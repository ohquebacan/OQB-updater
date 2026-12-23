#include "limpiezas.hpp"

#include <algorithm>
#include <memory>
#include <vector>

#include "confirm_page.hpp"
#include "constants.hpp"
#include "cuentas_offline.hpp"
#include "dialogue_page.hpp"
#include "limpiar_emunand.hpp"
#include "limpieza_mac.hpp"
#include "paginas_comunes.hpp"
#include "progress_event.hpp"
#include "utils.hpp"
#include "worker_page.hpp"

namespace i18n = brls::i18n;
using namespace i18n::literals;

namespace {
    using limpiarEmunand::Modo;
    using limpiarEmunand::Plan;

    // Reinicio como linkalho: al payload en Erista, spsm en Mariko.
    bool reiniciarYa(bool erista)
    {
        if (erista) {
            util::rebootToPayload(RCM_PAYLOAD_PATH);
            return false;
        }
        if (!util::prepareMarikoPayload()) return false;
        util::shutDown(true);
        return false;
    }

    /* La página final de la limpieza: si se vincularon las cuentas, el botón
       reinicia (los servicios de cuentas quedaron detenidos). Mismo reinicio
       que al actualizar Atmosphère. */
    class ConfirmPage_Reinicio : public ConfirmPage_Deferred
    {
    public:
        ConfirmPage_Reinicio(brls::StagedAppletFrame* frame, std::shared_ptr<std::string> mensaje, std::shared_ptr<bool> reiniciar, bool erista)
            : ConfirmPage_Deferred(frame, mensaje), reiniciar(reiniciar), erista(erista)
        {
            this->button->getClickEvent()->subscribe([reiniciar, erista](brls::View*) {
                if (!*reiniciar) return;
                if (!reiniciarYa(erista) && !erista) util::showDialogBoxInfo("menus/errors/mariko_payload_failed"_i18n);
            });
        }
        void draw(NVGcontext* vg, int x, int y, unsigned width, unsigned height, brls::Style* style, brls::FrameContext* ctx) override
        {
            if (*this->reiniciar && !this->etiqueta) {
                this->etiqueta = true;
                this->goHome = false;
                this->button->setLabel(this->erista ? "menus/common/reboot"_i18n : "menus/common/shut_down"_i18n);
                this->registerAction("", brls::Key::B, [] { return true; });
            }
            ConfirmPage_Deferred::draw(vg, x, y, width, height, style, ctx);
        }

    private:
        std::shared_ptr<bool> reiniciar;
        bool erista;
        bool etiqueta = false;
    };

    void terminado() { ProgressEvent::instance().setStep(ProgressEvent::instance().getMax()); }

    std::string t(const char* clave) { return i18n::getStr(std::string("menus/tools/") + clave); }

    /* Que limpiar de la emuNAND, lado a lado: lo que conserva las partidas
       primero (y elegido), y el borron total al final, en rojo. */
    class EligeModo : public vista::Vista
    {
    public:
        EligeModo(brls::StagedAppletFrame* frame, std::shared_ptr<Plan> plan, std::shared_ptr<Modo> modo) : frame(frame), plan(std::move(plan)), modo(std::move(modo))
        {
            const Plan& p = *this->plan;
            const size_t juegos = p.juegos.size(), sin = juegos - p.conArchivos, partidas = p.partidas.size();
            if (sin && p.conArchivos)
                this->opciones.push_back({Modo::SinArchivos, t("emu_1"), fmt::format("menus/tools/emu_1a"_i18n, sin), t("emu_1b"), fmt::format("menus/tools/emu_1c"_i18n, partidas), false});
            if (juegos)
                this->opciones.push_back({Modo::Juegos, t("emu_2"), fmt::format("menus/tools/emu_2a"_i18n, juegos), fmt::format("menus/tools/emu_2b"_i18n, partidas), t("emu_2c"), false});
            if (partidas)
                this->opciones.push_back({Modo::JuegosYPartidas, t("emu_3"), fmt::format("menus/tools/emu_3a"_i18n, juegos, partidas), t("emu_3b"), t("emu_3c"), true});
            this->accion(t("elegir"), brls::Key::A, [this] { this->aceptar(); });
            this->tecla(brls::Key::DLEFT, [this] { this->elegida = std::max(0, this->elegida - 1); });
            this->tecla(brls::Key::DRIGHT, [this] { this->elegida = std::min((int)this->opciones.size() - 1, this->elegida + 1); });
        }

    protected:
        void pintar(const vista::Pincel& p) override
        {
            const Plan& pl = *this->plan;
            const size_t juegos = pl.juegos.size();
            p.izq(130.0f, 124.0f, fmt::format("menus/tools/emu_tiene"_i18n, juegos, pl.partidas.size()), 25.0f, p.texto);
            std::string sub;
            if (juegos) sub = pl.conArchivos == juegos ? fmt::format("menus/tools/emu_todos_abren"_i18n, juegos) : fmt::format("menus/tools/emu_abren"_i18n, pl.conArchivos, juegos - pl.conArchivos);
            if (pl.nexus) sub += (sub.empty() ? "" : "  ·  ") + fmt::format("menus/tools/emu_nexus"_i18n, pl.nexus);
            sub += (sub.empty() ? "" : "  ·  ") + t("emu_sys");
            p.izq(130.0f, 158.0f, sub, 18.0f, p.tenue);

            const int n = (int)this->opciones.size();
            // Con una sola, no se estira a toda la pantalla.
            const float w = n == 1 ? 498.0f : (1020.0f - 24.0f * (n - 1)) / n;
            const bool dos = n < 3;
            for (int i = 0; i < n; ++i) {
                const Opcion& o = this->opciones[i];
                const NVGcolor c = o.total ? p.rojo : p.verde;
                const float x = 130.0f + i * (w + 24.0f), ancho = w - 52.0f;
                p.caja(x, 196.0f, w, 330.0f, i == this->elegida, c);
                p.izq(x + 26.0f, 240.0f, o.titulo, dos ? 26.0f : 23.0f, o.total ? p.rojo : p.texto, ancho);
                p.parrafo(x + 26.0f, 275.0f, o.que, dos ? 20.0f : 17.0f, p.claro, ancho, dos ? 30.0f : 27.0f);
                p.raya(x + 26.0f, 380.0f, ancho);
                if (o.total) p.punto(x + 38.0f, 418.0f, 8.0f, c);
                else p.visto(x + 38.0f, 418.0f, 11.0f);
                p.izq(x + 62.0f, 418.0f, o.queda, dos ? 20.0f : 17.0f, c, ancho - 36.0f);
                p.parrafo(x + 26.0f, 448.0f, o.nota, dos ? 17.0f : 16.0f, p.tenue, ancho, 25.0f);
                this->toque(x, 196.0f, w, 330.0f, [this, i] {
                    // El primer toque la elige y el segundo la abre: una es irreversible.
                    if (this->elegida == i) this->aceptar();
                    else this->elegida = i;
                });
            }
            p.nota(560.0f, t("emu_nota"), p.claro);
        }

    private:
        struct Opcion {
            Modo modo;
            std::string titulo, que, queda, nota;
            bool total;  // borra las partidas
        };
        void aceptar()
        {
            *this->modo = this->opciones[this->elegida].modo;
            this->frame->nextStage();
        }
        brls::StagedAppletFrame* frame;
        const std::shared_ptr<Plan> plan;
        const std::shared_ptr<Modo> modo;
        std::vector<Opcion> opciones;
        int elegida = 0;
    };

    // La confirmacion, con el texto de lo que se eligio en la etapa de antes.
    class ConfirmaModo : public ConfirmPage
    {
    public:
        ConfirmaModo(brls::StagedAppletFrame* frame, std::function<std::string()> texto) : ConfirmPage(frame, " "), texto(std::move(texto))
        {
            // B vuelve a elegir, no cierra todo.
            this->registerAction("brls/hints/back"_i18n, brls::Key::B, [frame] {
                frame->previousStage();
                return true;
            });
        }
        void willAppear(bool resetState) override
        {
            this->label->setText(this->texto());
            this->start = std::chrono::high_resolution_clock::now();
            this->invalidate();
            ConfirmPage::willAppear(resetState);
        }

    private:
        const std::function<std::string()> texto;
    };

    std::string resultadoCuentas(const cuentasOffline::Resultado& c)
    {
        std::string s = c.error                              ? t("cuentas_offline_error")
                        : c.vinculadas == 0 && c.fallos == 0 ? t("cuentas_offline_nada")
                                                             : fmt::format("menus/tools/cuentas_offline_listo"_i18n, c.vinculadas);
        if (c.reiniciar) s += t("cuentas_offline_reiniciar");
        return s;
    }
}  // namespace

namespace limpiezas {

    void mac()
    {
        using vista::Explica;
        brls::StagedAppletFrame* frame = new MarcoEtapas();
        frame->setTitle(t("clean_mac"));
        Explica::Datos d;
        d.sub = t("mac_intro");
        d.columnas = {{"menus/vista/se_quita"_i18n, Explica::Tono::Aviso, false,
                       {{t("mac_a"), t("mac_a2")}, {t("mac_b"), t("mac_b2")}, {t("mac_c"), ".Spotlight-V100, .fseventsd, .Trashes"}}},
                      {"menus/vista/no_toca"_i18n, Explica::Tono::Bien, true,
                       {{t("mac_d"), t("mac_d2")}, {t("mac_e"), t("mac_e2")}, {t("mac_f"), t("mac_f2")}}}};
        d.boton = t("limpiar");
        frame->addStage(new Explica(frame, d));
        auto mensaje = std::make_shared<std::string>();
        frame->addStage(new WorkerPage(frame, t("clean_mac_trabajando"), [mensaje]() {
            *mensaje = limpiezaMac::resumen(limpiezaMac::limpiar());
            terminado();
        }));
        frame->addStage(new ConfirmPage_Deferred(frame, mensaje));
        brls::Application::pushView(frame);
    }

    void cuentas(bool erista)
    {
        using vista::Explica;
        cuentasOffline::leer();  // antes de la pregunta, como linkalho
        brls::StagedAppletFrame* frame = new MarcoEtapas();
        frame->setTitle(t("cuentas_offline"));
        Explica::Datos d;
        d.sub = t("cu_intro");
        d.columnas = {{t("cu_cambia"), Explica::Tono::Acento, false, {{t("cu_a"), t("cu_a2")}, {t("cu_b"), t("cu_b2")}}},
                      {t("cu_saber"), Explica::Tono::Bien, true, {{t("cu_c"), t("cu_c2")}, {t("cu_d"), t("cu_d2")}}}};
        d.boton = t("cu_vincular");
        frame->addStage(new Explica(frame, d));
        auto mensaje = std::make_shared<std::string>();
        auto reiniciar = std::make_shared<bool>(false);
        frame->addStage(new WorkerPage(frame, t("cuentas_offline_trabajando"), [mensaje, reiniciar]() {
            const cuentasOffline::Resultado c = cuentasOffline::vincular();
            *reiniciar = c.reiniciar;
            std::string s = resultadoCuentas(c);
            s.erase(0, std::min(s.find_first_not_of('\n'), s.size()));
            *mensaje = s;
            terminado();
        }));
        frame->addStage(new ConfirmPage_Reinicio(frame, mensaje, reiniciar, erista));
        brls::Application::pushView(frame);
    }

    void emunand(bool erista)
    {
        using limpiarEmunand::Donde;
        auto plan = std::make_shared<Plan>(limpiarEmunand::armar());
        const char* aviso = plan->donde == Donde::SysNand                             ? "limpiar_emunand_sysnand"
                            : plan->donde == Donde::SinCarpeta                        ? "limpiar_emunand_sin_carpeta"
                            : plan->donde != Donde::Emunand || plan->error            ? "limpiar_emunand_error"
                            : plan->juegos.empty() && plan->partidas.empty()          ? "limpiar_emunand_nada"
                                                                                      : nullptr;
        if (aviso) {
            util::showDialogBoxInfo(t(aviso));
            return;
        }
        auto modo = std::make_shared<Modo>(Modo::Juegos);
        const size_t sinArchivos = plan->juegos.size() - plan->conArchivos;
        brls::StagedAppletFrame* frame = new MarcoEtapas();
        frame->setTitle(t("limpiar_emunand"));
        frame->addStage(new EligeModo(frame, plan, modo));
        frame->addStage(new ConfirmaModo(frame, [plan, modo, sinArchivos] {
            if (*modo == Modo::SinArchivos) return fmt::format("menus/tools/limpiar_emunand_confirm_sin_archivos"_i18n, sinArchivos);
            if (*modo == Modo::Juegos) return fmt::format("menus/tools/limpiar_emunand_confirm_juegos"_i18n, plan->juegos.size());
            return fmt::format("menus/tools/limpiar_emunand_confirm_partidas"_i18n, plan->juegos.size(), plan->partidas.size());
        }));
        auto mensaje = std::make_shared<std::string>();
        frame->addStage(new WorkerPage(frame, t("limpiar_emunand_trabajando"), [mensaje, plan, modo, sinArchivos]() {
            const limpiarEmunand::Resultado r = limpiarEmunand::ejecutar(*plan, *modo);
            if (r.cambio && r.juegos == 0 && r.partidas == 0)
                *mensaje = t("limpiar_emunand_cambio");
            else {
                const bool sin = *modo == Modo::SinArchivos;
                std::string s = fmt::format("menus/tools/limpiar_emunand_listo_juegos"_i18n, r.juegos, sin ? sinArchivos : plan->juegos.size());
                if (*modo == Modo::JuegosYPartidas) s += fmt::format("menus/tools/limpiar_emunand_listo_partidas"_i18n, r.partidas, plan->partidas.size());
                if (r.quedanJuegos >= 0)
                    s += sin ? fmt::format("menus/tools/limpiar_emunand_quedan_sin_archivos"_i18n, r.quedanJuegos)
                             : fmt::format("menus/tools/limpiar_emunand_quedan"_i18n, r.quedanJuegos, r.quedanPartidas);
                if (r.juegosMal || r.partidasMal || r.cambio) s += t("limpiar_emunand_fallos");
                *mensaje = s;
            }
            cuentasOffline::leer();  // antes de la pregunta, como linkalho
            terminado();
        }));
        /* Al terminar: vincular las cuentas sin conexion (linkalho), para que los
           juegos no se queden esperando la nube ni pidan vincular. */
        auto vincular = std::make_shared<bool>(false);
        auto reiniciar = std::make_shared<bool>(false);
        frame->addStage(new DialoguePage_optional(frame, t("cuentas_offline_pregunta"), vincular));
        frame->addStage(new WorkerPage(frame, t("cuentas_offline_trabajando"), [vincular, reiniciar, mensaje]() {
            if (*vincular) {
                const cuentasOffline::Resultado c = cuentasOffline::vincular();
                *reiniciar = c.reiniciar;
                *mensaje += resultadoCuentas(c);
            }
            terminado();
        }));
        frame->addStage(new ConfirmPage_Reinicio(frame, mensaje, reiniciar, erista));
        brls::Application::pushView(frame);
    }

}  // namespace limpiezas
