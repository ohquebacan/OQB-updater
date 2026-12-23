#pragma once

#include <borealis.hpp>
#include <functional>
#include <string>
#include <vector>

// Una cabecera de seccion que se puede leer despues (la de borealis guarda el
// texto en privado). Las listas que se convierten a PaginaOqb usan esta.
class HeaderOqb : public brls::Header
{
public:
    // `columnas`: tarjetas por fila en esta seccion (0 = las de la pagina).
    explicit HeaderOqb(const std::string& texto, int columnas = 0) : brls::Header(texto), texto(texto), columnas(columnas) {}
    std::string texto;
    int columnas;
};

// Una vista propia que deja lugar a su derecha para un boton: PaginaOqb dibuja
// ahi, dentro de la misma ficha, la entrada que la sigue (Bacán Shop: instalar).
struct ConBoton {
    float reservaDerecha = 0.0f;
    bool redondos = false;  // botones de pildora; el secundario, solo con borde
    virtual ~ConBoton() = default;
    // Cuantas de las entradas que la siguen se dibujan como botones dentro de la vista.
    virtual int botones() const { return 1; }
    // El boton i lo dibuja la propia vista (los pasos de OpenPak): la pagina solo pone el marco.
    virtual bool dibujado(int i) const { (void)i; return false; }
    /* Donde va el boton i dentro de la vista (de `ancho` x `alto`). Por defecto,
       uno solo a la derecha y centrado en alto (la ficha de Bacán Shop). */
    virtual void lugarBoton(int i, float ancho, float alto, float& x, float& y, float& w, float& h) const
    {
        (void)i;
        w = 200.0f;
        h = 50.0f;
        x = ancho - 26.0f - w;
        y = (alto - h) / 2;
    }
};

/* Una lista de origen que puede rearmarse al volver a la pagina: al terminar una
   accion se vuelve a donde se estaba, y si algo cambio (Nexus: se creo el acceso
   directo, se conecto el USB) la lista se arma de nuevo. Devuelve true si cambio. */
struct Recargable {
    virtual ~Recargable() = default;
    virtual bool recargar() = 0;
    // true si llegó algo en segundo plano y hay que rearmar sin salir de la página.
    virtual bool novedad() { return false; }
};

// Una entrada con icono (las apps sugeridas de Bacán Shop).
struct ConIcono {
    std::string iconoRuta;               // archivo (cache del catalogo o generico)
    std::vector<uint8_t> iconoBytes;     // o el JPEG del .nro instalado
    int iconoImagen = -1;                // textura, la crea PaginaOqb
    bool porInstalar = false;            // su valor se dibuja como un boton, no como un estado
};

/* Una entrada destacada (JKSV BACAN en Bacán Shop): su tarjeta va sola, a todo lo
   ancho, con el icono grande, lo que hace en etiquetas y su boton a la derecha. */
struct Destacada {
    std::string etiqueta;             // junto al titulo ("Hecha por OQB")
    std::string lema;                 // una frase, debajo del titulo
    std::vector<std::string> puntos;  // las etiquetas de abajo
    std::string boton;                // el texto del boton; vacio = el valor de la entrada
    std::string botonAviso;           // el mismo, si la entrada tiene un aviso
    NVGcolor colorA, colorB;          // los de su icono, para el fondo
    bool unColor = false;             // solo colorA, en un tono oscuro parejo
    /* Una franja al pie con los iconos de unos juegos. Se elige aparte y hace lo
       que la entrada tenga en X. Sin juegos no hay franja. */
    std::string franja, franjaBoton;
    int juegos = 0;
    std::function<std::vector<uint8_t>(int)> iconoJuego;  // el JPEG del juego i
    std::vector<int> imagenes;        // sus texturas, las crea PaginaOqb
    virtual ~Destacada() = default;
};

/* Dos entradas seguidas que se complementan (bajar mods y activarlos): comparten
   una tarjeta a todo lo ancho, en dos mitades iguales, cada una con su boton. */
struct MitadDuo {
    std::string paso;        // que hace, encima del nombre
    std::string botonAviso;  // el texto del boton si hay version nueva
    NVGcolor color;
    virtual ~MitadDuo() = default;
};

/* Rediseno: una pagina con titulo, armada a partir de una brls::List que ya
   existe (Packs, Herramientas): cada cabecera es una seccion, cada etiqueta su
   introduccion y cada ListItem una entrada con su titulo, subtitulo,
   descripcion y valor. A hace lo mismo que el click de la entrada original y X
   lo que tuviera registrado en X, asi que la logica sigue donde estaba. La
   lista original queda viva (no se ve) y se libera con la pagina.

   Dos formas:
   - Tarjetas: cada entrada es una tarjeta, en `columnas` por fila; con
     `botonA`, la tarjeta lleva abajo sus botones (A y, si la entrada tiene X, X).
   - Grupos: cada seccion es una caja (dos por fila) con sus entradas como filas. */
class PaginaOqb : public brls::View
{
public:
    // Secciones: cada seccion con su titulo, sus textos y sus vistas propias a lo
    // ancho (la ficha de Bacán Shop, el QR) y sus entradas como tarjetas.
    enum class Forma { Tarjetas, Grupos, Secciones };
    struct Opciones {
        Forma forma = Forma::Tarjetas;
        int columnas = 2;
        std::string botonA;       // texto del boton A en la tarjeta ("Instalar"); vacio = sin botones
        std::string botonAviso;   // el del boton A si la entrada tiene un aviso ("Actualizar")
        std::string hintX;        // texto de X en el pie (y en la tarjeta); vacio = sin X
        int compacta = 0;         // Secciones: 1 y 2, cada vez menos aire, para que todo entre en una pantalla
        NVGcolor (*colorTitulos)() = nullptr;  // el de los titulos de seccion; sin el, el verde de siempre
    };

    PaginaOqb(const std::string& titulo, const std::string& subtitulo, brls::List* origen, Opciones opciones);
    ~PaginaOqb() override;

    void draw(NVGcontext* vg, int x, int y, unsigned width, unsigned height, brls::Style* style, brls::FrameContext* ctx) override;
    void layout(NVGcontext* vg, brls::Style* style, brls::FontStash* stash) override {}
    brls::View* getDefaultFocus() override { return this->entradas.empty() ? nullptr : this; }
    void onFocusGained() override { this->focused = true; }
    void onFocusLost() override { this->focused = false; }
    bool onTouchTap(float x, float y) override;
    bool onTouchDrag(float dx, float dy, bool fin) override;
    // La lista original se entera de que se muestra (Bacán Shop y Nextendo
    // marcan ahi que ya se abrieron).
    void willAppear(bool resetState) override
    {
        if (this->origen) this->origen->willAppear(resetState);
        this->refrescarOrigen();
        brls::View::willAppear(resetState);
    }

private:
    struct Entrada {
        brls::ListItem* item;
        std::string titulo, desc;
        int seccion;
        // Donde quedo dibujada (coordenadas de la pagina, sin desplazar), para
        // moverse por cercania y para que el desplazamiento la deje a la vista.
        float x = 0, y = 0, w = 0, h = 0;
    };
    struct Elemento {
        int entrada = -1;           // una entrada (tarjeta)
        brls::View* bloque = nullptr;  // una vista propia, se dibuja tal cual
        std::string texto;          // un parrafo
    };
    struct Seccion {
        std::string titulo, intro;
        int columnas = 0;
        std::vector<int> entradas;
        std::vector<Elemento> orden;  // todo, en el orden de la lista original
    };
    std::string titulo, subtitulo;
    brls::List* origen;
    Opciones op;
    std::vector<Seccion> secciones;
    std::vector<Entrada> entradas;
    /* Lo que se elige con la cruceta: una entrada entera, o en las tarjetas con
       botones, cada boton (0: el de A, 1: el de X). */
    struct Objetivo {
        int entrada, boton;
        float x = 0, y = 0, w = 0, h = 0;
    };
    std::vector<Objetivo> objetivos;
    int elegida = 0;
    // − de la entrada elegida (Revisar consola en el pack instalado), con su texto en la barra.
    brls::ListItem* menosDe = nullptr;
    bool menosLeido = false;
    void actualizarMenos();
    void soltarImagenes();
    float scroll = 0.0f, scrollObjetivo = 0.0f;
    float altoTactil = 0.0f, vistaTactil = 720.0f, scrollArrastre = -1.0f;
    bool arrastrando = false;
    float flingVel = 0.0f;  // inercia al soltar el dedo (px/s)
    double flingT = 0.0;
    void elegirVisible();  // lo elegido pasa a algo que se ve (tras arrastrar)
    int fuente = -1;
    int fuenteFuerte = -1;  // Bebas Neue: titulos de seccion y la etiqueta INSTALADA
    bool fuenteIntentada = false;

    void leerOrigen();
    void refrescarOrigen();
    bool mover(int dx, int dy);
    bool tieneX(brls::ListItem* item) const;
};
