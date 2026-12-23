#pragma once

#include <borealis.hpp>
#include <string>
#include <utility>
#include <vector>

/* Textos con partes en otro color: <asi>. Marca, por ejemplo, las dos versiones
   que no coinciden (la del juego y la de los trucos). El tamaño y la letra van
   puestos antes de llamar. */
namespace marcado {

    using Trozos = std::vector<std::pair<std::string, bool>>;  // texto y si va marcado

    // Corta el texto con «…» si no entra en el ancho.
    std::string cortar(NVGcontext* vg, const std::string& texto, float ancho);
    std::string sinMarcas(std::string t);
    // Dibuja los trozos desde x y devuelve lo que ocupan.
    float dibujarTrozos(NVGcontext* vg, float x, float cy, const Trozos& trozos, NVGcolor color, NVGcolor marca);
    // Parte un parrafo en renglones, por palabras.
    std::vector<Trozos> renglones(NVGcontext* vg, const std::string& texto, float ancho);
    // Una linea. Si no entra, se corta y va sin marcas.
    void lineaMarcada(NVGcontext* vg, float x, float cy, const std::string& texto, float ancho, NVGcolor color, NVGcolor marca, bool centrada = false);
    // Una linea con su tamaño; si no entra (otros idiomas), se achica un poco antes que cortarse.
    void linea(NVGcontext* vg, float x, float cy, const std::string& texto, float tam, float ancho, NVGcolor color, NVGcolor marca);
    // Un parrafo. Devuelve su alto; con dibujar = false solo lo mide.
    float parrafoMarcado(NVGcontext* vg, float x, float y, float ancho, float altoLinea, const std::string& texto, NVGcolor color, NVGcolor marca, bool dibujar);

}  // namespace marcado
