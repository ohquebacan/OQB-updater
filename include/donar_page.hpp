#pragma once

#include <string>

namespace donar {

    // La invitacion a apoyar el proyecto, con el QR del enlace de donacion.
    void abrir(const std::string& url);

    // Cuenta una apertura de la app y, si toca, muestra la invitacion: la 3.a
    // vez y despues como mucho una vez cada 3 dias. `url` vacia = no se muestra
    // (se cuenta igual).
    void showIfDue(const std::string& url);

}  // namespace donar
