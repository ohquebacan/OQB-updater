#pragma once

#include <borealis.hpp>
#include <functional>

/* Herramientas > Tema: las tarjetas de cada tema con sus colores, como en Nexus
   Bacán. Al moverse el tema se aplica en vivo; A lo deja, B vuelve al de antes. */
class SelectorTemas : public brls::View
{
public:
    explicit SelectorTemas(std::function<void()> alCambiar);

    void draw(NVGcontext* vg, int x, int y, unsigned width, unsigned height, brls::Style* style, brls::FrameContext* ctx) override;
    brls::View* getDefaultFocus() override { return this; }
    // Sin el recuadro de foco de borealis: la carta elegida ya se marca sola.
    void onFocusGained() override {}
    void onFocusLost() override {}

    static void abrir(std::function<void()> alCambiar);

private:
    int elegido = 0;
    int original = 0;
    bool oledOriginal = false;
    void textoOled();
    std::function<void()> alCambiar;
    bool mover(int delta);
};
