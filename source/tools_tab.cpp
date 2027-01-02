#include "tools_tab.hpp"

#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <memory>

#include "accesos_page.hpp"
#include "actualizaciones_page.hpp"
#include "app_update.hpp"
#include "colores_page.hpp"
#include "confirm_page.hpp"
#include "constants.hpp"
#include "fs.hpp"
#include "home_rotos.hpp"
#include "idioma_page.hpp"
#include "led.hpp"
#include "limpiezas.hpp"
#include "memoria_page.hpp"
#include "net_page.hpp"
#include "oqb_theme.hpp"
#include "payload_page.hpp"
#include "progress_event.hpp"
#include "revisar_consola.hpp"
#include "selector_temas.hpp"
#include "utils.hpp"
#include "version_inicio.hpp"
#include "worker_page.hpp"
#include "textos.hpp"

namespace i18n = brls::i18n;
using namespace i18n::literals;

namespace {
    constexpr const char AppVersion[] = APP_VERSION;

    /* El tamano se mide con stat y no con std::filesystem: en esta consola
       std::filesystem no es de fiar con rutas de la SD (copy_file ya nos fallo
       en silencio en otra app). Devuelve -1 si no existe. */
    long long tamanoArchivo(const std::string& ruta)
    {
        struct stat st;
        if (stat(ruta.c_str(), &st) != 0 || !S_ISREG(st.st_mode))
            return -1;
        return (long long)st.st_size;
    }

    // Suma recursiva de una carpeta. -1 si no existe.
    long long tamanoCarpeta(const std::string& ruta)
    {
        DIR* dir = opendir(ruta.c_str());
        if (!dir)
            return -1;

        long long total = 0;
        while (struct dirent* entrada = readdir(dir)) {
            const std::string nombre = entrada->d_name;
            if (nombre == "." || nombre == "..")
                continue;

            std::string hijo = ruta;
            if (!hijo.empty() && hijo.back() != '/')
                hijo += '/';
            hijo += nombre;

            struct stat st;
            if (stat(hijo.c_str(), &st) != 0)
                continue;

            if (S_ISDIR(st.st_mode)) {
                const long long sub = tamanoCarpeta(hijo);
                if (sub > 0) total += sub;
            }
            else {
                total += (long long)st.st_size;
            }
        }
        closedir(dir);
        return total;
    }

    std::string enUnidades(long long bytes)
    {
        if (bytes >= 1024LL * 1024 * 1024)
            return fmt::format("{:.1f} GB", (double)bytes / (1024.0 * 1024.0 * 1024.0));
        if (bytes >= 1024LL * 1024)
            return fmt::format("{:.1f} MB", (double)bytes / (1024.0 * 1024.0));
        if (bytes >= 1024)
            return fmt::format("{:.1f} KB", (double)bytes / 1024.0);
        return fmt::format("{} B", bytes);
    }

    // Lo ultimo del camino, para nombrar en el mensaje sin la ruta entera.
    std::string nombreDe(const std::string& ruta)
    {
        std::string limpia = ruta;
        while (limpia.size() > 1 && limpia.back() == '/')
            limpia.pop_back();

        const size_t barra = limpia.rfind('/');
        return barra == std::string::npos ? limpia : limpia.substr(barra + 1);
    }

    void limpiarDescargas()
    {
        /* Antes borraba a ciegas y siempre decia "Finalizado", hubiera liberado
           11 MB o nada. Ahora se mide antes de borrar y se comprueba que de
           verdad desaparecio, para poder decir que paso. */
        long long liberado = 0;
        std::vector<std::string> borrados;

        // CHEATS_VERSION no: es lo que dice que base de trucos hay en la SD (Trucos
        // pediria bajarla otra vez aunque los trucos sigan ahi).
        for (const char* archivo : {AMS_FILENAME, APP_FILENAME, FIRMWARE_FILENAME,
                                    CHEATS_FILENAME, BOOTLOADER_FILENAME, CUSTOM_FILENAME}) {
            const long long tam = tamanoArchivo(archivo);
            if (tam < 0)
                continue;

            std::error_code ec;
            std::filesystem::remove(archivo, ec);

            // No se confia en lo que devuelve: se comprueba que ya no esta.
            if (tamanoArchivo(archivo) < 0) {
                liberado += tam;
                borrados.push_back(nombreDe(archivo));
            }
        }

        for (const char* carpeta : {AMS_DIRECTORY_PATH, SEPT_DIRECTORY_PATH, FW_DIRECTORY_PATH}) {
            const long long tam = tamanoCarpeta(carpeta);
            if (tam < 0)
                continue;

            fs::removeDir(carpeta);

            if (tamanoCarpeta(carpeta) < 0) {
                liberado += tam;
                borrados.push_back(nombreDe(carpeta) + "/");
            }
        }

        if (borrados.empty()) {
            util::showDialogBoxInfo("menus/tools/clean_up_nothing"_i18n);
            return;
        }

        std::string lista;
        for (const std::string& nombre : borrados) {
            if (!lista.empty())
                lista += ", ";
            lista += nombre;
        }

        util::showDialogBoxInfo(fmt::format("menus/tools/clean_up_done"_i18n,
                                            enUnidades(liberado),
                                            borrados.size(),
                                            lista));
    }

    void quitarAviso()
    {
        const std::vector<versionInicio::Pendiente> lista = versionInicio::buscar();
        if (lista.empty()) {
            util::showDialogBoxInfo("menus/tools/version_inicio_nada"_i18n);
            return;
        }
        brls::StagedAppletFrame* frame = new MarcoEtapas();
        frame->setTitle("menus/tools/version_inicio"_i18n);
        frame->addStage(new ConfirmPage(frame, fmt::format("menus/tools/version_inicio_confirm"_i18n, lista.size(), versionInicio::listado(lista))));
        auto mensaje = std::make_shared<std::string>();
        frame->addStage(new WorkerPage(frame, "menus/tools/version_inicio_trabajando"_i18n, [mensaje, lista]() {
            const int bien = versionInicio::arreglar(lista);
            *mensaje = bien == static_cast<int>(lista.size()) ? fmt::format("menus/tools/version_inicio_listo"_i18n, bien)
                                                               : fmt::format("menus/tools/version_inicio_parcial"_i18n, bien, lista.size());
            ProgressEvent::instance().setStep(ProgressEvent::instance().getMax());
        }));
        frame->addStage(new ConfirmPage_Deferred(frame, mensaje));
        brls::Application::pushView(frame);
    }

    void quitarRotos()
    {
        const std::vector<homeRotos::Entrada> rotos = homeRotos::buscar();
        if (rotos.empty()) {
            util::showDialogBoxInfo("menus/tools/home_rotos_nada"_i18n);
            return;
        }
        brls::StagedAppletFrame* frame = new MarcoEtapas();
        frame->setTitle("menus/tools/home_rotos"_i18n);
        frame->addStage(new ConfirmPage(frame, fmt::format("menus/tools/home_rotos_confirm"_i18n, rotos.size(), homeRotos::listado(rotos))));
        auto mensaje = std::make_shared<std::string>();
        frame->addStage(new WorkerPage(frame, "menus/tools/home_rotos_trabajando"_i18n, [mensaje, rotos]() {
            const int quitados = homeRotos::quitar(rotos);
            *mensaje = quitados == static_cast<int>(rotos.size())
                           ? fmt::format("menus/tools/home_rotos_listo"_i18n, quitados)
                           : fmt::format("menus/tools/home_rotos_parcial"_i18n, quitados, rotos.size());
            ProgressEvent::instance().setStep(ProgressEvent::instance().getMax());
        }));
        frame->addStage(new ConfirmPage_Deferred(frame, mensaje));
        brls::Application::pushView(frame);
    }

    void copiarBatch()
    {
        chdir("/");
        util::showDialogBoxInfo(std::filesystem::exists(COPY_FILES_TXT) ? fs::copyFiles(COPY_FILES_TXT) : "menus/tools/batch_copy_config_not_found"_i18n);
    }
}  // namespace

ToolsTab::ToolsTab(const std::string& tag, bool erista, const nlohmann::ordered_json& hideStatus, const nlohmann::ordered_json& nxlinks) : Vista(262.0f, 0.0f)
{
    const auto visible = [&hideStatus](const char* clave) { return !util::getBoolValue(hideStatus, clave); };
    std::vector<Opcion> sd, juegos, consola, app;

    // Primero, lo que se usa cuando la consola no anda bien.
    sd.push_back({"menus/consola/titulo"_i18n, "menus/consola/sub"_i18n, [nxlinks] { revisarConsola::abrir(nxlinks); }});
    if (visible("cleanup")) {
        sd.push_back({"menus/tools/clean_up"_i18n, "menus/tools/d_clean_up"_i18n, [this] {
                          limpiarDescargas();
                          this->descargados.clear();
                      }, [this] { return this->descargados; }});
        sd.push_back({"menus/tools/clean_mac"_i18n, "menus/tools/d_clean_mac"_i18n, limpiezas::mac});
        sd.push_back({"menus/tools/home_rotos"_i18n, "menus/tools/home_rotos_sub"_i18n, quitarRotos});
    }
    if (visible("move")) sd.push_back({"menus/tools/corto_batch"_i18n, "menus/tools/d_batch"_i18n, copiarBatch});

    if (visible("outdatedtitles")) juegos.push_back({"menus/tools/outdated_titles"_i18n, "menus/tools/d_outdated"_i18n, actualizaciones::abrir});
    if (visible("createforwarder") || visible("manageforwarders")) juegos.push_back({"menus/tools/accesos"_i18n, "menus/tools/accesos_sub"_i18n, accesos::abrir});
    if (visible("limpiaremunand")) juegos.push_back({"menus/tools/limpiar_emunand"_i18n, "menus/tools/limpiar_emunand_sub"_i18n, [erista] { limpiezas::emunand(erista); }});
    if (visible("cuentasoffline")) juegos.push_back({"menus/tools/cuentas_offline"_i18n, "menus/tools/cuentas_offline_sub"_i18n, [erista] { limpiezas::cuentas(erista); }});
    if (visible("versioninicio")) juegos.push_back({"menus/tools/corto_version"_i18n, "menus/tools/version_inicio_sub"_i18n, quitarAviso});

    if (visible("memoria"))
        consola.push_back({"menus/memoria/titulo"_i18n, "menus/memoria/sub"_i18n, memoria::abrir, [this] { return this->memoria; }});
    if (visible("netsettings")) consola.push_back({"menus/tools/corto_net"_i18n, "menus/tools/d_net"_i18n, internet::abrir});
    if (visible("jccolor")) consola.push_back({"menus/tools/corto_jc"_i18n, "menus/tools/d_jc"_i18n, [] { colores::abrir(false); }});
    if (visible("pccolor")) consola.push_back({"menus/tools/corto_pc"_i18n, "menus/tools/d_pc"_i18n, [] { colores::abrir(true); }});
    if (erista && visible("rebootpayload"))
        consola.push_back({"menus/tools/inject_payloads"_i18n, "menus/tools/d_payload"_i18n, [] { brls::PopupFrame::open("menus/tools/inject_payloads"_i18n, new PayloadPage(), "", ""); }});
    // La luz que late al instalar (y destella, parpadea o queda fija segun el caso).
    consola.push_back({"menus/tools/luz_mandos"_i18n, "menus/tools/luz_mandos_sub"_i18n, [] {
                           led::setActivada(!led::activada());
                           if (led::activada()) led::exito();  // para que se vea como es
                       }, nullptr, led::activada});

    /* Siempre visible: al dia, permite volver a descargar, que sirve para recoger
       una version corregida con el mismo numero. */
    const bool nueva = appUpdate::isAvailable(tag);
    const std::string cual = nueva ? tag : std::string(AppVersion);
    app.push_back({nueva ? "menus/tools/corto_app_nueva"_i18n : "menus/tools/corto_app"_i18n, nueva ? "menus/tools/d_app_nueva"_i18n : "menus/tools/d_app"_i18n,
                   [cual, nueva] { appUpdate::pushFlow(cual, nueva); },
                   [cual, nueva] { return nueva ? fmt::format("{} › {}", AppVersion, cual) : cual; }});
    // El negro puro (OLED) se elige dentro de Tema, con X.
    app.push_back({"menus/tools/tema"_i18n, "menus/tools/tema_sub"_i18n, [] { SelectorTemas::abrir([] {}); }, [] { return textos::catalogo(oqb::nombreTema(oqb::temaActual())); }});
    if (visible("language")) app.push_back({"menus/tools/language"_i18n, "menus/tools/d_language"_i18n, idioma::abrir, idioma::actual});

    for (auto& [titulo, opciones] : std::vector<std::pair<std::string, std::vector<Opcion>>>{{"menus/inicio/grupo_sd"_i18n, sd},
                                                                                             {"menus/inicio/grupo_juegos_home"_i18n, juegos},
                                                                                             {"menus/inicio/grupo_consola_red"_i18n, consola},
                                                                                             {"menus/tools/grupo_app"_i18n, app}})
        if (!opciones.empty()) this->grupos.push_back({util::upperCase(titulo), opciones});

    this->accion("menus/inicio/abrir"_i18n, brls::Key::A, [this] { this->abrir(); });
    this->tecla(brls::Key::DUP, [this] { this->subirBajar(-1); });
    this->tecla(brls::Key::DDOWN, [this] { this->subirBajar(1); });
    // A la izquierda del todo se vuelve al menu.
    this->registerAction("", brls::Key::DLEFT, [this] { return this->lado(-1); }, true);
    this->registerAction("", brls::Key::DRIGHT, [this] { this->lado(1); return true; }, true);
}

void ToolsTab::willAppear(bool resetState)
{
    long long total = 0;
    for (const char* archivo : {AMS_FILENAME, APP_FILENAME, FIRMWARE_FILENAME, CHEATS_FILENAME, BOOTLOADER_FILENAME, CUSTOM_FILENAME})
        total += std::max(0LL, tamanoArchivo(archivo));
    this->descargados = total > (1 << 20) ? fmt::format("{:.0f} MB", total / 1048576.0) : "";
    const memoria::Estado e = memoria::leer();
    this->memoria = e.ok && e.total > e.usado ? fmt::format("menus/tools/mb_libres"_i18n, (e.total - e.usado) >> 20) : "";
    Vista::willAppear(resetState);
}

void ToolsTab::abrir()
{
    // Una copia: al abrir otra pantalla esta puede volver a armarse.
    const auto hacer = this->grupos[this->grupo].opciones[this->opcion].hacer;
    hacer();
}

void ToolsTab::subirBajar(int dy)
{
    const int nueva = this->opcion + dy;
    if (nueva >= 0 && nueva < (int)this->grupos[this->grupo].opciones.size()) {
        this->opcion = nueva;
        return;
    }
    const int g = this->grupo + dy * 2;
    if (g < 0 || g >= (int)this->grupos.size()) return;
    this->grupo = g;
    this->opcion = dy > 0 ? 0 : (int)this->grupos[g].opciones.size() - 1;
}

bool ToolsTab::lado(int dx)
{
    const int columna = this->grupo % 2 + dx, g = this->grupo + dx;
    if (columna < 0 || columna > 1 || g >= (int)this->grupos.size()) return false;
    this->grupo = g;
    this->opcion = std::min(this->opcion, (int)this->grupos[g].opciones.size() - 1);
    return true;
}

void ToolsTab::pintar(const vista::Pincel& p)
{
    const int regular = brls::Application::getFontStash()->regular, titulos = std::max(regular, vista::letraTitulos(p.vg));
    const auto rotulo = [&](float x, float cy, const std::string& t, float tam, NVGcolor c) {
        nvgFontFaceId(p.vg, titulos);
        nvgTextLetterSpacing(p.vg, tam > 30.0f ? 1.0f : 0.0f);
        p.izq(x, cy, t, tam, c, 600.0f);
        nvgTextLetterSpacing(p.vg, 0.0f);
        nvgFontFaceId(p.vg, regular);
    };
    rotulo(302.0f, 50.0f, "menus/inicio/titulo_tools"_i18n, 40.0f, p.texto);

    for (int i = 0; i < (int)this->grupos.size(); ++i) {
        const Grupo& g = this->grupos[i];
        const float x = 302.0f + (i % 2) * 462.0f, y = 84.0f + (i / 2) * 246.0f, w = 446.0f, h = 234.0f;
        p.rect(x, y, w, h, 16.0f, this->a(oqb::tarjeta()));
        p.borde(x, y, w, h, 16.0f, vista::Pincel::suave(oqb::velo(40), p.alfa), 1.0f);
        p.rect(x + 20.0f, y + 15.0f, 4.0f, 20.0f, 2.0f, p.acento);
        rotulo(x + 34.0f, y + 25.0f, g.titulo, 20.0f, p.acento);
        // Con una sexta opcion (inyectar payload), un poco mas juntas.
        const float paso = g.opciones.size() > 5 ? 31.0f : 36.0f;
        for (int j = 0; j < (int)g.opciones.size(); ++j) {
            const Opcion& o = g.opciones[j];
            const float m = y + (paso < 36.0f ? 60.0f : 63.0f) + j * paso;
            if (this->isFocused() && i == this->grupo && j == this->opcion) p.foco(x + 8.0f, m - paso / 2, w - 16.0f, paso);
            float ocupa = 0.0f;
            if (o.encendida) {
                p.interruptor(x + w - 22.0f, m, o.encendida());
                ocupa = 60.0f;
            }
            else if (o.valor) {
                const std::string v = o.valor();
                if (!v.empty()) ocupa = p.der(x + w - 22.0f, m, v, 16.0f, p.tenue, 170.0f) + 14.0f;
            }
            p.izq(x + 22.0f, m, o.titulo, 18.0f, p.texto, w - 44.0f - ocupa);
            this->toque(x + 8.0f, m - paso / 2, w - 16.0f, paso, [this, i, j] {
                this->grupo = i;
                this->opcion = j;
                this->abrir();
            });
        }
    }
    if (this->grupos.empty()) return;
    const Opcion& o = this->grupos[this->grupo].opciones[this->opcion];
    std::string desc = o.desc;
    if (!desc.empty() && desc.back() != '.') desc += ".";
    p.rect(302.0f, 580.0f, 908.0f, 52.0f, 14.0f, vista::Pincel::suave(p.acento, 0.07f));
    p.izq(324.0f, 606.0f, desc, 17.0f, p.claro, 864.0f);
    this->ayuda(brls::Key::A, o.encendida ? "menus/vista/cambiar"_i18n : "menus/inicio/abrir"_i18n);
}
