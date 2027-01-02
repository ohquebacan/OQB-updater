#include <algorithm>
#include "ams_tab.hpp"
#include "acople.hpp"
#include "actividad.hpp"
#include "openpak_oqb.hpp"
#include "estado_pack.hpp"
#include <memory>
#include "nexus_tab.hpp"

#include <filesystem>
#include <iostream>
#include <string>

#include "confirm_page.hpp"
#include "explica_pack.hpp"
#include "current_cfw.hpp"
#include "dialogue_page.hpp"
#include "deep_clean.hpp"
#include "juego_remoto.hpp"
#include "download.hpp"
#include "extract.hpp"
#include "fs.hpp"
#include "hekate_idioma.hpp"
#include "bt_firmware.hpp"
#include "pagina_oqb.hpp"
#include "instalacion_limpia.hpp"
#include "firmware_page.hpp"
#include "list_download_tab.hpp"
#include "progress_event.hpp"
#include "pack_list_item.hpp"
#include "revisar_consola.hpp"
#include "pack_version.hpp"
#include "textos.hpp"
#include "utils.hpp"
#include "worker_page.hpp"
namespace i18n = brls::i18n;
using namespace i18n::literals;

namespace {
    /* pack-versions.json trae las fechas como AAAA-MM-DD, que es exacto pero raro
       de leer: en Latinoamerica se escribe dia/mes/año. El orden lo decide la
       traduccion (menus/packs/date_format), porque en ingles va mes/dia y fijarlo
       aqui haria que alguien leyera el 6 de octubre como el 10 de junio.
       Si la fecha no viene con esa forma no se inventa nada: se muestra tal cual. */
    std::string fechaLegible(const std::string& iso)
    {
        if (iso.size() != 10 || iso[4] != '-' || iso[7] != '-')
            return iso;

        return fmt::format("menus/packs/date_format"_i18n,
                           iso.substr(0, 4), iso.substr(5, 2), iso.substr(8, 2));
    }
}  // namespace

AmsTab::AmsTab(const nlohmann::ordered_json& nxlinks, const bool erista) : brls::List()
{
    this->erista = erista;
    this->nxlinks = nxlinks;
    this->hekate = util::getValueFromKey(nxlinks, "hekate");
}

const nlohmann::ordered_json& AmsTab::getPackVersions()
{
    if (!this->packVersionsPedidas) {
        this->packVersionsPedidas = true;
        this->packVersions = packVersion::fetchPublished();
    }
    return this->packVersions;
}

void AmsTab::RegisterListItemAction(brls::ListItem* listItem) {}

bool AmsTab::CreateDownloadItems(const nlohmann::ordered_json& cfw_links, bool hekate, bool ams)
{
    std::vector<std::pair<std::string, std::string>> links;
    links = download::getLinksFromJson(cfw_links);

    /* Detalle opcional de cada entrada: una linea que explica el pack y a que
       grupo pertenece. Va en una clave aparte de nx-links.json, no dentro de la
       propia entrada: getLinksFromJson de las versiones ya publicadas convierte
       el valor a string sin comprobar el tipo, asi que un objeto ahi tiraria una
       excepcion y la app se caeria en toda consola que no se haya actualizado.
       Una clave de mas, en cambio, la ignoran sin enterarse. */
    const nlohmann::ordered_json detalle = util::getValueFromKey(this->nxlinks, "cfws_detalle");
    std::string grupoActual;
    if (links.size() && !this->hekate.empty()) {  // non-empty this->hekate indicates internet connection
        auto hekate_link = download::getLinksFromJson(this->hekate);
        std::string hekate_url = hekate_link[0].second;
        std::string text_hekate = "menus/common/download"_i18n + hekate_link[0].first;

        for (const auto& link : links) {
            bool pack = link.first.contains("[PACK]");
            std::string url = link.second;
            std::string text("menus/common/download"_i18n + link.first);
            /* El texto lo escribe quien publica el pack, no la app: asi se
               puede corregir sin sacar una version nueva. */
            std::string descripcion, grupo;
            if (detalle.is_object()) {
                const auto entrada = detalle.find(link.first);
                if (entrada != detalle.end() && entrada->is_object()) {
                    const auto desc = entrada->find("desc");
                    if (desc != entrada->end() && desc->is_string())
                        descripcion = textos::catalogo(desc->get<std::string>());

                    const auto grp = entrada->find("grupo");
                    if (grp != entrada->end() && grp->is_string())
                        grupo = textos::catalogo(grp->get<std::string>());
                }
            }

            if (!grupo.empty() && grupo != grupoActual) {
                this->addView(new HeaderOqb(grupo));
                grupoActual = grupo;
            }

            PackListItem* packItem = new PackListItem(link.first, descripcion);
            listItem = packItem;
            /* Con descripcion la altura la calcula borealis (ListItem::layout la
               reescribe), asi que fijarla aqui solo provoca un salto al dibujar. */
            if (descripcion.empty())
                listItem->setHeight(LISTITEM_HEIGHT);

            /* Que version hay publicada y cual instalo el usuario. Un pack que
               no este en el json no muestra nada: esto es para los packs
               propios, no para cualquier descarga. */
            const std::string packKey = packVersion::couldBeTracked(url) ? packVersion::keyFromUrl(url) : "";
            const packVersion::Info packInfo = packKey.empty() ? packVersion::Info{} : packVersion::published(this->getPackVersions(), packKey);
            const std::string packDate = packInfo.date;

            if (!packDate.empty()) {
                /* Solo cuenta lo que se instalo de este pack si es el que esta en
                   la SD. Antes el normal y el de overclock decian los dos "al
                   dia" tras instalar uno y luego el otro. */
                const std::string instalada = packVersion::current() == packKey ? packVersion::installed(packKey) : "";
                packItem->setInstalado(!instalada.empty());

                if (!instalada.empty() && instalada != packDate) {
                    /* Marcado, no solo escrito: en una lista de varios packs el
                       aviso tiene que encontrarse sin leerla entera. */
                    /* La fecha de la version publicada, en dorado: el boton A ya dice
                       "Actualizar" (PaginaOqb, botonAviso). */
                    packItem->setWarningValue(fmt::format("menus/packs/version_of"_i18n, fechaLegible(packDate)));
                    listItem->setSubLabel(fmt::format("menus/packs/installed_date"_i18n, fechaLegible(instalada)));
                }
                else {
                    /* Aqui caen dos casos que antes decian lo mismo, "Actualizado el
                       ...", y los clientes lo leian como la fecha en que se actualizo
                       SU consola:

                       - La app sabe que tienes la ultima: se dice sin mas.
                       - La app no sabe que tienes, porque nunca instalaste desde
                         ella, o lo que tienes en la SD es otro pack (el normal
                         en vez del de overclock, o al reves): se muestra de que
                         fecha es el pack publicado, sin
                         afirmar nada de la consola. Tampoco se dice que este
                         desactualizado: quien ya lo tenia no dejo rastro, y
                         avisarle a ciegas seria mentirle la mitad de las veces. */
                    /* Siempre la fecha de la version, tambien la del instalado: los
                       packs pueden publicarse por separado. Que esta en la SD lo dice
                       la etiqueta INSTALADA junto al titulo (PaginaOqb). */
                    listItem->setValue(fmt::format("menus/packs/version_of"_i18n, fechaLegible(packDate)), true);

                    if (!packInfo.note.empty())
                        listItem->setSubLabel(packInfo.note);
                }
            }

            const std::string nombreCatalogo = link.first;
            auto instalar = [this, text, text_hekate, url, hekate_url, hekate, pack, ams, packKey, packDate, nombreCatalogo]() {
                if (!erista && !std::filesystem::exists(MARIKO_PAYLOAD_PATH)) {
                    util::showDialogBoxInfo("menus/errors/mariko_payload_missing"_i18n);
                }
                else {
                    CreateStagedFrames(text, url, erista, ams, hekate && !pack, text_hekate, hekate_url, packKey, packDate, nombreCatalogo);
                }
            };
            listItem->getClickEvent()->subscribe([instalar](brls::View* view) { instalar(); });
            if (!packKey.empty())
                this->porClave[packKey] = instalar;
            this->RegisterListItemAction(listItem);
            /* X: la misma instalacion pero dejando la SD solo con lo del pack
               (Herramientas > Instalacion limpia, con vista previa). */
            if (pack || !packKey.empty()) {
                const nlohmann::ordered_json links = this->nxlinks;
                const bool eristaPack = this->erista;
                const std::string nombrePack = link.first;
                listItem->registerAction("menus/inicio/limpia_corto"_i18n, brls::Key::X, [links, eristaPack, nombrePack, url] {
                    instalacionLimpia::abrirCon(links, eristaPack, nombrePack, url);
                    return true;
                });
            }
            /* −: revisar los archivos del pack que esta en la SD (como − en los ports). */
            if (!packKey.empty() && packVersion::current() == packKey) {
                const nlohmann::ordered_json links = this->nxlinks;
                listItem->registerAction("menus/consola/titulo"_i18n, brls::Key::MINUS, [links] {
                    revisarConsola::abrir(links);
                    return true;
                });
            }
            this->addView(listItem);
        }
        return true;
    }
    return false;
}

bool AmsTab::instalarPorClave(const std::string& clave)
{
    const auto it = this->porClave.find(clave);
    if (it == this->porClave.end())
        return false;
    it->second();
    return true;
}

void AmsTab::CreateStagedFrames(const std::string& text, const std::string& url, bool erista, bool ams, bool hekate, const std::string& text_hekate, const std::string& hekate_url, const std::string& packKey, const std::string& packDate, const std::string& packName)
{
    brls::StagedAppletFrame* stagedFrame = new MarcoEtapas();
    stagedFrame->setTitle(this->type == contentType::ams_cfw ? "menus/ams_update/getting_ams"_i18n : "menus/ams_update/custom_download"_i18n);
    /* En un pack, la primera pantalla explica que hace la instalacion normal,
       como la limpia: que se cambia, que se queda y cuando conviene la otra. */
    if (this->type == contentType::ams_cfw && !packKey.empty()) {
        stagedFrame->setTitle("menus/limpia/x_titulo_normal"_i18n);
        std::string nombre = packName;
        if (nombre.empty()) {
            nombre = packKey.substr(0, packKey.rfind(".zip"));
            std::replace(nombre.begin(), nombre.end(), '-', ' ');
        }
        const nlohmann::ordered_json links = this->nxlinks;
        stagedFrame->addStage(new ExplicaPack(stagedFrame, ExplicaPack::Tipo::Normal, nombre, packKey,
                                              [links, erista, nombre, url] { instalacionLimpia::abrirCon(links, erista, nombre, url); }));
    }
    else
        stagedFrame->addStage(new ConfirmPage(stagedFrame, text));
    /* Nexus Bacán y OpenPak: el pack los quita (trae su package3 y su
       system_settings.ini). Si estaban, se elige aqui si se vuelven a poner, y se
       hace solo despues del pack y antes del reinicio. Si alguno no se puede (otro
       Atmosphère, firmware sin probar), la misma pantalla dice por que. */
    NexusTab::Reponer nexus;
    openpakOqb::Reponer openpak;
    auto conNexus = std::make_shared<bool>(false), conOpenPak = std::make_shared<bool>(false), conRemoto = std::make_shared<bool>(true);
    if (this->type == contentType::ams_cfw && !packKey.empty()) {
        nexus = NexusTab::planReponer(this->nxlinks, this->getPackVersions(), packName, packKey);
        openpak = openpakOqb::planReponer(this->nxlinks, NexusTab::amsDePack(packName));
        *conNexus = nexus.tenia && nexus.puede;
        *conOpenPak = openpak.tenia && openpak.puede;
        const bool remoto = juegoRemoto::instalado();
        if (nexus.tenia || openpak.tenia || remoto) {
            acople::Datos a;
            a.sub = "menus/acople/sub_pack"_i18n;
            a.base = "menus/acople/pack"_i18n;
            if (nexus.tenia) a.tarjetas.push_back({acople::Tarjeta::Que::Nexus, "menus/acople/nx_si"_i18n, "menus/acople/nx_no"_i18n, nexus.motivo, conNexus});
            if (openpak.tenia) a.tarjetas.push_back({acople::Tarjeta::Que::OpenPak, "menus/acople/op_si"_i18n, "menus/acople/op_no"_i18n, openpak.motivo, conOpenPak});
            if (remoto) a.tarjetas.push_back({acople::Tarjeta::Que::Remoto, util::lowerCase(packKey).find("-oc-") != std::string::npos ? "menus/acople/jr_si_oc"_i18n : "menus/acople/jr_si"_i18n, "menus/acople/jr_no"_i18n, "", conRemoto});
            a.boton = "menus/acople/instalar"_i18n;
            stagedFrame->addStage(new acople::Elegir(stagedFrame, a));
        }
    }
    /* El tema o menu alternativo se conserva siempre al actualizar el pack: sin
       cambiar de firmware sigue funcionando, y borrarlo obligaba a ponerlo de nuevo
       cada vez. Se quita al bajar un firmware (firmware_page). */
    stagedFrame->addStage(
        new WorkerPage(stagedFrame, "menus/common/downloading"_i18n, [&, url]() {
            deep_clean::logPaso("=== inicio instalacion pack");
            util::downloadArchive(url, this->type);
        }));
    // Si el pack sale bien, despues se vuelve a poner lo elegido (ver mas abajo).
    auto packBien = std::make_shared<bool>(false);
    stagedFrame->addStage(
        new WorkerPage(stagedFrame, "menus/common/extracting"_i18n, [this, packKey, packDate, packBien, conRemoto]() {
            util::setConservarTema(true);
            util::extractArchive(this->type);
            /* Se anota la fecha que estaba publicada al empezar, no la de hoy:
               es la del pack que acaba de quedar en la SD. Despues de extraer,
               y solo si salio bien, para no dar por instalado algo que fallo. */
            if (ProgressEvent::instance().getStatusCode() <= 399) {
                actividad::paso(actividad::texto("anotando"));
                packVersion::recordInstalled(packKey, packDate);
                revisarConsola::guardarLista(AMS_FILENAME, packKey, packDate);  // para «Revisar consola»
                estadoPack::anotarInstalado();  // para saber despues si quedo en uso
                if (this->type == contentType::ams_cfw && !packKey.empty()) openpakOqb::olvidarRespaldo();  // era del pack anterior
                /* El pack trae hekate en inglés: se pone en el idioma de la consola. */
                if (this->type == contentType::ams_cfw && !packKey.empty()) hekateIdioma::trasInstalarPack();
                btFirmware::alAbrir();  // por si la instalación se llevó el firmware de la radio
                if (this->type == contentType::ams_cfw && !packKey.empty()) juegoRemoto::trasPack(*conRemoto);
                *packBien = true;
            }
        }));
    // Lo que se eligio volver a poner. Un fallo aqui no corta: el pack ya quedo instalado.
    if (*conNexus || *conOpenPak) {
        auto fallos = std::make_shared<std::vector<std::string>>();
        stagedFrame->addStage(new WorkerPage(stagedFrame, "menus/acople/trabajando"_i18n, [conNexus, conOpenPak, packBien, nexus, openpak, fallos]() {
            if (!*packBien) return;
            if (*conNexus)
                if (const std::string error = NexusTab::reponer(nexus); !error.empty()) fallos->push_back(i18n::getStr("menus/acople/fallo_nexus", error));
            if (*conOpenPak) acople::ponerOpenPak(openpak, *fallos);
        }));
        stagedFrame->addStage(new acople::Fallos(stagedFrame, fallos));
    }
    if (hekate) {
        stagedFrame->addStage(
            new DialoguePage_ams(stagedFrame, text_hekate, erista));
        stagedFrame->addStage(
            new WorkerPage(stagedFrame, "menus/common/downloading"_i18n, [hekate_url]() { util::downloadArchive(hekate_url, contentType::bootloaders); }));
        stagedFrame->addStage(
            new WorkerPage(stagedFrame, "menus/common/extracting"_i18n, []() { util::extractArchive(contentType::bootloaders); }));
    }
    if (ams)
        stagedFrame->addStage(new ConfirmPage_AmsUpdate(stagedFrame, "menus/ams_update/reboot_rcm"_i18n, erista));
    else
        stagedFrame->addStage(new ConfirmPage_Done(stagedFrame, "menus/common/all_done"_i18n));
    brls::Application::pushView(stagedFrame);
}

AmsTab_Regular::AmsTab_Regular(const nlohmann::ordered_json& nxlinks, const bool erista, bool conFirmwares) : AmsTab(nxlinks, erista)
{
    this->conFirmwares = conFirmwares;
    this->CreateLists();
}

bool AmsTab_Regular::CreateDownloadItems(const nlohmann::ordered_json& cfw_links, bool hekate, bool ams)
{
    if (!AmsTab::CreateDownloadItems(cfw_links, hekate, ams)) {
        brls::Label* description = new brls::Label(
            brls::LabelStyle::SMALL,
            "menus/main/links_not_found"_i18n,
            true);
        description->setHorizontalAlign(NVG_ALIGN_CENTER);
        this->addView(description);
        return true;
    }
    return false;
}

void AmsTab_Regular::CreateLists()
{
    this->type = contentType::ams_cfw;
    auto cfws = util::getValueFromKey(this->nxlinks, "cfws");

    /* Rediseno: una linea con lo que hay en la consola, en vez del parrafo que
       explicaba la diferencia con los firmwares (ahora estan al final de esta
       misma seccion). */
    {
        const std::string info = CurrentCfw::running_cfw == CFW::ams ? CurrentCfw::getAmsInfo() : "";
        const auto barra = info.find('|');
        const std::string ams = barra == std::string::npos ? info : info.substr(0, barra);
        const std::string nand = barra == std::string::npos ? "" : (info.substr(barra + 1) == "E" ? " · emuNAND" : " · sysNAND");
        this->addView(new brls::Label(brls::LabelStyle::DESCRIPTION,
                                      fmt::format("menus/inicio/packs_resumen"_i18n, ams.empty() ? "?" : ams, nand, erista ? "Erista" : "Mariko"), true));
    }
    CreateDownloadItems(util::getValueFromKey(cfws, "Atmosphere"), false);

    /* Firmwares: antes una pestana aparte; ahora una entrada al final de Packs,
       que es donde se piensa en el sistema de la consola. */
    if (this->conFirmwares) {
        this->addView(new HeaderOqb("menus/inicio/firmwares_titulo"_i18n));
        brls::ListItem* itemFw = new brls::ListItem("menus/main/download_firmware"_i18n, "", "menus/inicio/firmwares_sub"_i18n);
        const nlohmann::ordered_json links = this->nxlinks;
        itemFw->getClickEvent()->subscribe([links](brls::View* view) { firmwares::abrir(links); });
        this->addView(itemFw);
    }
}

std::string AmsTab_Regular::GetRepoName(const std::string& repo)
{
    return repo.substr(repo.find("/") + 1, repo.length());
}

std::set<std::string> AmsTab_Regular::GetLastDownloadedModules(const std::string& json_path)
{
    nlohmann::ordered_json package = fs::parseJsonFile(json_path);
    std::set<std::string> res;
    if (package.find("modules") != package.end()) {
        for (const auto& module : package.at("modules")) {
            res.insert(module.get<std::string>());
        }
    }
    return res;
}

nlohmann::ordered_json AmsTab_Regular::SortDeepseaModules(const nlohmann::ordered_json& modules)
{
    nlohmann::ordered_json sorted_modules = nlohmann::ordered_json::object();
    if (modules.find("modules") != modules.end()) {
        for (const auto& module : modules.at("modules").items()) {
            sorted_modules[std::string(module.value().at("category"))][module.key()] = module.value();
        }
    }
    return sorted_modules;
}

void AmsTab_Regular::ShowCustomDeepseaBuilder(nlohmann::ordered_json& modules)
{
    modules = SortDeepseaModules(modules);
    std::map<std::string, std::string> name_map;

    brls::TabFrame* appView = new brls::TabFrame();
    appView->setIcon("romfs:/deepsea_icon.png");

    std::vector<brls::List*> lists;
    std::set<std::string> old_modules = GetLastDownloadedModules(DEEPSEA_PACKAGE_PATH);

    brls::ToggleListItem* deepseaListItem;
    for (const auto& category : modules.items()) {
        brls::List* list = new brls::List();

        for (const auto& module : category.value().items()) {
            auto module_value = module.value();
            std::string requirements = "";
            if (!module_value.at("requires").empty()) {
                requirements = "menus/ams_update/depends_on"_i18n;
                for (const auto& r : module.value().at("requires")) {
                    requirements += " " + r.get<std::string>() + ",";
                }
                requirements.pop_back();
            }
            if (module_value.at("required")) {
                deepseaListItem = new UnTogglableListItem(module_value.at("displayName"), 1, requirements, "Required", "o");
            }
            else {
                deepseaListItem = new ::brls::ToggleListItem(module_value.at("displayName"),
                                                             old_modules.find(module.key()) != old_modules.end() ? 1 : 0,
                                                             requirements,
                                                             "menus/common/selected"_i18n,
                                                             "menus/common/off"_i18n);
            }
            name_map.insert(std::pair(module_value.at("displayName"), module.key()));
            deepseaListItem->registerAction("menus/ams_update/show_module_description"_i18n, brls::Key::Y, [module_value] {
                util::showDialogBoxInfo(fmt::format("{}:\n{}", module_value.at("repo"), module_value.at("description")));
                return true;
            });
            list->addView(deepseaListItem);
        }
        lists.push_back(list);
        appView->addTab(category.key(), list);
    }

    appView->registerAction("menus/ams_update/download_deepsea_package"_i18n, brls::Key::X, [this, lists, name_map] {
        std::set<std::string> desired_modules;
        for (const auto& list : lists) {
            for (size_t i = 0; i < list->getViewsCount(); i++) {
                if (brls::ToggleListItem* item = dynamic_cast<brls::ToggleListItem*>(list->getChild(i))) {
                    if (item->getToggleState()) {
                        desired_modules.insert(name_map.at(item->getLabel()));
                    }
                }
            }
        }

        std::string request_url = DEEPSEA_BUILD_URL;
        for (const auto& e : desired_modules)
            request_url += e + ";";

        this->CreateStagedFrames("menus/common/download"_i18n + "Custom DeepSea package" + "menus/common/from"_i18n + request_url,
                                 request_url,
                                 this->erista);
        return true;
    });
    appView->registerAction("", brls::Key::PLUS, [this] { return true; });

    brls::PopupFrame::open("menus/ams_update/deepsea_builder"_i18n, appView, modules.empty() ? "menus/ams_update/cant_fetch_deepsea"_i18n : "menus/ams_update/build_your_deepsea"_i18n, "");
}

AmsTab_Custom::AmsTab_Custom(const nlohmann::ordered_json& nxlinks, const bool erista) : AmsTab(nxlinks, erista)
{
    download::getRequest(CUSTOM_PACKS_URL, this->custom_packs);
    if (this->custom_packs.empty())
        this->custom_packs = fs::parseJsonFile(CUSTOM_PACKS_PATH);
    this->CreateLists();
}

void AmsTab_Custom::CreateLists()
{
    this->addView(new brls::Label(
        brls::LabelStyle::DESCRIPTION,
        fmt::format("menus/ams_update/custom_packs_label"_i18n, CUSTOM_PACKS_PATH),
        true));

    this->type = contentType::ams_cfw;
    this->addView(new brls::Label(
        brls::LabelStyle::DESCRIPTION,
        "menus/ams_update/custom_packs_ams"_i18n,
        true));
    CreateDownloadItems(util::getValueFromKey(this->custom_packs, "ams"), true);
    this->AddLinkCreator();

    this->type = contentType::custom;
    this->addView(new brls::Label(
        brls::LabelStyle::DESCRIPTION,
        "menus/ams_update/custom_packs_misc"_i18n,
        true));
    CreateDownloadItems(util::getValueFromKey(this->custom_packs, "misc"), false, false);
    this->AddLinkCreator();
}

void AmsTab_Custom::AddLinkCreator()
{
    std::string category = this->type == contentType::ams_cfw ? "ams" : "misc";
    listItem = new brls::ListItem("menus/ams_update/add_custom_link"_i18n);
    listItem->setHeight(LISTITEM_HEIGHT);
    listItem->getClickEvent()->subscribe([this, category](brls::View* view) {
        std::string title, link;
        brls::Swkbd::openForText([&title](std::string text) { title = text; }, "Enter title", "", 256, "", 0, "Submit", "Title");
        brls::Swkbd::openForText([&link](std::string text) { link = text; }, "Enter direct link", "", 256, "", 0, "Submit", "https://site/download.zip");
        auto links = util::getValueFromKey(this->custom_packs, category);
        links[title] = link;
        this->custom_packs[category] = links;
        fs::writeJsonToFile(this->custom_packs, CUSTOM_PACKS_PATH);
        util::restartApp();
    });
    this->addView(listItem);
}

void AmsTab_Custom::RegisterListItemAction(brls::ListItem* listItem)
{
    std::string label = listItem->getLabel();
    std::string category = this->type == contentType::ams_cfw ? "ams" : "misc";
    listItem->registerAction("menus/ams_update/delete_custom_link"_i18n, brls::Key::X, [this, label, category] {
        auto& links = this->custom_packs.at(category);
        links.erase(label);
        fs::writeJsonToFile(this->custom_packs, CUSTOM_PACKS_PATH);
        util::restartApp();
        return true;
    });
}

bool UnTogglableListItem::onClick()
{
    return true;
}
