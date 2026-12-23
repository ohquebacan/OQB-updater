#pragma once

#include <string>

#include "crash_report.hpp"

// Nombre para el cliente del programa que fallo: el de su titulo instalado, el
// de los programas del sistema conocidos, o el modulo donde fallo.
std::string crashProgramName(const crash::Group& g);

namespace errores {
    // Los errores de Atmosphere agrupados por programa, con que puede ser cada uno.
    void abrir();
}  // namespace errores
