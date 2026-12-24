#pragma once

#include <string>

namespace donar {

    // La invitacion a apoyar el proyecto, con el QR del enlace de donacion.
    // `espera`: unos segundos antes de poder cerrarla (no, si la abrio quien usa la app).
    void abrir(const std::string& url, bool espera = true);

    // Cuenta una apertura de la app y, si toca, muestra la invitacion: la 3.a
    // vez y despues como mucho una vez cada 3 dias. `url` vacia = no se muestra
    // (se cuenta igual).
    void showIfDue(const std::string& url);

}  // namespace donar
