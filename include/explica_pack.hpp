#pragma once

#include <chrono>
#include <functional>
#include <string>

#include "confirm_page.hpp"

/* La primera pantalla al instalar un pack: que hace la instalacion normal (que
   se actualiza, se queda y se quita), que trae de mas el pack de overclock, o los
   pasos de la instalacion limpia. */
class ExplicaPack : public ConfirmPage
{
public:
    enum class Tipo { Normal, Limpia };

    // `limpia`: con la normal, X abre la instalacion limpia del mismo pack.
    ExplicaPack(brls::StagedAppletFrame* frame, Tipo tipo, const std::string& nombre, const std::string& clave, std::function<void()> limpia = nullptr);

    void draw(NVGcontext* vg, int x, int y, unsigned width, unsigned height, brls::Style* style, brls::FrameContext* ctx) override;
    void layout(NVGcontext* vg, brls::Style* style, brls::FontStash* stash) override;

private:
    void cabecera(NVGcontext* vg, float x, float y, float ancho);
    void normal(NVGcontext* vg, float x, float y, float ancho);
    void overclock(NVGcontext* vg, float x, float y, float ancho);
    void pasos(NVGcontext* vg, float x, float y, float ancho);

    const Tipo tipo;
    const std::string nombre;
    const bool oc;
    NVGcolor texto{}, tenue{};
};

/* Como limpiar: «Desde cero» o «A elegir», lado a lado, con lo que se queda, lo
   que se quita y lo que se decide despues en cada una. */
class EligeLimpieza : public brls::View
{
public:
    // `nombre` se lee al dibujar: desde Herramientas, el pack se elige antes.
    EligeLimpieza(std::function<std::string()> nombre, std::function<void(bool desdeCero)> elegir);

    void draw(NVGcontext* vg, int x, int y, unsigned width, unsigned height, brls::Style* style, brls::FrameContext* ctx) override;
    void willAppear(bool resetState = false) override;
    brls::View* getDefaultFocus() override { return this; }
    // Sin el recuadro de borealis alrededor de toda la pantalla.
    void onFocusGained() override { this->focused = true; }
    void onFocusLost() override { this->focused = false; }

private:
    void aceptar();

    const std::function<std::string()> nombre;
    const std::function<void(bool)> elegir;
    int elegida = 0;  // 0 = desde cero, 1 = a elegir
    std::chrono::steady_clock::time_point desde = std::chrono::steady_clock::now();
};
