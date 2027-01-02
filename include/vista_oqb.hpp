#pragma once

#include <borealis.hpp>
#include <functional>
#include <string>
#include <vector>

/* Piezas para las pantallas dibujadas a mano. Las medidas son las de la pantalla
   entera (1280 x 720), no las de la vista: el contenido de una ventana va de 130
   a 1150 y de 88 a 647. */
namespace vista {

    // Los colores del tema, ya con la transparencia de la vista, y como se dibuja cada pieza.
    struct Pincel
    {
        NVGcontext* vg;
        float alfa;
        NVGcolor texto, claro, tenue, acento, fuerte, verde, dorado, rojo, sobreVerde, sobreAcento;

        // El de una vista, con los colores del tema y su transparencia.
        static Pincel de(NVGcontext* vg, brls::FrameContext* ctx, brls::View* v);

        static NVGcolor suave(NVGcolor c, float parte)
        {
            c.a *= parte;
            return c;
        }
        float mide(const std::string& t, float tam) const;
        // Textos de una linea, centrados en alto en `cy`. Si no entran en `ancho`, se achican y al final se cortan.
        void izq(float x, float cy, const std::string& t, float tam, NVGcolor c, float ancho = 1020.0f) const;
        float der(float x, float cy, const std::string& t, float tam, NVGcolor c, float ancho = 1020.0f) const;  // devuelve lo que ocupa
        void centro(float x, float cy, const std::string& t, float tam, NVGcolor c, float ancho = 1020.0f) const;
        // Varios renglones, con saltos «\n». `y` es el borde de arriba; devuelve donde termina.
        float parrafo(float x, float y, const std::string& t, float tam, NVGcolor c, float ancho, float paso, bool dibujar = true) const;

        void raya(float x, float y, float ancho) const;
        void rayaVertical(float x, float y, float alto) const;
        void rect(float x, float y, float w, float h, float r, NVGcolor c) const;
        void borde(float x, float y, float w, float h, float r, NVGcolor c, float grosor) const;
        void punto(float cx, float cy, float r, NVGcolor c) const;
        void visto(float cx, float cy, float r) const { this->visto(cx, cy, r, this->verde); }
        void visto(float cx, float cy, float r, NVGcolor c) const;
        // Circulo con «!» o un numero (lo que hay que mirar).
        void aviso(float cx, float cy, float r, NVGcolor c, const std::string& t = "!") const;
        void numero(float cx, float cy, int n) const;
        void foco(float x, float y, float w, float h) const;                   // lo elegido en una lista
        void caja(float x, float y, float w, float h, bool elegida = false) const { this->caja(x, y, w, h, elegida, this->acento); }
        void caja(float x, float y, float w, float h, bool elegida, NVGcolor c) const;
        float pildora(float x, float cy, const std::string& t, NVGcolor c, bool dibujar = true) const;  // devuelve su ancho
        void boton(float cx, float cy, const std::string& t, bool elegido, float ancho = 356.0f) const;
        void interruptor(float der, float cy, bool si) const;
        void nota(float y, const std::string& t, NVGcolor c) const;             // la franja de abajo, de 46 de alto
    };

    // Una vista que se dibuja entera: `pintar` recibe el pincel listo.
    class Vista : public brls::View
    {
    public:
        // Donde empieza la vista dentro de la pantalla (una ventana normal: 30, 88).
        explicit Vista(float x0 = 30.0f, float y0 = 88.0f) : x0(x0), y0(y0) {}

        void draw(NVGcontext* vg, int x, int y, unsigned width, unsigned height, brls::Style* style, brls::FrameContext* ctx) override;
        brls::View* getDefaultFocus() override { return this; }
        // Sin el recuadro de borealis alrededor de toda la pantalla.
        void onFocusGained() override { this->focused = true; }
        void onFocusLost() override { this->focused = false; }

    protected:
        virtual void pintar(const Pincel& p) = 0;
        void toque(float x, float y, float w, float h, std::function<void()> fn);
        // Teclas de la cruceta sin texto abajo.
        void tecla(brls::Key key, std::function<void()> fn);
        void accion(const std::string& texto, brls::Key key, std::function<void()> fn);
        // Cambia el texto de una tecla en la barra, solo si es otro.
        void ayuda(brls::Key key, const std::string& texto);

    private:
        const float x0, y0;
        float dx = 0.0f, dy = 0.0f;
        std::vector<std::pair<brls::Key, std::string>> ayudas;
    };

    // Una vista con una lista que se recorre con la cruceta y se desplaza si no entra.
    class VistaLista : public Vista
    {
    public:
        bool onTouchDrag(float dx, float dy, bool fin) override;

    protected:
        // Donde va la lista: borde, ancho, alto de cada fila y cuantas se ven.
        struct Zona {
            float x, y, ancho, alto;
            int visibles;
        };
        VistaLista();
        virtual int total() const = 0;
        virtual void fila(const Pincel& p, int i, float y, bool con) = 0;
        virtual void cambio() {}         // la elegida es otra
        virtual void aceptar() {}        // A, o un toque sobre la elegida
        // Un toque en una fila: la elige; con tocarAbre, ademas la abre.
        bool tocarAbre = true;
        // Sin foco, la cruceta solo desplaza la lista (no hay nada que abrir).
        bool conFoco = true;
        void lista(const Pincel& p, const Zona& z);
        void elegir(int i);
        void alInicio() { this->elegida = 0, this->pos = this->meta = 0.0f; }  // la lista es otra
        int elegida = 0;

    private:
        float pos = 0.0f, meta = 0.0f, arrastre = 0.0f;
        int caben = 1;
        float altoFila = 60.0f;
    };

    // La letra de los titulos de seccion (Upheaval) y la de los grandes (Bebas); -1 si falta.
    int letraTitulos(NVGcontext* vg);
    int letraGrande(NVGcontext* vg);

    // Una imagen JPEG o PNG en memoria o en un archivo. Se libera sola.
    class Imagen
    {
    public:
        Imagen() = default;
        ~Imagen();
        Imagen(const Imagen&) = delete;
        Imagen& operator=(const Imagen&) = delete;
        void poner(std::vector<uint8_t> datos);
        void poner(const std::string& ruta);
        bool dibujar(const Pincel& p, float x, float y, float lado, float radio);  // false si no hay o no se pudo leer

    private:
        std::vector<uint8_t> datos;
        std::string ruta;
        int id = -1;
    };

    // Una ventana sin titulo ni raya arriba: la vista ocupa todo menos la barra de abajo.
    // La vista se crea con Vista(30, 0).
    class Marco : public brls::AppletFrame
    {
    public:
        explicit Marco(brls::View* v);

    protected:
        void layout(NVGcontext* vg, brls::Style* style, brls::FontStash* stash) override;

    private:
        brls::View* const vista;
    };

    // Abre la vista en una ventana a pantalla completa con ese titulo.
    brls::AppletFrame* abrir(const std::string& titulo, brls::View* v);

}  // namespace vista
