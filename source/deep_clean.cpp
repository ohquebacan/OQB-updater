#include "deep_clean.hpp"

#include <switch.h>

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <functional>
#include <dirent.h>
#include <filesystem>
#include <chrono>
#include <fstream>
#include <iomanip>
#include <set>
#include <string>
#include <system_error>
#include <vector>

#include <minizip/unzip.h>

#include "constants.hpp"
#include "actividad.hpp"
#include "progress_event.hpp"
#include "app_updates.hpp"
#include "extract.hpp"
#include "fs.hpp"
#include "juego_remoto.hpp"
#include "limpieza_mac.hpp"
#include "limpieza_ports.hpp"
#include "utils.hpp"

namespace {

std::string minusculas(std::string s)
{
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return std::tolower(c); });
    return s;
}

// Prefijo de ruta, no de texto, y sin distinguir mayúsculas (la SD es FAT):
// "/a/0100B0" no es prefijo de "/a/0100B0FF". Igual que en OQB-updater PC.
bool prefijoDeRuta(const std::string& prefijo, const std::string& ruta)
{
    if (prefijo.empty() || prefijo.size() > ruta.size()) return false;
    for (size_t i = 0; i < prefijo.size(); ++i) {
        if (std::tolower((unsigned char)prefijo[i]) != std::tolower((unsigned char)ruta[i])) return false;
    }
    return prefijo.size() == ruta.size() || ruta[prefijo.size()] == '/';
}

// Criterio (el mismo de OQB Updater PC), de lo que más choca a lo que menos:
// - /atmosphere (fuera de contents) es lo que puede romper el arranque: queda
//   igual a lo que trae el pack, salvo lo que escriben Atmosphère y la consola.
// - /config: se conserva la carpeta de cada app que sigue en la SD, que trae el
//   pack o que registra el catálogo. La de una app que ya no está es basura.
// - /switch es del usuario: sus homebrew y ports se quedan aunque no los
//   conozcamos. Solo cae la segunda copia de una app que el pack ya trae (mismo
//   nombre dentro del .nro, otro archivo) y los .nro/.ovl vacíos o dañados. La
//   basura conocida de otros packs se quita con pack_remove.txt.
// - Las carpetas de otros CFW en la raíz (ReiNX, sxos, sept).

// Rutas propias del ecosistema OQB y lo que escriben Atmosphère y la consola
// (automatic_backups guarda el PRODINFO; los informes de error los lee el
// diagnóstico de esta app).
constexpr const char* SIEMPRE[] = {"/config/aio-switch-updater", "/config/sphaira", "/config/MissionControl", "/switch/Bacan-Shop",
                                   "/atmosphere/automatic_backups", "/atmosphere/crash_reports", "/atmosphere/fatal_reports",
                                   "/atmosphere/fatal_errors", "/atmosphere/erpt_reports", "/atmosphere/logs", "/atmosphere/flags",
                                   "/atmosphere/bluetooth_devices.db",
                                   /* Nexus Bacán: dónde está cada juego movido al USB y sus marcas del
                                      HOME. Sin esto, actualizar el pack normal dejaba esos juegos sin
                                      ruta aunque siguieran en el disco. */
                                   "/atmosphere/usb_content", "/atmosphere/usb_badges"};
// Carpetas de otros CFW/packs que a veces quedan en la raíz de la SD.
constexpr const char* RAIZ_AJENA[] = {"ReiNX", "sxos", "sept"};

/* Carpetas: con fsFsDeleteDirectoryRecursively (fs::removeDir), lo mismo que
   la limpieza de rutina y pack_remove.txt. std::filesystem::remove_all en la
   Switch deja archivos sin borrar y el error queda en el error_code sin avisar. */
void borrarCarpeta(const std::string& ruta)
{
    if (!fs::removeDir(ruta))
        deep_clean::logPaso("   no se pudo borrar dir " + ruta);
}

bool esApp(const std::string& baja)
{
    return baja.ends_with(".nro") || baja.ends_with(".ovl");
}

std::string archivoDe(const std::string& ruta)
{
    const auto barra = ruta.find_last_of('/');
    return barra == std::string::npos ? ruta : ruta.substr(barra + 1);
}

// Lector por desplazamiento: sirve igual para un archivo de la SD y para un
// .nro leído del zip a memoria.
using LeerEn = std::function<bool(u64 desde, void* destino, size_t largo)>;

// ¿Es un NRO (también los .ovl)? Lleva "NRO0" en 0x10.
bool esNro(const LeerEn& leer)
{
    char magia[4];
    return leer(0x10, magia, 4) && std::memcmp(magia, "NRO0", 4) == 0;
}

// El nombre de la app dentro del NACP (el primer idioma que lo tenga), en
// minúsculas; vacío si el NRO no trae metadatos.
std::string nombreApp(const LeerEn& leer)
{
    u32 tamNro = 0;
    char aset[0x38];
    if (!leer(0x18, &tamNro, 4) || !leer(tamNro, aset, sizeof(aset)) || std::memcmp(aset, "ASET", 4) != 0) return "";
    u64 inicio = 0, tam = 0;
    std::memcpy(&inicio, aset + 0x18, 8);
    std::memcpy(&tam, aset + 0x20, 8);
    if (tam < 0x3000) return "";
    std::vector<char> nacp(0x3000);
    if (!leer(tamNro + inicio, nacp.data(), nacp.size())) return "";
    for (size_t idioma = 0; idioma < 16; ++idioma) {
        const char* n = nacp.data() + idioma * 0x300;
        std::string nombre(n, strnlen(n, 0x200));
        while (!nombre.empty() && std::isspace((unsigned char)nombre.back())) nombre.pop_back();
        while (!nombre.empty() && std::isspace((unsigned char)nombre.front())) nombre.erase(0, 1);
        if (!nombre.empty()) return minusculas(nombre);
    }
    return "";
}

LeerEn lectorDeMemoria(const std::vector<char>& datos)
{
    return [&datos](u64 desde, void* destino, size_t largo) {
        if (desde + largo > datos.size()) return false;
        std::memcpy(destino, datos.data() + desde, largo);
        return true;
    };
}

LeerEn lectorDeArchivo(FILE* f)
{
    return [f](u64 desde, void* destino, size_t largo) {
        return std::fseek(f, (long)desde, SEEK_SET) == 0 && std::fread(destino, 1, largo, f) == largo;
    };
}

// Lo que trae el zip del pack.
struct DelZip {
    std::set<std::string> rutas;        // todos sus archivos, en minúsculas
    std::set<std::string> archivosApp;  // nombres de archivo de sus .nro/.ovl de /switch
    std::set<std::string> apps;         // nombres de app (NACP) de esos .nro/.ovl
};

DelZip leerZip(const std::string& archivo)
{
    DelZip d;
    const std::string envoltorio = extract::detectWrapperDir(archivo);
    unzFile zip = unzOpen(archivo.c_str());
    if (!zip) return d;
    if (unzGoToFirstFile(zip) == UNZ_OK) {
        do {
            unz_file_info info;
            char nombre[512];
            if (unzGetCurrentFileInfo(zip, &info, nombre, sizeof(nombre), nullptr, 0, nullptr, 0) != UNZ_OK) continue;
            std::string n = nombre;
            if (n.empty() || n.back() == '/' || n.rfind("__MACOSX/", 0) == 0) continue;
            const std::string base = archivoDe(n);
            if (base.rfind("._", 0) == 0 || base == ".DS_Store") continue;
            if (!envoltorio.empty() && n.rfind(envoltorio, 0) == 0) n = n.substr(envoltorio.size());
            if (n.empty()) continue;
            const std::string ruta = minusculas("/" + n);
            d.rutas.insert(ruta);
            // Un .nro pesa unos pocos MB; con tope por si el zip trae algo raro.
            if (ruta.rfind("/switch/", 0) == 0 && esApp(ruta)) {
                d.archivosApp.insert(archivoDe(ruta));
                if (info.uncompressed_size < (64u << 20) && unzOpenCurrentFile(zip) == UNZ_OK) {
                    std::vector<char> datos(info.uncompressed_size);
                    const int leidos = unzReadCurrentFile(zip, datos.data(), datos.size());
                    unzCloseCurrentFile(zip);
                    if (leidos == (int)datos.size()) {
                        const std::string app = nombreApp(lectorDeMemoria(datos));
                        if (!app.empty()) d.apps.insert(app);
                    }
                }
            }
        } while (unzGoToNextFile(zip) == UNZ_OK);
    }
    unzClose(zip);
    return d;
}

// Lo que registra el catálogo (app-versions.json). Solo suma protecciones: si
// no se pudo descargar, la limpieza no borra más por eso. Se usa la copia que
// el arranque ya descargó (pedirla acá era red bloqueante en plena instalación).
struct Conocidos {
    std::set<std::string> rutas;    // rutas completas en minúsculas (nros/marcas)
    std::set<std::string> nombres;  // nombres de .nro/.ovl en minúsculas
};

Conocidos conocidosDelCatalogo()
{
    Conocidos c;
    const nlohmann::ordered_json& versiones = appUpdates::catalogoGuardado();
    if (!versiones.is_object()) return c;
    for (const auto& [url, detalle] : versiones.items()) {
        if (!detalle.is_object()) continue;
        const std::string baja = minusculas(archivoDe(url));
        if (baja.size() > 4 && esApp(baja)) c.nombres.insert(baja);
        auto agregaRuta = [&c](const nlohmann::ordered_json& item, bool conClave) {
            std::string ruta;
            if (conClave) {
                if (item.contains("ruta") && item["ruta"].is_string()) ruta = item["ruta"].get<std::string>();
            } else if (item.is_string()) {
                ruta = item.get<std::string>();
            }
            if (ruta.empty()) return;
            if (ruta[0] != '/') ruta = "/" + ruta;
            ruta = minusculas(ruta);
            if (ruta == "/") return;
            c.nombres.insert(archivoDe(ruta));
            c.rutas.insert(ruta);
        };
        if (detalle.contains("nros") && detalle["nros"].is_array()) {
            for (const auto& n : detalle["nros"]) agregaRuta(n, true);
        }
        if (detalle.contains("marcas") && detalle["marcas"].is_array()) {
            for (const auto& m : detalle["marcas"]) agregaRuta(m, false);
        }
    }
    return c;
}

// Protegida por SIEMPRE o por preserve.txt (en las dos direcciones: lo que está
// dentro de algo conservado, y la carpeta que contiene algo conservado).
bool protegida(const std::string& baja, const std::set<std::string>& conservar)
{
    for (const char* s : SIEMPRE) {
        if (prefijoDeRuta(s, baja)) return true;
    }
    for (const auto& c : conservar) {
        if (prefijoDeRuta(c, baja) || prefijoDeRuta(baja, c)) return true;
    }
    return false;
}

bool conocida(const std::string& baja, const DelZip& zip, const Conocidos& conocidos, const std::set<std::string>& conservar)
{
    return zip.rutas.count(baja) || conocidos.rutas.count(baja) || protegida(baja, conservar);
}

std::vector<std::string> nombresDe(const std::string& carpeta, bool* existe = nullptr)
{
    std::vector<std::string> out;
    DIR* dir = opendir(carpeta.c_str());
    if (existe) *existe = dir != nullptr;
    if (!dir) return out;
    while (dirent* ent = readdir(dir)) {
        const std::string n = ent->d_name;
        if (n != "." && n != "..") out.push_back(n);
    }
    closedir(dir);
    return out;
}

bool esCarpeta(const std::string& ruta)
{
    std::error_code ec;
    return std::filesystem::is_directory(ruta, ec);
}

// Deja /atmosphere igual a lo que trae el pack: borra en el acto lo que no viene
// en el zip, no registra el catálogo ni está protegido. Devuelve true si la
// carpeta (o algo de ella) se conserva.
bool sincronizar(const std::string& carpeta, const DelZip& zip, const Conocidos& conocidos, const std::set<std::string>& conservar)
{
    bool existe = false;
    const auto nombres = nombresDe(carpeta, &existe);
    if (!existe) return true;
    bool conserva = conocida(minusculas(carpeta), zip, conocidos, conservar);
    std::error_code ec;
    for (const auto& nombre : nombres) {
        const std::string ruta = carpeta + "/" + nombre;
        if (nombre.rfind("._", 0) == 0) {
            std::filesystem::remove(ruta, ec);  // basura del Finder/Mac
            continue;
        }
        const std::string baja = minusculas(ruta);
        // /atmosphere/contents ya pasó por la limpieza de rutina (con
        // preserve.txt). AMS_CONTENTS lleva '/' final y esta ruta no: por eso
        // se compara con el texto, no con la constante.
        if (baja == "/atmosphere/contents") {
            conserva = true;
            continue;
        }
        if (esCarpeta(ruta)) {
            if (sincronizar(ruta, zip, conocidos, conservar)) {
                conserva = true;
            } else {
                deep_clean::logPaso("   borro dir " + ruta);
                actividad::detalle(actividad::texto("quitado", ruta));
                borrarCarpeta(ruta);
            }
        } else if (conocida(baja, zip, conocidos, conservar)) {
            conserva = true;
        } else {
            deep_clean::logPaso("   borro " + ruta);
            actividad::detalle(actividad::texto("quitado", ruta));
            std::filesystem::remove(ruta, ec);
        }
    }
    return conserva;
}

// "Sys-Clk_Overlay" -> "sysclkoverlay": para reconocer la carpeta de /config de
// una app aunque se escriba distinto.
std::string clave(const std::string& nombre)
{
    std::string out;
    for (unsigned char c : nombre) {
        if (std::isalnum(c)) out += (char)std::tolower(c);
    }
    return out;
}

std::string sinExtension(const std::string& nombre)
{
    const auto punto = nombre.find_last_of('.');
    return punto == std::string::npos ? nombre : nombre.substr(0, punto);
}

// Iguales, o una empieza por la otra (sys-clk <-> sys-clk-overlay). Con un
// mínimo de 4 letras, para que un nombre corto no reconozca medio /config.
bool clavesCoinciden(const std::string& a, const std::string& b)
{
    return a.size() >= 4 && b.size() >= 4 && (a.rfind(b, 0) == 0 || b.rfind(a, 0) == 0);
}

// Recorre /switch (3 niveles). Borra la segunda copia de una app que el pack ya
// trae (mismo nombre dentro del .nro, otro archivo) y los .nro/.ovl vacíos o que
// no son un NRO. Lo demás es del usuario y se queda; sus nombres (carpetas y
// archivos) se guardan en `claves` para reconocer su carpeta de /config. Un .nro
// con el mismo nombre de archivo que uno del pack no cae: es donde la
// extracción lo va a actualizar.
void barrerSwitch(const std::string& carpeta, int profundidad, const DelZip& zip, const std::set<std::string>& conservar, std::vector<std::string>& claves)
{
    if (profundidad == 0) return;
    std::vector<std::string> nombres;
    for (const auto& n : nombresDe(carpeta)) {
        if (n.rfind("._", 0) != 0) nombres.push_back(n);
    }
    // Una carpeta con otros archivos además de apps es un port con sus datos
    // (o algo del usuario): no se toca nada de ella.
    const bool conDatos = carpeta != "/switch" && carpeta != "/switch/.overlays" &&
        std::any_of(nombres.begin(), nombres.end(), [&carpeta](const std::string& n) {
            return !esApp(minusculas(n)) && !esCarpeta(carpeta + "/" + n);
        });
    std::error_code ec;
    for (const auto& nombre : nombres) {
        const std::string ruta = carpeta + "/" + nombre;
        const std::string baja = minusculas(ruta);
        if (esCarpeta(ruta)) {
            claves.push_back(clave(nombre));
            barrerSwitch(ruta, profundidad - 1, zip, conservar, claves);
            continue;
        }
        if (!esApp(baja)) continue;
        claves.push_back(clave(sinExtension(nombre)));
        if (conDatos || protegida(baja, conservar) || zip.rutas.count(baja) || zip.archivosApp.count(minusculas(nombre))) continue;
        // Esta misma app, desde donde se haya abierto: no se borra a sí misma.
        if (baja == minusculas(util::getAppPath())) continue;
        FILE* f = std::fopen(ruta.c_str(), "rb");
        if (!f) continue;
        const LeerEn leer = lectorDeArchivo(f);
        const char* motivo = nullptr;
        if (!esNro(leer)) {
            motivo = "   borro (vacio o danado) ";
        } else {
            const std::string app = nombreApp(leer);
            if (!app.empty() && zip.apps.count(app)) motivo = "   borro (copia repetida) ";
        }
        std::fclose(f);
        if (motivo) {
            deep_clean::logPaso(motivo + ruta);
            actividad::detalle(actividad::texto("quitado", ruta));
            std::filesystem::remove(ruta, ec);
        }
    }
}

// /config: se conserva entera la carpeta de cada app que sigue en la SD, que
// trae el pack o que registra el catálogo (con los ajustes del usuario). Lo
// demás es de apps que ya no están.
void sincronizarConfig(const DelZip& zip, const Conocidos& conocidos, const std::set<std::string>& conservar, const std::vector<std::string>& claves)
{
    std::error_code ec;
    for (const auto& nombre : nombresDe("/config")) {
        const std::string ruta = "/config/" + nombre;
        if (nombre.rfind("._", 0) == 0) {
            std::filesystem::remove(ruta, ec);
            continue;
        }
        const std::string baja = minusculas(ruta);
        if (conocida(baja, zip, conocidos, conservar)) continue;
        if (esCarpeta(ruta)) {
            const std::string dentro = baja + "/";
            auto empiezaDentro = [&dentro](const std::string& r) { return r.rfind(dentro, 0) == 0; };
            if (std::any_of(zip.rutas.begin(), zip.rutas.end(), empiezaDentro) ||
                std::any_of(conocidos.rutas.begin(), conocidos.rutas.end(), empiezaDentro))
                continue;
            const std::string k = clave(nombre);
            if (std::any_of(claves.begin(), claves.end(), [&k](const std::string& c) { return clavesCoinciden(k, c); })) continue;
            deep_clean::logPaso("   borro dir " + ruta);
            actividad::detalle(actividad::texto("quitado", ruta));
            borrarCarpeta(ruta);
        } else {
            deep_clean::logPaso("   borro " + ruta);
            actividad::detalle(actividad::texto("quitado", ruta));
            std::filesystem::remove(ruta, ec);
        }
    }
}

// Quita las carpetas de /switch que quedaron vacías (o solo con "._" del
// Finder). Devuelve true si queda algo.
bool podarVacias(const std::string& carpeta, int profundidad)
{
    if (profundidad == 0) return true;
    const auto nombres = nombresDe(carpeta);
    bool quedaAlgo = false;
    std::error_code ec;
    for (const auto& nombre : nombres) {
        const std::string ruta = carpeta + "/" + nombre;
        if (nombre.rfind("._", 0) == 0) {
            std::filesystem::remove(ruta, ec);
            continue;
        }
        if (protegida(minusculas(ruta), {})) {
            quedaAlgo = true;
            continue;
        }
        if (esCarpeta(ruta)) {
            if (podarVacias(ruta, profundidad - 1)) {
                quedaAlgo = true;
            } else {
                std::filesystem::remove(ruta, ec);
            }
        } else {
            quedaAlgo = true;
        }
    }
    return quedaAlgo;
}

}  // namespace

void deep_clean::truncarLog()
{
    std::ofstream(std::string(CONFIG_PATH) + "deep_clean.log", std::ios::trunc);
}

void deep_clean::logPaso(const std::string& paso)
{
    // Segundos desde el primer paso de la sesion: asi el log muestra que
    // fase se come el tiempo cuando algo tarda mas de lo debido.
    static const auto inicio = std::chrono::steady_clock::now();
    const float s = std::chrono::duration<float>(std::chrono::steady_clock::now() - inicio).count();
    // Cada corrida de instalacion empieza el registro de cero: si no, la
    // ventana de log mostraria los restos de la corrida anterior.
    const bool nuevaCorrida = paso.rfind("=== inicio", 0) == 0;
    std::ofstream log(std::string(CONFIG_PATH) + "deep_clean.log", nuevaCorrida ? std::ios::trunc : std::ios::app);
    log << "[" << std::fixed << std::setprecision(1) << std::setw(6) << s << "s] " << paso << '\n';
}

void deep_clean::removeForeignPackLeftovers(const std::string& archivePath)
{
    // Registro de pasos en la SD: si algo vuelve a frenar la instalación,
    // este archivo dice exactamente dónde quedó (vive en una carpeta protegida).
    auto paso = [](const std::string& p) { deep_clean::logPaso(p); };

    paso("--- inicio deep_clean");
    actividad::paso(actividad::texto("buscando_restos"));
    std::set<std::string> conservar;
    for (const auto& c : fs::readLineByLine(FILES_IGNORE)) {
        if (!c.empty()) conservar.insert(minusculas(c[0] == '/' ? c : "/" + c));
    }
    for (const auto& a : juegoRemoto::archivos()) conservar.insert(minusculas(a));
    const Conocidos conocidos = conocidosDelCatalogo();
    paso(conocidos.rutas.empty() && conocidos.nombres.empty() ? "catalogo: vacio" : "catalogo: ok");
    const DelZip zip = leerZip(archivePath);
    paso("zip: " + std::to_string(zip.rutas.size()) + " rutas, " + std::to_string(zip.apps.size()) + " apps");
    if (zip.rutas.empty()) {
        // Sin saber qué trae el pack, sincronizar /atmosphere lo vaciaría.
        paso("zip ilegible: no se limpia nada");
        return;
    }
    paso("sincronizando /atmosphere");
    sincronizar("/atmosphere", zip, conocidos, conservar);
    paso("barriendo /switch");
    std::vector<std::string> claves;
    barrerSwitch("/switch", 3, zip, conservar, claves);
    podarVacias("/switch", 3);
    for (const auto& n : zip.archivosApp) claves.push_back(clave(sinExtension(n)));
    for (const auto& n : zip.apps) claves.push_back(clave(n));
    for (const auto& n : conocidos.nombres) claves.push_back(clave(sinExtension(n)));
    paso("sincronizando /config");
    sincronizarConfig(zip, conocidos, conservar, claves);
    std::error_code ec;
    paso("raiz: payloads de otras versiones");
    {
        /* Un hekate de otra version (hekate_ctcaer_6.2.0.bin junto al del pack)
           y el fusee-primary/secondary de antes de Atmosphere 1.0 no los usa
           nada y confunden al elegir que payload lanzar. El de hekate solo si
           el pack trae el suyo; payload.bin, boot.dat y boot.ini no se tocan
           (los usan los chips). */
        const bool packTraeHekate = std::any_of(zip.rutas.begin(), zip.rutas.end(), [](const std::string& r) {
            return r.rfind("/hekate_ctcaer_", 0) == 0 && r.ends_with(".bin") && r.find('/', 1) == std::string::npos;
        });
        for (const auto& nombre : nombresDe("/")) {
            const std::string ruta = "/" + nombre;
            const std::string baja = minusculas(ruta);
            if (esCarpeta(ruta) || zip.rutas.count(baja) || protegida(baja, conservar)) continue;
            const bool hekateViejo = packTraeHekate && baja.rfind("/hekate_ctcaer_", 0) == 0 && baja.ends_with(".bin");
            const bool fuseeViejo = baja == "/fusee-primary.bin" || baja == "/fusee-secondary.bin";
            if (hekateViejo || fuseeViejo) {
                paso("   borro " + ruta);
                actividad::detalle(actividad::texto("quitado", ruta));
                std::filesystem::remove(ruta, ec);
            }
        }
    }
    for (const char* nombre : RAIZ_AJENA) {
        if (esCarpeta(std::string("/") + nombre)) {
            paso(std::string("   borro dir /") + nombre);
            borrarCarpeta(std::string("/") + nombre);
        }
    }
    /* Lo que deja macOS al copiar a la SD ("._" de AppleDouble, .DS_Store,
       .Spotlight-V100...): LayeredFS y algunos homebrew toman los "._" por
       archivos reales. Lo mismo que Herramientas > Limpiar archivos de Mac. */
    paso("basura de Mac");
    const limpiezaMac::Resultado mac = limpiezaMac::limpiar();
    paso("   " + std::to_string(mac.archivos) + " archivos y " + std::to_string(mac.carpetas) + " carpetas de Mac");
    paso("fin");
}

void deep_clean::quitarInisHuerfanos()
{
    /* bootloader/ini se conserva al instalar (ahi van las entradas que agrega
       el usuario), asi que la de otro pack seguia en el menu de hekate aunque
       lo que lanza ya no exista. Una entrada [..] esta rota si tiene rutas
       payload=/fss0= y ninguna existe en la SD. Si todas las del .ini estan
       rotas se borra el archivo; si solo algunas, se quitan esas y el resto
       queda igual (con sus lineas {..} de separador). */
    std::set<std::string> conservar;
    for (const auto& c : fs::readLineByLine(FILES_IGNORE)) {
        if (!c.empty()) conservar.insert(minusculas(c[0] == '/' ? c : "/" + c));
    }
    struct Seccion {
        std::vector<std::string> lineas;  // tal cual, con su \r si lo traian
        int rutas = 0, existen = 0;
        bool esEntrada = false;           // empieza con [..]
        bool rota() const { return esEntrada && rutas > 0 && existen == 0; }
    };
    std::error_code ec;
    for (const auto& nombre : nombresDe("/bootloader/ini")) {
        const std::string ruta = "/bootloader/ini/" + nombre;
        const std::string baja = minusculas(ruta);
        if (!baja.ends_with(".ini") || esCarpeta(ruta) || protegida(baja, conservar)) continue;
        std::vector<Seccion> secciones(1);  // la 0: lo que va antes de la primera entrada
        {
            std::ifstream ini(ruta, std::ios::binary);
            std::string linea;
            while (std::getline(ini, linea)) {
                std::string limpia = linea;
                while (!limpia.empty() && (limpia.back() == '\r' || limpia.back() == ' ')) limpia.pop_back();
                while (!limpia.empty() && limpia.front() == ' ') limpia.erase(0, 1);
                if (!limpia.empty() && limpia.front() == '[') {
                    secciones.emplace_back();
                    secciones.back().esEntrada = true;
                }
                Seccion& sec = secciones.back();
                sec.lineas.push_back(linea);
                const auto igual = limpia.find('=');
                if (igual == std::string::npos) continue;
                std::string clave = minusculas(limpia.substr(0, igual));
                while (!clave.empty() && clave.back() == ' ') clave.pop_back();
                if (clave != "payload" && clave != "fss0") continue;
                std::string valor = limpia.substr(igual + 1);
                while (!valor.empty() && valor.front() == ' ') valor.erase(0, 1);
                if (valor.empty()) continue;
                ++sec.rutas;
                if (std::filesystem::exists(valor[0] == '/' ? valor : "/" + valor, ec)) ++sec.existen;
            }
        }
        int entradas = 0, rotas = 0;
        for (const auto& sec : secciones) {
            if (!sec.esEntrada || sec.rutas == 0) continue;
            ++entradas;
            if (sec.rota()) ++rotas;
        }
        if (rotas == 0) continue;
        if (rotas == entradas) {
            deep_clean::logPaso("   borro (entrada de hekate sin archivos) " + ruta);
            actividad::detalle(actividad::texto("quitado", ruta));
            std::filesystem::remove(ruta, ec);
            continue;
        }
        // Solo algunas rotas: se reescribe sin ellas (tmp + rename).
        const std::string tmp = ruta + ".tmp";
        {
            std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
            for (const auto& sec : secciones) {
                for (size_t k = 0; k < sec.lineas.size(); ++k) {
                    if (sec.rota()) {
                        // De una entrada rota solo quedan sus separadores {..} (no su cabecera).
                        std::string l = sec.lineas[k];
                        while (!l.empty() && l.front() == ' ') l.erase(0, 1);
                        if (k == 0 || l.empty() || l.front() != '{') continue;
                    }
                    out << sec.lineas[k] << '\n';
                }
            }
            if (!out) {
                out.close();
                std::filesystem::remove(tmp, ec);
                continue;
            }
        }
        // En la SD rename no pisa un archivo que existe: el original pasa a .bak
        // y vuelve si algo falla.
        const std::string bak = ruta + ".bak";
        std::filesystem::remove(bak, ec);
        std::filesystem::rename(ruta, bak, ec);
        if (ec) {
            std::filesystem::remove(tmp, ec);
            continue;
        }
        std::filesystem::rename(tmp, ruta, ec);
        if (ec) {
            std::error_code e2;
            std::filesystem::rename(bak, ruta, e2);
            std::filesystem::remove(tmp, e2);
            continue;
        }
        std::filesystem::remove(bak, ec);
        deep_clean::logPaso("   " + ruta + ": quito " + std::to_string(rotas) + " entrada(s) de hekate sin archivos");
        actividad::detalle(actividad::texto("quitado", ruta));
    }
}

// ---------------------------------------------------------------------------
// Instalacion limpia
// ---------------------------------------------------------------------------

namespace {

/* Tamaño de una carpeta con el FS nativo: fsDirRead entrega cientos de entradas
   con su tamaño en una sola llamada. std::filesystem pide un stat por archivo, y
   en una caché con miles (la de letras de SpotiBacán) revisar tardaba minutos. */
uint64_t tamanoNativo(FsFileSystem* fs, const std::string& carpeta, int nivel)
{
    if (nivel > 32) return 0;
    char ruta[FS_MAX_PATH] = {};
    std::snprintf(ruta, sizeof(ruta), "%s", carpeta.c_str());
    FsDir dir;
    if (R_FAILED(fsFsOpenDirectory(fs, ruta, FsDirOpenMode_ReadDirs | FsDirOpenMode_ReadFiles, &dir))) return 0;
    static thread_local std::vector<FsDirectoryEntry> tanda(512);
    std::vector<std::string> sub;
    uint64_t total = 0;
    s64 leidas = 0;
    while (!ProgressEvent::instance().getInterupt() && R_SUCCEEDED(fsDirRead(&dir, &leidas, tanda.size(), tanda.data())) && leidas > 0) {
        for (s64 k = 0; k < leidas; ++k) {
            if (tanda[k].type == FsDirEntryType_Dir)
                sub.push_back(carpeta + "/" + tanda[k].name);
            else
                total += (uint64_t)tanda[k].file_size;
        }
    }
    fsDirClose(&dir);
    for (const auto& c : sub) {
        if (ProgressEvent::instance().getInterupt()) break;  // Cancelar en la ventana de trabajo
        total += tamanoNativo(fs, c, nivel + 1);
    }
    return total;
}

uint64_t tamano(const std::string& ruta)
{
    std::error_code ec;
    if (!std::filesystem::is_directory(ruta, ec)) {
        const auto t = std::filesystem::file_size(ruta, ec);
        return ec ? 0 : t;
    }
    // Las rutas del plan son de la SD ("/switch/..."): sin "sdmc:" van tal cual al FS.
    if (FsFileSystem* fs = fsdevGetDeviceFileSystem("sdmc")) {
        std::string r = ruta.rfind("sdmc:", 0) == 0 ? ruta.substr(5) : ruta;
        while (r.size() > 1 && r.back() == '/') r.pop_back();
        if (!r.empty() && r[0] == '/') return tamanoNativo(fs, r, 0);
    }
    uint64_t total = 0;
    for (auto it = std::filesystem::recursive_directory_iterator(ruta, ec); !ec && it != std::filesystem::recursive_directory_iterator(); it.increment(ec)) {
        std::error_code e2;
        if (it->is_regular_file(e2)) {
            const auto t = it->file_size(e2);
            if (!e2) total += t;
        }
    }
    return total;
}

bool terminaEn(const std::string& s, const char* fin)
{
    const size_t n = std::strlen(fin);
    return s.size() >= n && s.compare(s.size() - n, n, fin) == 0;
}

// Algo del zip esta en esa ruta o debajo de ella (ruta en minusculas).
bool zipTraeAlgoEn(const DelZip& zip, const std::string& baja)
{
    if (zip.rutas.count(baja)) return true;
    const std::string dentro = baja + "/";
    const auto it = zip.rutas.lower_bound(dentro);
    return it != zip.rutas.end() && it->rfind(dentro, 0) == 0;
}

// Todas las URL de una seccion del catalogo, este como este anidada.
void sumarUrls(const nlohmann::ordered_json& nodo, std::set<std::string>& urls)
{
    if (nodo.is_string()) {
        const std::string u = nodo.get<std::string>();
        if (u.rfind("http", 0) == 0) urls.insert(u);
    }
    else if (nodo.is_structured()) {
        for (const auto& hijo : nodo) sumarUrls(hijo, urls);
    }
}

/* Que rutas de la SD son de ports y cuales de apps, segun el catalogo que el
   arranque ya bajo, mas las listas de archivos que esta app anoto al instalar. */
limpiezaPorts::Reconocidos reconocer(const nlohmann::ordered_json& nxlinks)
{
    limpiezaPorts::Reconocidos r;
    std::set<std::string> ports, apps;
    if (nxlinks.is_object()) {
        for (const char* s : {"apps_ports", "ports_propios", "ports_nsp", "ports", "apps_emuladores"}) {
            if (nxlinks.contains(s)) sumarUrls(nxlinks[s], ports);
        }
        if (nxlinks.contains("apps")) sumarUrls(nxlinks["apps"], apps);
    }
    const nlohmann::ordered_json& versiones = appUpdates::catalogoGuardado();
    if (versiones.is_object()) {
        for (const auto& [url, detalle] : versiones.items()) {
            if (!detalle.is_object()) continue;
            auto& rutas = apps.count(url) && !ports.count(url) ? r.apps : r.ports;
            limpiezaPorts::sumarNro(rutas, archivoDe(url));
            if (detalle.contains("nros") && detalle["nros"].is_array()) {
                for (const auto& n : detalle["nros"])
                    if (n.is_object() && n.contains("ruta") && n["ruta"].is_string()) limpiezaPorts::sumar(rutas, n["ruta"].get<std::string>());
            }
            if (detalle.contains("marcas") && detalle["marcas"].is_array()) {
                for (const auto& m : detalle["marcas"])
                    if (m.is_string()) limpiezaPorts::sumar(rutas, m.get<std::string>());
            }
        }
    }
    const std::string listas = std::string(CONFIG_PATH) + "ports_listas";
    for (const auto& nombre : nombresDe(listas)) {
        if (!terminaEn(nombre, ".txt")) continue;
        std::ifstream f(listas + "/" + nombre);
        // Son miles de lineas seguidas de la misma carpeta: solo cuenta el cambio.
        std::string linea, ultima;
        while (std::getline(f, linea)) {
            const std::string raiz = limpiezaPorts::raizDe(linea);
            if (raiz.empty() || raiz == ultima) continue;
            r.instalados.insert(raiz);
            ultima = raiz;
        }
    }
    return r;
}

constexpr uint64_t PORT_GRANDE = 256ull << 20;

// El .nro es otra copia de una app que el pack ya trae.
bool copiaDelPack(const std::string& ruta, const DelZip& zip)
{
    FILE* f = std::fopen(ruta.c_str(), "rb");
    if (!f) return false;
    const std::string app = nombreApp(lectorDeArchivo(f));
    std::fclose(f);
    return !app.empty() && zip.apps.count(app);
}

/* Lo que se sabe recien con el plan completo: la otra mitad de un port
   (mkw-launcher/ y mkw-launcher.nro, umvc3.nro y /umvc3) y las carpetas de
   /config, que siguen a su app. Al final se cuenta todo de nuevo. */
void cerrarPlan(deep_clean::estricta::Plan& plan, bool desdeCero)
{
    using namespace deep_clean::estricta;
    const auto padre = [](const Elemento& e) { return minusculas(e.ruta.substr(0, e.ruta.find_last_of('/'))); };
    const auto claveDe = [](const Elemento& e) {
        const std::string n = archivoDe(e.ruta);
        return clave(esApp(minusculas(n)) ? sinExtension(n) : n);
    };
    std::set<std::string> ports;
    std::vector<std::string> clavesPorts, clavesDesconocidas;
    const auto suelta = [&padre](const Elemento& e) {
        const std::string p = padre(e);
        return p.empty() || p == "/switch";
    };
    for (const auto& e : plan.elementos)
        if (e.cat == PORTS && suelta(e)) ports.insert(claveDe(e));
    for (auto& e : plan.elementos) {
        if (!suelta(e)) continue;
        if (e.cat == DESCONOCIDAS && ports.count(claveDe(e))) e.cat = PORTS;
        if (e.cat == PORTS) clavesPorts.push_back(claveDe(e));
        if (e.cat == DESCONOCIDAS) clavesDesconocidas.push_back(claveDe(e));
    }
    for (auto& e : plan.elementos) {
        if (padre(e) != "/config" || (e.cat != RESTOS && e.cat != DESCONOCIDAS)) continue;
        const std::string k = clave(sinExtension(archivoDe(e.ruta)));
        const auto de = [&k](const std::vector<std::string>& claves) {
            return std::any_of(claves.begin(), claves.end(), [&k](const std::string& c) { return clavesCoinciden(k, c); });
        };
        if (de(clavesPorts)) e.cat = PORTS;
        else if (de(clavesDesconocidas)) e.cat = DESCONOCIDAS;
    }
    // «Desde cero» limpia todo: lo que nadie reconoce se va.
    if (desdeCero) {
        for (auto& e : plan.elementos)
            if (e.cat == DESCONOCIDAS) e.cat = RESTOS;
    }
    for (int c = 0; c < N_CATEGORIAS; ++c) {
        plan.bytes[c] = 0;
        plan.cuenta[c] = 0;
    }
    for (const auto& e : plan.elementos) {
        plan.bytes[e.cat] += e.bytes;
        plan.cuenta[e.cat] += 1;
    }
}

// En la raiz: lo que nunca se toca (en minusculas).
constexpr const char* RAIZ_INTOCABLE[] = {"nintendo", "emummc", "backup", "jksv", "atmosphere", "bootloader", "config", "switch",
                                          // Prelude / Nextendo dejan su estado aqui: borrarlo deja Nextendo a medias.
                                          "rootca.pem", "prelude_trace.txt", "prelude_exit.log"};
// Carpetas de mods en la raiz.
constexpr const char* RAIZ_MODS[] = {"ultimate", "mods", "saltysd"};

}  // namespace

deep_clean::estricta::Plan deep_clean::estricta::armar(const std::string& zipPath, const nlohmann::ordered_json& nxlinks)
{
    Plan plan;
    deep_clean::logPaso("=== inicio plan instalacion limpia");
    std::set<std::string> conservar;
    for (const auto& c : fs::readLineByLine(FILES_IGNORE)) {
        if (!c.empty()) conservar.insert(minusculas(c[0] == '/' ? c : "/" + c));
    }
    const DelZip zip = leerZip(zipPath);
    if (zip.rutas.empty()) {
        deep_clean::logPaso("plan: zip ilegible");
        return plan;
    }
    const limpiezaPorts::Reconocidos reconocidos = reconocer(nxlinks);

    // Nombres de las apps del pack, para reconocer su carpeta de datos.
    std::vector<std::string> clavesPack;
    for (const auto& n : zip.archivosApp) clavesPack.push_back(clave(sinExtension(n)));
    for (const auto& n : zip.apps) clavesPack.push_back(clave(n));
    for (const auto& r : zip.rutas) {
        if (r.rfind("/switch/", 0) == 0) {
            const auto fin = r.find('/', 8);
            if (fin != std::string::npos) clavesPack.push_back(clave(r.substr(8, fin - 8)));
        }
    }
    auto esDelPack = [&clavesPack](const std::string& nombre) {
        const std::string k = clave(nombre);
        return std::any_of(clavesPack.begin(), clavesPack.end(), [&k](const std::string& c) { return clavesCoinciden(k, c); });
    };
    const std::string propia = minusculas(util::getAppPath());

    // Las apps ajenas que entran al plan, con su categoria final:
    // su carpeta de /config sigue a la app.
    std::vector<std::pair<std::string, Categoria>> clavesApps;
    auto agrega = [&plan](const std::string& ruta, Categoria cat) {
        plan.elementos.push_back({ruta, tamano(ruta), cat});
        return cat;
    };
    /* Una cosa de /switch o de la raiz que el pack no trae: port, app o nadie
       sabe. Lo suelto que no es una app y las carpetas vacias van a `resto`. */
    auto agregaAjena = [&](const std::string& ruta, const std::string& baja, Categoria resto) {
        const uint64_t bytes = tamano(ruta);
        const bool carpeta = esCarpeta(ruta);
        Categoria cat = resto;
        switch (limpiezaPorts::que(reconocidos, baja)) {
            case limpiezaPorts::Que::Port: cat = PORTS; break;
            case limpiezaPorts::Que::App: cat = bytes >= PORT_GRANDE ? PORTS : limpiezaPorts::restoConocido(baja) ? resto : APPS; break;
            case limpiezaPorts::Que::Desconocida:
                if (bytes >= PORT_GRANDE) cat = PORTS;
                else if (bytes > 0 && (carpeta || esApp(baja))) cat = DESCONOCIDAS;
                break;
        }
        plan.elementos.push_back({ruta, bytes, cat});
        return cat;
    };
    // Nunca: las llaves de la consola (prod.keys, title.keys) y lo de Nextendo/Prelude.
    auto intocable = [](const std::string& baja) {
        const std::string nombre = archivoDe(baja);
        return terminaEn(nombre, ".keys") || nombre.find("prelude") != std::string::npos || nombre.find("nextendo") != std::string::npos;
    };

    /* Avance, cascada y Cancelar, como en «Desde cero»: un paso por cada cosa de
       las carpetas que se revisan (contarlas es rápido; lo lento es medir). */
    int paso = 0, pasos = 1;
    for (const char* c : {"/switch", "/config", "/themes", "/"}) pasos += (int)nombresDe(c).size();
    pasos += (int)nombresDe(DOWNLOAD_PATH).size();
    ProgressEvent::instance().setTotalSteps(pasos);
    auto tick = [&](const std::string& carpeta, const std::string& nombre) {
        if (ProgressEvent::instance().getInterupt()) return true;
        if (paso + 1 < pasos) ProgressEvent::instance().setStep(++paso);
        std::string c = carpeta;
        if (c.rfind("sdmc:", 0) == 0) c = c.substr(5);
        while (!c.empty() && (c[0] == '/')) c = c.substr(1);
        if (!c.empty() && c.back() != '/') c += '/';
        actividad::detalle(actividad::texto("revisando", c + nombre));
        return false;
    };

    // /switch: lo que no trae el pack.
    for (const auto& nombre : nombresDe("/switch")) {
        if (tick("/switch", nombre)) {
            deep_clean::logPaso("plan: cancelado");
            return Plan{};
        }
        const std::string ruta = "/switch/" + nombre;
        const std::string baja = minusculas(ruta);
        if (nombre.rfind("._", 0) == 0) {
            agrega(ruta, RESTOS);
            continue;
        }
        if (protegida(baja, conservar) || intocable(baja)) continue;
        if (propia == baja || propia.rfind(baja + "/", 0) == 0) continue;
        if (baja == "/switch/.overlays") {
            for (const auto& ovl : nombresDe(ruta)) {
                const std::string r = ruta + "/" + ovl;
                const std::string b = minusculas(r);
                if (esApp(b) && !zip.rutas.count(b) && !protegida(b, conservar) && !intocable(b))
                    clavesApps.emplace_back(clave(sinExtension(ovl)), agrega(r, APPS));
            }
            continue;
        }
        // Otras carpetas ocultas (.packages es la base de datos de HB App Store, que va en el pack).
        if (nombre[0] == '.') continue;
        if (zipTraeAlgoEn(zip, baja)) continue;
        if (esCarpeta(ruta)) {
            // La carpeta de datos de una app del pack (Checkpoint guarda ahi las partidas).
            if (esDelPack(nombre)) continue;
            clavesApps.emplace_back(clave(nombre), agregaAjena(ruta, baja, APPS));
            continue;
        }
        // Un .nro suelto: si es otra copia de una app del pack, es un resto.
        const Categoria catFinal = esApp(baja) && copiaDelPack(ruta, zip) ? agrega(ruta, RESTOS) : agregaAjena(ruta, baja, APPS);
        if (esApp(baja)) clavesApps.emplace_back(clave(sinExtension(nombre)), catFinal);
    }

    // /config: la carpeta de una app ajena sigue a esa app; la de nadie es un resto.
    for (const auto& nombre : nombresDe("/config")) {
        if (tick("/config", nombre)) {
            deep_clean::logPaso("plan: cancelado");
            return Plan{};
        }
        const std::string ruta = "/config/" + nombre;
        const std::string baja = minusculas(ruta);
        if (protegida(baja, conservar) || zipTraeAlgoEn(zip, baja)) continue;
        if (baja == "/config/aio-switch-updater") continue;
        if (esCarpeta(ruta) && esDelPack(nombre)) continue;
        const std::string k = clave(nombre);
        const auto app = std::find_if(clavesApps.begin(), clavesApps.end(), [&k](const auto& c) { return clavesCoinciden(k, c.first); });
        agrega(ruta, app == clavesApps.end() ? RESTOS : app->second);
    }

    // Descargas viejas de esta app (el pack recien bajado se borra al terminar).
    for (const auto& nombre : nombresDe(DOWNLOAD_PATH)) {
        if (tick(DOWNLOAD_PATH, nombre)) {
            deep_clean::logPaso("plan: cancelado");
            return Plan{};
        }
        const std::string ruta = std::string(DOWNLOAD_PATH) + nombre;
        if (terminaEn(minusculas(nombre), ".zip") && ruta != AMS_FILENAME && !esCarpeta(ruta)) agrega(ruta, RESTOS);
    }

    // /themes: los temas que no trae el pack.
    for (const auto& nombre : nombresDe("/themes")) {
        if (tick("/themes", nombre)) {
            deep_clean::logPaso("plan: cancelado");
            return Plan{};
        }
        const std::string ruta = "/themes/" + nombre;
        const std::string baja = minusculas(ruta);
        if (zipTraeAlgoEn(zip, baja) || protegida(baja, conservar)) continue;
        agrega(ruta, nombre.rfind("._", 0) == 0 ? RESTOS : TEMAS);
    }

    // La raiz.
    for (const auto& nombre : nombresDe("/")) {
        if (tick("/", nombre)) {
            deep_clean::logPaso("plan: cancelado");
            return Plan{};
        }
        const std::string ruta = "/" + nombre;
        const std::string baja = minusculas(nombre);
        if (std::any_of(std::begin(RAIZ_INTOCABLE), std::end(RAIZ_INTOCABLE), [&baja](const char* n) { return baja == n; })) continue;
        if (baja == "themes" || zipTraeAlgoEn(zip, "/" + baja) || protegida("/" + baja, conservar) || intocable("/" + baja)) continue;
        // Juegos sueltos: son del usuario, no de un pack.
        if (terminaEn(baja, ".nsp") || terminaEn(baja, ".nsz") || terminaEn(baja, ".xci") || terminaEn(baja, ".xcz")) continue;
        if (std::any_of(std::begin(RAIZ_MODS), std::end(RAIZ_MODS), [&baja](const char* n) { return baja == n; })) {
            agrega(ruta, MODS);
            continue;
        }
        if (baja[0] == '.') {  // .Spotlight-V100, .fseventsd, .mesa...
            agrega(ruta, RESTOS);
            continue;
        }
        agregaAjena(ruta, "/" + baja, RAIZ);
    }

    cerrarPlan(plan, false);
    ProgressEvent::instance().setStep(pasos);
    std::sort(plan.elementos.begin(), plan.elementos.end(), [](const Elemento& a, const Elemento& b) {
        return a.cat != b.cat ? a.cat < b.cat : a.bytes > b.bytes;
    });
    s64 total = 0, libre = 0;
    if (R_SUCCEEDED(nsGetTotalSpaceSize(NcmStorageId_SdCard, &total)) && R_SUCCEEDED(nsGetFreeSpaceSize(NcmStorageId_SdCard, &libre)) && total > libre)
        plan.usado = (uint64_t)(total - libre);
    plan.valido = true;
    deep_clean::logPaso("plan: " + std::to_string(plan.elementos.size()) + " elementos");
    return plan;
}

namespace {
// «Desde cero»: lo único que se queda (rutas completas, en minúsculas).
constexpr const char* DESDE_CERO_QUEDA[] = {
    "/nintendo", "/emummc", "/backup", "/jksv", "/emuiibo",
    "/switch/checkpoint/saves", "/switch/bacan-shop",
    "/atmosphere/automatic_backups", "/atmosphere/usb_content", "/atmosphere/usb_badges", "/atmosphere/bluetooth_devices.db",
    "/config/nexusmanager", "/config/missioncontrol",
    // Los mandos emparejados en hekate y el firmware de la radio.
    "/bootloader/bluetooth"};
// De los ajustes de esta app, lo que deja de ser cierto al borrar todo lo demás.
constexpr const char* DESDE_CERO_REGISTROS[] = {"nexus_bacan.json", "nexus_bacan_prueba.json", "nexus-prueba.zip", "nexus_respaldo"};
// El registro de ports instalados sigue a los ports: se borra solo si se borran ellos.
constexpr const char* DESDE_CERO_REGISTRO_PORTS[] = {"ports_listas", "ports_pendientes.json", "ports_a_medias"};
}  // namespace

deep_clean::estricta::Plan deep_clean::estricta::armarDesdeCero(const std::string& zipPath, const nlohmann::ordered_json& nxlinks)
{
    Plan plan;
    deep_clean::logPaso("=== inicio plan instalacion desde cero");
    std::set<std::string> conservar;
    for (const auto& c : fs::readLineByLine(FILES_IGNORE)) {
        if (!c.empty()) conservar.insert(minusculas(c[0] == '/' ? c : "/" + c));
    }
    // El zip tiene que leerse: si no, no se sabe si después se puede instalar.
    const DelZip zip = leerZip(zipPath);
    if (zip.rutas.empty()) {
        deep_clean::logPaso("plan: zip ilegible");
        return plan;
    }
    const limpiezaPorts::Reconocidos reconocidos = reconocer(nxlinks);
    const std::string propia = minusculas(util::getAppPath());
    const std::string ajustes = minusculas(std::string(CONFIG_PATH));  // termina en '/'
    const std::string ajustesDir = ajustes.substr(0, ajustes.size() - 1);

    std::vector<std::string> queda(std::begin(DESDE_CERO_QUEDA), std::end(DESDE_CERO_QUEDA));
    for (const auto& c : conservar) queda.push_back(c);
    queda.push_back(propia);

    auto seQueda = [&](const std::string& baja, bool enRaiz) {
        // Lo que el pack trae se sobrescribe al instalar: no se borra antes, así una
        // instalación cortada no deja la consola sin package3 ni hekate.
        if (zip.rutas.count(baja)) return true;
        if (std::any_of(queda.begin(), queda.end(), [&baja](const std::string& q) { return prefijoDeRuta(q, baja); })) return true;
        const std::string nombre = archivoDe(baja);
        if (terminaEn(nombre, ".keys") || nombre.find("prelude") != std::string::npos || nombre.find("nextendo") != std::string::npos) return true;
        if (enRaiz && (nombre == "rootca.pem" || terminaEn(nombre, ".nsp") || terminaEn(nombre, ".nsz") || terminaEn(nombre, ".xci") ||
                       terminaEn(nombre, ".xcz")))
            return true;
        // Los ajustes de esta app se quedan, menos los registros que dejan de ser ciertos.
        if (baja.rfind(ajustes, 0) == 0) {
            const std::string resto = baja.substr(ajustes.size());
            const std::string primero = resto.substr(0, resto.find('/'));
            // Descargas viejas (firmware.zip, app.zip...): solo el pack que se va a instalar.
            if (primero == resto && terminaEn(primero, ".zip") && baja != minusculas(std::string(AMS_FILENAME))) return false;
            auto en = [&primero](const char* const* a, size_t n) { return std::any_of(a, a + n, [&primero](const char* r) { return primero == r; }); };
            return !en(DESDE_CERO_REGISTROS, std::size(DESDE_CERO_REGISTROS)) && !en(DESDE_CERO_REGISTRO_PORTS, std::size(DESDE_CERO_REGISTRO_PORTS));
        }
        return false;
    };
    // Hay que entrar a la carpeta si adentro hay algo que se queda.
    auto hayQueEntrar = [&](const std::string& baja) {
        if (baja == "/switch" || baja == "/config" || baja == ajustesDir || zipTraeAlgoEn(zip, baja)) return true;
        return std::any_of(queda.begin(), queda.end(), [&baja](const std::string& q) { return q.size() > baja.size() && prefijoDeRuta(baja, q); });
    };
    // Los ports van aparte, para poder conservarlos.
    auto agrega = [&](const std::string& ruta) {
        Elemento e;
        e.ruta = ruta;
        e.bytes = tamano(ruta);
        const std::string baja = minusculas(ruta);
        const std::string padre = baja.substr(0, baja.rfind('/')), nombre = archivoDe(baja);
        const bool carpeta = esCarpeta(ruta);
        bool registro = false;
        if (baja.rfind(ajustes, 0) == 0) {
            const std::string dentro = baja.substr(ajustes.size());
            registro = std::any_of(std::begin(DESDE_CERO_REGISTRO_PORTS), std::end(DESDE_CERO_REGISTRO_PORTS),
                                   [&dentro](const char* r) { return dentro == r; });
        }
        const limpiezaPorts::Que que = limpiezaPorts::que(reconocidos, baja);
        const bool port = que == limpiezaPorts::Que::Port;
        std::error_code ec;
        if (registro)
            e.cat = PORTS;
        else if (padre == "/atmosphere/contents") {
            if (port || (que == limpiezaPorts::Que::Desconocida && carpeta && limpiezaPorts::esAccesoDePort(nombre, std::filesystem::exists(ruta + "/exefs.nsp", ec))))
                e.cat = PORTS;
        }
        else if (padre == "/config") {
            if (port) e.cat = PORTS;  // las demás siguen a su app: cerrarPlan
        }
        else if (padre.empty() || padre == "/switch") {
            const bool mods = padre.empty() && std::any_of(std::begin(RAIZ_MODS), std::end(RAIZ_MODS), [&nombre](const char* n) { return nombre == n; });
            if (port || (carpeta && e.bytes >= PORT_GRANDE && nombre[0] != '.'))
                e.cat = PORTS;
            else if (que == limpiezaPorts::Que::Desconocida && nombre[0] != '.' && !mods && e.bytes > 0 && (carpeta || (esApp(baja) && !copiaDelPack(ruta, zip))))
                e.cat = DESCONOCIDAS;
        }
        plan.elementos.push_back(std::move(e));
    };
    /* Avance: un paso por cada cosa de la raíz y de las carpetas de la raíz en
       las que se entra (/switch con todos sus ports). Se cuentan antes de
       empezar, que listar es rápido; lo lento es medir. Así la barra no se
       queda parada en /switch ni retrocede. */
    int paso = 0, pasos = 1;
    for (const auto& nombre : nombresDe("/")) {
        const std::string ruta = "/" + nombre;
        const std::string baja = minusculas(ruta);
        pasos += 1;
        if (!seQueda(baja, true) && esCarpeta(ruta) && hayQueEntrar(baja)) pasos += (int)nombresDe(ruta).size();
    }
    ProgressEvent::instance().setTotalSteps(pasos);
    std::function<void(const std::string&, int)> recorrer = [&](const std::string& carpeta, int nivel) {
        const auto nombres = nombresDe(carpeta);
        for (const auto& nombre : nombres) {
            if (ProgressEvent::instance().getInterupt()) return;
            if (nivel <= 1) {
                if (paso + 1 < pasos) ProgressEvent::instance().setStep(++paso);
                // En la cascada, como al instalar: qué se está revisando.
                actividad::detalle(actividad::texto("revisando", (carpeta == "/" ? "" : carpeta.substr(1) + "/") + nombre));
            }
            const std::string ruta = (carpeta == "/" ? "" : carpeta) + "/" + nombre;
            const std::string baja = minusculas(ruta);
            if (seQueda(baja, carpeta == "/")) continue;
            if (esCarpeta(ruta) && nivel < 12 && hayQueEntrar(baja)) {
                recorrer(ruta, nivel + 1);
                continue;
            }
            agrega(ruta);
        }
    };
    recorrer("/", 0);
    if (ProgressEvent::instance().getInterupt()) {
        deep_clean::logPaso("plan desde cero: cancelado");
        return Plan{};  // no válido: no se borra nada
    }
    cerrarPlan(plan, true);
    ProgressEvent::instance().setStep(pasos);

    std::sort(plan.elementos.begin(), plan.elementos.end(), [](const Elemento& a, const Elemento& b) { return a.bytes > b.bytes; });
    s64 total = 0, libre = 0;
    if (R_SUCCEEDED(nsGetTotalSpaceSize(NcmStorageId_SdCard, &total)) && R_SUCCEEDED(nsGetFreeSpaceSize(NcmStorageId_SdCard, &libre)) && total > libre)
        plan.usado = (uint64_t)(total - libre);
    plan.valido = true;
    deep_clean::logPaso("plan desde cero: " + std::to_string(plan.elementos.size()) + " elementos");
    return plan;
}

uint64_t deep_clean::estricta::aBorrar(const Plan& plan, const Opciones& op)
{
    uint64_t total = 0;
    for (int c = 0; c < N_CATEGORIAS; ++c) {
        if (c == RESTOS || !op.conservar[c]) total += plan.bytes[c];
    }
    return total;
}

namespace {
/* Bacán Shop se queda con sus descargas, pero su panel de Ultrahand y su módulo
   se van con la limpieza. En su carpeta queda anotado que el panel ya se puso, y
   con eso creía que lo había quitado el usuario y no lo reponía. */
void olvidarPanelBacanShop(bool quitado)
{
    std::error_code ec;
    if (std::filesystem::exists("/switch/.overlays/bacan-shop.ovl", ec)) return;
    // Si lo quitó el usuario y no esta limpieza, se respeta.
    if (!quitado && std::filesystem::exists("/atmosphere/contents/420000000000BAC0/exefs.nsp", ec)) return;
    if (std::filesystem::remove("/switch/Bacan-Shop/segundo-plano/panel.txt", ec))
        deep_clean::logPaso("Bacán Shop: al abrirla vuelve a poner su panel de Ultrahand");
}
}  // namespace

int deep_clean::estricta::ejecutar(const Plan& plan, const Opciones& op)
{
    static const char* NOMBRES[] = {"resto", "app", "mods", "tema", "raiz", "port", "desconocida"};
    std::ofstream log(std::string(CONFIG_PATH) + "limpieza.log", std::ios::trunc);
    log << "Instalacion limpia: lo que se quito antes de instalar el pack\n";
    int quitadas = 0;
    std::error_code ec;
    const bool teniaPanel = std::filesystem::exists("/switch/.overlays/bacan-shop.ovl", ec);
    for (const auto& e : plan.elementos) {
        if (e.cat != RESTOS && op.conservar[e.cat]) continue;
        log << "[" << NOMBRES[e.cat] << "] " << e.ruta << " (" << e.bytes << " B)\n";
        log.flush();
        actividad::detalle(actividad::texto("quitado", e.ruta));
        if (esCarpeta(e.ruta))
            borrarCarpeta(e.ruta);
        else
            std::filesystem::remove(e.ruta, ec);
        ++quitadas;
    }
    olvidarPanelBacanShop(teniaPanel);
    deep_clean::logPaso("instalacion limpia: " + std::to_string(quitadas) + " quitadas");
    return quitadas;
}

void deep_clean::sincronizarBootloader(const std::string& archivePath, const std::set<std::string>& conservar)
{
    // Con una carpeta envoltorio el pack no se extrae a /bootloader: no se toca.
    if (!extract::detectWrapperDir(archivePath).empty()) return;
    const DelZip zip = leerZip(archivePath);
    // Sin rutas de bootloader/ en el zip no se borra nada (zip raro o ilegible).
    bool traeBoot = false;
    for (const auto& r : zip.rutas) traeBoot = traeBoot || r.rfind("/bootloader/", 0) == 0;
    if (!traeBoot) return;
    std::set<std::string> guardar;
    for (std::string c : conservar) {
        // preserve.txt puede traer la barra final o dobles: sin normalizar, la
        // carpeta que el usuario quiere salvar no coincidia y se borraba.
        std::string n;
        for (char ch : c) {
            if (ch == '\\') ch = '/';
            if (ch == '/' && !n.empty() && n.back() == '/') continue;
            n.push_back(ch);
        }
        while (n.size() > 1 && n.back() == '/') n.pop_back();
        if (!n.empty()) guardar.insert(minusculas(n));
    }
    auto protegida = [&guardar](const std::string& ruta) {
        for (const auto& g : guardar)
            if (ruta == g || ruta.rfind(g + "/", 0) == 0) return true;
        return false;
    };
    std::error_code ec;
    std::vector<std::string> sobran;
    for (auto it = std::filesystem::recursive_directory_iterator("/bootloader", ec); !ec && it != std::filesystem::recursive_directory_iterator(); it.increment(ec)) {
        const std::string ruta = it->path().string();
        const std::string min = minusculas(ruta);
        if (protegida(min)) {
            if (it->is_directory(ec)) it.disable_recursion_pending();
            continue;
        }
        if (it->is_directory(ec)) continue;
        if (!zip.rutas.count(min)) sobran.push_back(ruta);
    }
    for (const auto& r : sobran) {
        std::filesystem::remove(r, ec);
        deep_clean::logPaso("bootloader: quitado " + r);
    }
}
