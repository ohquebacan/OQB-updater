#pragma once

#include <set>
#include <string>
#include <utility>
#include <vector>

/* Los archivos de trucos tal como los lee Atmosphère (dmnt.cheat):
   - <Build ID>.txt: los trucos. Admite 127 con codigo, 256 palabras cada uno y
     menos de 64 KB; si algo se pasa o esta mal escrito, rechaza el archivo entero.
   - toggles.txt: cuales estan encendidos. Lo lee al abrir el juego y lo guarda
     al cerrarlo con lo que se haya cambiado en EdiZon o Breeze. */
namespace trucosArchivo {
    constexpr size_t MAXIMO = 127;

    struct Truco {
        std::string nombre;   // sin corchetes, como lo guarda Atmosphère (hasta 63 bytes)
        std::string bloque;   // su nombre y su codigo, sin las lineas que no son codigo
        bool roto = false;    // el codigo esta mal escrito: Atmosphère rechazaria el archivo entero
        size_t palabras = 0;  // de codigo; 0: es solo un titulo
        bool maestro = false; // {codigo maestro}: siempre encendido
        bool grafico = false; // de imagen o FPS, no del juego
    };
    std::vector<Truco> leer(const std::string& texto);
    // Los que se pueden encender: con codigo, no maestros y sin nombres repetidos.
    std::vector<Truco> elegibles(const std::string& texto);

    // El texto con todos los trucos: el original guardado, si el archivo se recorto.
    std::string completo(const std::string& ruta);
    size_t cuantos(const std::string& texto);  // los que ocupan lugar, repetidos incluidos
    bool excede(const std::string& texto);     // asi como esta, Atmosphère no lo carga
    /* Si Atmosphère no cargaria el archivo, quita lo que esta mal escrito, deja los encendidos y los del juego, completa
       con los demas hasta el tope y guarda el original aparte. false: no se pudo. */
    bool ajustar(const std::string& ruta, const std::set<std::string>& encendidos);

    using Interruptores = std::vector<std::pair<std::string, bool>>;
    // carpeta: .../<Title ID>/cheats/
    Interruptores interruptores(const std::string& carpeta);
    bool guardarInterruptores(const std::string& carpeta, const Interruptores& v);
    std::set<std::string> encendidos(const std::string& carpeta);
}  // namespace trucosArchivo
