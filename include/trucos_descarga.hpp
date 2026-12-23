#pragma once

/* Descargar trucos: la base completa, las mejoras graficas, un juego suelto o
   Cheat Slips. Se abre desde Trucos y al terminar se vuelve ahi. */
namespace brls {
    class View;
}

namespace trucosDescarga {

    void abrir();

    /* Solo la vista, para ponerla en la ventana de Trucos cuando falta la base.
       Al terminar se cierra una sola pantalla: la ventana ya es la de Trucos. */
    brls::View* vistaParaTrucos();

    /* Las mejoras graficas de todos los juegos. En su propio archivo: no toca la
       base de la SD ni reemplaza sus trucos. `volverATrucos`: al terminar cierra
       tambien la pantalla desde la que se abrio. */
    void bajarGraficas(bool volverATrucos);

}  // namespace trucosDescarga
