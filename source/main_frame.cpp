#include "main_frame.hpp"
#include "cola.hpp"
#include "memoria_page.hpp"
#include "forwarder.hpp"
#include "instalar_app.hpp"
#include "juego_remoto.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <fstream>
#include <json.hpp>
#include <map>
#include <set>
#include <vector>
#include <cctype>
#include <thread>

#include "ventana_aviso.hpp"
#include "current_cfw.hpp"
#include "iconos_oqb.hpp"
#include "inicio_tab.hpp"
#include "oqb_theme.hpp"
#include "pack_version.hpp"
#include "pagina_oqb.hpp"
#include "apps_page.hpp"
#include "apps_pack.hpp"
#include "trucos_page.hpp"
#include "arranque.hpp"
#include "ams_tab.hpp"
#include "app_update.hpp"
#include "estado_page.hpp"
#include "app_updates.hpp"
#include "apps_tab.hpp"
#include "bacan_shop_tab.hpp"
#include "download.hpp"
#include "fs.hpp"
#include "confirm_page.hpp"
#include "worker_page.hpp"
#include "progress_event.hpp"
#include <filesystem>
#include "extract.hpp"
#include "list_download_tab.hpp"
#include "openpak_tab.hpp"
#include "ports_page.hpp"
#include "nexus_tab.hpp"
#include "protection.hpp"
#include "tools_tab.hpp"
#include "utils.hpp"

namespace i18n = brls::i18n;
using namespace i18n::literals;
using json = nlohmann::ordered_json;

namespace {

    /* Lo que cambia solo en las entradas de este menu: el marco del cursor mas
       redondo y sin la marca de borealis (la seccion abierta la pinta GrupoMenu).
       El estilo es global, asi que FinMenu lo devuelve antes de que se dibuje
       el contenido de la derecha. */
    float radioCursor = 0.0f;
    decltype(brls::Style::Sidebar.Item) entradaDeSiempre;

    /* El comienzo de un grupo del menu: su nombre y una linea hasta el borde, o
       solo la linea si va sin nombre (Herramientas). El primero, que se dibuja
       antes que todas las entradas, pinta ademas el fondo de la seccion abierta.
       Sus altos cuentan en el presupuesto del menu (oqb_theme.cpp). */
    class GrupoMenu : public brls::View
    {
    public:
        GrupoMenu(brls::Sidebar* menu, const std::string& nombre) : menu(menu), nombre(nombre), primero(menu->getViewsCount() == 0)
        {
            this->setHeight(nombre.empty() ? brls::Application::getStyle()->Sidebar.Separator.height : oqb::ALTO_TITULO_MENU);
        }
        void draw(NVGcontext* vg, int x, int y, unsigned width, unsigned height, brls::Style* style, brls::FrameContext* ctx) override
        {
            if (this->primero) {
                radioCursor = style->Highlight.cornerRadius;
                entradaDeSiempre = style->Sidebar.Item;
                style->Highlight.cornerRadius = 12.0f;
                /* Con ancho 0, borealis igual deja un hilo de un pixel (el suavizado).
                   Con estas medidas cae justo dentro de la marca redonda de abajo, y
                   el nombre queda donde estaba (9 + 14 = 11 + 12). */
                style->Sidebar.Item.activeMarkerWidth = 0;
                style->Sidebar.Item.padding = MARCA;
                style->Sidebar.Item.textOffsetX = entradaDeSiempre.padding + entradaDeSiempre.textOffsetX - MARCA;
                this->abierta(vg, ctx);
            }

            const float izq = x + 12.0f, der = x + width - 14.0f;
            float desde = izq, cy = y + height / 2;
            if (!this->nombre.empty()) {
                cy = y + 16.0f;
                NVGcolor color = ctx->theme->activeTabColor;
                color.a *= oqb::oscuro() ? 0.62f : 0.9f;
                nvgFontFaceId(vg, ctx->fontStash->regular);
                nvgFontSize(vg, 14.0f);
                nvgTextLetterSpacing(vg, 1.6f);
                nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
                nvgFillColor(vg, this->a(color));
                nvgBeginPath(vg);
                desde = nvgText(vg, izq, cy, this->nombre.c_str(), nullptr) + 8.0f;
                nvgTextLetterSpacing(vg, 0.0f);
            }
            if (desde < der) {
                nvgBeginPath(vg);
                nvgRect(vg, desde, cy, der - desde, 1);
                nvgFillColor(vg, this->a(nvgLerpRGBA(ctx->theme->sidebarSeparatorColor, ctx->theme->textColor, 0.14f)));
                nvgFill(vg);
            }
        }
        void layout(NVGcontext* vg, brls::Style* style, brls::FontStash* stash) override {}

    private:
        static constexpr unsigned MARCA = 11;  // centro y margen de la marca de la seccion abierta
        brls::Sidebar* menu;
        std::string nombre;
        bool primero;

        // Con el cursor encima no se ve: el marco de borealis lleva su propio fondo.
        void abierta(NVGcontext* vg, brls::FrameContext* ctx)
        {
            for (size_t i = 0; i < this->menu->getViewsCount(); ++i) {
                auto* item = dynamic_cast<brls::SidebarItem*>(this->menu->getChild(i));
                if (!item || !item->isActive()) continue;
                const float x = item->getX(), y = item->getY(), w = item->getWidth(), h = item->getHeight();
                NVGcolor fondo = oqb::acentoFuerte();
                fondo.a *= 0.16f;
                nvgBeginPath(vg);
                nvgRoundedRect(vg, x, y + 1, w - 2, h - 2, 12.0f);
                nvgFillColor(vg, this->a(fondo));
                nvgFill(vg);
                nvgBeginPath(vg);
                nvgRoundedRect(vg, x + MARCA - 2, y + MARCA - 1, 4, h - 2 * MARCA + 2, 2.0f);
                nvgFillColor(vg, this->a(ctx->theme->activeTabColor));
                nvgFill(vg);
            }
        }
    };

    // Va al final del menu, sin ocupar lugar: devuelve el estilo de siempre.
    class FinMenu : public brls::View
    {
    public:
        FinMenu() { this->setHeight(0); }
        void draw(NVGcontext* vg, int x, int y, unsigned width, unsigned height, brls::Style* style, brls::FrameContext* ctx) override
        {
            style->Highlight.cornerRadius = radioCursor;
            style->Sidebar.Item = entradaDeSiempre;
        }
        void layout(NVGcontext* vg, brls::Style* style, brls::FontStash* stash) override {}
    };

    constexpr const char AppTitle[] = APP_TITLE;
    constexpr const char AppVersion[] = APP_VERSION;

    /* Lo que la pantalla de inicio pide a internet. La pantalla se vuelve a
       armar cada vez que se termina una descarga ("Volver al inicio"); el
       catalogo no cambia en una sesion, asi que se consulta una vez y se
       reutiliza (antes el boton tardaba varios segundos en responder). */
    bool consultado = false;
    std::string tagGuardado;
    nlohmann::ordered_json nxlinksGuardado;
    nlohmann::ordered_json packsGuardado;  // pack-versions.json, para el aviso de Inicio
    nlohmann::ordered_json appsPackObtenido;  // apps-pack.json, para Apps › Del pack

    /* Las protecciones de la primera ventana, calculadas en segundo plano
       mientras se ve la pantalla de carga. Solo valen para esa ventana: al
       volver al inicio se vuelven a mirar, por si se cambio algo en Ajustes. */
    bool hayPrecargadas = false;
    std::vector<protection::Check> precargadas;

    /* Las consultas van en paralelo: cada una es un viaje de ida y vuelta
       a un servidor distinto y en paralelo cuesta lo que la mas lenta. curl es
       seguro entre hilos: el global se inicializa una sola vez en main(). */
    void consultarRed()
    {
        if (consultado || !util::hayInternet())
            return;
        std::string tagObtenido;
        nlohmann::ordered_json nxObtenido, catalogoObtenido, partidasObtenidas;
        std::thread h1([&] {
            tagObtenido = util::getLatestTag(TAGS_INFO);
            arranque::marca("red: tag listo");
        });
        std::thread h2([&] {
            download::getRequest(NXLINKS_URL, nxObtenido);
            /* Los packs van en "cfws_v2" desde la 5.5.0: las versiones anteriores
               a la 5.4.8 vaciaban bootloader/ antes de extraer y, si algo fallaba,
               la consola quedaba sin arrancar. Ellas leen "cfws", que queda vacio. */
            if (nxObtenido.is_object() && nxObtenido.contains("cfws_v2"))
                nxObtenido["cfws"] = nxObtenido["cfws_v2"];
            arranque::marca("red: nx-links listo");
        });
        std::thread h3([&] {
            catalogoObtenido = appUpdates::fetchPublished();
            arranque::marca("red: catalogo listo");
        });
        std::thread h4([] {
            util::getCheatsVersion();  // queda guardada para la pestana Trucos
            arranque::marca("red: version de trucos lista");
            juegoRemoto::bajarRedes();  // un archivo de 1 KB, solo si esta instalado
            arranque::marca("red: redes de Remote Play listas");
        });
        nlohmann::ordered_json packsObtenidos;
        std::thread h7([&] {
            appsPackObtenido = appsPack::bajarManifiesto();
            arranque::marca("red: apps del pack listas");
        });
        std::thread h6([&] {
            packsObtenidos = packVersion::fetchPublished();
            arranque::marca("red: packs listos");
        });
        std::thread h5([&] {
            // Pocos KB. Si todavia no existe (404) queda vacio y no se muestra nada.
            if (download::getRequest(PARTIDAS_URL, partidasObtenidas) != 200)
                partidasObtenidas = nlohmann::ordered_json::object();
            arranque::marca("red: partidas listas");
        });
        h1.join();
        h2.join();
        h3.join();
        h4.join();
        h5.join();
        h6.join();
        h7.join();
        packsGuardado = packsObtenidos;
        /* Los iconos de las apps: aqui mismo, con la pantalla de carga a la
           vista y despues de las demas consultas. Sin hilo suelto: uno que
           seguia corriendo mientras se armaba la ventana tumbaba la 3.2. Solo
           baja algo si falta alguno (la primera vez, ~150 KB). */
        appUpdates::asegurarIconos(catalogoObtenido);
        tagGuardado = tagObtenido;
        nxlinksGuardado = nxObtenido;
        if (nxlinksGuardado.is_object()) {
            nxlinksGuardado[appUpdates::NXLINKS_KEY] = catalogoObtenido;
            nxlinksGuardado["_partidas"] = partidasObtenidas;
        }
        consultado = nxlinksGuardado.is_object() && !nxlinksGuardado.empty();
    }

    // "23.5.0" -> {23,5,0} para comparar.
    std::vector<int> partesVersion(const std::string& v)
    {
        std::vector<int> out;
        int n = 0;
        bool hay = false;
        for (char c : v + ".") {
            if (std::isdigit(static_cast<unsigned char>(c))) {
                n = n * 10 + (c - '0');
                hay = true;
            }
            else if (c == '.') {
                out.push_back(hay ? n : 0);
                n = 0;
                hay = false;
            }
            else
                break;
        }
        while (out.size() < 3) out.push_back(0);
        return out;
    }

    /* Generacion de llave maestra -> primer firmware que la usa. Sale de
       Atmosphère (pkg1_key_generation.hpp). El catalogo puede agregar las nuevas
       ("llaves_firmware": {"17": "24.0.0"}, en hex) sin sacar version. */
    std::map<int, std::string> tablaLlaves(const nlohmann::ordered_json& nxlinks)
    {
        std::map<int, std::string> t = {{0x00, "1.0.0"},  {0x01, "3.0.0"},  {0x02, "3.0.1"},  {0x03, "4.0.0"},  {0x04, "5.0.0"},  {0x05, "6.0.0"},
                                        {0x06, "6.2.0"},  {0x07, "7.0.0"},  {0x08, "8.1.0"},  {0x09, "9.0.0"},  {0x0A, "9.1.0"},  {0x0B, "12.1.0"},
                                        {0x0C, "13.0.0"}, {0x0D, "14.0.0"}, {0x0E, "15.0.0"}, {0x0F, "16.0.0"}, {0x10, "17.0.0"}, {0x11, "18.0.0"},
                                        {0x12, "19.0.0"}, {0x13, "20.0.0"}, {0x14, "21.0.0"}, {0x15, "22.0.0"}, {0x16, "23.0.0"}};
        if (nxlinks.is_object() && nxlinks.contains("llaves_firmware") && nxlinks["llaves_firmware"].is_object())
            for (const auto& [k, v] : nxlinks["llaves_firmware"].items())
                if (v.is_string()) t[std::strtol(k.c_str(), nullptr, 16)] = v.get<std::string>();
        return t;
    }

    // La generacion de llave mas alta con valor en un prod.keys (-1 si no hay).
    int llaveMasAlta(const std::string& ruta)
    {
        std::ifstream f(ruta);
        std::string linea;
        int max = -1;
        while (std::getline(f, linea)) {
            const auto p = linea.find("master_key_");
            if (p == std::string::npos || p != linea.find_first_not_of(" \t")) continue;
            const std::string idx = linea.substr(p + 11, 2);
            const auto igual = linea.find('=');
            if (idx.size() != 2 || !std::isxdigit(static_cast<unsigned char>(idx[0])) || !std::isxdigit(static_cast<unsigned char>(idx[1])) || igual == std::string::npos)
                continue;
            std::string valor = linea.substr(igual + 1);
            valor.erase(std::remove_if(valor.begin(), valor.end(), [](char c) { return std::isspace(static_cast<unsigned char>(c)); }), valor.end());
            if (valor.size() != 32 || valor.find_first_not_of('0') == std::string::npos) continue;
            max = std::max(max, (int)std::strtol(idx.c_str(), nullptr, 16));
        }
        return max;
    }
}  // namespace

void MainFrame::precargar()
{
    arranque::marca("precarga: inicio");
    /* La comprobacion de protecciones hace una consulta DNS: va en su propio
       hilo, a la par de la red. */
    std::thread prot([] {
        precargadas = protection::runOnConsole();
        hayPrecargadas = true;
        arranque::marca("precarga: protecciones listas");
    });
    consultarRed();
    prot.join();
    arranque::marca("precarga: fin");
}

MainFrame::MainFrame() : TabFrame()
{
    /* Rediseno: sin la barra de titulo. El logo y el nombre van arriba del panel
       izquierdo (los dibuja draw) y la seccion usa toda la altura. */
    this->setTitle("");

    /* Las pestañas preguntan por cada app del catálogo si está en /switch:
       con esto /switch se lee una sola vez para toda la ventana. */
    util::LecturaSwitch lecturaSwitch;
    arranque::marca("ventana: /switch indexado");

    s64 freeStorage;

    /* Normalmente ya lo hizo precargar() con la pantalla de carga a la vista.
       Si al abrir no habia internet, se reintenta al volver al inicio.
       hayInternet() le pregunta al sistema antes: sin conexion la app se
       quedaba hasta un minuto esperando que vencieran los timeouts. */
    consultarRed();
    const bool conectado = consultado;

    /* Una sola comprobacion por ventana: antes la hacian Estado y Nextendo
       por separado, con una consulta DNS cada una. */
    std::vector<protection::Check> checks;
    if (hayPrecargadas) {
        checks = std::move(precargadas);
        hayPrecargadas = false;
    }
    else {
        checks = protection::runOnConsole();
    }

    std::string tag = conectado ? tagGuardado : "";
    this->latestTag = tag;
    this->pieBase = fmt::format("menus/main/footer_text"_i18n,
                                appUpdate::isAvailable(tag) ? AppVersion + "menus/main/new_update"_i18n : AppVersion,
                                R_SUCCEEDED(fs::getFreeStorageSD(freeStorage)) ? (float)freeStorage / 0x40000000 : -1);
    this->pieActual = this->pieBase;
    this->setFooterText(this->pieBase);

    /* 4.0: las pestanas ocultas ya no existen (la opcion se reemplazo por Temas).
       Se ignora lo que haya quedado guardado: si no, quien oculto algo antes ya
       no tendria como volver a verlo. */
    json hideStatus = json::object();
    nlohmann::ordered_json nxlinks;
    if (conectado)
        nxlinks = nxlinksGuardado;
    /* Prueba sin publicar: config/aio-switch-updater/nexus_bacan_prueba.json en
       la SD reemplaza la entrada de Nexus Bacán del catalogo (por ejemplo, un
       zip local o "oc": true). Sin ese archivo no cambia nada. */
    if (conectado) NexusTab::aplicarPrueba(nxlinks);
    /* Iconos propios para los accesos directos del menu HOME (el de Prelude se ve
       muy basico): nombre del .nro -> JPEG de 256x256, desde el catalogo. */
    if (nxlinks.is_object() && nxlinks.contains("iconos_acceso_directo") && nxlinks["iconos_acceso_directo"].is_object()) {
        std::map<std::string, std::string> iconos;
        for (const auto& [nro, url] : nxlinks["iconos_acceso_directo"].items())
            if (url.is_string()) iconos[nro] = url.get<std::string>();
        fwd::recordarIconosPropios(iconos);
    }
    if (nxlinks.is_object() && nxlinks.contains("accesos_39bit") && nxlinks["accesos_39bit"].is_array()) {
        std::set<std::string> nros;
        for (const auto& n : nxlinks["accesos_39bit"])
            if (n.is_string()) nros.insert(n.get<std::string>());
        fwd::recordarAccesos39(nros);
    }
    if (nxlinks.is_object() && nxlinks.contains("enlaces") && nxlinks["enlaces"].is_object()) {
        const auto& enlaces = nxlinks["enlaces"];
        if (enlaces.contains("donar") && enlaces["donar"].is_string() && !enlaces["donar"].get<std::string>().empty())
            this->donationUrl = enlaces["donar"].get<std::string>();
    }

    bool erista = util::isErista();

    /* Rediseno: seis secciones con iconos (Inicio, Packs, Apps, Bacán Shop,
       Nextendo, Herramientas) en vez de nueve. Estado queda a un boton desde
       Inicio, Firmwares dentro de Packs e Idioma en Herramientas. */
    const bool conBacan = !util::getBoolValue(hideStatus, "apps") && BacanShopTab::available(nxlinks);
    const bool conTrucos = !util::getBoolValue(hideStatus, "cheats");
    /* La sección de Nextendo (cerró) la reemplaza OpenPak; las variables conservan el nombre. */
    const bool conNextendo = !util::getBoolValue(hideStatus, "apps");

    // Lo que muestra Inicio: todo de lo que ya se calculo, sin red ni SD aparte.
    InicioTab::Datos datos;
    {
        const std::string info = CurrentCfw::getAmsInfo();
        const auto barra = info.find('|');
        datos.ams = barra == std::string::npos ? "" : info.substr(0, barra);
        if (barra != std::string::npos) datos.arranque = info.substr(barra + 1) == "E" ? "emuNAND" : "sysNAND";
        datos.firmware = fmt::format("{}.{}.{}", HOSVER_MAJOR(hosversionGet()), HOSVER_MINOR(hosversionGet()), HOSVER_MICRO(hosversionGet()));
        s64 libre = 0;
        if (R_SUCCEEDED(fs::getFreeStorageSD(libre))) datos.libre = fmt::format("{:.0f} GB", libre / 1073741824.0);
        const std::string clave = packVersion::current();
        if (!clave.empty()) {
            std::string nombre = clave.substr(0, clave.rfind(".zip"));
            std::replace(nombre.begin(), nombre.end(), '-', ' ');
            /* El nombre que se muestra sale del catalogo (la etiqueta del pack en
               "cfws"), no del nombre del zip: el zip conserva su nombre para que la
               app reconozca la actualizacion ("OQB-HATS-PACK-23.0.zip" sigue
               siendo el pack de 23.5). Se corta en " · " para la tarjeta. */
            if (nxlinks.is_object() && nxlinks.contains("cfws") && nxlinks["cfws"].is_object()) {
                const std::string fin = "/" + clave;
                for (const auto& [cfw, packs] : nxlinks["cfws"].items()) {
                    if (!packs.is_object()) continue;
                    for (const auto& [etiqueta, url] : packs.items()) {
                        if (!url.is_string()) continue;
                        const std::string u = url.get<std::string>();
                        if (u.size() >= fin.size() && u.compare(u.size() - fin.size(), fin.size(), fin) == 0) {
                            nombre = etiqueta.substr(0, etiqueta.find(" \u00b7 "));
                        }
                    }
                }
            }
            datos.pack = nombre;
            const std::string tengo = packVersion::installed(clave);
            const std::string publicada = packVersion::published(packsGuardado, clave).date;
            if (!publicada.empty() && !tengo.empty() && publicada != tengo) {
                datos.packNuevo = true;
                datos.packNuevoNombre = nombre;
                datos.packNuevoFecha = publicada;
            }
        }
        datos.appVersion = AppVersion;
        datos.appTag = conectado ? tagGuardado : "";
        datos.appNueva = appUpdate::isAvailable(datos.appTag);
        const nlohmann::ordered_json instaladas = appUpdates::installed();
        if (nxlinks.is_object() && nxlinks.contains("apps") && nxlinks["apps"].is_object()) {
            std::vector<std::string> nombres;
            for (const auto& [nombre, url] : nxlinks["apps"].items()) {
                if (url.is_string() && appUpdates::hasUpdate(nxlinks, instaladas, url.get<std::string>())) {
                    ++datos.appsNuevas;
                    nombres.push_back(nombre);
                }
            }
            for (size_t i = 0; i < nombres.size() && i < 2; ++i) datos.appsNombres += (i ? ", " : "") + nombres[i];
            if (nombres.size() > 2) datos.appsNombres += fmt::format("menus/inicio/y_mas"_i18n, nombres.size() - 2);
        }
        datos.hayTrucos = conTrucos;
        // Lo que reviso Trucos la ultima vez (su cache): sin cache, se invita a entrar.
        {
            std::ifstream f(std::string(CONFIG_PATH) + "trucos_juegos.json");
            const nlohmann::json cache = f ? nlohmann::json::parse(f, nullptr, false) : nlohmann::json();
            if (cache.is_object() && cache.contains("juegos") && cache["juegos"].is_array()) {
                datos.trucosListos = 0;
                for (const auto& g : cache["juegos"]) {
                    const int e = g.is_object() ? g.value("estado", 3) : 3;
                    if (e == 0) ++datos.trucosListos;
                    else if (e == 1 || e == 2) ++datos.trucosOtra;
                }
            }
        }
        // Partidas completas para los juegos instalados.
        if (nxlinks.is_object() && nxlinks.contains("_partidas") && nxlinks["_partidas"].is_object() && nxlinks["_partidas"].contains("partidas") &&
            nxlinks["_partidas"]["partidas"].is_array()) {
            std::set<u64> instalados;
            std::vector<NsApplicationRecord> registros(64000);
            s32 total = 0;
            if (R_SUCCEEDED(nsListApplicationRecord(registros.data(), registros.size(), 0, &total)))
                for (s32 i = 0; i < total; ++i) instalados.insert(registros[i].application_id);
            std::set<u64> conPartida;
            for (const auto& p : nxlinks["_partidas"]["partidas"])
                if (p.is_object() && p.contains("id") && p["id"].is_string()) {
                    const u64 id = std::strtoull(p["id"].get<std::string>().c_str(), nullptr, 16);
                    if (instalados.count(id)) conPartida.insert(id);
                }
            datos.partidas = conPartida.size();
        }
        // prod.keys: si estan y de que firmware son, comparado con el de la consola.
        {
            const char* rutas[] = {"/switch/prod.keys", "/prod.keys"};
            std::string ruta;
            for (const char* r : rutas)
                if (util::existeEnSd(r)) {
                    ruta = r;
                    break;
                }
            if (ruta.empty()) {
                datos.llavesEstado = 2;
                datos.llavesTexto = "menus/inicio/llaves_no"_i18n;
            }
            else {
                const auto tabla = tablaLlaves(nxlinks);
                const int tengo = llaveMasAlta(ruta);
                const auto consola = partesVersion(datos.firmware);
                int necesita = -1;
                for (const auto& [gen, fw] : tabla)
                    if (partesVersion(fw) <= consola) necesita = std::max(necesita, gen);
                const auto suya = tabla.find(tengo);
                if (tengo < 0 || suya == tabla.end()) {
                    datos.llavesEstado = 3;
                    datos.llavesTexto = "menus/inicio/llaves_hay"_i18n;
                }
                else if (necesita > tengo) {
                    datos.llavesEstado = 1;
                    datos.llavesTexto = fmt::format("menus/inicio/llaves_viejas"_i18n, suya->second);
                }
                else {
                    datos.llavesEstado = 0;
                    datos.llavesTexto = fmt::format("menus/inicio/llaves_ok_hasta"_i18n, suya->second);
                }
            }
        }
        /* Aviso de firmware nuevo que Atmosphère no soporta todavia. Lo manda el
           catalogo ("firmware_aviso": {"version": "23.5.0", "soportado": false}). */
        if (nxlinks.is_object() && nxlinks.contains("firmware_aviso") && nxlinks["firmware_aviso"].is_object()) {
            const auto& av = nxlinks["firmware_aviso"];
            const std::string v = av.contains("version") && av["version"].is_string() ? av["version"].get<std::string>() : "";
            const bool soportado = av.contains("soportado") && av["soportado"].is_boolean() && av["soportado"].get<bool>();
            if (!v.empty() && !soportado) {
                if (partesVersion(datos.firmware) >= partesVersion(v)) {
                    datos.fwAvisoGrave = true;
                    datos.fwAviso = fmt::format("menus/inicio/fw_aviso_en"_i18n, datos.firmware);
                }
                else
                    datos.fwAviso = fmt::format("menus/inicio/fw_aviso_antes"_i18n, v);
                /* En Mariko, quien ya actualizo en stock necesita el warmboot de esa
                   version para salir del reposo: la franja lo ofrece y A lo instala. */
                const std::string wbUrl = av.contains("warmboot_url") && av["warmboot_url"].is_string() ? av["warmboot_url"].get<std::string>() : "";
                if (!util::isErista() && !wbUrl.empty()) {
                    datos.fwAvisoWarmboot = true;
                    datos.fwAviso += "\n" + fmt::format("menus/inicio/fw_aviso_warmboot"_i18n, v);
                }
            }
        }
        {
            // La memoria para sysmodules (5.1.1): lo del sistema, lo agregado y lo libre.
            const memoria::Estado mem = memoria::leer();
            if (mem.ok && mem.total) {
                datos.memTotal = mem.total;
                memoria::repartir(mem, datos.memSistema, datos.memAgregados);
            }
        }
        datos.hayNextendo = conNextendo;
        datos.nextendoFunciona = conNextendo && OpenPakTab::working(nxlinks);
        /* Nextendo activo solo en la otra NAND: lo que «falla» es de aquella, esta
           sigue bloqueando. No se cuenta como «por revisar»; la linea lo dice. */
        const bool otraNand = protection::nextendoOnlyOtherNand(checks);
        if (otraNand) datos.nextendoOtraNand = protection::nextendoOtherNandName(checks);
        /* Nextendo activo en ESTA NAND, a proposito: lo que cambio es por Nextendo
           y se dice asi («Nextendo activado · N ajustes cambiados»), no como
           «cosas para revisar». Lo que falla por otra cosa sigue contandose. */
        const bool porNextendo = !otraNand && protection::failedOnlyByNextendo(checks);
        for (const auto& c : checks) {
            if (c.status == protection::Status::Fail && !c.byNextendo) datos.proteccionFalla = true;
            else if (otraNand && c.otherNand) continue;
            else if (porNextendo && c.status == protection::Status::Fail && c.byNextendo) ++datos.nextendoCambios;
            else if (c.status != protection::Status::Ok) ++datos.avisos;
        }
    }

    View* vistaPacks = nullptr;
    View* vistaApps = nullptr;
    View* vistaTrucos = nullptr;
    View* vistaBacan = nullptr;
    View* vistaNextendo = nullptr;
    auto entrada = [this](iconos::Icono icono) {
        brls::View* item = this->sidebar->getChild(this->sidebar->getViewsCount() - 1);
        /* Borealis marca abierta la primera entrada solo si el menu esta vacio, y
           arriba de ella ya va el titulo del grupo. */
        if (this->iconosMenu.empty()) this->sidebar->setActive(static_cast<brls::SidebarItem*>(item));
        this->iconosMenu.push_back({item, icono});
        return item;
    };
    // El comienzo de cada grupo, solo si el grupo lleva algo.
    auto grupo = [this](const std::string& nombre) { this->sidebar->addView(new GrupoMenu(this->sidebar, nombre)); };
    if (!util::getBoolValue(hideStatus, "about") || !util::getBoolValue(hideStatus, "atmosphere") || (conTrucos && !conBacan))
        grupo("menus/main/grupo_consola"_i18n);

    if (!util::getBoolValue(hideStatus, "about")) {
        const std::string donar = this->donationUrl;
        const std::vector<protection::Check> copia = checks;
        const bool packNuevo = datos.packNuevo, appNueva = datos.appNueva;
        const std::string clavePack = packVersion::current();
        const int llavesEstado = datos.llavesEstado;
        const std::string firmwareConsola = datos.firmware;
        const bool esErista = util::isErista();
        std::string wbVersion, wbUrl;
        if (nxlinks.is_object() && nxlinks.contains("firmware_aviso") && nxlinks["firmware_aviso"].is_object()) {
            const auto& av = nxlinks["firmware_aviso"];
            if (av.contains("version") && av["version"].is_string()) wbVersion = av["version"].get<std::string>();
            if (av.contains("warmboot_url") && av["warmboot_url"].is_string()) wbUrl = av["warmboot_url"].get<std::string>();
        }
        const nlohmann::ordered_json links = nxlinks;
        auto ir = [this, tag, donar, copia, conBacan, packNuevo, appNueva, clavePack, llavesEstado, firmwareConsola, esErista, wbVersion, wbUrl, links](InicioTab::Destino d) {
            switch (d) {
                case InicioTab::Destino::Memoria:
                    memoria::abrir();
                    return;
                case InicioTab::Destino::Estado: {
                    // Rediseno: protecciones, Cliente OQB y apoyo (los datos de la consola ya estan en Inicio).
                    brls::Application::pushView(new EstadoFrame(donar, copia));
                    return;
                }
                case InicioTab::Destino::Trucos:
                    if (conBacan) {
                        trucos::abrir();
                        return;
                    }
                    this->irA(this->itemTrucos);
                    return;
                case InicioTab::Destino::Packs:
                    // Con version nueva, directo a actualizar el pack que esta en la SD.
                    if (packNuevo && this->tabPacks && this->tabPacks->instalarPorClave(clavePack)) return;
                    this->irA(this->itemPacks);
                    return;
                case InicioTab::Destino::App:
                    if (!tag.empty()) appUpdate::pushFlow(appNueva ? tag : std::string(AppVersion), appNueva);
                    return;
                case InicioTab::Destino::Apps: this->irA(this->itemApps); return;
                case InicioTab::Destino::Partidas: {
                    /* Las partidas se ponen con JKSV BACAN: directo a ella si esta
                       al dia; si falta o hay version nueva, se instala o actualiza. */
                    std::string jksv;
                    if (links.contains("apps") && links["apps"].is_object() && links["apps"].contains("JKSV BACAN") && links["apps"]["JKSV BACAN"].is_string())
                        jksv = links["apps"]["JKSV BACAN"].get<std::string>();
                    if (jksv.empty()) {
                        this->irA(this->itemBacan);
                        return;
                    }
                    abrirOInstalar(links, "JKSV BACAN", jksv);
                    return;
                }
                case InicioTab::Destino::Nextendo: this->irA(this->itemNextendo); return;
                case InicioTab::Destino::Warmboot: {
                    /* Con el flujo de siempre (pantallas de progreso), no desde los
                       botones de un Dialog: hacerlo ahi mientras el Dialog se cerraba
                       y abrir otro encima botaba la app (crash 10-nov 04:16). */
                    brls::StagedAppletFrame* frame = new MarcoEtapas();
                    frame->setTitle(fmt::format("Warmboot {}", wbVersion));
                    ConfirmPage* explica = new ConfirmPage(frame, fmt::format("menus/inicio/wb_explica"_i18n, wbVersion, wbVersion));
                    explica->explicacion();
                    frame->addStage(explica);
                    const std::string zip = std::string(CONFIG_PATH) + "warmboot.zip";
                    frame->addStage(new WorkerPage(frame, "menus/common/downloading"_i18n, [wbUrl, zip]() {
                        const long rc = download::downloadFile(wbUrl, zip, OFF);
                        std::error_code ec;
                        if (rc != 200 || !std::filesystem::exists(zip, ec))
                            ProgressEvent::instance().setStatusCode(rc > 399 ? rc : STATUS_DOWNLOAD_FAILED);
                    }));
                    frame->addStage(new WorkerPage(frame, "menus/common/extracting"_i18n, [zip]() {
                        // Dos archivos: warmboot_mariko/wb_XX.bin y bootloader/sys/l4t/sc7exit_b01.bin (el anterior queda como .bak).
                        const std::string sc7 = "/bootloader/sys/l4t/sc7exit_b01.bin";
                        std::error_code ec;
                        if (std::filesystem::exists(sc7, ec)) std::filesystem::copy_file(sc7, sc7 + ".bak", std::filesystem::copy_options::overwrite_existing, ec);
                        extract::extract(zip, ROOT_PATH);
                        std::filesystem::remove(zip, ec);
                        if (!std::filesystem::exists(sc7, ec) || !std::filesystem::exists("/warmboot_mariko", ec))
                            ProgressEvent::instance().setStatusCode(STATUS_DOWNLOAD_FAILED);
                    }));
                    frame->addStage(new ConfirmPage_Done(frame, fmt::format("menus/inicio/wb_ok"_i18n, wbVersion)));
                    brls::Application::pushView(frame);
                    return;
                }
                case InicioTab::Destino::Llaves: {
                    /* Explica, y solo reinicia en Lockpick_RCM Pro si se elige. */
                    const std::string payload = "/bootloader/payloads/Lockpick_RCM_Pro.bin";
                    std::string texto;
                    if (llavesEstado == 2) texto = "menus/inicio/llaves_explica_no"_i18n;
                    else if (llavesEstado == 1) texto = fmt::format("menus/inicio/llaves_explica_viejas"_i18n, firmwareConsola);
                    else texto = "menus/inicio/llaves_explica_ok"_i18n;
                    if (!util::existeEnSd(payload)) {
                        VentanaAviso* d = new VentanaAviso(texto + "\n\n" + "menus/inicio/llaves_sin_payload"_i18n);
                        d->addButton("menus/common/ok"_i18n, [d](brls::View*) { d->close(); });
                        d->setCancelable(true);
                        d->open();
                        return;
                    }
                    /* En Mariko (con chip) no se puede reiniciar directo a un payload:
                       la consola vuelve a hekate y Lockpick se elige en Payloads. */
                    VentanaAviso* d = new VentanaAviso(texto + "\n\n" + (esErista ? "menus/inicio/llaves_pasos"_i18n : "menus/inicio/llaves_pasos_mariko"_i18n));
                    d->addButton("menus/inicio/llaves_ahora_no"_i18n, [d](brls::View*) { d->close(); });
                    d->addButton(esErista ? "menus/inicio/llaves_reiniciar"_i18n : "menus/inicio/llaves_reiniciar_hekate"_i18n, [d, payload, esErista](brls::View*) {
                        d->close();
                        if (esErista) util::rebootToPayload(payload);
                        else util::shutDown(true);
                    });
                    d->setCancelable(true);
                    d->principal(1, false);
                    d->open();
                    return;
                }
            }
        };
        this->addTab("menus/inicio/menu"_i18n, new InicioTab(datos, ir));
        entrada(iconos::Icono::Inicio);
    }
    arranque::marca("ventana: pestaña inicio");

    if (!util::getBoolValue(hideStatus, "atmosphere")) {
        PaginaOqb::Opciones op;
        op.columnas = 2;
        op.botonA = "menus/inicio/boton_instalar"_i18n;
        op.botonAviso = "menus/inicio/boton_actualizar"_i18n;
        op.hintX = "menus/inicio/limpia_corto"_i18n;
        this->addTab("menus/inicio/menu_packs"_i18n,
                     vistaPacks = new PaginaOqb("menus/inicio/titulo_packs"_i18n, "menus/inicio/sub_packs"_i18n,
                                                this->tabPacks = new AmsTab_Regular(nxlinks, erista, !util::getBoolValue(hideStatus, "firmwares")), op));
        this->itemPacks = entrada(iconos::Icono::Packs);
    }
    arranque::marca("ventana: pestaña packs");

    /* Con Bacán Shop, los trucos van dentro de su seccion. Sin ella (sin
       conexion, o el catalogo no la trae) siguen en su pestana. */
    if (conTrucos && !conBacan) {
        this->addTab("menus/main/download_cheats"_i18n, vistaTrucos = new ListDownloadTab(contentType::cheats));
        this->itemTrucos = entrada(iconos::Icono::Trucos);
        arranque::marca("ventana: pestaña trucos");
    }

    if (!util::getBoolValue(hideStatus, "apps")) grupo("menus/main/grupo_descargar"_i18n);
    if (!util::getBoolValue(hideStatus, "apps")) {
        this->addTab("menus/main/apps"_i18n, vistaApps = new AppsPage(nxlinks, appsPackObtenido));
        this->itemApps = entrada(iconos::Icono::Apps);
        arranque::marca("ventana: pestaña apps");
        this->appsSidebar = this->itemApps;
        if (datos.appsNuevas)
            this->appsItem = this->appsSidebar;
    }

    /* Ports (4.6.0): fuera de Apps, en su propia seccion, con los juegos en
       varias partes ya agrupados. Solo si el catalogo trae "ports". */
    if (!util::getBoolValue(hideStatus, "apps") && ports::disponible(nxlinks)) {
        this->addTab("menus/ports/menu"_i18n, new PortsPage(nxlinks, this->donationUrl));
        entrada(iconos::Icono::Ports);
        arranque::marca("ventana: pestaña ports");
    }

    const bool conRemoto = !util::getBoolValue(hideStatus, "apps") && !util::getBoolValue(hideStatus, "juegoremoto");
    if (conBacan || conNextendo || NexusTab::available(nxlinks) || conRemoto) grupo("menus/main/grupo_jugar"_i18n);

    /* Bacán Shop. Punto dorado si hay version nueva de la tienda o de los
       trucos, o si no esta instalada y nunca se abrio. */
    if (conBacan) {
        PaginaOqb::Opciones op;
        op.forma = PaginaOqb::Forma::Secciones;
        this->addTab("Bacán Shop", vistaBacan = new PaginaOqb("menus/inicio/titulo_bacan"_i18n, "menus/inicio/sub_bacan"_i18n,
                                                               new BacanShopTab(nxlinks, checks, conTrucos), op));
        this->itemBacan = entrada(iconos::Icono::Shop);
        arranque::marca("ventana: pestaña bacan shop");
        const std::string urlTienda = BacanShopTab::url(nxlinks);
        const bool instalada = appUpdates::isInstalled(nxlinks, urlTienda);
        this->bacanNueva = instalada && appUpdates::hasUpdate(nxlinks, appUpdates::installed(), urlTienda);
        this->bacanTrucos = conTrucos && BacanShopTab::trucosNuevos();
        this->bacanSidebar = this->itemBacan;
        if (this->bacanNueva || this->bacanTrucos || (!instalada && !BacanShopTab::seen()))
            this->bacanItem = this->bacanSidebar;
    }

    /* OpenPak: juego en línea (reemplaza a Nextendo, que cerró). */
    if (conNextendo) {
        PaginaOqb::Opciones op;
        op.forma = PaginaOqb::Forma::Secciones;
        op.compacta = 2;
        op.colorTitulos = OpenPakTab::colorTitulos;
        this->addTab("OpenPak", vistaNextendo = new PaginaOqb("OPENPAK", "menus/inicio/sub_openpak"_i18n, new OpenPakTab(nxlinks, tag), op));
        this->itemNextendo = entrada(iconos::Icono::Nextendo);
        arranque::marca("ventana: pestaña openpak");
        this->nextendoFunciona = datos.nextendoFunciona;
        if (!OpenPakTab::seen() || this->nextendoFunciona)
            this->nextendoItem = this->itemNextendo;
    }
    /* Nexus Bacán: juegos en un disco USB. Solo si el catalogo la trae. */
    if (NexusTab::available(nxlinks)) {
        PaginaOqb::Opciones op;
        op.forma = PaginaOqb::Forma::Secciones;
        op.compacta = 1;
        op.colorTitulos = NexusTab::colorTitulos;
        auto reinstalar = [this](const std::string& clave) { return this->tabPacks && this->tabPacks->instalarPorClave(clave); };
        this->addTab("Nexus USB", new PaginaOqb("NEXUS BACÁN", NexusTab::subtitulo(), new NexusTab(nxlinks, packsGuardado, reinstalar), op));
        this->itemNexus = entrada(iconos::Icono::Usb);
        this->nexusAviso = NexusTab::necesitaAtencion(nxlinks, packsGuardado);
        arranque::marca("ventana: pestaña nexus");
    }
    /* Juego remoto: la consola en otra pantalla, con NX Remote Play. */
    if (conRemoto) {
        this->addTab("menus/remoto/titulo"_i18n, juegoRemoto::crear(nxlinks));
        this->itemRemoto = entrada(iconos::Icono::Ports);
        arranque::marca("ventana: pestaña juego remoto");
    }
    this->catalogo = nxlinks;
    this->genInstalaciones = appUpdates::generacionInstalaciones();
    (void)vistaPacks;
    (void)vistaApps;
    (void)vistaTrucos;
    (void)vistaBacan;
    (void)vistaNextendo;

    if (!util::getBoolValue(hideStatus, "tools")) {
        grupo("");
        this->addTab("menus/main/tools"_i18n, new ToolsTab(tag, erista, hideStatus, nxlinks));
        entrada(iconos::Icono::Herramientas);
    }
    this->sidebar->addView(new FinMenu());
    arranque::marca("ventana: pestaña ajustes");

    this->registerAction("", brls::Key::B, [this] { return true; });
}

void MainFrame::irA(brls::View* item)
{
    // Enfocar la entrada del menu cambia de seccion; despues el foco pasa al contenido.
    if (!item) return;
    brls::Application::giveFocus(item);
    if (auto* entrada = dynamic_cast<brls::SidebarItem*>(item))
        if (brls::View* vista = entrada->getAssociatedView())
            if (brls::View* foco = vista->getDefaultFocus()) brls::Application::giveFocus(foco);
}

void MainFrame::recalcularAvisos()
{
    util::LecturaSwitch lectura;
    const nlohmann::ordered_json& nxlinks = this->catalogo;
    const nlohmann::ordered_json instaladas = appUpdates::installed();
    if (this->appsSidebar) {
        size_t nuevas = 0;
        if (nxlinks.is_object() && nxlinks.contains("apps") && nxlinks["apps"].is_object()) {
            for (const auto& url : nxlinks["apps"]) {
                if (url.is_string() && appUpdates::hasUpdate(nxlinks, instaladas, url.get<std::string>()))
                    ++nuevas;
            }
        }
        this->appsItem = nuevas ? this->appsSidebar : nullptr;
    }
    if (this->bacanSidebar) {
        const std::string urlTienda = BacanShopTab::url(nxlinks);
        const bool instalada = appUpdates::isInstalled(nxlinks, urlTienda);
        this->bacanNueva = instalada && appUpdates::hasUpdate(nxlinks, instaladas, urlTienda);
        this->bacanItem = (this->bacanNueva || this->bacanTrucos || (!instalada && !BacanShopTab::seen())) ? this->bacanSidebar : nullptr;
    }
}

/* La altura de la cabecera es un valor global del estilo (la usan todos los
   marcos). Solo este va sin ella: se pone en 0 mientras se acomoda y se dibuja,
   y se devuelve enseguida para los demas. */
void MainFrame::layout(NVGcontext* vg, brls::Style* style, brls::FontStash* stash)
{
    const unsigned cabecera = style->AppletFrame.headerHeightRegular;
    style->AppletFrame.headerHeightRegular = 0;
    brls::AppletFrame::layout(vg, style, stash);
    style->AppletFrame.headerHeightRegular = cabecera;
}

void MainFrame::draw(NVGcontext* vg, int x, int y, unsigned width, unsigned height, brls::Style* style, brls::FrameContext* ctx)
{
    {
        const unsigned cabecera = style->AppletFrame.headerHeightRegular;
        style->AppletFrame.headerHeightRegular = 0;
        brls::TabFrame::draw(vg, x, y, width, height, style, ctx);
        style->AppletFrame.headerHeightRegular = cabecera;
    }

    /* El nombre arriba del panel izquierdo, en Bebas Neue (OFL) y en dos lineas:
       "OQB" con la Trifuerza a su derecha, en el color del tema, y "UPDATER"
       debajo. En una sola linea, a esta altura, Bebas no entra en el panel. */
    {
        static int fuente = -2;
        if (fuente == -2) fuente = nvgCreateFont(vg, "bebas", "romfs:/fonts/BebasNeue-Regular.ttf");
        const float lx = x + style->Sidebar.marginLeft + 12.0f;
        const float tam = 56.0f;
        nvgFontFaceId(vg, fuente >= 0 ? fuente : ctx->fontStash->regular);
        nvgFontSize(vg, tam);
        nvgTextLetterSpacing(vg, 1.0f);
        nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
        nvgFillColor(vg, this->a(ctx->theme->textColor));
        const float cy1 = y + 38.0f, cy2 = y + 86.0f;
        nvgBeginPath(vg);
        const float finOqb = nvgText(vg, lx, cy1, "OQB", nullptr);
        nvgBeginPath(vg);
        nvgText(vg, lx, cy2, "UPDATER", nullptr);
        nvgTextLetterSpacing(vg, 0.0f);

        /* La Trifuerza, del alto de las mayusculas de "OQB": en Bebas la H mide 0,70
           del tamano y, centrada la linea, la base queda 0,25 bajo el centro. La
           punta queda a la altura del borde de arriba de las letras. */
        const float th = tam * 0.70f, esc = th / 31.0f;
        const float tx = finOqb + 12.0f, ty = cy1 + tam * 0.25f - th;
        const float tris[3][6] = {{18, 0, 27, 15.5f, 9, 15.5f}, {27, 15.5f, 36, 31, 18, 31}, {9, 15.5f, 18, 31, 0, 31}};
        nvgFillColor(vg, this->a(oqb::acentoFuerte()));
        for (const auto& t : tris) {
            nvgBeginPath(vg);
            nvgMoveTo(vg, tx + t[0] * esc, ty + t[1] * esc);
            nvgLineTo(vg, tx + t[2] * esc, ty + t[3] * esc);
            nvgLineTo(vg, tx + t[4] * esc, ty + t[5] * esc);
            nvgClosePath(vg);
            nvgFill(vg);
        }
    }


    /* El pie (5.0.0). Con la cola trabajando, a la izquierda va una pildora con
       lo que se instala, su barra y «− Abrir cola»; si no, el texto de siempre
       (version y espacio libre). Las dos cosas se miden contra los botones de
       la derecha y se acortan con «…»: antes se montaban encima. */
    {
        const float pieY = y + height - style->AppletFrame.footerHeight / 2.0f;
        const float izq = x + style->AppletFrame.separatorSpacing + style->AppletFrame.footerTextSpacing;
        const float libre = this->inicioBotones(vg, x, width, style, ctx) - 24.0f - izq;
        nvgFontFaceId(vg, ctx->fontStash->regular);

        const auto cortar = [vg](std::string t, float ancho) {
            if (nvgTextBounds(vg, 0, 0, t.c_str(), nullptr, nullptr) <= ancho) return t;
            while (!t.empty()) {
                size_t c = t.size() - 1;
                while (c > 0 && (t[c] & 0xC0) == 0x80) --c;
                t.erase(c);
                if (nvgTextBounds(vg, 0, 0, (t + "…").c_str(), nullptr, nullptr) <= ancho) return t + "…";
            }
            return t;
        };

        if (cola::ocupada()) {
            if (!this->pieActual.empty()) {
                this->pieActual.clear();
                this->setFooterText("");
            }
            const cola::Estado e = cola::estado();
            double frac = e.total > 0 ? e.ahora / e.total : (e.max > 0 ? (double)e.step / e.max : 0);
            frac = std::max(0.0, std::min(1.0, frac));
            nvgFontSize(vg, 18.0f);
            std::string cifras = e.trabajando ? std::to_string((int)(frac * 100)) + " %" : "";
            if (!e.espera.empty()) cifras += "  +" + std::to_string(e.espera.size());
            const std::string abrir = " " + "menus/cola/abrir"_i18n;
            const float fijo = 38.0f + nvgTextBounds(vg, 0, 0, cifras.c_str(), nullptr, nullptr) + 18.0f +
                               nvgTextBounds(vg, 0, 0, abrir.c_str(), nullptr, nullptr) + 20.0f + 10.0f;
            const std::string nombre = cortar(e.trabajando ? e.actual : "menus/cola/esperando_corto"_i18n, std::max(40.0f, libre - fijo));
            const float wNombre = nvgTextBounds(vg, 0, 0, nombre.c_str(), nullptr, nullptr);
            const float h = 36.0f, w = fijo + wNombre, px = izq - 10.0f, py = pieY - h / 2;
            nvgBeginPath(vg);
            nvgRoundedRect(vg, px, py, w, h, h / 2);
            nvgFillColor(vg, this->a(oqb::velo(30)));
            nvgFill(vg);
            // El avance llena la pildora de izquierda a derecha.
            nvgSave(vg);
            nvgScissor(vg, px, py, w * (float)frac, h);
            nvgBeginPath(vg);
            nvgRoundedRect(vg, px, py, w, h, h / 2);
            nvgFillColor(vg, this->a(nvgTransRGBA(oqb::acentoFuerte(), 70)));
            nvgFill(vg);
            nvgRestore(vg);
            // Flecha hacia abajo.
            const float fx = px + 22.0f;
            nvgBeginPath(vg);
            nvgMoveTo(vg, fx - 7, pieY - 2);
            nvgLineTo(vg, fx + 7, pieY - 2);
            nvgLineTo(vg, fx, pieY + 7);
            nvgClosePath(vg);
            nvgFillColor(vg, this->a(oqb::acentoFuerte()));
            nvgFill(vg);
            nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
            float tx = px + 38.0f;
            nvgFillColor(vg, this->a(ctx->theme->textColor));
            nvgBeginPath(vg);
            nvgText(vg, tx, pieY, nombre.c_str(), nullptr);
            tx += wNombre + 10.0f;
            nvgFillColor(vg, this->a(oqb::grisTexto()));
            nvgBeginPath(vg);
            tx = nvgText(vg, tx, pieY, cifras.c_str(), nullptr) + 18.0f;
            nvgFillColor(vg, this->a(ctx->theme->textColor));
            nvgBeginPath(vg);
            nvgText(vg, tx, pieY, abrir.c_str(), nullptr);
        }
        else {
            nvgFontSize(vg, style->AppletFrame.footerTextSize);
            const std::string pie = cortar(this->pieBase, libre);
            if (pie != this->pieActual) {
                this->pieActual = pie;
                this->setFooterText(pie);
            }
        }
    }

    // Termino una instalacion: lo que ya esta al dia deja de figurar pendiente.
    if (const int gen = appUpdates::generacionInstalaciones(); gen != this->genInstalaciones) {
        this->genInstalaciones = gen;
        this->recalcularAvisos();
    }

    /* Nextendo, mientras no se haya abierto: un punto violeta que respira
       lento. Otro color y otro ritmo que el aviso verde de las apps, para que
       se lea como una invitacion y no como algo pendiente. */
    /* Encendido y quieto cuando Nextendo esta funcionando: se ve que esta activo. */
    /* Coral y latiendo si en OpenPak falta algo (reiniciar, reaplicar). */
    if (this->itemNextendo && OpenPakTab::necesita()) {
        static const auto inicioO = std::chrono::steady_clock::now();
        const float t = std::chrono::duration<float>(std::chrono::steady_clock::now() - inicioO).count();
        const float respiro = 0.5f + 0.5f * std::sin(t * 1.8f);
        brls::View* item = this->itemNextendo;
        const float cy = item->getY() + item->getHeight() / 2.0f;
        const float cx = item->getX() + item->getWidth() - style->Sidebar.Item.padding - 16.0f;
        nvgBeginPath(vg);
        nvgCircle(vg, cx, cy, 9.0f + 3.0f * respiro);
        NVGcolor halo = OpenPakTab::colorAviso();
        halo.a = (30 + 40 * respiro) / 255.0f;
        nvgFillColor(vg, this->a(halo));
        nvgFill(vg);
        nvgBeginPath(vg);
        nvgCircle(vg, cx, cy, 5.0f);
        nvgFillColor(vg, this->a(OpenPakTab::colorAviso()));
        nvgFill(vg);
    }
    else if (this->nextendoItem && (!OpenPakTab::seen() || this->nextendoFunciona)) {
        static const auto inicioN = std::chrono::steady_clock::now();
        const float t = std::chrono::duration<float>(std::chrono::steady_clock::now() - inicioN).count();
        const float respiro = this->nextendoFunciona ? 1.0f : 0.5f + 0.5f * std::sin(t * 1.4f);
        brls::View* item = this->nextendoItem;
        const float cy = item->getY() + item->getHeight() / 2.0f;
        const float cx = item->getX() + item->getWidth() - style->Sidebar.Item.padding - 16.0f;
        nvgBeginPath(vg);
        nvgCircle(vg, cx, cy, 9.0f + 3.0f * respiro);
        nvgFillColor(vg, this->a(nvgRGBA(150, 120, 255, (unsigned char)(30 + 40 * respiro))));
        nvgFill(vg);
        nvgBeginPath(vg);
        nvgCircle(vg, cx, cy, 5.0f);
        nvgFillColor(vg, this->a(nvgRGB(160, 132, 255)));
        nvgFill(vg);
    }

    /* Nexus Bacán: violeta y latiendo si hay version nueva o el pack normal la
       quito al actualizarse. */
    if (this->itemNexus && this->nexusAviso) {
        static const auto inicioX = std::chrono::steady_clock::now();
        const float t = std::chrono::duration<float>(std::chrono::steady_clock::now() - inicioX).count();
        const float respiro = 0.5f + 0.5f * std::sin(t * 1.8f);
        brls::View* item = this->itemNexus;
        const float cy = item->getY() + item->getHeight() / 2.0f;
        const float cx = item->getX() + item->getWidth() - style->Sidebar.Item.padding - 16.0f;
        nvgBeginPath(vg);
        nvgCircle(vg, cx, cy, 9.0f + 3.0f * respiro);
        nvgFillColor(vg, this->a(nvgRGBA(192, 168, 238, (unsigned char)(30 + 40 * respiro))));
        nvgFill(vg);
        nvgBeginPath(vg);
        nvgCircle(vg, cx, cy, 5.0f);
        nvgFillColor(vg, this->a(nvgRGB(192, 168, 238)));
        nvgFill(vg);
    }

    /* Juego remoto: celeste. Late hasta que se abre; despues, quieto mientras se
       comparte la consola, para que no quede encendido sin querer. */
    if (this->itemRemoto && (!juegoRemoto::visto() || juegoRemoto::compartiendo())) {
        static const auto inicioR = std::chrono::steady_clock::now();
        const float t = std::chrono::duration<float>(std::chrono::steady_clock::now() - inicioR).count();
        const float respiro = juegoRemoto::compartiendo() ? 1.0f : 0.5f + 0.5f * std::sin(t * 1.4f);
        brls::View* item = this->itemRemoto;
        const float cy = item->getY() + item->getHeight() / 2.0f;
        const float cx = item->getX() + item->getWidth() - style->Sidebar.Item.padding - 16.0f;
        NVGcolor halo = juegoRemoto::color();
        halo.a = (30 + 40 * respiro) / 255.0f;
        nvgBeginPath(vg);
        nvgCircle(vg, cx, cy, 9.0f + 3.0f * respiro);
        nvgFillColor(vg, this->a(halo));
        nvgFill(vg);
        nvgBeginPath(vg);
        nvgCircle(vg, cx, cy, 5.0f);
        nvgFillColor(vg, this->a(juegoRemoto::color()));
        nvgFill(vg);
    }

    /* Bacán Shop: dorado, como las particulas de la app PC. Late mientras no
       se haya abierto, haya una version nueva o trucos nuevos. */
    if (this->bacanItem && (this->bacanNueva || this->bacanTrucos || !BacanShopTab::seen())) {
        static const auto inicioB = std::chrono::steady_clock::now();
        const float t = std::chrono::duration<float>(std::chrono::steady_clock::now() - inicioB).count();
        const float respiro = 0.5f + 0.5f * std::sin(t * 1.8f);
        brls::View* item = this->bacanItem;
        const float cy = item->getY() + item->getHeight() / 2.0f;
        const float cx = item->getX() + item->getWidth() - style->Sidebar.Item.padding - 16.0f;
        nvgBeginPath(vg);
        nvgCircle(vg, cx, cy, 9.0f + 3.0f * respiro);
        nvgFillColor(vg, this->a(nvgRGBA(230, 185, 92, (unsigned char)(30 + 40 * respiro))));
        nvgFill(vg);
        nvgBeginPath(vg);
        nvgCircle(vg, cx, cy, 5.0f);
        nvgFillColor(vg, this->a(nvgRGB(230, 185, 92)));
        nvgFill(vg);
    }

    if (!this->appsItem)
        return;

    /* "Nuevas" a la derecha de Apps, con el mismo halo que pulsa en los packs
       pero en verde. Una palabra corta en todos los idiomas, y si aun asi no
       cabe junto al nombre, solo el punto: nunca se corta. */
    static const auto inicio = std::chrono::steady_clock::now();
    const float fase = std::chrono::duration<float>(std::chrono::steady_clock::now() - inicio).count();
    const float pulso = 0.5f + 0.5f * std::sin(fase * 2.5f);
    const bool oscuro = brls::Application::getThemeVariant() == brls::ThemeVariant::DARK;
    const NVGcolor verde = oscuro ? nvgRGB(52, 213, 131) : nvgRGB(20, 140, 80);

    brls::View* item = this->appsItem;
    const float cy = item->getY() + item->getHeight() / 2.0f;
    const float derecha = item->getX() + item->getWidth() - style->Sidebar.Item.padding - 10.0f;

    nvgFontFaceId(vg, ctx->fontStash->regular);
    nvgFontSize(vg, style->Sidebar.Item.textSize);
    const std::string nombre = "menus/main/apps"_i18n;
    const float finNombre = item->getX() + style->Sidebar.Item.textOffsetX + style->Sidebar.Item.padding + nvgTextBounds(vg, 0, 0, nombre.c_str(), nullptr, nullptr);

    const std::string texto = "menus/apps/pending_short"_i18n;
    nvgFontSize(vg, 15.0f);
    const float anchoTexto = nvgTextBounds(vg, 0, 0, texto.c_str(), nullptr, nullptr);
    const float alto = 26.0f, holgura = 11.0f;
    const float ancho = anchoTexto + holgura * 2.0f;

    if (derecha - ancho > finNombre + 12.0f) {
        nvgBeginPath(vg);
        nvgRoundedRect(vg, derecha - ancho, cy - alto / 2.0f, ancho, alto, alto / 2.0f);
        nvgFillColor(vg, this->a(nvgRGBA(verde.r * 255, verde.g * 255, verde.b * 255, (unsigned char)(38.0f + 54.0f * pulso))));
        nvgFill(vg);
        nvgFillColor(vg, this->a(verde));
        nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
        nvgBeginPath(vg);
        nvgText(vg, derecha - ancho / 2.0f, cy, texto.c_str(), nullptr);
    }
    else {
        nvgBeginPath(vg);
        nvgCircle(vg, derecha - 6.0f, cy, 6.0f + 2.0f * pulso);
        nvgFillColor(vg, this->a(verde));
        nvgFill(vg);
    }
}

/* Donde empiezan los botones del pie (borealis los arma a la derecha con las
   acciones de la vista enfocada y sus padres, igual que aqui). Para que el
   texto de la izquierda no se monte encima. */
float MainFrame::inicioBotones(NVGcontext* vg, int x, unsigned width, brls::Style* style, brls::FrameContext* ctx)
{
    std::set<brls::Key> vistas;
    float total = 0;
    int n = 0;
    nvgFontFaceId(vg, ctx->fontStash->regular);
    nvgFontSize(vg, style->Label.hintFontSize);
    for (brls::View* v = brls::Application::getCurrentFocus(); v; v = v->getParent()) {
        for (const auto& a : v->getActions()) {
            if (a.hidden || vistas.count(a.key)) continue;
            vistas.insert(a.key);
            if (a.hintText.empty()) continue;
            // Los iconos de los botones miden lo mismo: se mide con el de A.
            const std::string t = "\uE0E0  " + a.hintText;
            total += nvgTextBounds(vg, 0, 0, t.c_str(), nullptr, nullptr);
            ++n;
        }
    }
    if (n > 1) total += (n - 1) * style->AppletFrame.footerTextSpacing;
    return x + width - style->AppletFrame.separatorSpacing - style->AppletFrame.footerTextSpacing - total;
}
