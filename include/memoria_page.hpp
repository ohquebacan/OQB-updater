#pragma once

#include <borealis.hpp>

#include <cstdint>
#include <string>
#include <vector>

/* Memoria del sistema (5.1.1): cuánto ocupa el área de memoria de los
   servicios (de ahí salen los sysmodules: sys-patch, emuiibo, sys-clk,
   MissionControl, Nexus, Greeny...) y qué ocupa cada uno. Si se llena, el
   siguiente módulo no arranca y la consola puede quedarse en negro al
   encender. Las apps y los juegos usan otra área aparte. */
namespace memoria {

    struct Proceso {
        uint64_t programa = 0;
        std::string nombre;
        uint64_t usado = 0;   // bytes
        bool agregado = false;  // un sysmodule de la SD (no del sistema)
    };

    struct Estado {
        uint64_t total = 0, usado = 0;  // el área del sistema, en bytes
        bool ok = false;
        std::vector<Proceso> procesos;  // de mayor a menor
    };

    Estado leer();
}

class MemoriaPage : public brls::AppletFrame
{
public:
    MemoriaPage();
};
