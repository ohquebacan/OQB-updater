#pragma once

#include <atomic>
#include <json.hpp>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include "openpak_catalogo.hpp"

/* Compatibilidad de juegos con OpenPak: su catálogo, cruzado aquí mismo con los
   juegos instalados (la lista de juegos no sale de la consola). Se baja como
   mucho una vez al día, al abrir la sección; sin internet vale lo guardado. */
namespace openpakJuegos {

    // Lo que la tarjeta de la sección dice de los juegos de esta consola.
    struct Resumen {
        bool hay = false;  // hay catálogo (recién bajado o guardado)
        int funcionan = 0, beta = 0, cambios = 0;
        std::vector<std::string> caratulas;  // hasta cuatro (JPEG), primero las de los que funcionan
    };

    /* Consulta en segundo plano: el estado del servicio y el resumen. Los datos se
       leen cuando `listo` es true. Al destruirse corta la descarga y espera al hilo. */
    class Consulta
    {
    public:
        Consulta();
        ~Consulta();
        std::atomic<bool> listo{false};
        Resumen resumen;
        std::string servicio;  // "ok", "partial", "down" o "" (no se sabe)
        int enLinea = -1;      // cuántos hay conectados, o -1

    private:
        std::atomic<bool> cancelar{false};
        std::thread hilo;
    };

    /* Los juegos instalados y los demás ids con que OpenPak conoce a cada uno (uno
       por región). `catalogo` recibe el guardado: no baja nada, y queda vacío si no
       se pudo leer ahora. */
    std::set<unsigned long long> instalados(std::vector<openpakCatalogo::Titulo>& catalogo);
    std::string carpetaCaratulas();

    // Sube cada vez que se cierra la página: los cambios ya se vieron.
    int visitas();

    // `pendientes`: ids de los juegos con un parche que falta copiar (Reaplicar).
    void abrir(const nlohmann::ordered_json& nxlinks, const std::vector<unsigned long long>& pendientes);

}  // namespace openpakJuegos
