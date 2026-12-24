#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <utility>
#include <vector>

/* El catálogo de juegos de OpenPak (https://openpak.org/api/v1/titles, público y
   sin clave) y qué cambió desde la última visita. Solo datos: sin consola ni
   pantalla, para poder probarlo en el PC. */
namespace openpakCatalogo {

    enum class Nivel { Funciona, Beta, Alfa, SinOnline, Pedido };

    struct Titulo {
        std::string nombre;
        std::vector<std::uint64_t> ids;  // uno por región; el primero es el principal
        std::uint64_t icono = 0;         // el de su imagen en openpak.org/titles/icon/, o 0
        Nivel nivel = Nivel::Pedido;
        std::vector<std::pair<std::string, bool>> funciones;  // en inglés, como las publica OpenPak
        int hechas() const;
    };

    // Lo que se guarda de cada juego para saber si cambió: nivel y funciones listas.
    struct Marca {
        int nivel = 0, hechas = 0;
    };
    using Marcas = std::map<std::uint64_t, Marca>;

    enum class Cambio { Ninguno, Mejoro, Empeoro, Nuevo };

    // Lee la respuesta de OpenPak (solo Switch). false si no es un catálogo.
    bool leerRespuesta(const std::string& json, std::vector<Titulo>& out);

    // La copia de la SD, con lo justo. `fecha`: cuándo se bajó (segundos).
    std::string guardar(const std::vector<Titulo>& titulos, std::int64_t fecha);
    bool leerGuardado(const std::string& json, std::vector<Titulo>& out, std::int64_t& fecha);

    std::string guardarMarcas(const std::vector<Titulo>& titulos);
    bool leerMarcas(const std::string& json, Marcas& out);

    // Sin marcas (la primera vez) no hay cambios: todo sería nuevo.
    Cambio cambioDe(const Titulo& t, const Marcas& antes, Marca* previa = nullptr);

    // El estado del servicio de Switch en status/live.json: "ok", "partial", "down" o "" si no se sabe.
    std::string estadoSwitch(const std::string& json);

    /* Quién está en línea ahora, del mismo archivo. OpenPak publica cantidades por
       juego, no nombres. Solo Switch. */
    struct EnVivo {
        struct Juego {
            std::string nombre;
            std::uint64_t id = 0, icono = 0;
            int jugando = 0;
            bool conOnline = true;
        };
        int enLinea = -1;           // -1: OpenPak no lo está contando
        std::vector<Juego> juegos;  // de más a menos gente
        int jugando() const;
    };
    // false si no es el archivo de estado.
    bool leerEnVivo(const std::string& json, EnVivo& out);
    /* OpenPak cuenta cualquier cosa abierta en una consola conectada: también YouTube
       o un juego de un jugador. Marca los que su catálogo da por sin multijugador. */
    void marcarSinOnline(EnVivo& v, const std::vector<Titulo>& catalogo);
    void quitarSinOnline(EnVivo& v);  // los marcados

}  // namespace openpakCatalogo
