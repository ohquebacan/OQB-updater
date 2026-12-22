#include "openpak_tab.hpp"

#include <switch.h>

#include <ctime>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>

#include "confirm_page.hpp"
#include "donar_page.hpp"
#include "fs.hpp"
#include "hora.hpp"
#include "openpak_oqb.hpp"
#include "oqb_theme.hpp"
#include "pagina_oqb.hpp"
#include "pack_list_item.hpp"
#include "progress_event.hpp"
#include "utils.hpp"
#include "worker_page.hpp"

namespace i18n = brls::i18n;
using namespace i18n::literals;

namespace {

    constexpr const char VISTO_PATH[] = "/config/aio-switch-updater/openpak_visto";
    constexpr const char CONFIRMADOS_PATH[] = "/config/aio-switch-updater/openpak_checklist.json";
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

    // El error del último paso, para decirlo al volver a la sección.
    std::string pendiente;

    // Un párrafo que puede tener el foco sin mostrar el marco.
    class Parrafo : public brls::Label
    {
    public:
        using brls::Label::Label;
        brls::View* getDefaultFocus() override { return this; }
        void onFocusGained() override
        {
            this->focused = true;
            this->getFocusEvent()->fire(this);
            if (this->hasParent()) this->getParent()->onChildFocusGained(this);
        }
    };

    void abrirDetalle(const std::string& titulo, const std::string& cuerpo, const std::string& qr,
                      std::function<void(bool)> alResponder = nullptr)
    {
        brls::List* l = new brls::List();
        Parrafo* texto = new Parrafo(brls::LabelStyle::REGULAR, cuerpo, true);
        texto->setFontSize(brls::Application::getStyle()->Label.descriptionFontSize + 2);
        l->addView(texto);
        if (!qr.empty()) l->addView(new QrFilaView(qr, "menus/openpak/scan"_i18n));
        if (alResponder) {
            brls::ListItem* si = new brls::ListItem("menus/openpak/done_yes"_i18n);
            si->getClickEvent()->subscribe([alResponder](brls::View*) { alResponder(true); brls::Application::popView(); });
            l->addView(si);
            brls::ListItem* no = new brls::ListItem("menus/openpak/done_no"_i18n);
            no->getClickEvent()->subscribe([alResponder](brls::View*) { alResponder(false); brls::Application::popView(); });
            l->addView(no);
        }
        else {
            brls::ListItem* volver = new brls::ListItem("menus/common/back"_i18n);
            volver->getClickEvent()->subscribe([](brls::View*) { brls::Application::popView(); });
            l->addView(volver);
        }
        brls::AppletFrame* frame = new brls::AppletFrame(true, true);
        frame->setContentView(l);
        brls::PopupFrame::open(titulo, frame, "", "");
    }

    bool confirmado(const std::string& clave)
    {
        const nlohmann::ordered_json j = fs::parseJsonFile(CONFIRMADOS_PATH);
        return j.is_object() && j.contains(clave) && j[clave].is_boolean() && j[clave].get<bool>();
    }

    void guardarConfirmado(const std::string& clave, bool valor)
    {
        nlohmann::ordered_json j = fs::parseJsonFile(CONFIRMADOS_PATH);
        if (!j.is_object()) j = nlohmann::ordered_json::object();
        j[clave] = valor;
        fs::writeJsonToFile(j, CONFIRMADOS_PATH);
    }

    std::string otraNand(const openpakOqb::Estado& e) { return e.emummc == 0 ? "emuMMC" : "sysMMC"; }
    std::string aquiNand(const openpakOqb::Estado& e) { return e.emummc == 0 ? "sysMMC" : "emuMMC"; }

    std::string firmaDe(const openpakOqb::Estado& e)
    {
        return e.variante + (e.atmosphereSd ? "1" : "0") + (e.atmosphereEnUso ? "1" : "0") + (e.respaldo ? "1" : "0") +
               (e.activo ? "1" : "0") + (e.aioPendiente ? "1" : "0") + (e.reiniciarRed ? "1" : "0") + (e.porMover ? "1" : "0") + (e.activoOtra ? "1" : "0") + std::to_string(e.emummc) +
               (e.activo ? openpakOqb::usuarioVinculado() : std::string());
    }

    /* Un flujo de pasos: explicación, el trabajo y el final. `reiniciar`: el
       final ofrece reiniciar (lo que cambia se aplica al arrancar). */
    void flujo(const std::string& titulo, const std::string& explica, std::function<void()> trabajo, const std::string& final, bool reiniciar)
    {
        pendiente.clear();
        brls::StagedAppletFrame* frame = new brls::StagedAppletFrame();
        frame->setTitle(titulo);
        ConfirmPage* c = new ConfirmPage(frame, explica);
        c->explicacion();
        frame->addStage(c);
        frame->addStage(new WorkerPage(frame, "menus/openpak/working"_i18n, [trabajo]() {
            trabajo();
            pendiente = openpakOqb::ultimoError();
            for (const auto& n : openpakOqb::ultimasNotas()) brls::Logger::info("OpenPak: {}", n);
        }));
        if (reiniciar)
            frame->addStage(new ConfirmPage_AmsUpdate(frame, final, util::isErista()));
        else
            frame->addStage(new ConfirmPage_Done(frame, final));
        brls::Application::pushView(frame);
    }

    std::string t(const std::string& clave) { return i18n::getStr("menus/openpak/" + clave); }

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

    /* El resultado: arriba la conclusión en una franja, y las 9 pruebas en dos
       columnas, cada una con su valor en verde, dorado o gris. */
    class ResultadoDiag : public ConfirmPage_Done
    {
        std::shared_ptr<diagnostics> d;

    public:
        ResultadoDiag(brls::StagedAppletFrame* frame, std::shared_ptr<diagnostics> d) : ConfirmPage_Done(frame, ""), d(std::move(d)) {}

        void draw(NVGcontext* vg, int x, int y, unsigned width, unsigned height, brls::Style* style, brls::FrameContext* ctx) override
        {
            ConfirmPage_Done::draw(vg, x, y, width, height, style, ctx);
            static const char* const filas[] = {"diag_hosts", "diag_cert", "diag_dns", "diag_profile", "diag_auth",
                                                "diag_udp1", "diag_udp2", "diag_nat", "diag_reboot"};
            const diagnostics& r = *this->d;
            const float m = 90.0f, ancho = width - 2 * m, x0 = x + m;
            nvgFontFaceId(vg, ctx->fontStash->regular);

            // La conclusión.
            const std::string consejo = consejoDiag(r);
            const bool bien = consejo == t("diag_tip_ok");
            NVGcolor c = bien ? oqb::verdeTexto() : oqb::doradoTexto(), fondo = c, borde = c;
            fondo.a = 0.10f;
            borde.a = 0.45f;
            caja(vg, x0, y + 20, ancho, 70, this->a(fondo), this->a(borde));
            nvgFontSize(vg, 18.0f);
            nvgTextLineHeight(vg, 1.25f);
            nvgFillColor(vg, this->a(c));
            nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
            float b[4];
            nvgTextBoxBounds(vg, 0, 0, ancho - 40, consejo.c_str(), nullptr, b);
            nvgBeginPath(vg);
            nvgTextBox(vg, x0 + 20, y + 55 - (b[3] - b[1]) / 2 + 11, ancho - 40, consejo.c_str(), nullptr);

            // Las pruebas: 5 a la izquierda y 4 a la derecha.
            const float gap = 16.0f, cw = (ancho - gap) / 2, fh = 46.0f, y0 = y + 106;
            for (int i = 0; i < 9; i++) {
                const int col = i < 5 ? 0 : 1, fila = i < 5 ? i : i - 5;
                const float fx = x0 + col * (cw + gap), fy = y0 + fila * (fh + 8);
                nvgBeginPath(vg);
                nvgRoundedRect(vg, fx, fy, cw, fh, 10.0f);
                nvgFillColor(vg, this->a(oqb::tarjeta()));
                nvgFill(vg);
                nvgFontSize(vg, 16.0f);
                nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
                nvgFillColor(vg, this->a(ctx->theme->textColor));
                nvgBeginPath(vg);
                nvgText(vg, fx + 16, fy + fh / 2, t(filas[i]).c_str(), nullptr);
                const int tono = tonoDiag(r, i);
                const std::string v = valorDiag(r, i);
                nvgFontSize(vg, 14.0f);
                const float pw = nvgTextBounds(vg, 0, 0, v.c_str(), nullptr, nullptr) + 20;
                NVGcolor tc = tono == 2 ? oqb::verdeTexto() : tono == 1 ? oqb::doradoTexto() : oqb::grisTexto(), pf = tc;
                pf.a = 0.14f;
                nvgBeginPath(vg);
                nvgRoundedRect(vg, fx + cw - 12 - pw, fy + 10, pw, fh - 20, 8.0f);
                nvgFillColor(vg, this->a(pf));
                nvgFill(vg);
                nvgFillColor(vg, this->a(tc));
                nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
                nvgBeginPath(vg);
                nvgText(vg, fx + cw - 12 - pw / 2, fy + fh / 2 + 1, v.c_str(), nullptr);
            }
            nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_TOP);
        }
    };

    void diagnostico(const nlohmann::ordered_json& nxlinks)
    {
        const openpakOqb::Estado e = openpakOqb::leer(nxlinks);
        auto resultado = std::make_shared<diagnostics>();
        brls::StagedAppletFrame* frame = new brls::StagedAppletFrame();
        frame->setTitle(t("diag"));
        frame->addStage(new WorkerPage(frame, t("diag_working"), [e, resultado]() {
            *resultado = openpakOqb::diagnosticar(e);
            ProgressEvent::instance().setStep(ProgressEvent::instance().getMax());
        }));
        frame->addStage(new ResultadoDiag(frame, resultado));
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

void OpenPakTab::willAppear(bool resetState)
{
    if (!seen()) {
        visto = 1;
        std::ofstream(VISTO_PATH).put('1');
    }
    brls::List::willAppear(resetState);
}

OpenPakTab::OpenPakTab(const nlohmann::ordered_json& nxlinks) : brls::List(), nxlinks(nxlinks)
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
    const std::string ahora = firmaDe(openpakOqb::leer(this->nxlinks));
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


    /* Arriba de todo: su logo, cómo está OpenPak en una frase y la variante,
       dónde corre y el firmware. A la derecha, la acción que toca (la entrada
       que la sigue, la dibuja PaginaOqb). */
    class Tarjeta : public brls::View, public ConBoton
    {
        std::string estado;
        bool bien;
        std::vector<std::string> chips;

    public:
        Tarjeta(std::string estado, bool bien, std::vector<std::string> chips)
            : estado(std::move(estado)), bien(bien), chips(std::move(chips))
        {
            this->setHeight(172);
        }
        void layout(NVGcontext*, brls::Style*, brls::FontStash*) override {}
        void draw(NVGcontext* vg, int x, int y, unsigned width, unsigned height, brls::Style*, brls::FrameContext* ctx) override
        {
            caja(vg, x, y, width, height, this->a(oqb::tarjeta()), this->a(ctx->theme->sidebarSeparatorColor));
            const float lado = 96.0f, ly = y + (height - lado) / 2;
            if (const int id = logo(vg); id > 0) {
                nvgBeginPath(vg);
                nvgRect(vg, x + 24, ly, lado, lado);
                nvgFillPaint(vg, nvgImagePattern(vg, x + 24, ly, lado, lado, 0, id, this->getAlpha()));
                nvgFill(vg);
            }
            const float tx = x + 24 + lado + 22;
            nvgFontFaceId(vg, ctx->fontStash->regular);
            nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_TOP);
            nvgFontSize(vg, 30.0f);
            nvgFillColor(vg, this->a(ctx->theme->textColor));
            nvgBeginPath(vg);
            nvgText(vg, tx, y + 20, "OpenPak", nullptr);
            /* Hasta dos líneas; las píldoras van abajo, siempre debajo del texto. */
            nvgFontSize(vg, 18.0f);
            nvgTextLineHeight(vg, 1.2f);
            nvgFillColor(vg, this->a(this->bien ? oqb::verdeTexto() : oqb::doradoTexto()));
            nvgBeginPath(vg);
            nvgTextBox(vg, tx, y + 58, width - (tx - x) - 24 - this->reservaDerecha, this->estado.c_str(), nullptr);
            nvgTextLineHeight(vg, 1.0f);
            const float py = y + height - 44;
            // Las pildoras: variante, dónde corre y firmware.
            float cx = tx;
            nvgFontSize(vg, 15.0f);
            for (const auto& c : this->chips) {
                const float w = nvgTextBounds(vg, 0, 0, c.c_str(), nullptr, nullptr) + 20.0f;
                nvgBeginPath(vg);
                nvgRoundedRect(vg, cx, py, w, 26, 8.0f);
                nvgFillColor(vg, this->a(oqb::tarjetaFila()));
                nvgFill(vg);
                nvgFillColor(vg, this->a(ctx->theme->descriptionColor));
                nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
                nvgBeginPath(vg);
                nvgText(vg, cx + w / 2, py + 13, c.c_str(), nullptr);
                nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_TOP);
                cx += w + 8;
            }
        }
    };

    // Un aviso como franja dorada: la frase en claro y el detalle debajo.
    class Franja : public brls::View
    {
        std::string titulo, detalle;

    public:
        Franja(std::string titulo, std::string detalle) : titulo(std::move(titulo)), detalle(std::move(detalle)) { this->setHeight(84); }
        void layout(NVGcontext*, brls::Style*, brls::FontStash*) override {}
        void draw(NVGcontext* vg, int x, int y, unsigned width, unsigned height, brls::Style*, brls::FrameContext* ctx) override
        {
            NVGcolor fondo = oqb::doradoTexto(), borde = oqb::doradoTexto();
            fondo.a = 0.10f;
            borde.a = 0.45f;
            caja(vg, x, y, width, height, this->a(fondo), this->a(borde));
            nvgFontFaceId(vg, ctx->fontStash->regular);
            nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_TOP);
            nvgFontSize(vg, 18.0f);
            nvgFillColor(vg, this->a(oqb::doradoTexto()));
            nvgBeginPath(vg);
            nvgText(vg, x + 20, y + 14, this->titulo.c_str(), nullptr);
            nvgFontSize(vg, 15.0f);
            nvgTextLineHeight(vg, 1.25f);
            nvgFillColor(vg, this->a(ctx->theme->descriptionColor));
            nvgBeginPath(vg);
            nvgTextBox(vg, x + 20, y + 40, width - 40, this->detalle.c_str(), nullptr);
        }
    };

    std::string nombreVariante(const std::string& v)
    {
        if (v == "nexus-oc") return "Nexus OC";
        if (v == "nexus") return "Nexus";
        if (v == "oc") return "OC";
        return "Normal";
    }

    void reiniciar()
    {
        brls::StagedAppletFrame* frame = new brls::StagedAppletFrame();
        frame->setTitle("OpenPak");
        frame->addStage(new ConfirmPage_AmsUpdate(frame, t("reboot_explain"), util::isErista()));
        brls::Application::pushView(frame);
    }

    // Qué hacer con un firmware que OpenPak no soporta (-1 viejo, 1 nuevo).
    void avisoFirmware(int fuera, const std::string& firmware)
    {
        if (fuera < 0) util::showDialogBoxInfo(i18n::getStr("menus/openpak/fw_old_how", firmware));
        else if (fuera > 0) util::showDialogBoxInfo(i18n::getStr("menus/openpak/fw_new_how", firmware));
        else util::showDialogBoxInfo(fmt::format("menus/openpak/bad_firmware"_i18n, firmware));
    }

    void instalar(const std::string& variante, const std::string& url, int fwFuera = 0, const std::string& firmware = "",
                  const std::string& packViejo = "")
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
        flujo("menus/openpak/ams"_i18n, fmt::format("menus/openpak/ams_explain"_i18n, variante),
              [url, local, hayLocal]() {
                  if (hayLocal) {
                      fs::createTree(DOWNLOAD_PATH);
                      fs::copyFile(local, CUSTOM_FILENAME);
                      openpakOqb::instalarAtmosphere("");
                  }
                  else
                      openpakOqb::instalarAtmosphere(url);
              },
              "menus/openpak/ams_done"_i18n, true);
    }

    void elegir(const std::string& pregunta, const std::string& a, std::function<void()> fa, const std::string& b, std::function<void()> fb);

    void activar(const openpakOqb::Estado& e)
    {
        if (e.emummc < 0) { util::showDialogBoxInfo(t("nand_unknown")); return; }
        if (!e.firmwareOk) { avisoFirmware(openpakOqb::firmwareFuera(e), e.firmware); return; }
        if (!e.atmosphereSd) { util::showDialogBoxInfo("menus/openpak/need_ams"_i18n); return; }
        // En sysMMC hace falta el Atmosphère por NAND (el de antes lo dejaba solo en emuMMC).
        if (e.emummc == 0 && e.nivelLado < 2) { util::showDialogBoxInfo(t("sysmmc_need_ams")); return; }
        auto seguir = []() {
            flujo("menus/openpak/turn_on"_i18n, "menus/openpak/turn_on_explain"_i18n,
                  []() { openpakOqb::activar(); }, "menus/openpak/turned_on"_i18n, true);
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
        flujo(t("reapply"), t("reapply_explain"), []() { openpakOqb::activar(); }, t("reapplied"), true);
    }

    void desactivar()
    {
        flujo(t("turn_off"), t("turn_off_explain"), []() { openpakOqb::desactivar(); }, t("turned_off"), true);
    }

    void volverAms()
    {
        flujo("menus/openpak/ams_remove"_i18n, "menus/openpak/ams_remove_explain"_i18n,
              []() { openpakOqb::quitarAtmosphere(); }, "menus/openpak/ams_removed"_i18n, true);
    }

    // Dos caminos en un diálogo de 2 botones (borealis no aguanta más).
    void elegir(const std::string& pregunta, const std::string& a, std::function<void()> fa, const std::string& b, std::function<void()> fb)
    {
        brls::Dialog* d = new brls::Dialog(pregunta);
        d->addButton(a, [d, fa](brls::View*) { d->close(fa); });
        d->addButton(b, [d, fb](brls::View*) { d->close(fb); });
        d->setCancelable(true);
        d->open();
    }

}  // namespace

void OpenPakTab::armar()
{
    const openpakOqb::Estado e = openpakOqb::leer(this->nxlinks);
    this->firma = firmaDe(e);
    const std::string variante = e.variante;
    const std::string url = openpakOqb::urlAtmosphere(this->nxlinks, variante);
    const bool conectado = e.activo && e.atmosphereEnUso && !e.reiniciarRed;
    const int fwFuera = openpakOqb::firmwareFuera(e);
    const std::string firmware = e.firmware;
    const std::string packViejo = e.packViejo ? e.amsEnUso : std::string();

    /* La tarjeta: cómo está y la acción que toca ahora. */
    std::string estado, accion;
    std::function<void()> hacer;
    if (e.emummc < 0) {
        estado = t("nand_unknown");
    }
    else if (!e.activo && fwFuera != 0) {
        /* Firmware que OpenPak no soporta: se dice primero, antes de ofrecer
           el Atmosphère. Más viejo: actualizar pack y sistema. Más nuevo: esperar. */
        estado = i18n::getStr(fwFuera < 0 ? "menus/openpak/hero_fw_old" : "menus/openpak/hero_fw_new", firmware);
        accion = fwFuera < 0 ? t("btn_update_fw") : t("btn_fw_why");
        hacer = [fwFuera, firmware]() { avisoFirmware(fwFuera, firmware); };
    }
    else if (!e.activo && !packViejo.empty()) {
        // Pack anterior al Atmosphère de OpenPak: primero el pack completo.
        estado = i18n::getStr("menus/openpak/hero_pack_old", packViejo);
        accion = t("btn_update_fw");
        hacer = [packViejo]() { util::showDialogBoxInfo(i18n::getStr("menus/openpak/pack_old_how", packViejo)); };
    }
    else if (e.aioPendiente || (e.activo && e.reiniciarRed) || (!e.activo && e.reiniciarRed)) {
        estado = e.aioPendiente ? t("hero_reboot_ams") : t("hero_reboot_net");
        accion = t("btn_reboot");
        hacer = []() { reiniciar(); };
    }
    else if (!e.atmosphereSd || (e.activo && !e.atmosphereEnUso)) {
        estado = e.activo ? t("hero_ams_missing") : t("hero_install");
        accion = t("btn_install");
        hacer = [variante, url, fwFuera, firmware, packViejo]() { instalar(variante, url, fwFuera, firmware, packViejo); };
    }
    else if (e.activo && e.porMover) {
        estado = t("hero_move");
        accion = t("reapply");
        hacer = []() { reaplicar(); };
    }
    else if (!e.activo && e.emummc == 0 && e.sysmmcEnLinea) {
        // En línea oficial: se puede activar igual, con los dos avisos.
        estado = e.activoOtra ? t("hero_sysmmc_online_other") : t("hero_sysmmc_online");
        accion = i18n::getStr("menus/openpak/btn_activate_here", "sysMMC");
        hacer = [e]() { activar(e); };
    }
    else if (!e.activo && e.activoOtra) {
        // Activo en la otra NAND: aquí sigue apagado (y conectado a Nintendo).
        estado = i18n::getStr("menus/openpak/hero_other", otraNand(e), aquiNand(e));
        accion = i18n::getStr("menus/openpak/btn_activate_here", aquiNand(e));
        hacer = [e]() { activar(e); };
    }
    else if (!e.activo) {
        estado = t("hero_activate");
        accion = t("btn_activate");
        hacer = [e]() { activar(e); };
    }
    else {
        estado = t("hero_on");
        accion = t("btn_diag");
        hacer = [this]() { diagnostico(this->nxlinks); };
    }
    std::vector<std::string> chips = {nombreVariante(variante), e.emummc == 1 ? "emuMMC" : e.emummc == 0 ? "sysMMC" : "?",
                                      "FW " + (e.firmware.empty() ? std::string("?") : e.firmware)};
    this->addView(new Tarjeta(estado, conectado || (!e.activo && (e.activoOtra || (e.emummc == 0 && e.sysmmcEnLinea))), chips));
    if (hacer) {
        PackListItem* boton = new PackListItem(accion);
        boton->setPositiveValue(accion);  // relleno con el acento
        boton->getClickEvent()->subscribe([hacer](brls::View*) { hacer(); });
        this->addView(boton);
    }

    // Avisos, como los que da su app al abrirse.
    for (const auto& a : openpakOqb::avisos(e))
        this->addView(new Franja(i18n::getStr("menus/openpak/" + a.clave, a.dato), i18n::getStr("menus/openpak/" + a.clave + "_sub", a.dato)));

    // Los tres pasos, cada uno con su estado.
    this->addView(new HeaderOqb("menus/openpak/steps"_i18n, 3));
    {
        PackListItem* item = new PackListItem(t("step_ams"), "", t("step_ams_sub"));
        if (e.atmosphereEnUso) item->setPositiveValue(t("ready"));
        else if (e.aioPendiente) item->setWarningValue("menus/openpak/ams_reboot"_i18n);
        else if (fwFuera != 0) item->setWarningValue(t("fw_not_supported"));
        else if (!packViejo.empty()) item->setWarningValue(t("pack_old"));
        else item->setWarningValue(t("pending"));
        const bool enUso = e.atmosphereEnUso, pendiente = e.aioPendiente;
        item->getClickEvent()->subscribe([variante, url, enUso, pendiente, fwFuera, firmware, packViejo](brls::View*) {
            if (pendiente) reiniciar();
            else if (enUso) util::showDialogBoxInfo(t("step_ams_ok"));
            else instalar(variante, url, fwFuera, firmware, packViejo);
        });
        this->addView(item);
    }
    {
        PackListItem* item = new PackListItem(t("step_net"), "", t("step_net_sub"));
        if (e.activo && e.porMover) item->setWarningValue(t("needs_reapply"));
        else if (e.activo) item->setPositiveValue("menus/openpak/on"_i18n);
        else if (e.activoOtra) item->setPositiveValue(i18n::getStr("menus/openpak/on_other", otraNand(e)));
        else item->setWarningValue(t("pending"));
        item->getClickEvent()->subscribe([e](brls::View*) {
            if (e.activo && e.porMover)
                reaplicar();
            else if (e.activo)
                elegir(t("active_ask"), t("reapply"), []() { reaplicar(); }, t("turn_off"), []() { desactivar(); });
            else
                activar(e);
        });
        this->addView(item);
    }
    {
        // Se ve sola: un usuario con cuenta en línea que responde.
        /* Solo con OpenPak activo en esta NAND: si no, la cuenta que responde
           es la de Nintendo y no dice nada de OpenPak. */
        const std::string vinculado = e.activo ? openpakOqb::usuarioVinculado() : std::string();
        PackListItem* item = new PackListItem(t("step_account"), "",
                                              vinculado.empty() ? t("step_account_sub") : i18n::getStr("menus/openpak/step_account_linked", vinculado));
        if (!vinculado.empty()) item->setPositiveValue(t("ready"));
        else item->setWarningValue(t("pending"));
        item->getClickEvent()->subscribe([vinculado](brls::View*) {
            // El QR a la izquierda y los pasos al lado: todo en una pantalla.
            std::string texto = vinculado.empty() ? "" : i18n::getStr("menus/openpak/step_account_linked", vinculado) + "\n\n";
            texto += t("account_steps");
            brls::List* l = new brls::List();
            l->addView(new QrFilaView(WEB, texto));
            brls::ListItem* volver = new brls::ListItem("menus/common/back"_i18n);
            volver->getClickEvent()->subscribe([](brls::View*) { brls::Application::popView(); });
            l->addView(volver);
            brls::AppletFrame* frame = new brls::AppletFrame(true, true);
            frame->setContentView(l);
            brls::PopupFrame::open(t("step_account"), frame, "", "");
        });
        this->addView(item);
    }

    // Lo demás, en una lista corta.
    this->addView(new HeaderOqb(t("more"), 2));
    {
        PackListItem* item = new PackListItem(t("diag"), "", t("diag_sub"));
        item->getClickEvent()->subscribe([this](brls::View*) { diagnostico(this->nxlinks); });
        this->addView(item);
    }
    if (e.activo) {
        PackListItem* item = new PackListItem(t("reapply"), "", t("reapply_sub"));
        item->getClickEvent()->subscribe([](brls::View*) { reaplicar(); });
        this->addView(item);
    }
    // Su comunidad en Discord: el QR para abrirla en el teléfono.
    {
        ItemConIcono* item = new ItemConIcono(t("discord"), "", t("discord_sub"));
        item->iconoRuta = "romfs:/openpak/discord.png";
        item->getClickEvent()->subscribe([](brls::View*) {
            brls::List* l = new brls::List();
            l->addView(new QrFilaView(DISCORD, t("discord_steps")));
            brls::ListItem* volver = new brls::ListItem("menus/common/back"_i18n);
            volver->getClickEvent()->subscribe([](brls::View*) { brls::Application::popView(); });
            l->addView(volver);
            brls::AppletFrame* frame = new brls::AppletFrame(true, true);
            frame->setContentView(l);
            brls::PopupFrame::open(t("discord"), frame, "", "");
        });
        this->addView(item);
    }
    // Fecha y hora (antes en Nextendo): mal puesta, rompe la conexión segura.
    {
        const std::time_t ahora = std::time(nullptr);
        std::tm local{};
        localtime_r(&ahora, &local);
        char fecha[32];
        std::strftime(fecha, sizeof(fecha), "%d/%m/%Y %H:%M", &local);
        PackListItem* item = new PackListItem("menus/openpak/clock"_i18n, "", "menus/openpak/clock_sub"_i18n);
        if (local.tm_year + 1900 < 2026)
            item->setWarningValue(fecha);
        else
            item->setValue(fecha, false, false);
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
    // Quitar: desactivar la red, volver al Atmosphère de antes, o las dos cosas en orden.
    if (e.activo || (e.atmosphereSd && e.respaldo)) {
        PackListItem* item = new PackListItem(t("remove"), "", t("remove_sub"));
        item->setPeligro(true);
        const bool activo = e.activo, ams = e.atmosphereSd && e.respaldo;
        (void)ams;
        // Primero la red y después el Atmosphère: con las redirecciones puestas y
        // el Atmosphère de antes, la consola queda sin conexión.
        item->getClickEvent()->subscribe([activo](brls::View*) {
            if (activo) desactivar();
            else volverAms();
        });
        this->addView(item);
    }
    {
        PackListItem* item = new PackListItem("menus/openpak/credits"_i18n, "", t("credits_sub"));
        item->getClickEvent()->subscribe([](brls::View*) {
            abrirDetalle("menus/openpak/credits"_i18n, "menus/openpak/credits_text"_i18n, "https://github.com/openpak/openpak-nro");
        });
        this->addView(item);
    }
}
