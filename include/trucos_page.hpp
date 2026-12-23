#pragma once

#include <functional>
#include <cstdint>
#include <string>
#include <vector>

// Trucos (desde Bacán Shop): por cada juego instalado, que version tienes y si
// la base de trucos trae trucos para ESA version. Lo que mas confunde es tener
// el juego en una version para la que no hay trucos: aqui se ve de un vistazo
// y se dice que version los tiene.
//
// De donde sale cada dato, sin pedir nada por juego:
// - la version instalada: ns (la misma que usa la descarga de trucos por juego);
// - su build: versions.json de la base (3,6 MB), guardado en la SD y renovado
//   solo cuando sale una base nueva;
// - que builds tienen trucos: los archivos que la base dejo en
//   atmosphere/contents/<juego>/cheats/ al bajarla.
// La lectura de los juegos corre en un hilo que solo llena datos; la pantalla
// se dibuja siempre desde el hilo de la interfaz.
namespace trucos {
    void abrir();

    struct JuegoInstalado {
        uint64_t tid = 0;
        bool conControl = false;      // el sistema dio sus datos: esta instalado
        std::string nombre, visible;  // visible: la version que muestra el menu HOME
        uint32_t version = 0;
        std::vector<uint8_t> icono;   // JPEG
    };
    // Una consulta a ns (lenta): llamar desde un hilo. Sin nombre, queda el Title ID.
    JuegoInstalado leerJuego(uint64_t tid);
    // Para extract::extractCheats: anota en la cascada "Trucos de <juego>" con cada uno.
    std::function<void(const std::string&)> avisoAlCopiar();
    void olvidar(uint64_t tid);
    // "Actualización 9 · v1.3.0"; sin la visible, solo el numero.
    std::string nombreVersion(const std::string& visible, uint32_t numero);
}
