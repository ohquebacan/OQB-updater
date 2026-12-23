#pragma once

/* Las limpiezas de Herramientas: cada una explica que hace, pide confirmar,
   trabaja y dice como quedo. */
namespace limpiezas {
    void mac();                  // lo que macOS deja en la SD
    void emunand(bool erista);   // los juegos (y, si se elige, las partidas) de la emuNAND
    void cuentas(bool erista);   // vincular las cuentas sin conexion
}  // namespace limpiezas
