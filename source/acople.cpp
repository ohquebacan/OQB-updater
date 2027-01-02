#include "acople.hpp"

#include <algorithm>
#include <filesystem>

#include "confirm_page.hpp"
#include "fs.hpp"
#include "iconos_oqb.hpp"
#include "nexus_tab.hpp"
#include "openpak_pasos.hpp"
#include "openpak_tab.hpp"
#include "actividad.hpp"
#include "oqb_theme.hpp"
#include "progress_event.hpp"
#include "remoto_dibujo.hpp"
#include "textos.hpp"
#include "utils.hpp"

namespace i18n = brls::i18n;
using namespace i18n::literals;
using vista::Pincel;

namespace acople {

    namespace {
        std::string t(const std::string& clave) { return i18n::getStr("menus/acople/" + clave); }

        constexpr float ARRIBA = 214.0f;
        // Con tres tarjetas van más juntas: si no, la última tapa el botón.
        float alto(int n) { return n > 2 ? 90.0f : 118.0f; }
        float paso(int n) { return n > 2 ? 100.0f : 132.0f; }
        constexpr float BOTON_Y = 597.0f;

        bool espera(const std::string& ruta) { return ruta == "/atmosphere/package3" || ruta == "/atmosphere/stratosphere.romfs"; }

        // Los motivos de Nexus se escribieron para ir a mitad de una frase.
        std::string frase(std::string s)
        {
            if (!s.empty() && s[0] >= 'a' && s[0] <= 'z') s[0] -= 'a' - 'A';
            return s;
        }

        std::string nombre(Tarjeta::Que q)
        {
            if (q == Tarjeta::Que::Remoto) return "OQB Remote Play";
            return q == Tarjeta::Que::Nexus ? "Nexus Bacán" : "OpenPak";
        }

        void logo(const Pincel& p, Tarjeta::Que q, float cx, float cy, float lado, bool encendido)
        {
            if (q == Tarjeta::Que::OpenPak) {
                using openpakPasos::Pieza;
                const Pieza z = encendido ? Pieza::Hecha : Pieza::Falta;
                openpakPasos::dibujarLogo(p, cx - lado / 2, cy - lado / 2, lado, {z, z, z});
            }
            else if (q == Tarjeta::Que::Remoto) remoto::imagen(p, encendido ? "logo" : "logo_apagado", cx - lado / 2, cy - lado / 2, lado, lado);
            else iconos::nexusBacan(p.vg, cx - lado / 2, cy - lado / 2, lado, p.alfa, encendido);
        }
    }  // namespace

    std::string vigente(const std::string& ruta)
    {
        std::error_code ec;
        const std::string aio = ruta + ".aio";
        return espera(ruta) && std::filesystem::exists(aio, ec) ? aio : ruta;
    }

    static bool copiar(const std::string& de, const std::string& a)
    {
        std::error_code ec, ec2;
        std::filesystem::remove(a, ec);  // en la Switch, copiar encima de uno existente puede fallar
        if (!fs::copyFile(de, a)) return false;
        const auto x = std::filesystem::file_size(de, ec), y = std::filesystem::file_size(a, ec2);
        return !ec && !ec2 && x == y;
    }

    bool respaldar(const std::string& ruta, const std::string& copia)
    {
        actividad::paso(actividad::texto("respaldando", actividad::nombre(ruta)));
        return copiar(vigente(ruta), copia);
    }

    bool deshacer(const std::string& copia, const std::string& ruta)
    {
        actividad::paso(actividad::texto("deshaciendo", actividad::nombre(ruta)));
        const std::string destino = espera(ruta) ? ruta + ".aio" : ruta;
        if (copiar(copia, destino)) return true;
        // Un .aio a medias dejaría la consola sin arrancar: mejor el que ya estaba.
        std::error_code ec;
        if (espera(ruta)) std::filesystem::remove(destino, ec);
        return false;
    }

    std::string tomarError()
    {
        ProgressEvent& e = ProgressEvent::instance();
        std::string error;
        if (e.getInterupt()) error = t("cancelado");
        else if (e.getStatusCode() > 399) error = util::getErrorMessage(e.getStatusCode());
        e.setInterupt(false);
        e.setStatusCode(0);
        return error;
    }

    void ponerOpenPak(const openpakOqb::Reponer& plan, std::vector<std::string>& fallos)
    {
        actividad::paso(actividad::texto("volviendo", "OpenPak"));
        const std::string error = textos::aviso(openpakOqb::reponer(plan));
        if (!error.empty()) {
            fallos.push_back(i18n::getStr("menus/acople/fallo_openpak", error));
            return;
        }
        if (const std::string red = openpakOqb::reponerRed(plan); !red.empty()) fallos.push_back(i18n::getStr("menus/acople/fallo_red", red));
        if (openpakOqb::apagadoEnLaOtra(plan)) fallos.push_back(i18n::getStr("menus/acople/fallo_otra"));
    }

    // --- Elegir -------------------------------------------------------------
    Elegir::Elegir(brls::StagedAppletFrame* frame, Datos datos) : frame(frame), d(std::move(datos)), foco((int)this->d.tarjetas.size())
    {
        this->accion(this->d.boton, brls::Key::A, [this] { this->aceptar(); });
        this->tecla(brls::Key::DUP, [this] { this->mover(-1); });
        this->tecla(brls::Key::DDOWN, [this] { this->mover(1); });
    }

    void Elegir::willAppear(bool resetState)
    {
        this->desde = std::chrono::steady_clock::now();
        Vista::willAppear(resetState);
    }

    // Las que no se pueden no se eligen: se saltean.
    void Elegir::mover(int dy)
    {
        const int n = this->d.tarjetas.size();
        for (int i = this->foco + dy; i >= 0 && i <= n; i += dy)
            if (i == n || this->d.tarjetas[i].motivo.empty()) {
                this->foco = i;
                return;
            }
    }

    void Elegir::aceptar()
    {
        // El toque que abrió esta pantalla no debe pasarla.
        if (std::chrono::steady_clock::now() - this->desde < std::chrono::milliseconds(700)) return;
        if (this->foco < (int)this->d.tarjetas.size()) {
            bool& si = *this->d.tarjetas[this->foco].elegida;
            si = !si;
        }
        else this->frame->nextStage();
    }

    void Elegir::pintar(const Pincel& p)
    {
        const int n = this->d.tarjetas.size();
        const float ALTO = alto(n), PASO = paso(n);
        this->ayuda(brls::Key::A, this->foco == n ? this->d.boton : t("cambiar"));
        p.izq(130.0f, 128.0f, t("titulo"), 30.0f, p.texto);
        p.parrafo(130.0f, 150.0f, this->d.sub, 18.0f, p.tenue, 1020.0f, 24.0f);

        const NVGcolor coral = Pincel::suave(OpenPakTab::colorAviso(), p.alfa);
        for (int i = 0; i < n; ++i) {
            const Tarjeta& c = this->d.tarjetas[i];
            const float y = ARRIBA + i * PASO, cy = y + ALTO / 2;
            const bool puede = c.motivo.empty(), si = puede && *c.elegida;
            p.caja(130.0f, y, 1020.0f, ALTO, this->foco == i);
            logo(p, c.que, 192.0f, cy, (c.que == Tarjeta::Que::OpenPak ? 66.0f : 72.0f) * (n > 2 ? 0.9f : 1.0f), si);
            // El nombre y su texto, centrados juntos: el texto puede ser de uno o dos renglones.
            const std::string texto = puede ? (si ? c.si : c.no) : frase(c.motivo);
            const float arriba = cy - (30.0f + p.parrafo(258.0f, 0.0f, texto, 17.0f, p.claro, 640.0f, 23.0f, false)) / 2;
            p.izq(258.0f, arriba + 13.0f, nombre(c.que), 23.0f, si ? p.texto : p.tenue, 400.0f);
            p.parrafo(258.0f, arriba + 30.0f, texto, 17.0f, puede ? p.claro : coral, 640.0f, 23.0f);
            if (puede) {
                p.der(1062.0f, cy, si ? t("se_pone") : t("no_por_ahora"), 17.0f, si ? p.verde : p.tenue, 160.0f);
                p.interruptor(1124.0f, cy, si);
                this->toque(130.0f, y, 1020.0f, ALTO, [this, i] {
                    this->foco = i;
                    this->aceptar();
                });
            }
            else p.der(1124.0f, cy, t("esta_vez_no"), 17.0f, coral, 200.0f);
        }

        // Cómo queda la consola con lo elegido.
        const float ry = ARRIBA + n * PASO + (n > 2 ? 16.0f : 26.0f);
        p.izq(130.0f, ry, t("queda"), 17.0f, p.tenue);
        float x = 130.0f + p.mide(t("queda"), 17.0f) + 20.0f;
        x += p.pildora(x, ry, this->d.base, p.acento) + 12.0f;
        for (const Tarjeta& c : this->d.tarjetas)
            if (c.motivo.empty() && *c.elegida) {
                p.izq(x, ry, "+", 19.0f, p.tenue);
                x += 24.0f;
                x += p.pildora(x, ry, nombre(c.que), p.verde) + 12.0f;
            }

        p.boton(640.0f, BOTON_Y, this->d.boton, this->foco == n);
        this->toque(462.0f, BOTON_Y - 28.0f, 356.0f, 56.0f, [this, n] {
            this->foco = n;
            this->aceptar();
        });
    }

    // --- Fallos -------------------------------------------------------------
    Fallos::Fallos(brls::StagedAppletFrame* frame, std::shared_ptr<std::vector<std::string>> fallos) : frame(frame), fallos(std::move(fallos))
    {
        this->accion(t("seguir"), brls::Key::A, [this] { this->seguir(); });
        this->accion("", brls::Key::B, [] {});  // falta reiniciar: no se vuelve atrás
    }

    void Fallos::seguir()
    {
        if (this->pasado) return;
        this->pasado = true;
        this->frame->nextStage();
    }

    void Fallos::draw(NVGcontext* vg, int x, int y, unsigned width, unsigned height, brls::Style* style, brls::FrameContext* ctx)
    {
        if (this->fallos->empty()) {
            this->seguir();
            return;
        }
        Vista::draw(vg, x, y, width, height, style, ctx);
    }

    void Fallos::pintar(const Pincel& p)
    {
        const NVGcolor coral = Pincel::suave(OpenPakTab::colorAviso(), p.alfa);
        p.aviso(158.0f, 150.0f, 26.0f, coral);
        p.izq(206.0f, 138.0f, t("fallo_titulo"), 28.0f, p.texto, 940.0f);
        p.izq(206.0f, 172.0f, t("fallo_sub"), 18.0f, p.tenue, 940.0f);
        float y = 222.0f;
        for (const std::string& f : *this->fallos) {
            p.caja(130.0f, y, 1020.0f, 118.0f);
            p.parrafo(158.0f, y + 24.0f, f, 18.0f, p.claro, 964.0f, 25.0f);
            y += 132.0f;
        }
        p.boton(640.0f, BOTON_Y, t("seguir"), true);
        this->toque(462.0f, BOTON_Y - 28.0f, 356.0f, 56.0f, [this] { this->seguir(); });
    }

}  // namespace acople
