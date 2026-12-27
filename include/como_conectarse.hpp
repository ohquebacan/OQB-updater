#pragma once

#include <functional>
#include <string>

/* Cómo conectarse a la sala de Juego remoto: se elige el equipo a la izquierda y
   a la derecha salen sus pasos, el código para bajar la app y la sala. */
namespace comoConectarse {

    struct Sala {
        // Vieja: el módulo instalado todavía no deja entrar a un teléfono sin una computadora.
        enum Estado { SinServicio, Cerrada, Abriendo, SinRed, Abierta, Vieja } estado = SinServicio;
        std::string id, clave;          // solo con la sala abierta
        Estado telefono = SinServicio;  // lo mismo, visto desde un teléfono
    };

    struct Fuente {
        std::function<Sala()> mirar;         // se llama una vez por segundo
        std::function<void()> abrir;         // abre la sala
        std::function<void()> reiniciar;     // el servicio no responde
        std::function<void()> actualizar;    // con el módulo viejo
        std::function<void()> soltar;        // la ventana se cierra
    };

    // invitar: empieza en iPhone y iPad, con el código que entra directo a la sala.
    void mostrar(Fuente fuente, bool invitar = false);

}  // namespace comoConectarse
