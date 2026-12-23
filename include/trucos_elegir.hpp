#pragma once

#include <cstdint>
#include <string>

/* Los trucos de un juego para su version, con un interruptor cada uno. Usa el mismo
   archivo que Atmosphère, asi que va a la par con EdiZon y Breeze. */
namespace trucosElegir {
    // Con el juego abierto, Atmosphère pisaria los encendidos al cerrarlo.
    bool abierto(uint64_t tid);
    // false: ese archivo no tiene trucos que se puedan encender.
    bool abrir(uint64_t tid, const std::string& bid, const std::string& nombre);
}  // namespace trucosElegir
