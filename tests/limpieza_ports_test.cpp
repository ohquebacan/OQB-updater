/* La instalación limpia sobre una SD de mentira, con el source/deep_clean.cpp de
   verdad: qué se queda y qué se va. Necesita ser la raíz («/switch»), así que
   corre dentro de un chroot: ver tests/limpieza_ports_test.sh.
     sin argumentos: arma su propia SD y comprueba los dos modos.
     --plan: escribe el plan de los dos modos para la SD que encuentre. */
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>

#include "actividad.hpp"
#include "app_updates.hpp"
#include "constants.hpp"
#include "deep_clean.hpp"
#include "extract.hpp"
#include "fs.hpp"
#include "juego_remoto.hpp"
#include "limpieza_mac.hpp"
#include "limpieza_ports.hpp"
#include "utils.hpp"

using json = nlohmann::ordered_json;
namespace sfs = std::filesystem;
using namespace deep_clean::estricta;

static json versiones = json::object();

// Lo que deep_clean usa del resto de la app.
namespace util { std::string getAppPath() { return "/switch/OQB-updater.nro"; } }
namespace actividad {
    void paso(const std::string&) {}
    void detalle(const std::string&) {}
    std::string texto(const char*, const std::string&) { return ""; }
}
namespace appUpdates { const json& catalogoGuardado() { return versiones; } }
namespace extract { std::string detectWrapperDir(const std::string&) { return ""; } }
namespace juegoRemoto { std::vector<std::string> archivos() { return {}; } }
namespace limpiezaMac { Resultado limpiar() { return {}; } }
namespace fs {
    std::set<std::string> readLineByLine(const std::string& ruta)
    {
        std::set<std::string> out;
        std::ifstream f(ruta);
        for (std::string l; std::getline(f, l);) out.insert(l);
        return out;
    }
    bool removeDir(const std::string& ruta) { return sfs::remove_all(ruta) > 0; }
}

static const char* NOMBRES[] = {"resto", "app", "mods", "tema", "raiz", "port", "desconocida"};

static void archivo(const std::string& ruta, uint64_t bytes = 1000)
{
    sfs::create_directories(sfs::path(ruta).parent_path());
    std::ofstream(ruta).close();
    sfs::resize_file(ruta, bytes);  // sin ocupar disco
}

// Un .nro mínimo con su nombre en el NACP.
static void nro(const std::string& ruta, const std::string& nombre)
{
    std::string d(0x80 + 0x38 + 0x4000, '\0');
    const uint32_t tam = 0x80;
    const uint64_t desde = 0x38, largo = 0x4000;
    d.replace(0x10, 4, "NRO0");
    d.replace(0x18, 4, reinterpret_cast<const char*>(&tam), 4);
    d.replace(0x80, 4, "ASET");
    d.replace(0x80 + 0x18, 8, reinterpret_cast<const char*>(&desde), 8);
    d.replace(0x80 + 0x20, 8, reinterpret_cast<const char*>(&largo), 8);
    d.replace(0x80 + 0x38, nombre.size(), nombre);
    sfs::create_directories(sfs::path(ruta).parent_path());
    std::ofstream(ruta, std::ios::binary) << d;
}

static int fallas = 0;
static void espera(const char* modo, const std::map<std::string, std::string>& plan, const std::string& ruta, const std::string& cat)
{
    const auto it = plan.find(ruta);
    const std::string sale = it == plan.end() ? "protegido" : it->second;
    if (sale != cat) ++fallas;
    std::cout << (sale == cat ? "ok     " : "FALLA  ") << modo << " " << ruta << ": " << sale << (sale == cat ? "" : " (debía ser " + cat + ")") << "\n";
}

static std::map<std::string, std::string> porRuta(const Plan& p)
{
    std::map<std::string, std::string> out;
    uint64_t bytes[N_CATEGORIAS] = {};
    int cuenta[N_CATEGORIAS] = {};
    for (const auto& e : p.elementos) {
        out[e.ruta] = NOMBRES[e.cat];
        bytes[e.cat] += e.bytes;
        cuenta[e.cat] += 1;
    }
    for (int c = 0; c < N_CATEGORIAS; ++c)
        if (bytes[c] != p.bytes[c] || cuenta[c] != p.cuenta[c]) { ++fallas; std::cout << "FALLA  no cuadran las cuentas de " << NOMBRES[c] << "\n"; }
    return out;
}

int main(int argc, char** argv)
{
    if (argc > 1) {
        json nx;
        std::ifstream("/nx-links.json") >> nx;
        std::ifstream("/app-versions.json") >> versiones;
        for (const bool cero : {true, false}) {
            const Plan p = cero ? armarDesdeCero(AMS_FILENAME, nx) : armar(AMS_FILENAME, nx);
            for (const auto& e : p.elementos) std::cout << (cero ? "cero" : "elegir") << "\t" << NOMBRES[e.cat] << "\t" << e.bytes << "\t" << e.ruta << "\n";
        }
        return 0;
    }

    const json nx = {{"apps", {{"Tienda", "https://x/tienda.zip"}, {"Suelta", "https://x/suelta.nro"}, {"Emulador", "https://x/emu.zip"}}},
                     {"apps_ports", {{"Chico", "https://x/chico.zip"}, {"Solo", "https://x/solo.nro"}}},
                     {"apps_emuladores", {{"Emulador", "https://x/emu.zip"}}},
                     {"ports_propios", {{"Partes", {{"partes", {"https://x/p1.zip", "https://x/p2.zip"}}, {"icono", "https://x/i.png"}}}}}};
    versiones = {{"https://x/tienda.zip", {{"nros", {{{"ruta", "/switch/Tienda/Tienda.nro"}}}}}},
                 {"https://x/suelta.nro", {{"nro_version", "1"}}},
                 {"https://x/emu.zip", {{"nros", {{{"ruta", "/switch/emu/emu.nro"}}}}}},
                 {"https://x/chico.zip", {{"marcas", {"/switch/Chico/chico.nro"}}}},
                 {"https://x/solo.nro", {{"nro_version", "1"}}},
                 {"https://x/p2.zip", {{"marcas", {"/datosport/a.bin", "/atmosphere/contents/01F2D6C0A9E40000/romfs/a"}}}}};

    // El pack.
    nro("/zip/switch/JKSV.nro", "JKSV");
    sfs::create_directories("/config/aio-switch-updater/ports_listas");
    std::ofstream(AMS_FILENAME) << "atmosphere/package3\natmosphere/contents/420000000000000B/exefs.nsp\nbootloader/hekate_ipl.ini\nswitch/JKSV.nro\nswitch/.overlays/ovlmenu.ovl\nconfig/tesla/config.ini\nhbmenu.nro\n";
    std::ofstream("/config/aio-switch-updater/ports_listas/0011.txt") << "switch/anotado/a.nro\nswitch/anotado/datos/b\natmosphere/package3\nswitch/Tienda/x\n";
    // La SD.
    for (const char* r : {"/Nintendo/Contents/a", "/emuMMC/emummc.ini", "/backup/a", "/JKSV/partida", "/atmosphere/package3", "/atmosphere/automatic_backups/PRODINFO.bin",
                          "/bootloader/hekate_ipl.ini", "/bootloader/bluetooth/mandos.bin", "/hbmenu.nro", "/switch/prod.keys", "/juego.nsp", "/switch/Bacan-Shop/a",
                          "/switch/chico/chico.nro", "/switch/emu/emu.nro", "/switch/anotado/a.nro", "/switch/omega-xx/saves/main", "/switch/tienda/Tienda.nro",
                          "/switch/breeze/Breeze.nro", "/retroarch/a", "/switch/2ship-switch/a", "/switch/SwitchU/bin/a", "/switch/CustomUpdater.nro", "/noua_nx/a", "/switch/linkalho/backups/a", "/switch/registro.log", "/switch/.oculta/a", "/switch/.overlays/ajena.ovl", "/switch/mitad/datos.json",
                          "/config/chico/ajustes.ini", "/config/omega-xx/ajustes.ini", "/config/tienda/a.ini", "/config/nadie/a.ini", "/config/tesla/config.ini",
                          "/datosport/a.bin", "/misroms/a.bin", "/sxos/a.dat", "/manifest.json", "/mods/a", "/atmosphere/contents/05C1559E07C62000/exefs/main.npdm",
                          "/atmosphere/contents/01F2D6C0A9E40000/romfs/a", "/atmosphere/contents/054e4f4558454000/exefs.nsp", "/atmosphere/contents/0100000000001000/exefs.nsp",
                          "/atmosphere/contents/420000000000000B/exefs.nsp", "/atmosphere/kips/otro.kip"})
        archivo(r);
    archivo("/switch/grande/datos.bin", 300ull << 20);
    archivo("/raizgrande/datos.bin", 300ull << 20);
    sfs::create_directories("/switch/vacia");
    sfs::create_directories("/vacia");
    nro("/switch/JKSV.nro", "JKSV");
    nro("/switch/JKSV-viejo.nro", "JKSV");
    nro("/switch/solo.nro", "Solo");
    nro("/switch/suelta.nro", "Suelta");
    nro("/switch/mitad.nro", "Mitad");
    nro("/switch/raro.nro", "Raro");
    std::ofstream("/config/aio-switch-updater/ports_listas/0022.txt") << "switch/mitad.nro\n";

    const Plan cero = armarDesdeCero(AMS_FILENAME, nx);
    const Plan elegir = armar(AMS_FILENAME, nx);
    const auto c = porRuta(cero), e = porRuta(elegir);
    for (const char* r : {"/Nintendo", "/emuMMC", "/backup", "/JKSV", "/hbmenu.nro", "/switch/prod.keys", "/juego.nsp", "/switch/JKSV.nro", "/switch/Bacan-Shop", "/config/tesla"}) {
        espera("cero", c, r, "protegido");
        espera("elegir", e, r, "protegido");
    }
    for (const char* r : {"/bootloader/bluetooth", "/atmosphere/package3", "/atmosphere/automatic_backups", "/atmosphere/contents/420000000000000B"}) espera("cero", c, r, "protegido");
    // Ports: por el catálogo (también en partes), por el registro, por la otra mitad y por tamaño.
    for (const char* r : {"/switch/chico", "/switch/solo.nro", "/switch/emu", "/switch/anotado", "/switch/mitad.nro", "/switch/mitad", "/switch/grande", "/datosport", "/raizgrande", "/config/chico"}) {
        espera("cero", c, r, "port");
        espera("elegir", e, r, "port");
    }
    for (const char* r : {"/atmosphere/contents/05C1559E07C62000", "/atmosphere/contents/01F2D6C0A9E40000", "/config/aio-switch-updater/ports_listas"}) espera("cero", c, r, "port");
    // Lo que nadie reconoce.
    for (const char* r : {"/switch/linkalho", "/switch/omega-xx", "/switch/raro.nro", "/misroms", "/config/omega-xx"}) {
        espera("cero", c, r, "resto");
        espera("elegir", e, r, "desconocida");
    }
    // Lo que se sabe que no es un port se sigue quitando.
    for (const char* r : {"/switch/SwitchU", "/switch/CustomUpdater.nro", "/noua_nx", "/switch/tienda", "/switch/suelta.nro", "/switch/breeze", "/switch/registro.log", "/switch/.oculta", "/switch/.overlays/ajena.ovl", "/switch/JKSV-viejo.nro",
                          "/switch/vacia", "/vacia", "/config/tienda", "/config/nadie", "/sxos", "/manifest.json", "/mods", "/atmosphere/contents/054e4f4558454000",
                          "/atmosphere/contents/0100000000001000", "/atmosphere/kips"})
        espera("cero", c, r, "resto");
    for (const char* r : {"/switch/tienda", "/switch/suelta.nro", "/switch/breeze", "/switch/registro.log", "/switch/vacia", "/config/tienda"}) espera("elegir", e, r, "app");
    for (const char* r : {"/sxos", "/manifest.json", "/vacia"}) espera("elegir", e, r, "raiz");
    espera("elegir", e, "/mods", "mods");
    espera("elegir", e, "/switch/JKSV-viejo.nro", "resto");
    espera("elegir", e, "/config/nadie", "resto");

    // Por omisión se quedan los ports, y lo no reconocido se va; si el usuario los quita, se van.
    Opciones op;
    ejecutar(cero, op);
    auto hay = [](const char* que, const char* r, bool debe) {
        const bool esta = sfs::exists(r);
        if (esta != debe) ++fallas;
        std::cout << (esta == debe ? "ok     " : "FALLA  ") << que << " " << r << (esta ? " está" : " no está") << "\n";
    };
    for (const char* r : {"/switch/chico/chico.nro", "/retroarch/a", "/switch/2ship-switch/a", "/config/chico", "/atmosphere/contents/05C1559E07C62000/exefs/main.npdm", "/Nintendo/Contents/a", "/bootloader/bluetooth/mandos.bin", "/raizgrande"}) hay("omisión", r, true);
    for (const char* r : {"/switch/omega-xx", "/misroms", "/switch/raro.nro", "/config/omega-xx", "/switch/linkalho", "/switch/tienda", "/manifest.json", "/atmosphere/kips"}) hay("omisión", r, false);
    op.conservar[PORTS] = op.conservar[DESCONOCIDAS] = false;
    ejecutar(armarDesdeCero(AMS_FILENAME, nx), op);
    for (const char* r : {"/switch/chico", "/switch/solo.nro", "/switch/omega-xx", "/datosport", "/raizgrande", "/config/chico", "/atmosphere/contents/05C1559E07C62000", "/config/aio-switch-updater/ports_listas"}) hay("sin ports", r, false);
    for (const char* r : {"/Nintendo/Contents/a", "/emuMMC/emummc.ini", "/JKSV/partida", "/switch/prod.keys", "/switch/JKSV.nro", "/atmosphere/package3", "/juego.nsp"}) hay("sin ports", r, true);

    // Bacán Shop: si la limpieza se lleva su panel, también se va la marca; lo demás de su carpeta se queda.
    const char *PANEL = "/switch/.overlays/bacan-shop.ovl", *MODULO = "/atmosphere/contents/420000000000BAC0/exefs.nsp",
               *MARCA = "/switch/Bacan-Shop/segundo-plano/panel.txt", *COLA = "/switch/Bacan-Shop/segundo-plano/cola/a.txt";
    const auto bacan = [&](const char* que, bool cero, bool conPanel, bool conModulo, bool conservarApps, bool marca) {
        for (const char* r : {PANEL, MODULO}) sfs::remove(r);
        if (conPanel) archivo(PANEL);
        if (conModulo) archivo(MODULO);
        for (const char* r : {MARCA, COLA}) archivo(r);
        Opciones o;
        o.conservar[APPS] = conservarApps;
        ejecutar(cero ? armarDesdeCero(AMS_FILENAME, nx) : armar(AMS_FILENAME, nx), o);
        hay(que, MARCA, marca);
        hay(que, COLA, true);
        if (cero) for (const char* r : {PANEL, MODULO}) hay(que, r, false);
        else hay(que, PANEL, conPanel && conservarApps);
    };
    bacan("bacán, desde cero", true, true, true, true, false);
    bacan("bacán, desde cero otra vez", true, false, false, true, false);
    bacan("bacán, a elegir con apps", false, true, true, true, true);
    bacan("bacán, a elegir sin apps", false, true, true, false, false);
    bacan("bacán, lo había quitado el usuario", false, false, true, true, true);

    std::cout << (fallas ? "FALLAS: " + std::to_string(fallas) : std::string("TODO OK")) << "\n";
    return fallas ? 1 : 0;
}
