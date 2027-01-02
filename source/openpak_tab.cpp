#include "openpak_tab.hpp"
#include "openpak_marcas.hpp"
#include "openpak_vivo.hpp"

#include <optional>
#include <switch.h>

#include <algorithm>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>

#include "app_update.hpp"
#include "confirm_page.hpp"
#include "fs.hpp"
#include "hora.hpp"
#include "openpak_oqb.hpp"
#include "openpak_pasos.hpp"
#include "oqb_theme.hpp"
#include "pagina_oqb.hpp"
#include "paginas_comunes.hpp"
#include "pack_list_item.hpp"
#include "progress_event.hpp"
#include "textos.hpp"
#include "utils.hpp"
#include "vista_oqb.hpp"
#include "worker_page.hpp"
#include "ventana_aviso.hpp"

namespace i18n = brls::i18n;
using namespace i18n::literals;

namespace {

    constexpr const char VISTO_PATH[] = "/config/aio-switch-updater/openpak_visto";
    constexpr const char WEB[] = "https://openpak.org";
    constexpr const char DISCORD[] = "https://discord.gg/dmztkueT5u";  // el de openpak.org y su documentación

    // Una entrada con icono en su tarjeta (PaginaOqb lo dibuja a la izquierda).
    class ItemConIcono : public PackListItem, public ConIcono
    {
    public:
        using PackListItem::PackListItem;
    };
    // Para probar sin publicar: un zip en la SD gana a la descarga.
    constexpr const char ZIP_LOCAL[] = "/config/aio-switch-updater/openpak/";
    int visto = -1;
    bool algoPendiente = false;
    constexpr const char WEB_ESTADO[] = "https://status.openpak.org";

    // El error del último paso, para decirlo al volver a la sección.
    std::string pendiente;

    std::string otraNand(const openpakOqb::Estado& e) { return e.emummc == 0 ? "emuMMC" : "sysMMC"; }
    std::string aquiNand(const openpakOqb::Estado& e) { return e.emummc == 0 ? "sysMMC" : "emuMMC"; }

    std::string firmaDe(const openpakOqb::Estado& e)
    {
        return e.variante + e.version + (e.atmosphereSd ? "1" : "0") + (e.atmosphereEnUso ? "1" : "0") + (e.respaldo ? "1" : "0") +
               (e.activo ? "1" : "0") + (e.aioPendiente ? "1" : "0") + (e.reiniciarRed ? "1" : "0") + (e.porMover ? "1" : "0") + (e.activoOtra ? "1" : "0") + std::to_string(e.emummc) +
               (e.activo ? openpakOqb::usuarioVinculado() : std::string());
    }

    /* Un flujo de pasos: explicación, el trabajo y el final. `reiniciar`: el
       final ofrece reiniciar (lo que cambia se aplica al arrancar). */
    void flujo(const std::string& titulo, std::function<brls::View*(brls::StagedAppletFrame*)> explica, std::function<void()> trabajo, const std::string& final, bool reiniciar)
    {
        pendiente.clear();
        brls::StagedAppletFrame* frame = new MarcoEtapas();
        frame->setTitle(titulo);
        frame->addStage(explica(frame));
        frame->addStage(new WorkerPage(frame, "menus/openpak/working"_i18n, [trabajo]() {
            trabajo();
            pendiente = textos::aviso(openpakOqb::ultimoError());
            for (const auto& n : openpakOqb::ultimasNotas()) brls::Logger::info("OpenPak: {}", n);
        }));
        if (reiniciar)
            frame->addStage(new ConfirmPage_AmsUpdate(frame, final, util::isErista()));
        else
            frame->addStage(new ConfirmPage_Done(frame, final));
        brls::Application::pushView(frame);
    }

    void flujo(const std::string& titulo, const std::string& explica, std::function<void()> trabajo, const std::string& final, bool reiniciar)
    {
        flujo(titulo, [explica](brls::StagedAppletFrame* frame) -> brls::View* {
            ConfirmPage* c = new ConfirmPage(frame, explica);
            c->explicacion();
            return c;
        }, trabajo, final, reiniciar);
    }

    std::string t(const std::string& clave) { return i18n::getStr("menus/openpak/" + clave); }

    using openpakPasos::Fila;
    using openpakPasos::Marca;
    using openpakPasos::Pieza;

    // Cómo está cada paso y dónde corre: lo pone armar() y lo usan las pantallas de los pasos.
    openpakPasos::Logo hechos{};
    std::string donde;

    std::string tituloPaso(int paso) { return "OpenPak · " + t(paso == 0 ? "p_ams" : paso == 1 ? "pa_red" : "p_cuenta"); }

    openpakPasos::Datos datosPaso(int paso)
    {
        openpakPasos::Datos d;
        d.paso = paso;
        d.logo = hechos;
        d.logo[paso] = Pieza::Toca;
        d.pie = donde;
        return d;
    }

    // El final de los pasos 1 y 2: falta reiniciar.
    openpakPasos::Datos finalPaso(int paso)
    {
        openpakPasos::Datos d = datosPaso(paso);
        d.logo[paso] = Pieza::Hecha;
        d.titulo = "menus/openpak/ams_reboot"_i18n;
        d.boton = util::isErista() ? t("pa_reiniciar") : "menus/common/shut_down"_i18n;
        if (paso == 0) {
            d.sub = t("pa_1_listo");
            d.filas = {{t("pa_1a_si"), t("pa_1a_volver"), Marca::Hecha}, {t("pa_1b_si"), t("pa_1b_arranque"), Marca::Hecha}};
        }
        else {
            d.sub = t("pa_2_listo");
            d.filas = {{t("pa_2a"), t("pa_2a_sub"), Marca::Hecha}, {t("pa_2b"), t("pa_2b_si"), Marca::Hecha}};
        }
        d.filas.push_back({t("pa_rein"), t(paso == 0 ? "pa_rein_1" : "pa_rein_2"), Marca::Toca});
        return d;
    }

    // Un paso completo: qué se hace, el avance y el final, o el error si no se pudo.
    void flujoPaso(openpakPasos::Datos antes, openpakPasos::Datos durante, std::function<void()> trabajo, openpakPasos::Durante::Mirar mirar, openpakPasos::Datos despues)
    {
        pendiente.clear();
        const int paso = antes.paso;
        auto* frame = new openpakPasos::Marco(paso, hechos);
        frame->setTitle(tituloPaso(paso));
        frame->addStage(new openpakPasos::Antes(frame, std::move(antes)));
        frame->addStage(new openpakPasos::Durante(frame, std::move(durante), [trabajo]() {
            trabajo();
            pendiente = textos::aviso(openpakOqb::ultimoError());
            for (const auto& n : openpakOqb::ultimasNotas()) brls::Logger::info("OpenPak: {}", n);
        }, std::move(mirar)));
        // El error se dice en el final: al volver a la sección no se repite.
        frame->addStage(new openpakPasos::Despues(std::move(despues), []() {
            const std::string e = pendiente;
            pendiente.clear();
            return e;
        }));
        brls::Application::pushView(frame);
    }

    /* El resultado de su diagnóstico, fila por fila, como lo muestra su app
       (diag_value y diag_advice de diagnostics.c, con nuestros textos). */
    std::string valorDiag(const diagnostics& d, int fila)
    {
        if (fila == 0) return !d.enabled ? t("diag_off") : d.hosts_ok ? t("diag_match") : t("diag_check_rules");
        if (fila == 8) return d.reboot ? t("diag_reboot_needed") : t("diag_no_changes");
        if (d.reboot || !d.enabled) return t("diag_skipped");
        if (fila == 1) {
            switch (d.cert) {
                case CERT_ACTIVE: return t("diag_active");
                case CERT_INACTIVE: return t("diag_not_active");
                case CERT_SKIPPED: return t("diag_skipped");
                default: return t("diag_probe_error");
            }
        }
        if (!d.online) return t("diag_offline");
        switch (fila) {
            case 2: {
                switch (d.dns) {
                    case DNS_DISTINCT: return t("diag_dns_distinct");
                    case DNS_SAME: return t("diag_dns_same");
                    case DNS_BLOCKED: return t("diag_dns_blocked");
                    case DNS_FAILED: return t("diag_dns_failed");
                    default: return t("diag_skipped");
                }
            }
            case 3: return d.profile ? t("diag_reached") : t("diag_unavailable");
            case 4: return d.auth ? t("diag_reached") : t("diag_unavailable");
            case 5:
            case 6: {
                if (d.udp_error) return t("diag_probe_error");
                const unsigned r = (d.replies >> (2 * (fila - 5))) & 3;
                return r == 3 ? "10025 + 10125" : r == 2 ? "10125" : r == 1 ? "10025" : t("diag_no_reply");
            }
            default: return d.changed ? t("diag_nat_varies") : d.replies == 15 ? t("diag_nat_stable") : t("diag_nat_unknown");
        }
    }

    std::string consejoDiag(const diagnostics& d)
    {
        if (!d.enabled) return t("diag_tip_off");
        if (d.reboot) return t("diag_tip_reboot");
        if (!d.hosts_ok || d.cert != CERT_ACTIVE) return t("diag_tip_reapply");
        if (!d.online) return t("diag_tip_offline");
        if (d.dns != DNS_DISTINCT) return t("diag_tip_dns");
        if (!d.profile || !d.auth) return t("diag_tip_server");
        if (d.udp_error || d.replies != 15) return t("diag_tip_udp");
        if (d.changed) return t("diag_tip_nat");
        return t("diag_tip_ok");
    }

    void caja(NVGcontext* vg, float x, float y, float w, float h, NVGcolor fondo, NVGcolor borde)
    {
        nvgBeginPath(vg);
        nvgRoundedRect(vg, x, y, w, h, 16.0f);
        nvgFillColor(vg, fondo);
        nvgFill(vg);
        nvgStrokeColor(vg, borde);
        nvgStrokeWidth(vg, 1.0f);
        nvgStroke(vg);
    }

    // 2 verde (bien), 1 dorado (revisar), 0 gris (omitido o sin datos).
    int tonoDiag(const diagnostics& d, int fila)
    {
        if (fila == 0) return !d.enabled ? 0 : d.hosts_ok ? 2 : 1;
        if (fila == 8) return d.reboot ? 1 : 2;
        if (d.reboot || !d.enabled) return 0;
        if (fila == 1) return d.cert == CERT_ACTIVE ? 2 : 1;
        if (!d.online) return 1;
        switch (fila) {
            case 2: return d.dns == DNS_DISTINCT ? 2 : 1;
            case 3: return d.profile ? 2 : 1;
            case 4: return d.auth ? 2 : 1;
            case 5:
            case 6: return !d.udp_error && ((d.replies >> (2 * (fila - 5))) & 3) == 3 ? 2 : 1;
            default: return d.changed ? 1 : d.replies == 15 ? 2 : 0;
        }
    }

    // El resultado: arriba la conclusión y las 9 pruebas en dos columnas.
    vista::Comprobacion::Datos resumirDiag(const diagnostics& r)
    {
        using Estado = vista::Comprobacion::Estado;
        static const char* const filas[] = {"diag_hosts", "diag_cert", "diag_dns", "diag_profile", "diag_auth",
                                            "diag_udp1", "diag_udp2", "diag_nat", "diag_reboot"};
        vista::Comprobacion::Datos d;
        const std::string consejo = consejoDiag(r);
        const bool bien = consejo == t("diag_tip_ok");
        d.estado = bien ? Estado::Bien : Estado::Revisar;
        d.titulo = bien ? t("di_bien") : t("di_mal");
        d.sub = bien ? t("di_bien_sub") : consejo;
        d.dosColumnas = true;
        for (int i = 0; i < 9; ++i) {
            const int tono = tonoDiag(r, i);
            d.pruebas.push_back({t(filas[i]), "", valorDiag(r, i), tono == 2 ? Estado::Bien : tono == 1 ? Estado::Revisar : Estado::SinDatos});
        }
        return d;
    }

    void diagnostico(const nlohmann::ordered_json& nxlinks)
    {
        const openpakOqb::Estado e = openpakOqb::leer(nxlinks);
        auto resultado = std::make_shared<diagnostics>();
        brls::StagedAppletFrame* frame = new MarcoEtapas();
        frame->setTitle(t("diag_ventana"));
        frame->addStage(new WorkerPage(frame, t("diag_working"), [e, resultado]() {
            *resultado = openpakOqb::diagnosticar(e);
            ProgressEvent::instance().setStep(ProgressEvent::instance().getMax());
        }));
        frame->addStage(new vista::Comprobacion([resultado] { return resumirDiag(*resultado); }, [] { brls::Application::popView(); }));
        brls::Application::pushView(frame);
    }

}  // namespace

bool OpenPakTab::seen()
{
    if (visto < 0) {
        std::error_code ec;
        visto = std::filesystem::exists(VISTO_PATH, ec) ? 1 : 0;
    }
    return visto == 1;
}

bool OpenPakTab::working(const nlohmann::ordered_json& nxlinks)
{
    const openpakOqb::Estado e = openpakOqb::leer(nxlinks);
    return e.activo && e.atmosphereEnUso;
}

bool OpenPakTab::necesita() { return algoPendiente; }

NVGcolor OpenPakTab::colorTitulos() { return oqb::oscuro() ? nvgRGB(84, 214, 196) : nvgRGB(10, 116, 104); }
NVGcolor OpenPakTab::colorAviso() { return oqb::oscuro() ? nvgRGB(255, 158, 102) : nvgRGB(178, 78, 20); }

std::string OpenPakTab::firmaTodo(const openpakOqb::Estado& e) const
{
    std::string s = firmaDe(e) + "|" + this->servicio + (this->juegos.hay ? "1" : "0") + std::to_string(this->juegos.funcionan) + "," +
                    std::to_string(this->juegos.beta) + "," + std::to_string(this->juegos.cambios) + "," + std::to_string(this->juegos.caratulas.size()) + "," + std::to_string(this->enLinea);
    for (const auto& a : openpakOqb::avisos(e)) s += "|" + a.clave + a.dato;
    return s;
}

void OpenPakTab::willAppear(bool resetState)
{
    // El servicio y los juegos, como mucho cada 10 minutos (el catálogo, una vez al día).
    const auto ahora = std::chrono::steady_clock::now();
    if (!this->consulta && (this->ultimaConsulta.time_since_epoch().count() == 0 || ahora - this->ultimaConsulta > std::chrono::minutes(10))) {
        this->ultimaConsulta = ahora;
        this->visitas = openpakJuegos::visitas();
        this->consulta = std::make_unique<openpakJuegos::Consulta>();
    }
    if (!seen()) {
        visto = 1;
        std::ofstream(VISTO_PATH).put('1');
    }
    brls::List::willAppear(resetState);
}

OpenPakTab::OpenPakTab(const nlohmann::ordered_json& nxlinks, const std::string& ultimaVersion)
    : brls::List(), nxlinks(nxlinks), ultimaVersion(ultimaVersion)
{
    this->armar();
}

bool OpenPakTab::recargar()
{
    if (!pendiente.empty()) {
        const std::string e = pendiente;
        pendiente.clear();
        util::showDialogBoxInfo(fmt::format("menus/openpak/failed"_i18n, e));
    }
    if (this->novedad()) {
        this->juegos = this->consulta->resumen;
        this->servicio = this->consulta->servicio;
        this->enLinea = this->consulta->enLinea;
        this->consulta.reset();
    }
    // Se cerró la página de juegos: sus cambios ya se vieron.
    if (this->visitas != openpakJuegos::visitas()) this->juegos.cambios = 0;
    const std::string ahora = this->firmaTodo(openpakOqb::leer(this->nxlinks));
    if (ahora == this->firma) return false;
    this->clear(true);
    this->armar();
    return true;
}

namespace {

    int logo(NVGcontext* vg)
    {
        static int id = 0;  // una vez por sesión
        if (id == 0) id = nvgCreateImage(vg, "romfs:/openpak/logo.png", 0);
        return id;
    }


    // Texto en renglones de `alto`; devuelve cuántos hicieron falta (hasta `maximo` se dibujan).
    int renglones(NVGcontext* vg, float x, float y, float ancho, float alto, int maximo, const std::string& t, bool dibujar)
    {
        const char *p = t.c_str(), *fin = p + t.size();
        NVGtextRow fila;
        int n = 0;
        while (p < fin && nvgTextBreakLines(vg, p, fin, ancho, &fila, 1) > 0) {
            if (dibujar && n < maximo) {
                nvgBeginPath(vg);
                nvgText(vg, x, y + n * alto, fila.start, fila.end);
            }
            p = fila.next;
            ++n;
        }
        return n;
    }

    /* Arriba de todo: cómo está OpenPak, en grande, con lo que toca hacer (la entrada
       que la sigue) y a la derecha sus tres pasos, que también se eligen. El logo va
       de fondo. */
    class Carta : public brls::View, public ConBoton
    {
    public:
        struct Paso {
            std::string titulo, detalle, estado;
            bool listo;
            std::string accion{};  // el paso que toca: lo que hace al abrirlo, en vez del estado
        };
        Carta(std::string titulo, std::string mensaje, bool conAccion, std::vector<Paso> pasos)
            : titulo(std::move(titulo)), mensaje(std::move(mensaje)), conAccion(conAccion), pasos(std::move(pasos))
        {
            this->redondos = true;
            this->setHeight(214);
        }
        int botones() const override { return (int)this->conAccion + (int)this->pasos.size(); }
        bool dibujado(int i) const override { return !this->conAccion || i > 0; }
        void lugarBoton(int i, float ancho, float, float& x, float& y, float& w, float& h) const override
        {
            if (!this->dibujado(i)) {
                x = 32.0f;
                y = 142.0f;
                w = 270.0f;
                h = 52.0f;
                return;
            }
            w = PASO;
            h = 60.0f;
            x = ancho - 18.0f - w;
            y = 9.0f + (i - (int)this->conAccion) * 68.0f;
        }
        void layout(NVGcontext*, brls::Style*, brls::FontStash*) override {}
        void draw(NVGcontext* vg, int ix, int iy, unsigned width, unsigned height, brls::Style*, brls::FrameContext* ctx) override
        {
            const float x = ix, y = iy, w = width, h = height;
            const int regular = ctx->fontStash->regular;
            const bool oscuro = oqb::oscuro();
            const NVGcolor texto = this->a(ctx->theme->textColor), tenue = this->a(ctx->theme->descriptionColor);
            const NVGcolor aviso = OpenPakTab::colorAviso();

            nvgBeginPath(vg);
            nvgRoundedRect(vg, x, y, w, h, 20.0f);
            nvgFillPaint(vg, nvgLinearGradient(vg, x, y, x + w * 0.9f, y + h * 0.6f, this->a(oscuro ? nvgRGB(20, 98, 91) : nvgRGB(176, 230, 222)),
                                               this->a(oscuro ? nvgRGB(13, 26, 28) : nvgRGB(234, 247, 245))));
            nvgFill(vg);
            // El logo, grande y tenue, recortado por la carta.
            if (const int id = logo(vg); id > 0) {
                constexpr float LADO = 396.0f;
                NVGpaint tinta = nvgImagePattern(vg, x + 328.0f - LADO / 2, y + 112.0f - LADO / 2, LADO, LADO, 0, id, 1.0f);
                tinta.innerColor = tinta.outerColor = this->a(oscuro ? nvgRGBAf(0.47f, 1.0f, 0.94f, 0.17f) : nvgRGBAf(0.05f, 0.50f, 0.45f, 0.13f));
                nvgFillPaint(vg, tinta);
                nvgFill(vg);
            }
            NVGcolor borde = OpenPakTab::colorTitulos();
            borde.a = 0.75f;
            nvgStrokeColor(vg, this->a(borde));
            nvgStrokeWidth(vg, 2.0f);
            nvgStroke(vg);

            const float tx = x + 32.0f, tw = w - PASO - 18.0f - 32.0f - 22.0f;
            const int grande = vista::letraGrande(vg);
            nvgFontFaceId(vg, grande >= 0 ? grande : regular);
            nvgFontSize(vg, 62.0f);
            if (const float mide = nvgTextBounds(vg, 0, 0, this->titulo.c_str(), nullptr, nullptr); mide > tw) nvgFontSize(vg, 62.0f * tw / mide);
            nvgFillColor(vg, texto);
            nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
            nvgBeginPath(vg);
            // Sin botón, todo baja un poco y abajo va cuántos pasos están listos.
            const float baja = this->conAccion ? 0.0f : 8.0f;
            nvgText(vg, tx, y + 45.0f + baja, this->titulo.c_str(), nullptr);
            nvgFontFaceId(vg, regular);
            // Dos renglones; los avisos con más detalle, más chico y en tres.
            nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_TOP);
            nvgTextLineHeight(vg, 1.0f);
            nvgFontSize(vg, 18.0f);
            if (renglones(vg, 0, 0, tw, 0, 0, this->mensaje, false) <= 2) renglones(vg, tx, y + 78.0f + baja, tw, 25.0f, 2, this->mensaje, true);
            else {
                nvgFontSize(vg, 15.0f);
                renglones(vg, tx, y + 75.0f + baja, tw, 19.0f, 3, this->mensaje, true);
            }
            if (!this->conAccion) {
                const int listos = (int)std::count_if(this->pasos.begin(), this->pasos.end(), [](const Paso& p) { return p.listo; });
                float bx = tx;
                for (const Paso& p : this->pasos) {
                    nvgBeginPath(vg);
                    nvgRoundedRect(vg, bx, y + 171.0f, 34.0f, 8.0f, 4.0f);
                    nvgFillColor(vg, this->a(p.listo ? oqb::verdeTexto() : aviso));
                    nvgFill(vg);
                    bx += 44.0f;
                }
                nvgFontSize(vg, 16.0f);
                nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
                nvgFillColor(vg, texto);
                nvgBeginPath(vg);
                nvgText(vg, bx + 6.0f, y + 176.0f, i18n::getStr("menus/openpak/pa_cuantos", std::to_string(listos)).c_str(), nullptr);
            }

            for (size_t i = 0; i < this->pasos.size(); ++i) {
                const Paso& p = this->pasos[i];
                const float px = x + w - 18.0f - PASO, py = y + 9.0f + i * 68.0f, cy = py + 30.0f;
                nvgBeginPath(vg);
                nvgRoundedRect(vg, px, py, PASO, 60.0f, 14.0f);
                nvgFillColor(vg, this->a(oscuro ? nvgRGB(24, 33, 36) : nvgRGB(250, 253, 253)));
                nvgFill(vg);
                // Lo que falta, en coral; del tema, solo el botón del paso que toca.
                const bool toca = !p.accion.empty();
                NVGcolor c = p.listo ? oqb::verdeTexto() : aviso;
                if (!p.listo) {
                    NVGcolor orilla = c;
                    orilla.a = toca ? 0.8f : 0.45f;
                    nvgStrokeColor(vg, this->a(orilla));
                    nvgStrokeWidth(vg, 1.0f);
                    nvgStroke(vg);
                }
                nvgBeginPath(vg);
                nvgCircle(vg, px + 30.0f, cy, 14.0f);
                NVGcolor relleno = c;
                if (!p.listo) relleno.a = 0.18f;
                nvgFillColor(vg, this->a(relleno));
                nvgFill(vg);
                if (p.listo) {
                    nvgBeginPath(vg);
                    nvgMoveTo(vg, px + 23.5f, cy + 0.5f);
                    nvgLineTo(vg, px + 28.0f, cy + 5.0f);
                    nvgLineTo(vg, px + 36.5f, cy - 4.5f);
                    nvgLineCap(vg, NVG_ROUND);
                    nvgLineJoin(vg, NVG_ROUND);
                    nvgStrokeColor(vg, this->a(oscuro ? nvgRGB(16, 26, 26) : nvgRGB(255, 255, 255)));
                    nvgStrokeWidth(vg, 3.0f);
                    nvgStroke(vg);
                }
                else {
                    nvgStrokeColor(vg, this->a(c));
                    nvgStrokeWidth(vg, 1.5f);
                    nvgStroke(vg);
                    nvgFontSize(vg, 17.0f);
                    nvgFillColor(vg, this->a(c));
                    nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
                    nvgBeginPath(vg);
                    nvgText(vg, px + 30.0f, cy + 1.0f, std::to_string(i + 1).c_str(), nullptr);
                }
                nvgFontSize(vg, 17.0f);
                nvgFillColor(vg, this->a(c));
                nvgTextAlign(vg, NVG_ALIGN_RIGHT | NVG_ALIGN_MIDDLE);
                nvgBeginPath(vg);
                if (toca) {
                    const float ancho = nvgTextBounds(vg, 0, 0, p.accion.c_str(), nullptr, nullptr) + 36.0f;
                    nvgRoundedRect(vg, px + PASO - 12.0f - ancho, cy - 18.0f, ancho, 36.0f, 18.0f);
                    nvgFillColor(vg, this->a(oqb::acentoFuerte()));
                    nvgFill(vg);
                    nvgFillColor(vg, this->a(oscuro ? oqb::sobreAcento() : nvgRGB(255, 255, 255)));
                    nvgBeginPath(vg);
                    nvgText(vg, px + PASO - 30.0f, cy + 1.0f, p.accion.c_str(), nullptr);
                }
                else nvgText(vg, px + PASO - 18.0f, cy + 1.0f, p.estado.c_str(), nullptr);
                nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
                nvgFontSize(vg, 18.0f);
                nvgFillColor(vg, texto);
                nvgBeginPath(vg);
                nvgText(vg, px + 58.0f, cy - 10.0f, p.titulo.c_str(), nullptr);
                nvgFontSize(vg, 14.0f);
                nvgFillColor(vg, tenue);
                nvgBeginPath(vg);
                nvgText(vg, px + 58.0f, cy + 13.0f, p.detalle.c_str(), nullptr);
            }
            nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_TOP);
        }

    private:
        static constexpr float PASO = 428.0f;
        const std::string titulo, mensaje;
        const bool conAccion;
        const std::vector<Paso> pasos;
    };

    // Dónde corre, en píldoras; la del servicio, con un punto de su color.
    class Lugar : public brls::View
    {
    public:
        Lugar(std::vector<std::string> chips, std::string servicio) : chips(std::move(chips)), servicio(std::move(servicio)) { this->setHeight(40); }
        void layout(NVGcontext*, brls::Style*, brls::FontStash*) override {}
        void draw(NVGcontext* vg, int x, int y, unsigned width, unsigned height, brls::Style*, brls::FrameContext* ctx) override
        {
            nvgFontFaceId(vg, ctx->fontStash->regular);
            nvgFontSize(vg, 15.0f);
            nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
            const float alto = 32.0f, cy = y + height / 2.0f;
            float px = x;
            for (size_t i = 0; i < this->chips.size() + !this->servicio.empty(); ++i) {
                const bool deServicio = i == this->chips.size();
                const std::string c = deServicio ? t("servicio_" + this->servicio) : this->chips[i];
                const float antes = deServicio ? 32.0f : 13.0f, w = antes + nvgTextBounds(vg, 0, 0, c.c_str(), nullptr, nullptr) + 13.0f;
                NVGcolor tinta = OpenPakTab::colorTitulos();
                tinta.a = 0.10f;
                nvgBeginPath(vg);
                nvgRoundedRect(vg, px, cy - alto / 2, w, alto, alto / 2);
                nvgFillColor(vg, this->a(tinta));
                nvgFill(vg);
                tinta.a = 0.32f;
                nvgStrokeColor(vg, this->a(tinta));
                nvgStrokeWidth(vg, 1.0f);
                nvgStroke(vg);
                if (deServicio) {
                    nvgBeginPath(vg);
                    nvgCircle(vg, px + 19.0f, cy, 5.0f);
                    nvgFillColor(vg, this->a(this->servicio == "ok" ? oqb::verdeTexto() : this->servicio == "down" ? oqb::rojoTexto() : OpenPakTab::colorAviso()));
                    nvgFill(vg);
                }
                nvgFillColor(vg, this->a(ctx->theme->textColor));
                nvgBeginPath(vg);
                nvgText(vg, px + antes, cy + 1.0f, c.c_str(), nullptr);
                px += w + 9.0f;
            }
            nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_TOP);
        }

    private:
        const std::vector<std::string> chips;
        const std::string servicio;
    };

    // Tus juegos en OpenPak, con sus carátulas. Toda la ficha es la entrada que la sigue.
    class FichaJuegos : public brls::View, public ConBoton
    {
    public:
        FichaJuegos(std::string titulo, std::string detalle, std::string cambios, std::vector<std::string> jpgs)
            : titulo(std::move(titulo)), detalle(std::move(detalle)), cambios(std::move(cambios)), jpgs(std::move(jpgs))
        {
            this->setHeight(72);
        }
        ~FichaJuegos() override
        {
            for (int id : this->imagenes)
                if (id > 0) nvgDeleteImage(brls::Application::getNVGContext(), id);
        }
        bool dibujado(int) const override { return true; }
        void lugarBoton(int, float ancho, float alto, float& x, float& y, float& w, float& h) const override
        {
            x = y = 0.0f;
            w = ancho;
            h = alto;
        }
        void layout(NVGcontext*, brls::Style*, brls::FontStash*) override {}
        void draw(NVGcontext* vg, int x, int y, unsigned width, unsigned height, brls::Style*, brls::FrameContext* ctx) override
        {
            if (!this->leidas) {
                this->leidas = true;
                for (auto& j : this->jpgs) this->imagenes.push_back(nvgCreateImageMem(vg, 0, reinterpret_cast<unsigned char*>(j.data()), (int)j.size()));
                std::vector<std::string>().swap(this->jpgs);
            }
            caja(vg, x, y, width, height, this->a(oqb::tarjeta()), this->a(ctx->theme->sidebarSeparatorColor));
            const float cy = y + height / 2.0f;
            nvgFontFaceId(vg, ctx->fontStash->regular);
            nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
            nvgFontSize(vg, 19.0f);
            nvgFillColor(vg, this->a(ctx->theme->textColor));
            nvgBeginPath(vg);
            nvgText(vg, x + 20, cy - 12.0f, this->titulo.c_str(), nullptr);
            nvgFontSize(vg, 15.0f);
            nvgFillColor(vg, this->a(ctx->theme->descriptionColor));
            nvgBeginPath(vg);
            const float fin = nvgText(vg, x + 20, cy + 14.0f, this->detalle.c_str(), nullptr);
            if (!this->cambios.empty()) {
                nvgFillColor(vg, this->a(OpenPakTab::colorTitulos()));
                nvgBeginPath(vg);
                nvgText(vg, fin, cy + 14.0f, ("  ·  " + this->cambios).c_str(), nullptr);
            }
            nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_TOP);

            nvgStrokeColor(vg, this->a(ctx->theme->descriptionColor));
            nvgStrokeWidth(vg, 2.2f);
            nvgLineCap(vg, NVG_ROUND);
            nvgLineJoin(vg, NVG_ROUND);
            nvgBeginPath(vg);
            nvgMoveTo(vg, x + width - 30.0f, cy - 8.0f);
            nvgLineTo(vg, x + width - 22.0f, cy);
            nvgLineTo(vg, x + width - 30.0f, cy + 8.0f);
            nvgStroke(vg);
            constexpr float LADO = 54.0f;
            float px = x + width - 48.0f - LADO;
            for (auto it = this->imagenes.rbegin(); it != this->imagenes.rend(); ++it) {
                if (*it <= 0) continue;
                nvgBeginPath(vg);
                nvgRoundedRect(vg, px, cy - LADO / 2, LADO, LADO, 10.0f);
                nvgFillPaint(vg, nvgImagePattern(vg, px, cy - LADO / 2, LADO, LADO, 0, *it, this->getAlpha()));
                nvgFill(vg);
                px -= LADO + 10.0f;
            }
        }

    private:
        const std::string titulo, detalle, cambios;
        std::vector<std::string> jpgs;
        std::vector<int> imagenes;
        bool leidas = false;
    };

    std::string nombreVariante(const std::string& v)
    {
        if (v == "nexus-oc") return "Nexus OC";
        if (v == "nexus") return "Nexus";
        if (v == "oc") return "OC";
        return "Normal";
    }

    // Lo instalado espera el reinicio: el final de ese paso.
    void reiniciar(bool delAtmosphere)
    {
        const int paso = delAtmosphere ? 0 : 1;
        auto* frame = new openpakPasos::Marco(paso, hechos);
        frame->setTitle(tituloPaso(paso));
        openpakPasos::Datos d = finalPaso(paso);
        // La red también pide reiniciar al desactivarla: sin filas que digan lo contrario.
        if (!delAtmosphere) {
            d.logo = hechos;
            d.sub = t("hero_reboot_net");
            d.filas = {{t("pa_rein"), t("reboot_explain"), Marca::Toca}};
        }
        frame->addStage(new openpakPasos::Despues(d, nullptr));
        brls::Application::pushView(frame);
    }

    // Qué hacer con un firmware que OpenPak no soporta (-1 viejo, 1 nuevo).
    void avisoFirmware(int fuera, const std::string& firmware)
    {
        if (fuera < 0) util::showDialogBoxInfo(i18n::getStr("menus/openpak/fw_old_how", firmware));
        else if (fuera > 0) util::showDialogBoxInfo(i18n::getStr("menus/openpak/fw_new_how", firmware));
        else util::showDialogBoxInfo(fmt::format("menus/openpak/bad_firmware"_i18n, firmware));
    }

    // `version`: la que corre, si es anterior a la de la app, y si OpenPak está activado aquí.
    void instalar(const std::string& variante, const std::string& url, int fwFuera = 0, const std::string& firmware = "",
                  const std::string& packViejo = "", std::optional<std::pair<std::string, bool>> version = std::nullopt)
    {
        // Sin firmware compatible, el Atmosphère con OpenPak no sirve: no se instala.
        if (fwFuera != 0) { avisoFirmware(fwFuera, firmware); return; }
        // Con un pack viejo, poner solo package3 y kips puede dejar la consola sin arrancar.
        if (!packViejo.empty()) { util::showDialogBoxInfo(i18n::getStr("menus/openpak/pack_old_how", packViejo)); return; }
        const std::string local = std::string(ZIP_LOCAL) + "OpenPak-OQB-" + variante + ".zip";
        std::error_code ec;
        const bool hayLocal = std::filesystem::exists(local, ec);
        if (url.empty() && !hayLocal) {
            util::showDialogBoxInfo("menus/openpak/no_url"_i18n);
            return;
        }
        openpakPasos::Datos antes = datosPaso(0);
        antes.titulo = t("pa_1");
        antes.sub = t("pa_1_sub");
        antes.filas = {{t("pa_1a"), t("pa_1a_sub")}, {t("pa_1b"), t("pa_no_toca")}, {t("pa_1c"), t("pa_rein_1")}};
        antes.boton = t("pa_instalar");
        openpakPasos::Datos durante = datosPaso(0);
        durante.titulo = t("pa_instalando");
        durante.sub = t("pa_no_apagues");
        durante.filas = {{t("pa_1a"), t("pa_1a_sub"), Marca::Toca}, {t("pa_1b_va"), t("pa_no_toca")}, {t("pa_rein"), t("pa_rein_1"), Marca::Luego}};
        // Con uno anterior en uso: el Atmosphère y la red a la vez, con un solo reinicio.
        openpakPasos::Datos despues = finalPaso(0);
        if (version) {
            const std::string de = i18n::getStr("menus/openpak/ve_de", version->first, openpakOqb::version());
            const Fila red = {t("ve_red"), t("ve_red_sub")}, rein = {t("pa_rein"), t("ve_rein")};
            antes.titulo = t("ve_titulo");
            antes.sub = de;
            antes.filas = {{t("ve_ams"), t("pa_no_toca")}};
            antes.boton = i18n::getStr("menus/openpak/btn_version", openpakOqb::version());
            durante.titulo = t("ve_va");
            durante.filas = {{t("ve_ams"), t("pa_no_toca"), Marca::Toca}};
            despues.sub = i18n::getStr("menus/openpak/ve_listo", openpakOqb::version());
            despues.filas = {{t("pa_1b_si"), t("pa_1b_arranque"), Marca::Hecha}};
            if (version->second) {
                antes.filas.push_back(red);
                durante.filas.push_back(red);
                despues.filas.push_back({red.titulo, red.sub, Marca::Hecha});
            }
            antes.filas.push_back(rein);
            durante.filas.push_back({rein.titulo, rein.sub, Marca::Luego});
            despues.filas.push_back({rein.titulo, rein.sub, Marca::Toca});
        }
        const bool nueva = version.has_value(), conRed = nueva && version->second;
        openpakOqb::empezarAtmosphere();
        flujoPaso(antes, durante,
              [url, local, hayLocal, nueva]() {
                  if (hayLocal) {
                      fs::createTree(DOWNLOAD_PATH);
                      fs::copyFile(local, CUSTOM_FILENAME);
                  }
                  const std::string de = hayLocal ? "" : url;
                  if (nueva) openpakOqb::actualizar(de);
                  else openpakOqb::instalarAtmosphere(de);
              },
              [nueva, conRed](float barra, std::vector<Fila>& filas) {
                  const int fase = openpakOqb::faseAtmosphere();
                  if (nueva) {
                      const float ams = fase == 0 ? 0.0f : fase == 1 ? 0.05f + 0.65f * barra : fase == 2 ? 0.72f : 0.75f + 0.25f * barra;
                      if (fase < 4) return conRed ? ams * 0.75f : ams;
                      filas[0].marca = Marca::Hecha;
                      filas[1].marca = Marca::Toca;
                      return 0.75f + 0.25f * barra;
                  }
                  if (fase > 0) {
                      filas[0] = {t("pa_1a_si"), t("pa_1a_sub"), Marca::Hecha};
                      filas[1].marca = Marca::Toca;
                  }
                  // Casi todo es la descarga; el resto, comprobar el zip y copiarlo.
                  return fase == 0 ? 0.0f : fase == 1 ? 0.05f + 0.65f * barra : fase == 2 ? 0.72f : 0.75f + 0.25f * barra;
              }, despues);
    }

    void elegir(const std::string& pregunta, const std::string& a, std::function<void()> fa, const std::string& b, std::function<void()> fb);

    // El paso 2, la primera vez o para reaplicarlo.
    void ponerRed(bool otraVez)
    {
        openpakPasos::Datos antes = datosPaso(1);
        antes.titulo = t(otraVez ? "pa_2_otra" : "pa_2");
        antes.sub = t(otraVez ? "pa_2_otra_sub" : "pa_2_sub");
        antes.filas = {{t("pa_2a"), t("pa_2a_sub")}, {t("pa_2b"), t("pa_2b_sub")}, {t("pa_1c"), t("pa_rein_2")}};
        antes.boton = t(otraVez ? "reapply" : "btn_activate");
        openpakPasos::Datos durante = datosPaso(1);
        durante.titulo = t("pa_instalando");
        durante.sub = t("pa_no_apagues");
        durante.filas = {{t("pa_2a"), t("pa_2a_sub"), Marca::Toca}, {t("pa_2b"), t("pa_2b_sub")}, {t("pa_rein"), t("pa_rein_2"), Marca::Luego}};
        flujoPaso(antes, durante, []() { openpakOqb::activar(); }, [](float barra, std::vector<Fila>& filas) {
            // Los pasos de openpakOqb::activar: del 7 en adelante son las reglas de red.
            if (barra >= 7.0f / 9.0f - 0.01f) {
                filas[0].marca = Marca::Hecha;
                filas[1].marca = Marca::Toca;
            }
            return barra;
        }, finalPaso(1));
    }

    void activar(const openpakOqb::Estado& e)
    {
        if (e.emummc < 0) { util::showDialogBoxInfo(t("nand_unknown")); return; }
        if (!e.firmwareOk) { avisoFirmware(openpakOqb::firmwareFuera(e), e.firmware); return; }
        if (!e.atmosphereSd) { util::showDialogBoxInfo("menus/openpak/need_ams"_i18n); return; }
        // En sysMMC hace falta el Atmosphère por NAND (el de antes lo dejaba solo en emuMMC).
        if (e.emummc == 0 && e.nivelLado < 2) { util::showDialogBoxInfo(t("sysmmc_need_ams")); return; }
        auto seguir = []() {
            ponerRed(false);
        };
        /* En la consola original, dos avisos con «Cancelar» primero (el que queda
           elegido): solo lo activa quien de verdad quiere. */
        if (e.emummc == 0) {
            const std::string aviso = e.sysmmcEnLinea ? t("sysmmc_online_warn") : t("sysmmc_warn");
            elegir(aviso, "menus/common/cancel"_i18n, []() {}, t("sysmmc_continue"), [seguir]() {
                elegir(t("sysmmc_confirm"), "menus/common/cancel"_i18n, []() {}, t("sysmmc_yes"), seguir);
            });
        }
        else seguir();
    }

    void reaplicar()
    {
        ponerRed(true);
    }

    void desactivar()
    {
        flujo(t("turn_off"), [](brls::StagedAppletFrame* frame) -> brls::View* {
            using vista::Explica;
            Explica::Datos d;
            d.titulo = t("de_titulo");
            d.sub = t("de_sub");
            d.filas = {{"menus/vista/se_quita"_i18n, Explica::Tono::Mal, t("de_a")}, {t("vuelve"), Explica::Tono::Bien, t("de_b")}, {t("despues"), Explica::Tono::Aviso, t("de_c")}};
            d.boton = t("de_boton");
            return new Explica(frame, d);
        }, []() { openpakOqb::desactivar(); }, t("turned_off"), true);
    }

    void volverAms()
    {
        flujo("menus/openpak/ams_remove"_i18n, "menus/openpak/ams_remove_explain"_i18n,
              []() { openpakOqb::quitarAtmosphere(); }, "menus/openpak/ams_removed"_i18n, true);
    }

    using vista::PaginaQr;

    // Los tres pasos de la cuenta, con lo que ya está hecho.
    void abrirCuenta(bool activo, const std::string& vinculado, std::function<void()> verJuegos)
    {
        const bool si = !vinculado.empty();
        openpakPasos::Datos d = datosPaso(2);
        if (si) d.logo[2] = Pieza::Hecha;
        d.pie = t("pa_entrar");
        d.titulo = si ? t("cu_si") : t("cu_no");
        d.sub = si ? t("pa_3_si_sub") : activo ? t("cu_no_sub") : t("cu_off_sub");
        if (si) {
            d.filas = {{t("pa_3a_si"), t("pa_3a_en"), Marca::Hecha}, {t("pa_3b_si"), t("pa_3b_en"), Marca::Hecha}, {t("cu_3"), t("cu_3b")}};
            d.boton = t("btn_juegos");
        }
        else d.filas = {{t("cu_1"), t("cu_1b"), Marca::Toca}, {t("cu_2"), t("cu_2b")}, {t("cu_3"), t("cu_3b")}};
        auto* frame = new openpakPasos::Marco(2, d.logo);
        frame->setTitle(tituloPaso(2));
        frame->addStage(new openpakPasos::Cuenta(d, WEB, "openpak.org", si ? vinculado : activo ? t("cu_pendiente") : t("cu_falta"), si, si ? verJuegos : nullptr));
        brls::Application::pushView(frame);
    }

    void abrirDiscord()
    {
        PaginaQr::Datos d;
        d.url = DISCORD;
        d.pie = "discord.gg/dmztkueT5u";
        d.titulo = t("di_titulo");
        d.sub = t("di_sub");
        d.icono = "romfs:/openpak/discord.png";
        d.pasos = {{t("di_1"), t("di_1b")}, {t("di_2"), t("di_2b")}, {t("di_3"), t("di_3b")}};
        vista::abrir(t("di_ventana"), new PaginaQr(d));
    }

    void abrirServicio()
    {
        PaginaQr::Datos d;
        d.url = WEB_ESTADO;
        d.pie = "status.openpak.org";
        d.titulo = t("es_titulo");
        d.sub = t("es_sub");
        d.pasos = {{t("di_1"), t("di_1b")}, {t("es_2"), t("es_2b")}, {t("es_3"), t("es_3b")}};
        vista::abrir(t("es_ventana"), new PaginaQr(d));
    }

    void abrirCreditos()
    {
        const auto nada = PaginaQr::Marca::Nada;
        PaginaQr::Datos d;
        d.url = "https://github.com/openpak/openpak-nro";
        d.pie = "github.com/openpak/openpak-nro";
        d.titulo = t("cr_titulo");
        d.sub = t("cr_sub");
        d.pasos = {{t("cr_a"), "AGPL-3.0", nada}, {t("cr_b"), t("cr_b2"), nada}, {t("cr_c"), t("cr_c2"), nada}};
        vista::abrir(t("cr_ventana"), new PaginaQr(d));
    }

    // Dos caminos en un diálogo de 2 botones (borealis no aguanta más).
    void elegir(const std::string& pregunta, const std::string& a, std::function<void()> fa, const std::string& b, std::function<void()> fb)
    {
        VentanaAviso* d = new VentanaAviso(pregunta);
        d->addButton(a, [d, fa](brls::View*) { d->close(fa); });
        d->addButton(b, [d, fb](brls::View*) { d->close(fb); });
        d->setCancelable(true);
        d->open();
    }

}  // namespace

void OpenPakTab::armar()
{
    const openpakOqb::Estado e = openpakOqb::leer(this->nxlinks);
    this->firma = this->firmaTodo(e);
    const std::string variante = e.variante;
    const std::string url = openpakOqb::urlAtmosphere(this->nxlinks, variante);
    const int fwFuera = openpakOqb::firmwareFuera(e);
    const std::string firmware = e.firmware;
    const std::string packViejo = e.packViejo ? e.amsEnUso : std::string();

    /* Un aviso a la vez, el más importante: primero lo que se arregla aquí,
       después el servicio y al final la versión nueva de la app. */
    const auto avisos = openpakOqb::avisos(e);
    const bool porReiniciar = e.aioPendiente || e.reiniciarRed;
    const bool faltaReaplicar = std::any_of(avisos.begin(), avisos.end(), [](const auto& a) { return a.clave.rfind("aviso_parches", 0) == 0 || a.clave == "aviso_reglas"; });
    const bool caido = e.activo && this->servicio == "down";
    const bool appNueva = e.activo && appUpdate::isAvailable(this->ultimaVersion);
    algoPendiente = porReiniciar || (e.activo && (e.porMover || e.porActualizar || !avisos.empty()));
    /* Se ve sola: un usuario con cuenta en línea que responde. Solo con OpenPak activo
       en esta NAND: si no, la cuenta que responde es la de Nintendo. */
    const std::string vinculado = e.activo ? openpakOqb::usuarioVinculado() : std::string();
    std::vector<unsigned long long> parchesDe;
    for (const auto& j : openpakOqb::juegosConParche(openpakOqb::parchesPendientes(e))) parchesDe.insert(parchesDe.end(), j.ids.begin(), j.ids.end());
    const auto verJuegos = [this, parchesDe]() { openpakJuegos::abrir(this->nxlinks, parchesDe); };

    /* La carta: cómo está, en grande, qué significa y la acción que toca ahora. */
    std::string titular = t("ca_casi"), estado, accion;
    std::function<void()> hacer;
    /* El paso que resuelve lo que falta, si es uno de los tres: la acción va en su
       fila, sin un botón aparte que haga lo mismo. */
    int toca = -1;
    if (e.emummc < 0) {
        titular = t("ca_nuevo");
        estado = t("nand_unknown");
    }
    else if (!e.activo && fwFuera != 0) {
        /* Firmware que OpenPak no soporta: se dice primero, antes de ofrecer
           el Atmosphère. Más viejo: actualizar pack y sistema. Más nuevo: esperar. */
        titular = t("ca_fw");
        estado = i18n::getStr(fwFuera < 0 ? "menus/openpak/hero_fw_old" : "menus/openpak/hero_fw_new", firmware);
        accion = fwFuera < 0 ? t("btn_update_fw") : t("btn_fw_why");
        hacer = [fwFuera, firmware]() { avisoFirmware(fwFuera, firmware); };
    }
    else if (!e.activo && !packViejo.empty()) {
        // Pack anterior al Atmosphère de OpenPak: primero el pack completo.
        titular = t("ca_pack");
        estado = i18n::getStr("menus/openpak/hero_pack_old", packViejo);
        accion = t("btn_update_fw");
        hacer = [packViejo]() { util::showDialogBoxInfo(i18n::getStr("menus/openpak/pack_old_how", packViejo)); };
    }
    else if (porReiniciar) {
        titular = t("ca_reinicia");
        estado = e.aioPendiente ? t("hero_reboot_ams") : t("hero_reboot_net");
        accion = t("btn_reboot");
        if (e.aioPendiente) toca = 0;
        else hacer = []() { reiniciar(false); };
    }
    else if (e.activo && !e.firmwareOk) {
        // Se actualizó la consola a un firmware sin soporte: lo que se puede hacer es quitarlo.
        titular = t("ca_fw");
        estado = i18n::getStr("menus/openpak/hero_fw_on", firmware);
        accion = t("turn_off");
        hacer = []() { desactivar(); };
    }
    else if (!e.atmosphereSd || (e.activo && !e.atmosphereEnUso)) {
        if (!e.activo) titular = t("ca_nuevo");
        estado = e.activo ? t("m_ams") : t("m_nuevo");
        accion = t("pa_instalar");
        toca = 0;
    }
    else if (e.activo && e.porMover) {
        estado = t("hero_move");
        accion = t("reapply");
        toca = 1;
    }
    else if (e.porActualizar && !(e.activo && e.porMover)) {
        titular = t("ca_version");
        estado = i18n::getStr("menus/openpak/hero_version", openpakOqb::version());
        accion = i18n::getStr("menus/openpak/btn_version", openpakOqb::version());
        toca = 0;
    }
    else if (!e.activo && e.emummc == 0 && e.sysmmcEnLinea) {
        // En línea oficial: se puede activar igual, con los dos avisos.
        titular = t("ca_aqui_no");
        estado = e.activoOtra ? t("hero_sysmmc_online_other") : t("hero_sysmmc_online");
        accion = i18n::getStr("menus/openpak/btn_activate_here", "sysMMC");
        hacer = [e]() { activar(e); };
    }
    else if (!e.activo && e.activoOtra) {
        // Activo en la otra NAND: aquí sigue apagado (y conectado a Nintendo).
        titular = t("ca_aqui_no");
        estado = i18n::getStr("menus/openpak/hero_other", otraNand(e), aquiNand(e));
        accion = i18n::getStr("menus/openpak/btn_activate_here", aquiNand(e));
        hacer = [e]() { activar(e); };
    }
    else if (!e.activo) {
        estado = t("hero_activate");
        accion = t("btn_activate");
        toca = 1;
    }
    else if (faltaReaplicar) {
        const auto a = std::find_if(avisos.begin(), avisos.end(), [](const auto& v) { return v.clave.rfind("aviso_parches", 0) == 0; });
        estado = a == avisos.end() ? t("m_reglas") : i18n::getStr("menus/openpak/" + a->clave + "_sub", a->dato);
        accion = t("reapply");
        toca = 1;
    }
    else if (caido) {
        titular = t("ca_caido");
        estado = t("aviso_caido_sub");
        accion = t("btn_status");
        hacer = []() { abrirServicio(); };
    }
    else if (appNueva) {
        titular = t("ca_si");
        estado = i18n::getStr("menus/openpak/aviso_app", this->ultimaVersion);
        accion = t("btn_update_app");
        const std::string tag = this->ultimaVersion;
        hacer = [tag]() { appUpdate::pushFlow(tag, true); };
    }
    else if (vinculado.empty()) {
        estado = t("m_cuenta");
        accion = t("pa_vincular");
        toca = 2;
    }
    else {
        titular = t("ca_si");
        // Lo que no impide jugar se dice aquí mismo.
        if (!avisos.empty()) estado = i18n::getStr("menus/openpak/" + avisos.front().clave + "_sub", avisos.front().dato);
        else if (this->servicio == "partial") estado = t("aviso_parcial_sub");
        else if (this->enLinea > 1) estado = i18n::getStr("menus/openpak/m_listo_vivo", std::to_string(this->enLinea), vinculado);
        else estado = i18n::getStr("menus/openpak/m_listo", vinculado);
        // Sus juegos ya tienen su propia tarjeta, justo debajo.
        accion = t("btn_vivo");
        hacer = []() { openpakVivo::abrir(); };
    }

    std::vector<Carta::Paso> pasos;
    pasos.push_back({t("p_ams"), e.porActualizar ? i18n::getStr("menus/openpak/ve_tienes", e.version) : t("step_ams_sub"),
                     e.porActualizar        ? i18n::getStr("menus/openpak/ve_hay", openpakOqb::version())
                     : e.atmosphereEnUso    ? t("ready")
                     : e.aioPendiente       ? "menus/openpak/ams_reboot"_i18n
                     : fwFuera != 0         ? t("fw_not_supported")
                     : !packViejo.empty()   ? t("pack_old")
                                            : t("pending"),
                     e.atmosphereEnUso});
    const bool porReaplicar = e.activo && (e.porMover || faltaReaplicar);
    pasos.push_back({t("p_red"), t("step_net_sub"),
                     porReaplicar   ? t("reapply")
                     : e.activo     ? "menus/openpak/on"_i18n
                     : e.activoOtra ? i18n::getStr("menus/openpak/on_other", otraNand(e))
                                    : t("pending"),
                     !porReaplicar && (e.activo || e.activoOtra)});
    pasos.push_back({t("p_cuenta"), vinculado.empty() ? t("p_cuenta_sub") : vinculado, vinculado.empty() ? t("pending") : t("ready"), !vinculado.empty()});

    if (toca >= 0) pasos[toca].accion = accion;
    hechos = {e.atmosphereEnUso ? Pieza::Hecha : Pieza::Falta, e.activo && !porReaplicar ? Pieza::Hecha : Pieza::Falta, vinculado.empty() ? Pieza::Falta : Pieza::Hecha};
    donde = nombreVariante(variante) + " · " + (e.emummc == 1 ? "emuMMC" : e.emummc == 0 ? "sysMMC" : "?") + " · " + (e.firmware.empty() ? std::string("?") : e.firmware);
    // La versión de OpenPak: la que trae la app y, si corre otra, de cuál se pasa.
    const std::string deOpenPak = "OpenPak " + (e.porActualizar ? e.version + " › " + openpakOqb::version() : openpakOqb::version());
    std::vector<std::string> chips = {deOpenPak, nombreVariante(variante), e.emummc == 1 ? "emuMMC" : e.emummc == 0 ? "sysMMC" : "?",
                                      "FW " + (e.firmware.empty() ? std::string("?") : e.firmware)};
    this->addView(new Carta(titular, estado, (bool)hacer, pasos));
    if (hacer) {
        PackListItem* boton = new PackListItem(accion);
        boton->setPositiveValue(accion);  // relleno con el acento
        boton->getClickEvent()->subscribe([hacer](brls::View*) { hacer(); });
        this->addView(boton);
    }

    // Los tres pasos: los dibuja la carta, aquí va lo que hace cada uno.
    {
        PackListItem* item = new PackListItem(t("p_ams"));
        const bool enUso = e.atmosphereEnUso, pendiente = e.aioPendiente, porActualizar = e.porActualizar, activo = e.activo;
        const std::string corre = e.version;
        item->getClickEvent()->subscribe([variante, url, enUso, pendiente, porActualizar, activo, corre, fwFuera, firmware, packViejo](brls::View*) {
            if (pendiente) reiniciar(true);
            else if (porActualizar) instalar(variante, url, fwFuera, firmware, "", std::make_pair(corre, activo));
            else if (enUso) util::showDialogBoxInfo(t("step_ams_ok"));
            else instalar(variante, url, fwFuera, firmware, packViejo);
        });
        this->addView(item);
    }
    {
        PackListItem* item = new PackListItem(t("p_red"));
        item->getClickEvent()->subscribe([e, faltaReaplicar](brls::View*) {
            if (e.activo && (e.porMover || faltaReaplicar) && e.firmwareOk)
                reaplicar();
            else if (e.activo)
                elegir(t("active_ask"), t("reapply"), []() { reaplicar(); }, t("turn_off"), []() { desactivar(); });
            else
                activar(e);
        });
        this->addView(item);
    }
    {
        PackListItem* item = new PackListItem(t("p_cuenta"));
        const bool activo = e.activo;
        item->getClickEvent()->subscribe([activo, vinculado, verJuegos](brls::View*) { abrirCuenta(activo, vinculado, verJuegos); });
        this->addView(item);
    }

    this->addView(new Lugar(chips, this->servicio));

    // Qué juegos funcionan, y si alguno de los instalados cambió.
    {
        const bool mios = this->juegos.hay && this->juegos.funcionan + this->juegos.beta > 0;
        const std::string cambios = this->juegos.cambios <= 0   ? ""
                                    : this->juegos.cambios == 1 ? t("compat_change")
                                                                : i18n::getStr("menus/openpak/compat_changes", std::to_string(this->juegos.cambios));
        this->addView(new FichaJuegos(mios ? t("tus_juegos") : t("compat"),
                                      mios ? i18n::getStr("menus/openpak/tus_juegos_sub", std::to_string(this->juegos.funcionan), std::to_string(this->juegos.beta)) : t("compat_sub"),
                                      cambios, this->juegos.caratulas));
        PackListItem* item = new PackListItem(t("compat"));
        item->getClickEvent()->subscribe([verJuegos](brls::View*) { verJuegos(); });
        this->addView(item);
    }

    // Lo demás. Sin nada puesto son cuatro y van en una sola fila.
    const bool sePuedeQuitar = e.activo || (e.atmosphereSd && e.respaldo);
    const bool pocas = !e.activo && !sePuedeQuitar;
    this->addView(new HeaderOqb(t("opciones"), pocas ? 4 : 3));
    {
        PackListItem* item = new PackListItem(t("diag"), "", pocas ? t("o_diag_sub2") : t("o_diag_sub"));
        item->getClickEvent()->subscribe([this](brls::View*) { diagnostico(this->nxlinks); });
        this->addView(item);
    }
    if (e.activo) {
        PackListItem* item = new PackListItem(t("reapply"), "", t("o_reaplicar_sub"));
        item->getClickEvent()->subscribe([](brls::View*) { reaplicar(); });
        this->addView(item);
    }
    // Lo que OpenPak dibuja en los íconos del menú HOME: es de la 0.8.2 y vive en la emuNAND.
    if (e.activo && e.emummc == 1 && e.nivelLado >= 4) {
        PackListItem* item = new PackListItem(t("o_marcas"), "", t("o_marcas_sub"));
        item->getClickEvent()->subscribe([](brls::View*) { openpakMarcas::abrir(); });
        this->addView(item);
    }
    // Fecha y hora (antes en Nextendo): mal puesta, rompe la conexión segura.
    {
        const std::time_t ahora = std::time(nullptr);
        std::tm local{};
        localtime_r(&ahora, &local);
        char fecha[32];
        std::strftime(fecha, sizeof(fecha), "%d/%m/%Y %H:%M", &local);
        const bool mal = local.tm_year + 1900 < 2026;
        PackListItem* item = new PackListItem("menus/openpak/clock"_i18n, "", mal ? "" : fecha);
        if (mal) item->setWarningValue(fecha);
        item->getClickEvent()->subscribe([](brls::View*) {
            brls::List* l = new brls::List();
            brls::ListItem* ya = new brls::ListItem("menus/time/sync"_i18n, "", "menus/openpak/clock_sync_sub"_i18n);
            ya->getClickEvent()->subscribe([](brls::View*) { hora::sincronizar(); });
            l->addView(ya);
            bool activa = false;
            const bool leida = hora::leerAutomatica(activa);
            brls::ListItem* auto_ = new brls::ListItem("menus/time/system_sync"_i18n, "", "menus/openpak/clock_auto_sub"_i18n);
            auto_->setValue(!leida ? "menus/about/status_unknown"_i18n : activa ? "menus/time/system_sync_on"_i18n : "menus/time/system_sync_off"_i18n);
            auto_->getClickEvent()->subscribe([](brls::View*) { hora::alternarAutomatica(); });
            l->addView(auto_);
            brls::AppletFrame* frame = new brls::AppletFrame(true, true);
            frame->setContentView(l);
            brls::PopupFrame::open("menus/openpak/clock"_i18n, frame, "", "");
        });
        this->addView(item);
    }
    // Su comunidad en Discord: el QR para abrirla en el teléfono.
    {
        ItemConIcono* item = new ItemConIcono(pocas ? t("o_discord") : t("discord"), "", t("o_discord_sub"));
        item->iconoRuta = "romfs:/openpak/discord.png";
        item->getClickEvent()->subscribe([](brls::View*) { abrirDiscord(); });
        this->addView(item);
    }
    {
        PackListItem* item = new PackListItem(pocas ? t("o_creditos") : "menus/openpak/credits"_i18n, "", pocas ? "AGPL-3.0" : t("credits_sub"));
        item->getClickEvent()->subscribe([](brls::View*) { abrirCreditos(); });
        this->addView(item);
    }
    // Quitar: desactivar la red, volver al Atmosphère de antes, o las dos cosas en orden.
    if (sePuedeQuitar) {
        PackListItem* item = new PackListItem(t("remove"), "", t("o_quitar_sub"));
        item->setPeligro(true);
        const bool activo = e.activo;
        // Primero la red y después el Atmosphère: con las redirecciones puestas y
        // el Atmosphère de antes, la consola queda sin conexión.
        item->getClickEvent()->subscribe([activo](brls::View*) {
            if (activo) desactivar();
            else volverAms();
        });
        this->addView(item);
    }
}
