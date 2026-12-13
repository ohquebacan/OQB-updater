#pragma once

#include <cstdint>
#include <string>

/* Estado del pack instalado: avisa solo cuando lo que la app misma instaló no
   quedó en uso. Nunca mira lo que el usuario cambia a propósito (temas, mods,
   sysmodules, ajustes) ni dice nada si en la consola no hay un pack nuestro.

   Dos casos:
   - Sin terminar: hay .aio pendientes (package3, stratosphere.romfs,
     payload.bin). Solo los crea la instalación y los renombra el payload del
     reinicio final; si siguen ahí, ese reinicio no llegó.
   - Sin reiniciar: el package3 de la SD es el que se instaló (misma revisión
     anotada al instalar) pero el Atmosphère que corre es otro. Si el package3
     de la SD ya no es el instalado, alguien lo cambió y no se avisa. */
namespace estadoPack {

    enum class Estado { Bien, SinTerminar, SinReiniciar };

    // Revisión de git del package3 en la cabecera PK31 (0 si no se puede leer).
    uint32_t revisionPackage3(const std::string& ruta);

    // Lo que hay que avisar al abrir la app.
    Estado revisar();

    // Tras instalar un pack: anota la revisión del package3 que quedó (el .aio
    // si está pendiente).
    void anotarInstalado();

    // Muestra el aviso si hace falta. Devuelve true si mostró algo.
    bool avisarSiHaceFalta();

}  // namespace estadoPack
