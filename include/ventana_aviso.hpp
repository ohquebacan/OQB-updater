#pragma once

#include <borealis.hpp>
#include <functional>
#include <string>
#include <vector>

#include "texto_marcado.hpp"

/* La ventana de aviso de toda la app: titulo, explicacion y botones redondos,
   con los colores del tema. Se usa igual que brls::Dialog (addButton,
   setCancelable, open, close), que ya no se usa en la app.

   Con un solo texto, el titulo sale de el: su primer parrafo o su primera frase
   si son cortos; si no, va todo como explicacion. */
class VentanaAviso : public brls::View
{
public:
    explicit VentanaAviso(const std::string& texto);
    VentanaAviso(const std::string& titulo, const std::string& cuerpo);
    ~VentanaAviso() override;

    // El primer boton es el principal (con el color del tema) y el que abre elegido.
    void addButton(const std::string& etiqueta, brls::GenericEvent::Callback cb);
    // Otro boton principal. Con elegido = false, la seleccion se queda en el primero.
    void principal(size_t indice, bool elegido = true);
    // Ese boton borra algo: va en rojo y la seleccion empieza en otro.
    void peligro(size_t indice);
    // Los textos traen partes <en rojo>.
    void conMarcas() { this->marcas = true; }
    // Con B se cierra (si no se dice nada, si).
    void setCancelable(bool si) { this->cancelable = si; }

    void open();
    void close(std::function<void(void)> cb = [] {});

    void draw(NVGcontext* vg, int x, int y, unsigned width, unsigned height, brls::Style* style, brls::FrameContext* ctx) override;
    void layout(NVGcontext* vg, brls::Style* style, brls::FontStash* stash) override;
    brls::View* getDefaultFocus() override;
    brls::View* getNextFocus(brls::FocusDirection direction, brls::View* currentView) override;
    bool isTranslucent() override { return true; }

private:
    class Boton;
    struct Renglon {
        marcado::Trozos trozos;
        float cy;   // desde el borde de arriba de la ventana
        float tam;
        bool titulo;
    };

    void iniciar();
    float armar(NVGcontext* vg, float tamCuerpo);

    std::string titulo, cuerpo;
    bool marcas = false, cancelable = true;
    size_t elegido = 0;
    std::vector<Boton*> botones;
    std::vector<Renglon> lineas;
    float vx = 0.0f, vy = 0.0f, alto = 0.0f;
};
