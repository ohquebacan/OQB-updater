#pragma once

#include <json.hpp>
#include <string>
#include <vector>

/* OpenPak (openpak.org, AGPL-3.0): red en línea alternativa. Su código va en
   source/openpak, sin cambios salvo lo marcado con OQB_UPDATER. Aquí se usa
   sin lo que su app hace en el arranque (package3-openpak, hekate_ipl.ini,
   loader, Álbum): el package3 con sus parches viene en un Atmosphère del pack.

   El catálogo (clave "openpak" de nx-links.json) puede traer:
     "atmosphere": {"normal": url, "oc": url, "nexus": url, "nexus-oc": url}
     "revisiones": ["d1f69a31", ...]   revisiones de package3 con OpenPak
   Si no las trae, se usan las de esta versión de la app. */
namespace openpakOqb {

    struct Estado
    {
        std::string variante;      // normal, oc, nexus o nexus-oc
        bool atmosphereSd = false;  // el package3 de la SD trae los parches
        bool atmosphereEnUso = false;  // y es el que está corriendo
        bool respaldo = false;      // hay respaldo del Atmosphère de antes
        bool activo = false;        // OpenPak activado en la SD (hosts)
        int emummc = -1;            // 1 emuMMC, 0 sysMMC, -1 no se sabe
        std::string firmware;
        bool firmwareOk = false;
    };

    Estado leer(const nlohmann::ordered_json& nxlinks);

    // Enlace del Atmosphère con OpenPak para la variante, o "" si no hay.
    std::string urlAtmosphere(const nlohmann::ordered_json& nxlinks, const std::string& variante);

    /* Pasos que corren en un WorkerPage (fuera del hilo de la interfaz).
       Dejan el resultado en ultimoError(): vacío si salió bien. */
    void instalarAtmosphere(const std::string& url);  // respalda, descarga y extrae
    void quitarAtmosphere();                          // vuelve al respaldo
    void activar();
    void desactivar();
    const std::string& ultimoError();
    const std::vector<std::string>& ultimasNotas();
}
