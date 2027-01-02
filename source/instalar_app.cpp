#include "instalar_app.hpp"

#include <borealis.hpp>
#include <memory>

#include "app_updates.hpp"
#include "bloqueo.hpp"
#include "cola.hpp"
#include "confirm_page.hpp"
#include "current_cfw.hpp"
#include "desinstalar_app.hpp"
#include "dialogue_page.hpp"
#include "textos.hpp"
#include "ventana_aviso.hpp"
#include "download.hpp"
#include "extract.hpp"
#include "fs.hpp"
#include "list_download_tab.hpp"
#include "nsp_installer.hpp"
#include "progress_event.hpp"
#include "utils.hpp"
#include "worker_page.hpp"

namespace i18n = brls::i18n;
using namespace i18n::literals;

bool bloqueadoPorNexus(const std::string& url)
{
    if (url.find("/sys-icon") == std::string::npos || !CurrentCfw::nexusCorriendo()) return false;
    VentanaAviso* d = new VentanaAviso("menus/apps/sysicon_nexus"_i18n);
    d->addButton("menus/common/ok"_i18n, [d](brls::View*) { d->close(); });
    d->setCancelable(true);
    d->open();
    return true;
}

void instalarAppDelCatalogo(const nlohmann::ordered_json& nxlinks, const std::string& nombre, const std::string& url)
{
    if (bloqueadoPorNexus(url)) return;
    if (const auto b = bloqueo::deApp(nxlinks, url)) {
        bloqueo::avisar(nombre, b);
        return;
    }
    const std::string fecha = appUpdates::published(nxlinks, url);
    brls::StagedAppletFrame* frame = new MarcoEtapas();
    frame->setTitle(nombre);
    {
        const bool ya = appUpdates::isInstalled(nxlinks, url), nueva = ya && appUpdates::hasUpdate(nxlinks, appUpdates::installed(), url);
        const std::string pregunta = nueva ? "menus/apps/preg_actualizar"_i18n : ya ? "menus/apps/preg_reinstalar"_i18n : "menus/apps/preg_instalar"_i18n;
        const std::string ruta = nombre == "Bacán Shop" ? "romfs:/bacan/icono.png" : appUpdates::rutaIcono(nxlinks, url);
        // Qué hace, si el catálogo lo trae: un pack viejo no tiene la clave.
        std::string sub = "menus/apps/preg_sub"_i18n;
        const auto descs = nxlinks.find("apps_descripciones");
        if (descs != nxlinks.end() && descs->is_object()) {
            const auto d = descs->find(nombre);
            if (d != descs->end() && d->is_string() && !d->get<std::string>().empty()) sub = textos::catalogo(d->get<std::string>());
        }
        frame->addStage((new ConfirmPage(frame, ""))->conIcono(ruta, ruta.empty() ? appUpdates::iconoInstalado(nxlinks, url) : std::vector<uint8_t>{},
                                                              fmt::format(pregunta, nombre), sub));
    }

    agregarEtapasApp(frame, nxlinks, nombre, url, fecha);
    brls::Application::pushView(frame);
}

void abrirOInstalar(const nlohmann::ordered_json& nxlinks, const std::string& nombre, const std::string& url, const std::string& argumentos)
{
    const bool alDia = appUpdates::isInstalled(nxlinks, url) && !appUpdates::hasUpdate(nxlinks, appUpdates::installed(), url);
    const std::string ruta = alDia ? appUpdates::rutaParaAbrir(nxlinks, url) : "";
    if (!ruta.empty())
        util::abrirAppInstalada(ruta, nombre, argumentos);
    else
        instalarAppDelCatalogo(nxlinks, nombre, url);
}

namespace {
    // Bajar e instalar una app (sin preguntas): lo comun a instalar una y a «Actualizar todas».
    std::vector<cola::Paso> pasosDeApp(const nlohmann::ordered_json& nxlinks, const std::string& url, const std::string& fecha, std::shared_ptr<std::string> nroPath)
    {
        std::vector<cola::Paso> pasos;
        if (url.size() > 4 && url.substr(url.size() - 4) == ".nro") {
            const std::string destino = util::resolveNroDestination(url.substr(url.rfind('/') + 1));
            *nroPath = destino;
            pasos.push_back({"menus/common/downloading"_i18n, [url, destino, fecha]() {
                fs::createTree(destino.substr(0, destino.rfind('/') + 1));
                // Solo si bajo de verdad: un corte deja el archivo viejo en su lugar.
                if (download::bajarYReemplazar(url, destino) == 200)
                    appUpdates::recordInstalled(url, fecha);
            }});
        }
        else if (nspInstaller::isNspUrl(url)) {
            // Se instala mientras baja, sin guardar el NSP en la SD.
            pasos.push_back({"menus/common/downloading"_i18n, [url, fecha]() {
                Result r = 0;
                if (nspInstaller::bajarEInstalar(url, &r) == 200 && R_SUCCEEDED(r))
                    appUpdates::recordInstalled(url, fecha);
                else
                    ProgressEvent::instance().setStatusCode(R_FAILED(r) ? STATUS_EXTRACT_FAILED : STATUS_DOWNLOAD_FAILED);
            }});
        }
        else {
            // Un zip puede traer homebrew, sysmodules y tambien uno o varios NSP.
            pasos.push_back({"menus/common/downloading"_i18n, [url]() { util::downloadArchive(url, contentType::apps); }});
            pasos.push_back({"menus/common/extracting"_i18n, [nroPath, url, fecha]() {
                const std::string wrapper = extract::detectWrapperDir(CUSTOM_FILENAME);
                *nroPath = extract::findNroInArchive(CUSTOM_FILENAME, ROOT_PATH, wrapper);
                const auto nsps = nspInstaller::findInArchive(CUSTOM_FILENAME, wrapper);
                util::extractArchive(contentType::apps);
                Result rc = 0;
                for (const auto& nsp : nsps) {
                    rc = nspInstaller::installAndDelete(nsp);
                    if (R_FAILED(rc)) break;
                }
                if (!nsps.empty()) nroPath->clear();  // el NSP ya pone su entrada en el HOME
                if (R_SUCCEEDED(rc)) appUpdates::recordInstalled(url, fecha);
            }});
        }
        // Despues de terminar: las versiones se releen en la cola, no en la pantalla.
        pasos.push_back({"", [nxlinks]() { appUpdates::precalentar(nxlinks); }});
        return pasos;
    }
}  // namespace

void encolarActualizaciones(const nlohmann::ordered_json& nxlinks, const std::vector<std::pair<std::string, std::string>>& apps)
{
    for (const auto& [nombre, url] : apps) {
        if (cola::idDe(nombre) || bloqueo::deApp(nxlinks, url)) continue;
        if (url.find("/sys-icon") != std::string::npos && CurrentCfw::nexusCorriendo()) continue;
        auto nroPath = std::make_shared<std::string>();
        cola::agregar(nombre, pasosDeApp(nxlinks, url, appUpdates::published(nxlinks, url), nroPath));
    }
}

void agregarEtapasApp(brls::StagedAppletFrame* frame, const nlohmann::ordered_json& nxlinks, const std::string& nombre, const std::string& url, const std::string& fecha)
{
    // Donde queda el .nro, para ofrecer el acceso directo. En un zip lo descubre el paso de extraer.
    auto nroPath = std::make_shared<std::string>();
    std::vector<cola::Paso> pasos;
    /* Apps que no pueden estar juntas (6.5.1, "apps_conflictos": por ejemplo
       dos menus HOME): si hay otra instalada, se ofrece quitarla antes. */
    const auto choques = desinstalar::enConflicto(nxlinks, url);
    if (!choques.empty()) {
        std::string nombres;
        for (size_t i = 0; i < choques.size(); ++i) nombres += (i ? (i + 1 == choques.size() ? " " + "menus/apps/conflicto_y"_i18n + " " : ", ") : "") + choques[i].first;
        auto quitar = std::make_shared<bool>(false);
        frame->addStage(new DialoguePage_optional(frame, fmt::format("menus/apps/conflicto_pregunta"_i18n, nombre, nombres, nombres), quitar));
        for (const auto& [otro, otraUrl] : choques)
            pasos.push_back({fmt::format("menus/apps/conflicto_quitando"_i18n, otro), [nxlinks, otro, otraUrl, quitar]() {
                if (*quitar) desinstalar::borrar(nxlinks, otro, otraUrl);
            }});
    }
    for (auto& p : pasosDeApp(nxlinks, url, fecha, nroPath)) pasos.push_back(std::move(p));
    const bool nuevo = !appUpdates::isInstalled(nxlinks, url);
    frame->addStage(WorkerPage::deCola(frame, [nombre, pasos, nroPath, nuevo]() {
        // Ya en la cola: se muestra esa, no se baja otra vez.
        if (const int ya = cola::idDe(nombre)) return ya;
        return cola::agregar(nombre, pasos, [nroPath, nuevo]() { return ListDownloadTab::accesosPorCrear({*nroPath}, nuevo); });
    }));
    /* Un menu HOME nuevo (6.5.1, catalogo "apps_menu_home") no se ve hasta
       reiniciar: se dice al terminar, para que no parezca que no se instalo. */
    std::string listo = "menus/apps/listo_sub"_i18n;
    const auto home = nxlinks.find("apps_menu_home");
    if (home != nxlinks.end() && home->is_array())
        for (const auto& n : *home)
            if (n.is_string() && n.get<std::string>() == nombre) listo = fmt::format("menus/apps/reiniciar_home"_i18n, nombre);
    frame->addStage((new ConfirmPage_Done(frame, ""))->returnToList()->exito(fmt::format("menus/cola/listo"_i18n, nombre), listo));
}
