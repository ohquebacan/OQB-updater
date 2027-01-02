#pragma once

#include <string>

/* Textos que no salen de i18n: los del catálogo (nx-links.json) y los avisos que arma
   el código se escriben en español. Aquí se pasan al idioma de la app con
   romfs:/textos/<idioma>.json; en español, o si falta la traducción, quedan como están.
   Un idioma sin archivo usa el inglés, igual que i18n. */
namespace textos {

    // "es", "en", "pt"…: el idioma de la app, no el de la consola.
    std::string idioma();

    // Un texto completo del catálogo.
    std::string catalogo(const std::string& es);

    // Un aviso armado por partes («probado: x → 127.0.0.1, va a Nextendo»).
    std::string aviso(const std::string& es);

}  // namespace textos
