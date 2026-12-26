#pragma once

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <set>
#include <string>

#include "contents_keep.hpp"

/* Qué es cada cosa que no trae el pack, para la instalación limpia.

   Antes un port era «una carpeta de 256 MB o más»: los chicos, los .nro sueltos
   y las partidas de los ports iban como restos y se borraban aunque el usuario
   dejara los ports en «Se queda». Ahora manda el catálogo (y la lista de lo que
   esta app instaló). Lo que nadie reconoce se va en «Desde cero»; en «A elegir»
   se muestra aparte y decide el usuario. */
namespace limpiezaPorts {

    enum class Que { Port, App, Desconocida };

    // Rutas en minúsculas y con '/' al principio.
    struct Reconocidos {
        std::set<std::string> ports, apps;  // lo que dice el catálogo
        std::set<std::string> instalados;   // lo que anotó esta app al instalar (ver raizDe)
    };

    inline std::string normal(const std::string& ruta)
    {
        std::string r = ruta.empty() || ruta[0] != '/' ? "/" + ruta : ruta;
        std::transform(r.begin(), r.end(), r.begin(), [](unsigned char c) { return (char)std::tolower(c); });
        while (r.size() > 1 && (r.back() == '/' || r.back() == '\r')) r.pop_back();
        return r;
    }

    inline void sumar(std::set<std::string>& rutas, const std::string& ruta)
    {
        const std::string r = normal(ruta);
        if (r != "/") rutas.insert(r);
    }

    // Un .nro del catálogo puede estar suelto o en su propia carpeta.
    inline void sumarNro(std::set<std::string>& rutas, const std::string& archivo)
    {
        const std::string n = normal(archivo).substr(1);
        if (n.size() <= 4 || n.compare(n.size() - 4, 4, ".nro") != 0) return;
        rutas.insert("/switch/" + n);
        rutas.insert("/switch/" + n.substr(0, n.size() - 4) + "/" + n);
    }

    // Alguna de esas rutas es `baja` o está dentro de ella.
    inline bool hayEn(const std::set<std::string>& rutas, const std::string& baja)
    {
        if (rutas.count(baja)) return true;
        const std::string dentro = baja + "/";
        const auto it = rutas.lower_bound(dentro);
        return it != rutas.end() && it->compare(0, dentro.size(), dentro) == 0;
    }

    /* De un archivo instalado, lo que la limpieza ve como una sola cosa:
       /switch/X, /config/X, /atmosphere/contents/ID o la carpeta de la raíz. Vacío
       si no cuenta: el resto de /atmosphere y /bootloader es del pack. */
    inline std::string raizDe(const std::string& archivo)
    {
        const std::string r = normal(archivo);
        const auto hasta = [&r](int niveles) {
            size_t p = 0;
            while (niveles-- > 0 && p != std::string::npos) p = r.find('/', p + 1);
            return p == std::string::npos ? r : r.substr(0, p);
        };
        if (r.rfind("/atmosphere/contents/", 0) == 0) return hasta(3);
        if (r.rfind("/switch/.", 0) == 0) return "";
        if (r.rfind("/switch/", 0) == 0 || r.rfind("/config/", 0) == 0) return hasta(2);
        const std::string primera = hasta(1);
        if (primera == "/" || primera == "/atmosphere" || primera == "/bootloader" || primera == "/switch" || primera == "/config") return "";
        return primera;
    }

    // Lo que traían otros packs (y versiones viejas de este) y no está en el catálogo.
    inline bool restoConocido(const std::string& baja)
    {
        static const std::set<std::string> switchs = {"appstore", "breeze", "edizon", "tinfoil", "akira", "checkpoint", "reset_parental_controls",
                                                      "aio-switch-updater", "aio-switch-updater-mod", "sys-clk-manager", "ldnmitm_config", "atmosphere-updater",
                                                      "kefir-updater", "nx-ovlloader",
                                                      "customupdater", "homebrew-manager", "homenx", "icongrabber-tactil", "mesa_shader_cache", "nexusmanager",
                                                      "nx-remote-play", "nxdumptool", "openpak", "simplemoddownloader-tactil", "simplemodmanager-tactil", "switchu",
                                                      "usbloader", "xuperswitch-original"};
        static const std::set<std::string> raiz = {"reinx", "sxos", "sept", "next", "argon", "pegascape", "gameicons", "noua_nx"};
        const auto barra = baja.find_last_of('/');
        std::string nombre = baja.substr(barra + 1);
        const std::string padre = baja.substr(0, barra);
        if (padre.empty()) return raiz.count(nombre) > 0;
        if (padre != "/switch") return false;
        if (nombre.size() > 4 && nombre.compare(nombre.size() - 4, 4, ".nro") == 0) nombre.resize(nombre.size() - 4);
        return switchs.count(nombre) > 0;
    }

    // Ports y emuladores que no están en el catálogo.
    inline bool portConocido(const std::string& baja)
    {
        static const std::set<std::string> rutas = {"/switch/2ship-switch", "/switch/carafe", "/switch/dantheman_nx", "/switch/dk64recomp", "/switch/gtav-nx",
                                                    "/switch/idas3-reimagined", "/switch/omega-nx", "/switch/opencmr2-nintendo", "/switch/outrunners",
                                                    "/switch/spacecadetft", "/switch/survivalcrisisz", "/switch/umvc3-ce.nro",
                                                    "/ce",  // los mods de umvc3-ce
                                                    "/retroarch"};
        return rutas.count(baja) > 0;
    }

    inline Que que(const Reconocidos& r, const std::string& baja)
    {
        if (hayEn(r.ports, baja) || portConocido(baja)) return Que::Port;
        if (hayEn(r.apps, baja) || restoConocido(baja)) return Que::App;
        if (r.instalados.count(baja)) return Que::Port;
        return Que::Desconocida;
    }

    /* La carpeta de atmosphere/contents de un acceso directo de port (05...): su
       main.npdm le da la memoria que pide. Con un exefs.nsp suelto es un sysmodule. */
    inline bool esAccesoDePort(const std::string& nombre, bool tieneExefsNsp)
    {
        uint64_t id = 0;
        return contentsKeep::parsearId(nombre, id) && (id >> 56) == 0x05 && contentsKeep::esContenidoDeJuego(nombre, tieneExefsNsp);
    }

}  // namespace limpiezaPorts
