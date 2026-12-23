#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

/* Partidas completas (Bacán Shop): los juegos instalados que tienen una y como
   ponerla con JKSV BACAN. */
namespace partidas {

    struct Juego {
        std::string nombre;
        std::function<std::vector<uint8_t>()> icono;  // el JPEG; vacio si no hay
    };

    // `boton`: que hace A ("Abrir JKSV BACAN" o "Instalar JKSV BACAN").
    void abrir(std::vector<Juego> juegos, const std::string& boton, std::function<void()> accion);

}  // namespace partidas
