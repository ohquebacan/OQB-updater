#include "openpak_tab.hpp"

#include <switch.h>

#include <ctime>
#include <filesystem>
#include <fstream>
#include <functional>

#include "confirm_page.hpp"
#include "donar_page.hpp"
#include "fs.hpp"
#include "hora.hpp"
#include "openpak_oqb.hpp"
#include "pack_list_item.hpp"
#include "utils.hpp"
#include "worker_page.hpp"

namespace i18n = brls::i18n;
using namespace i18n::literals;

namespace {

    constexpr const char VISTO_PATH[] = "/config/aio-switch-updater/openpak_visto";
    constexpr const char CONFIRMADOS_PATH[] = "/config/aio-switch-updater/openpak_checklist.json";
    constexpr const char WEB[] = "https://openpak.org";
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

    std::string firmaDe(const openpakOqb::Estado& e)
    {
        return e.variante + (e.atmosphereSd ? "1" : "0") + (e.atmosphereEnUso ? "1" : "0") + (e.respaldo ? "1" : "0") +
               (e.activo ? "1" : "0") + std::to_string(e.emummc);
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

void OpenPakTab::armar()
{
    const openpakOqb::Estado e = openpakOqb::leer(this->nxlinks);
    this->firma = firmaDe(e);

    this->addView(new brls::Label(brls::LabelStyle::DESCRIPTION, "menus/openpak/intro"_i18n, true));

    this->addView(new HeaderOqb("menus/openpak/steps"_i18n));

    // 1. El Atmosphère con los parches de OpenPak.
    {
        PackListItem* item = new PackListItem("menus/openpak/ams"_i18n, "", fmt::format("menus/openpak/ams_sub"_i18n, e.variante));
        if (e.atmosphereEnUso)
            item->setPositiveValue("menus/openpak/ams_in_use"_i18n);
        else if (e.atmosphereSd)
            item->setWarningValue("menus/openpak/ams_reboot"_i18n);
        else
            item->setWarningValue("menus/openpak/ams_install"_i18n);
        const std::string variante = e.variante;
        const std::string local = std::string(ZIP_LOCAL) + "OpenPak-OQB-" + variante + ".zip";
        const std::string url = openpakOqb::urlAtmosphere(this->nxlinks, variante);
        const bool instalado = e.atmosphereSd, respaldo = e.respaldo;
        item->getClickEvent()->subscribe([variante, local, url, instalado, respaldo](brls::View*) {
            if (instalado && respaldo) {
                flujo("menus/openpak/ams_remove"_i18n, "menus/openpak/ams_remove_explain"_i18n,
                      []() { openpakOqb::quitarAtmosphere(); }, "menus/openpak/ams_removed"_i18n, true);
                return;
            }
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
        });
        this->addView(item);
    }

    // 2. Activar o desactivar OpenPak en la SD.
    {
        PackListItem* item = new PackListItem("menus/openpak/switch"_i18n, "", "menus/openpak/switch_sub"_i18n);
        if (e.activo)
            item->setPositiveValue("menus/openpak/on"_i18n);
        else
            item->setValue("menus/openpak/off"_i18n, true, false);
        const bool activo = e.activo, listo = e.atmosphereSd, emu = e.emummc == 1, fwOk = e.firmwareOk;
        const std::string fw = e.firmware;
        item->getClickEvent()->subscribe([activo, listo, emu, fwOk, fw](brls::View*) {
            if (activo) {
                flujo("menus/openpak/turn_off"_i18n, "menus/openpak/turn_off_explain"_i18n,
                      []() { openpakOqb::desactivar(); }, "menus/openpak/turned_off"_i18n, true);
                return;
            }
            if (!emu) { util::showDialogBoxInfo("menus/openpak/only_emummc"_i18n); return; }
            if (!fwOk) { util::showDialogBoxInfo(fmt::format("menus/openpak/bad_firmware"_i18n, fw)); return; }
            if (!listo) { util::showDialogBoxInfo("menus/openpak/need_ams"_i18n); return; }
            flujo("menus/openpak/turn_on"_i18n, "menus/openpak/turn_on_explain"_i18n,
                  []() { openpakOqb::activar(); }, "menus/openpak/turned_on"_i18n, true);
        });
        this->addView(item);
    }

    // Dónde corre: OpenPak se activa solo en emuMMC.
    {
        PackListItem* item = new PackListItem("menus/openpak/where"_i18n, "", "menus/openpak/where_sub"_i18n);
        if (e.emummc == 1)
            item->setPositiveValue("emuMMC");
        else if (e.emummc == 0)
            item->setWarningValue("sysMMC");
        else
            item->setWarningValue("?");
        this->addView(item);
    }
    {
        PackListItem* item = new PackListItem(fmt::format("menus/openpak/firmware"_i18n, e.firmware.empty() ? "?" : e.firmware), "",
                                              "menus/openpak/firmware_sub"_i18n);
        if (e.firmwareOk)
            item->setPositiveValue("menus/openpak/ok"_i18n);
        else
            item->setWarningValue("menus/openpak/check"_i18n);
        this->addView(item);
    }

    // 3. Lo que se hace a mano.
    this->addView(new HeaderOqb("menus/openpak/manual"_i18n));
    const std::pair<const char*, const char*> pasos[] = {
        {"cuenta", "account"},
        {"usuario", "link_user"},
        {"juegos", "games"},
    };
    for (const auto& [clave, texto] : pasos) {
        const std::string c = clave, t = texto;
        brls::ListItem* item = new brls::ListItem(i18n::getStr("menus/openpak/" + t));
        item->setValue(confirmado(c) ? "menus/openpak/confirmed"_i18n : "menus/openpak/see_more"_i18n, !confirmado(c), false);
        item->getClickEvent()->subscribe([item, c, t](brls::View*) {
            abrirDetalle(i18n::getStr("menus/openpak/" + t), i18n::getStr("menus/openpak/" + t + "_text"), c == "cuenta" ? WEB : "",
                         [item, c](bool hecho) {
                             guardarConfirmado(c, hecho);
                             item->setValue(hecho ? "menus/openpak/confirmed"_i18n : "menus/openpak/see_more"_i18n, !hecho, false);
                         });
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

    // Crédito y licencia: el código de OpenPak es AGPL-3.0.
    this->addView(new HeaderOqb("menus/openpak/about"_i18n));
    {
        brls::ListItem* item = new brls::ListItem("menus/openpak/credits"_i18n);
        item->getClickEvent()->subscribe([](brls::View*) {
            abrirDetalle("menus/openpak/credits"_i18n, "menus/openpak/credits_text"_i18n, "https://github.com/openpak/openpak-nro");
        });
        this->addView(item);
    }
}
