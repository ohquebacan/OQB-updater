#pragma once

#include <borealis.hpp>
#include <string>

/* Las piezas de las pantallas de espera (instalar, descargar, revisar los
   trucos), para que todas se vean igual. `y` es el borde de arriba del contenido. */
namespace pantallaAvance {
    // Un brillo muy leve del color del tema detras.
    void brillo(NVGcontext* vg, float x, float arriba, float ancho, float abajo, float cy, float alfa);
    /* La Trifuerza animada (t: segundos desde que empezo), con la transparencia de la vista. */
    void trifuerza(NVGcontext* vg, float cx, float y, float t, float alfa);
    /* El porcentaje en grande y la barra (frac: 0 a 1) con un texto debajo: a los
       lados, izq y der; con der vacio y `centrado`, izq va al centro. */
    void barra(NVGcontext* vg, brls::FrameContext* ctx, float cx, float y, float alfa, float frac, const std::string& izq, const std::string& der, bool centrado);
    // Donde va la primera linea de la cascada, desde y.
    constexpr float CASCADA = 374.0f;
}  // namespace pantallaAvance
