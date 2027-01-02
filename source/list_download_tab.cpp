#include "actividad.hpp"
#include "list_download_tab.hpp"
#include "instalar_app.hpp"

#include <algorithm>
#include <filesystem>
#include <map>
#include <fstream>
#include <string>

#include "app_page.hpp"
#include "app_updates.hpp"
#include "confirm_page.hpp"
#include "current_cfw.hpp"
#include "dialogue_page.hpp"
#include "download.hpp"
#include "extract.hpp"
#include "forwarder.hpp"
#include "fs.hpp"
#include "pack_list_item.hpp"
#include "pack_version.hpp"
#include "nsp_installer.hpp"
#include "progress_event.hpp"
#include "textos.hpp"
#include "trucos_descarga.hpp"
#include "trucos_juego.hpp"
#include "utils.hpp"
#include "worker_page.hpp"
#include "ventana_aviso.hpp"

namespace i18n = brls::i18n;
using namespace i18n::literals;

void ListDownloadTab::ponerIcono(brls::ListItem* item, const nlohmann::ordered_json& nxlinks, const std::string& url)
{
    // 68 px de alto: icono de 46 px (borealis le deja 11 px arriba y abajo). Con
    // subtitulo se deja la altura que ya tenia: el icono crece con la fila.
    if (item->getSubLabel().empty())
        item->setHeight(68);
    // Esquinas redondeadas, como los iconos del menu HOME (no un cuadrado en punta).
    brls::Image* icono = nullptr;
    const std::string ruta = appUpdates::rutaIcono(nxlinks, url);
    if (!ruta.empty())
        icono = new brls::Image(ruta);
    else {
        std::vector<uint8_t> propio = appUpdates::iconoInstalado(nxlinks, url);
        icono = propio.empty() ? new brls::Image(std::string("romfs:/iconos/generico.png")) : new brls::Image(propio.data(), propio.size());
    }
    icono->setScaleType(brls::ImageScaleType::FIT);
    icono->setCornerRadius(10.0f);
    item->setThumbnail(icono);
}

void ListDownloadTab::draw(NVGcontext* vg, int x, int y, unsigned width, unsigned height, brls::Style* style, brls::FrameContext* ctx)
{
    // Termino una instalacion: se vuelve a marcar cada app (la recien
    // actualizada deja de decir "Version nueva").
    if (const int gen = appUpdates::generacionInstalaciones(); gen != this->genInstalaciones) {
        this->genInstalaciones = gen;
        util::LecturaSwitch lectura;  // /switch se lee una vez para toda la lista
        const nlohmann::ordered_json instaladas = appUpdates::installed();
        for (auto& [item, url] : this->filasApps) {
            if (appUpdates::hasUpdate(this->nxlinks, instaladas, url))
                item->setValue("menus/apps/new_version"_i18n, false, false);
            else if (appUpdates::isInstalled(this->nxlinks, url))
                item->setValue("menus/apps/installed"_i18n, true, false);
            else
                item->setValue("", false, false);
        }
    }
    brls::List::draw(vg, x, y, width, height, style, ctx);
}

ListDownloadTab::ListDownloadTab(const contentType type, const nlohmann::ordered_json& nxlinks, const std::string& jsonKey, const std::string& filter, bool soloNuevas) : brls::List(), type(type), nxlinks(nxlinks), jsonKey(jsonKey), filter(filter), soloNuevas(soloNuevas)
{
    this->genInstalaciones = appUpdates::generacionInstalaciones();
    this->setDescription();

    this->createList();

    if (this->type == contentType::cheats) {
        brls::Label* cheatsLabel = new brls::Label(
            brls::LabelStyle::DESCRIPTION,
            "menus/cheats/cheats_label"_i18n,
            true);
        this->addView(cheatsLabel);
        this->createGbatempItem();
        this->createGfxItem();
        this->createCheatSlipItem();
    }

    if (this->type == contentType::bootloaders) {
        this->setDescription(contentType::hekate_ipl);
        this->createList(contentType::hekate_ipl);
        this->setDescription(contentType::payloads);
        this->createList(contentType::payloads);
    }
}

void ListDownloadTab::createList()
{
    ListDownloadTab::createList(this->type);
}

void ListDownloadTab::createList(contentType type)
{
    std::vector<std::pair<std::string, std::string>> links;
    if (type == contentType::cheats && this->newCheatsVer != "") {
        links.push_back(std::make_pair(fmt::format("menus/main/get_cheats"_i18n, this->newCheatsVer), CurrentCfw::running_cfw == CFW::sxos ? CHEATS_URL_TITLES : CHEATS_URL_CONTENTS));
        links.push_back(std::make_pair("menus/main/get_cheats_gfx"_i18n, CurrentCfw::running_cfw == CFW::sxos ? GFX_CHEATS_URL_TITLES : GFX_CHEATS_URL_CONTENTS));
    }
    else {
        /* Si la seccion pedida no existe en el json -- por ejemplo un pack viejo
           que todavia no trae las claves nuevas -- se cae a la lista completa en
           lugar de mostrar una seccion vacia. */
        const std::string key = this->jsonKey.empty() ? std::string(contentTypeNames[(int)type].data()) : this->jsonKey;
        auto section = util::getValueFromKey(this->nxlinks, key);
        if (section.empty() && !this->jsonKey.empty()) {
            section = util::getValueFromKey(this->nxlinks, contentTypeNames[(int)type].data());
        }
        links = download::getLinksFromJson(section);
    }

    links = this->applyFilter(links);

    // El registro de la SD, una vez para toda la lista.
    const nlohmann::ordered_json instaladas = type == contentType::apps ? appUpdates::installed() : nlohmann::ordered_json::object();

    if (this->soloNuevas) {
        links.erase(std::remove_if(links.begin(), links.end(), [this, &instaladas](const auto& link) {
                        return !appUpdates::hasUpdate(this->nxlinks, instaladas, link.second);
                    }),
                    links.end());
    }

    // En "Todas las aplicaciones", primero las que tienen version nueva.
    if (type == contentType::apps && this->jsonKey.empty()) {
        std::stable_partition(links.begin(), links.end(), [this, &instaladas](const auto& link) {
            return appUpdates::hasUpdate(this->nxlinks, instaladas, link.second);
        });
    }

    /* Apps que van juntas o son alternativas: un encabezado con su titulo
       (apps_grupos de nx-links.json). Solo en una categoria y sin busqueda:
       en los resultados de buscar, los grupos quedarian partidos. */
    std::map<std::string, std::string> grupoDe;
    if (type == contentType::apps && !this->jsonKey.empty() && this->filter.empty()) {
        const auto grupos = this->nxlinks.find("apps_grupos");
        if (grupos != this->nxlinks.end() && grupos->is_object() && grupos->contains(this->jsonKey) && (*grupos)[this->jsonKey].is_array()) {
            for (const auto& g : (*grupos)[this->jsonKey]) {
                if (!g.is_object() || !g.contains("titulo") || !g["titulo"].is_string() || !g.contains("apps") || !g["apps"].is_array())
                    continue;
                for (const auto& nombre : g["apps"]) {
                    if (nombre.is_string())
                        grupoDe[nombre.get<std::string>()] = textos::catalogo(g["titulo"].get<std::string>());
                }
            }
        }
    }
    std::string grupoActual;

    if (links.size()) {
        for (const auto& link : links) {
            const std::string title = link.first;
            const std::string url = link.second;
            if (!grupoDe.empty()) {
                const auto g = grupoDe.find(title);
                const std::string grupo = g != grupoDe.end() ? g->second : "menus/apps/group_more"_i18n;
                if (grupo != grupoActual) {
                    this->addView(new brls::Header(grupo));
                    grupoActual = grupo;
                }
            }
            std::string text("menus/common/download"_i18n + link.first);
            const bool nueva = type == contentType::apps && appUpdates::hasUpdate(this->nxlinks, instaladas, url);
            listItem = new brls::ListItem(link.first);
            listItem->setHeight(LISTITEM_HEIGHT);
            if (type == contentType::apps) {
                ListDownloadTab::ponerIcono(listItem, this->nxlinks, url);
                this->filasApps.emplace_back(listItem, url);
            }
            // Marcar las apps que ya están en la SD: su .nro o, para un zip, lo
            // que el catálogo dice que deja (app-versions.json).
            if (type == contentType::apps && appUpdates::isInstalled(this->nxlinks, url)) {
                listItem->setValue("menus/apps/installed"_i18n, true, false);
            }
            // Sin atenuar, para que se distinga de "Instalada".
            if (nueva) {
                listItem->setValue("menus/apps/new_version"_i18n, false, false);
            }
            listItem->getClickEvent()->subscribe([this, type, text, url, title](brls::View* view) {
                // Las apps, por el mismo camino que desde Bacán Shop: con su icono y por la cola.
                if (type == contentType::apps) {
                    instalarAppDelCatalogo(this->nxlinks, title, url);
                    return;
                }
                if (type == contentType::cheats && (url == GFX_CHEATS_URL_CONTENTS || url == GFX_CHEATS_URL_TITLES)) {
                    trucosDescarga::bajarGraficas(false);
                    return;
                }
                brls::StagedAppletFrame* stagedFrame = new MarcoEtapas();
                stagedFrame->setTitle(fmt::format("menus/main/getting"_i18n, contentTypeNames[(int)type].data()));
                stagedFrame->addStage(new ConfirmPage(stagedFrame, text));
                if (type != contentType::payloads && type != contentType::hekate_ipl) {
                    /* La base se vuelve a bajar si salio otra, y tambien si la que quedo
                       en la SD no trae trucos (la 2026-09-08 vacia se quedaba para siempre). */
                    if (type != contentType::cheats || (this->newCheatsVer != this->currentCheatsVer && this->newCheatsVer != "offline") ||
                        !util::baseTrucosValida(CHEATS_FILENAME)) {
                        stagedFrame->addStage(new WorkerPage(stagedFrame, "menus/common/downloading"_i18n, [this, type, url]() { util::downloadArchive(url, type); }));
                    }
                    stagedFrame->addStage(new WorkerPage(stagedFrame, "menus/common/extracting"_i18n, [this, type]() { util::extractArchive(type, this->newCheatsVer); }));
                }
                else if (type == contentType::payloads) {
                    fs::createTree(BOOTLOADER_PL_PATH);
                    std::string path = std::string(BOOTLOADER_PL_PATH) + title;
                    stagedFrame->addStage(new WorkerPage(stagedFrame, "menus/common/downloading"_i18n, [url, path]() { download::bajarYReemplazar(url, path); }));
                }
                else if (type == contentType::hekate_ipl) {
                    fs::createTree(BOOTLOADER_PATH);
                    std::string path = std::string(BOOTLOADER_PATH) + title;
                    stagedFrame->addStage(new WorkerPage(stagedFrame, "menus/common/downloading"_i18n, [url, path]() { download::bajarYReemplazar(url, path); }));
                }

                stagedFrame->addStage(new ConfirmPage_Done(stagedFrame, "menus/common/all_done"_i18n));
                brls::Application::pushView(stagedFrame);
            });
            this->addView(listItem);
        }
    }
    else {
        this->displayNotFound();
    }
}

std::vector<std::pair<std::string, std::string>> ListDownloadTab::applyFilter(
    const std::vector<std::pair<std::string, std::string>>& links) const
{
    if (this->filter.empty())
        return links;

    // Por trozo de texto y sin distinguir mayusculas, que es como se busca
    // "zelda" o "ftp" sin saber el nombre exacto de la entrada. El lowerCase es
    // byte a byte, asi que no empareja acentos entre si: buscar "pokemon" no
    // encuentra "Pokemon" con tilde. Los nombres del catalogo no las llevan.
    const std::string needle = util::lowerCase(this->filter);

    std::vector<std::pair<std::string, std::string>> matches;
    for (const auto& link : links) {
        if (util::lowerCase(link.first).find(needle) != std::string::npos)
            matches.push_back(link);
    }
    return matches;
}

void ListDownloadTab::openSearch(contentType type, const nlohmann::ordered_json& nxlinks, const std::string& jsonKey)
{
    std::string query;
    if (!brls::Swkbd::openForText([&query](std::string text) { query = text; },
                                  "menus/search/entry"_i18n, "", 64, "", 0,
                                  "menus/search/submit"_i18n, "menus/search/hint"_i18n)) {
        return;
    }

    // Un texto en blanco mostraria la lista entera dentro de una pagina de
    // resultados, que no es lo que se pidio.
    if (query.find_first_not_of(' ') == std::string::npos)
        return;

    /* Los resultados van en una pagina nueva en vez de rehacer la de origen. La
       entrada que abre el teclado es una de las vistas de esa lista y tiene el
       foco mientras corre este codigo, asi que borrarlas para reconstruirla
       dejaria el foco apuntando a algo ya liberado.

       Se construye otro ListDownloadTab con el mismo tipo y la misma clave,
       solo que filtrado: asi los resultados se descargan por el mismo camino
       que la lista completa, sin una segunda copia de esa logica. */
    brls::AppletFrame* frame = new brls::AppletFrame(true, true);
    frame->setContentView(new ListDownloadTab(type, nxlinks, jsonKey, query));
    brls::PopupFrame::open(fmt::format("menus/search/results"_i18n, query), frame, "", "");
}

namespace {
    // Crea un acceso directo; devuelve el mensaje para la pagina final.
    // `silencioso`: sin tocar la barra ni la cascada (se crea mientras la cola baja otra cosa).
    /* El acceso de `otra` es uno viejo de `nro`: ese archivo ya no esta o es el
       mismo con otras mayusculas. Si es otro archivo es otro juego: Left 4 Dead
       y Left 4 Dead 2 traen un .nro con el mismo nombre, y crear el acceso de
       uno borraba el del otro. */
    bool accesoViejo(const std::string& otra, const std::string& nro)
    {
        const bool mismo = otra.size() == nro.size() && std::equal(otra.begin(), otra.end(), nro.begin(), [](unsigned char a, unsigned char b) { return std::tolower(a) == std::tolower(b); });
        std::error_code ec;
        return mismo || !std::filesystem::exists(otra, ec);
    }

    std::string crearAccesoDe(std::shared_ptr<std::string> nroPath, bool silencioso = false)
    {
            fwd::Config config;
            Result rc = fwd::configFromNro(*nroPath, config);
            if (R_SUCCEEDED(rc)) {
                fwd::aplicarIconoPropio(config);
                if (!silencioso) actividad::paso(actividad::texto("acceso_directo", config.name));
                rc = silencioso ? fwd::install(config)
                                : fwd::install(config, [](int step, int total) {
                                      ProgressEvent::instance().setTotalSteps(total);
                                      ProgressEvent::instance().setStep(step);
                                  });
            }

            // El tid de un forwarder es el hash de la ruta del NRO, y esa ruta
            // cambia si la app pasa de /switch/x.nro a /switch/x/x.nro o al
            // revés. Reinstalar entonces NO sobrescribe el forwarder viejo:
            // quedan dos en el menú HOME y el viejo apunta a un archivo que ya
            // no está, así que da error al abrirlo. Borramos los de las demás
            // ubicaciones posibles de este mismo .nro.
            /* El HOME guarda el ícono de cada título en caché: un acceso rehecho
               con el mismo ID (el mismo .nro, como Wind Waker HD de otro origen)
               seguía con el ícono viejo hasta reiniciar. Igual que en Nexus: que
               vuelva a leerlos todos (InvalidateAllApplicationControlCache). */
            if (R_SUCCEEDED(rc)) {
                Service am{};
                if (R_SUCCEEDED(nsGetApplicationManagerInterface(&am))) {
                    (void)serviceDispatch(&am, 405);
                    serviceClose(&am);
                }
            }
            if (R_SUCCEEDED(rc)) {
                const std::string filename = nroPath->substr(nroPath->rfind('/') + 1);
                for (const auto& candidate : util::nroCandidatePaths(filename)) {
                    if (candidate != *nroPath && accesoViejo(candidate, *nroPath)) {
                        fwd::remove(candidate);
                    }
                }
            }
            // El diálogo no se puede abrir desde este hilo, así que el mensaje
            // se deja acá y lo muestra la página siguiente.
            return R_SUCCEEDED(rc)
                                   ? "menus/common/all_done"_i18n
                                   : fmt::format("menus/apps/forwarder_error"_i18n, textos::aviso(fwd::resultToString(rc)));
    }
}

std::string ListDownloadTab::crearAcceso(const std::string& nro, bool silencioso)
{
    return crearAccesoDe(std::make_shared<std::string>(nro), silencioso);
}

std::vector<std::string> ListDownloadTab::accesosPorCrear(const std::vector<std::string>& nros, bool nuevo)
{
    std::vector<std::string> out;
    std::error_code ec;
    for (const auto& nro : nros) {
        if (nro.empty() || !std::filesystem::exists(nro, ec)) continue;
        bool crear = nuevo;
        if (!nuevo && !fwd::exists(nro)) {
            // Se actualizo y el .nro cambio de carpeta: el acceso viejo ya no abre.
            const auto otras = util::nroCandidatePaths(nro.substr(nro.rfind('/') + 1));
            crear = std::any_of(otras.begin(), otras.end(), [&nro](const std::string& o) { return o != nro && accesoViejo(o, nro) && fwd::exists(o); });
        }
        if (crear) out.push_back(nro);
    }
    return out;
}

void ListDownloadTab::addForwarderStages(brls::StagedAppletFrame* stagedFrame, std::shared_ptr<std::string> nroPath)
{
    auto makeForwarder = std::make_shared<bool>(false);
    auto forwarderResult = std::make_shared<std::string>();

    // Si nroPath sigue vacío al llegar acá, el zip no traía ningún .nro y la
    // pregunta se saltea sola.
    stagedFrame->addStage(new DialoguePage_optional(stagedFrame, "menus/apps/forwarder_ask"_i18n, makeForwarder, nroPath));
    stagedFrame->addStage(new WorkerPage(stagedFrame, "menus/apps/forwarder_creating"_i18n, [nroPath, makeForwarder, forwarderResult]() {
        auto& progress = ProgressEvent::instance();
        *forwarderResult = (*makeForwarder && !nroPath->empty()) ? crearAccesoDe(nroPath) : "menus/common/all_done"_i18n;
        progress.setStep(progress.getMax());
    }));
    stagedFrame->addStage((new ConfirmPage_Deferred(stagedFrame, forwarderResult))->returnToList());
}

void ListDownloadTab::addForwarderStages(brls::StagedAppletFrame* stagedFrame, const std::vector<std::string>& nros)
{
    if (nros.size() <= 1) {
        addForwarderStages(stagedFrame, std::make_shared<std::string>(nros.empty() ? std::string() : nros[0]));
        return;
    }
    auto makeForwarder = std::make_shared<bool>(false);
    auto forwarderResult = std::make_shared<std::string>();
    auto primero = std::make_shared<std::string>(nros[0]);
    stagedFrame->addStage(new DialoguePage_optional(stagedFrame, fmt::format("menus/apps/forwarder_ask_varios"_i18n, nros.size()), makeForwarder, primero));
    stagedFrame->addStage(new WorkerPage(stagedFrame, "menus/apps/forwarder_creating"_i18n, [nros, makeForwarder, forwarderResult]() {
        auto& progress = ProgressEvent::instance();
        *forwarderResult = "menus/common/all_done"_i18n;
        if (*makeForwarder) {
            for (const auto& nro : nros) {
                const std::string r = crearAccesoDe(std::make_shared<std::string>(nro));
                if (r != "menus/common/all_done"_i18n) *forwarderResult = r;
            }
        }
        progress.setStep(progress.getMax());
    }));
    stagedFrame->addStage((new ConfirmPage_Deferred(stagedFrame, forwarderResult))->returnToList());
}

void ListDownloadTab::displayNotFound()
{
    // Buscar y no encontrar nada no es lo mismo que no haber podido traer el
    // catalogo, y decirlo igual manda a revisar la conexion sin motivo.
    brls::Label* notFound = new brls::Label(
        brls::LabelStyle::SMALL,
        this->filter.empty() ? "menus/main/links_not_found"_i18n
                             : fmt::format("menus/search/no_results"_i18n, this->filter),
        true);
    notFound->setHorizontalAlign(NVG_ALIGN_CENTER);
    this->addView(notFound);
}

void ListDownloadTab::setDescription()
{
    this->setDescription(this->type);
}

void ListDownloadTab::setDescription(contentType type)
{
    brls::Label* description = new brls::Label(brls::LabelStyle::DESCRIPTION, "", true);

    switch (type) {
        case contentType::fw: {
            SetSysFirmwareVersion ver;
            description->setText(fmt::format("{}{}", "menus/main/firmware_text"_i18n, R_SUCCEEDED(setsysGetFirmwareVersion(&ver)) ? ver.display_version : "menus/main/not_found"_i18n));
            break;
        }
        case contentType::bootloaders:
            description->setText(
                "menus/main/bootloaders_text"_i18n);
            break;
        case contentType::cheats:
            this->newCheatsVer = util::getCheatsVersion();
            util::revisarBaseTrucos();
            this->currentCheatsVer = util::readFile(CHEATS_VERSION);
            description->setText("menus/main/cheats_text"_i18n + this->currentCheatsVer);
            break;
        case contentType::payloads:
            description->setText(fmt::format("menus/main/payloads_label"_i18n, BOOTLOADER_PL_PATH));
            break;
        case contentType::hekate_ipl:
            description->setText("menus/main/hekate_ipl_label"_i18n);
            break;
        case contentType::apps:
            description->setText("menus/main/apps_text"_i18n);
            break;
        default:
            break;
    }

    this->addView(description);
}

void ListDownloadTab::abrirCheatSlips()
{
    if (std::filesystem::exists(TOKEN_PATH)) {
        brls::Application::pushView(new AppPage_CheatSlips());
    }
    else {
        std::string usr, pwd;
        // Result rc = swkbdCreate(&kbd, 0);
        brls::Swkbd::openForText([&usr](std::string text) { usr = text; }, "cheatslips.com e-mail", "", 64, "", 0, "Submit", "cheatslips.com e-mail");
        brls::Swkbd::openForText([&pwd](std::string text) { pwd = text; }, "cheatslips.com password", "", 64, "", 0, "Submit", "cheatslips.com password", true);
        std::string body = "{\"email\":\"" + std::string(usr) + "\",\"password\":\"" + std::string(pwd) + "\"}";
        nlohmann::ordered_json token;
        download::getRequest(CHEATSLIPS_TOKEN_URL, token,
                             {"Accept: application/json",
                              "Content-Type: application/json",
                              "charset: utf-8"},
                             body);
        if (token.find("token") != token.end()) {
            std::ofstream tokenFile(TOKEN_PATH);
            tokenFile << token.dump();
            tokenFile.close();
            brls::Application::pushView(new AppPage_CheatSlips());
        }
        else {
            util::showDialogBoxInfo("menus/cheats/cheatslips_wrong_id"_i18n + "\n" + "menus/cheats/kb_error"_i18n);
        }
    }
}

void ListDownloadTab::createCheatSlipItem()
{
    brls::ListItem* cheatslipsItem = new brls::ListItem("menus/cheats/get_cheatslips"_i18n);
    cheatslipsItem->setHeight(LISTITEM_HEIGHT);
    cheatslipsItem->getClickEvent()->subscribe([](brls::View* view) {
        abrirCheatSlips();
        return true;
    });
    this->addView(cheatslipsItem);
}

void ListDownloadTab::createGbatempItem()
{
    brls::ListItem* gbatempItem = new brls::ListItem("menus/cheats/get_gbatemp"_i18n);
    gbatempItem->setHeight(LISTITEM_HEIGHT);
    gbatempItem->getClickEvent()->subscribe([](brls::View* view) {
        trucosJuego::abrir(false);
        return true;
    });
    this->addView(gbatempItem);
}

void ListDownloadTab::createGfxItem()
{
    brls::ListItem* gfxItem = new brls::ListItem("menus/cheats/get_gfx"_i18n);
    gfxItem->setHeight(LISTITEM_HEIGHT);
    gfxItem->getClickEvent()->subscribe([](brls::View* view) {
        trucosJuego::abrir(true);
        return true;
    });
    this->addView(gfxItem);
}