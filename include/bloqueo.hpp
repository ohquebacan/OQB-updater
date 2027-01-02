#pragma once

#include <json.hpp>
#include <string>

/* Apps y ports que el catalogo bloquea: se ven en su lista, pero no se instalan ni
   se actualizan; lo que ya esta en la consola se abre y se elimina igual.

   "bloqueadas": {
       "apps":  {"CardsNX (como app)": "mantenimiento"},
       "ports": {"Otro port": {"es": "...", "en": "...", "pt": "...", "fr": "..."}}
   }

   El motivo es "mantenimiento", "firmware", "problema" o un texto propio (suelto o
   por idioma). Cualquier otra palabra bloquea con un motivo general. */
namespace bloqueo {

    struct Bloqueo {
        std::string etiqueta;  // corta, para la lista y el boton; vacia: no esta bloqueada
        std::string motivo;    // una o dos frases, para la ficha y el aviso
        explicit operator bool() const { return !this->etiqueta.empty(); }
    };

    // seccion: "apps" o "ports". El nombre, tal cual esta en el catalogo.
    Bloqueo de(const nlohmann::ordered_json& nxlinks, const char* seccion, const std::string& nombre);

    // Una app por su enlace.
    Bloqueo deApp(const nlohmann::ordered_json& nxlinks, const std::string& url);

    // La ventana que dice por que no se puede instalar.
    void avisar(const std::string& nombre, const Bloqueo& b);

}  // namespace bloqueo
