#pragma once

#include <string>

#include "constants.hpp"

namespace CurrentCfw {

    CFW getCFW();
    std::string getAmsInfo();
    extern CFW running_cfw;
    // Un servicio registrado ahora (Atmosphère), sin esperar a que aparezca.
    bool hayServicio(const char* nombre);
    // Nexus Bacán corriendo ahora: registra el servicio «ams:usb» mientras funciona.
    bool nexusCorriendo();

}  // namespace CurrentCfw