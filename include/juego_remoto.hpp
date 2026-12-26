#pragma once

#include <borealis.hpp>
#include <json.hpp>
#include <string>
#include <vector>

/* Juego remoto: NX Remote Play (electrotamp/NX-Remote-Play, GPL-2.0) transmite
   la consola a un celular, una PC, un navegador u otra Switch. Es un sysmodule
   aparte: aquí se baja su paquete oficial, se instala o se quita, y se maneja
   por su servicio «nxremote» (encenderlo, los códigos y quién está conectado).
   Su código no va dentro de esta app.

   La versión va fija, con su SHA-256: el sysmodule arranca con la consola, así
   que solo se instala lo que se revisó. El catálogo (clave "remoteplay" de
   nx-links.json) puede ofrecer otra sin publicar la app de nuevo:
     {"version": "1.0.0-beta.2", "url": "...", "sha256": "...",
      "firmwares": ["23.0.1", "23.5.0"]} */
namespace juegoRemoto {
    // La sección del menú.
    brls::View* crear(const nlohmann::ordered_json& nxlinks);

    // Para el punto del menú: si ya se abrió alguna vez y si está compartiendo ahora.
    bool visto();
    bool compartiendo();
    NVGcolor color();

    /* Al instalar un pack. Sus archivos en la SD, para que la limpieza no se los
       lleve (vacío si no está): quedaba el módulo sin sus parches. */
    bool instalado();
    std::vector<std::string> archivos();
    // Con el pack ya puesto: se queda como estaba o, si no se quiso, se quita.
    void trasPack(bool conservar);
}
