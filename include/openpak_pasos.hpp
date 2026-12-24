#pragma once

#include <array>
#include <functional>
#include <string>
#include <vector>

#include "confirm_page.hpp"
#include "paginas_comunes.hpp"
#include "vista_oqb.hpp"
#include "worker_page.hpp"

/* Las pantallas de los tres pasos de OpenPak. Su logo se arma con ellos: la mitad
   blanca es el Atmosphère, la verde la red y los dos puntos la cuenta. */
namespace openpakPasos {

    enum class Pieza { Falta, Toca, Hecha };
    using Logo = std::array<Pieza, 3>;  // Atmosphère, red y cuenta

    // `lleno` (0 a 1): cuánto lleva la pieza que toca, si se está instalando.
    void dibujarLogo(const vista::Pincel& p, float x, float y, float lado, const Logo& logo, float lleno = 0.0f);

    enum class Marca { Numero, Toca, Hecha, Luego };
    struct Fila {
        std::string titulo, sub;
        Marca marca = Marca::Numero;
    };

    // Lo que comparten las pantallas de un paso.
    struct Datos {
        int paso = 0;            // 0 Atmosphère, 1 red, 2 cuenta
        Logo logo{};
        std::string pie;         // debajo del logo
        std::string titulo, sub;
        std::vector<Fila> filas;
        std::string boton;
    };

    // La ventana: arriba a la derecha, «Paso N de 3» y cuáles están hechos.
    class Marco : public brls::StagedAppletFrame
    {
    public:
        Marco(int paso, const Logo& logo) : paso(paso), logo(logo) {}
        void draw(NVGcontext* vg, int x, int y, unsigned width, unsigned height, brls::Style* style, brls::FrameContext* ctx) override;

    private:
        const int paso;
        const Logo logo;
    };

    // Antes de empezar: qué se va a hacer y el botón que lo hace.
    class Antes : public vista::Vista
    {
    public:
        Antes(brls::StagedAppletFrame* frame, Datos d);
        void willAppear(bool resetState = false) override;

    protected:
        void pintar(const vista::Pincel& p) override;

    private:
        void seguir();
        brls::StagedAppletFrame* frame;
        const Datos d;
        std::chrono::steady_clock::time_point desde = std::chrono::steady_clock::now();
    };

    /* Mientras trabaja: la pieza del logo se llena con el avance. `mirar` recibe el
       avance de la barra y devuelve el total del paso (0 a 1) y pone las marcas. */
    class Durante : public WorkerPage
    {
    public:
        using Mirar = std::function<float(float barra, std::vector<Fila>& filas)>;
        Durante(brls::StagedAppletFrame* frame, Datos d, worker_func_t trabajo, Mirar mirar);

    protected:
        void dibujarTrabajo(NVGcontext* vg, brls::FrameContext* ctx) override;

    private:
        Datos d;
        const Mirar mirar;
        float total = 0.0f;
        std::string linea;
        std::chrono::steady_clock::time_point cambio{};
    };

    /* El final: falta reiniciar. Si `error` devuelve algo, se dice eso y solo se
       puede volver: no se ofrece reiniciar con el trabajo a medias. */
    class Despues : public vista::Vista
    {
    public:
        Despues(Datos d, std::function<std::string()> error);

    protected:
        void pintar(const vista::Pincel& p) override;

    private:
        void aceptar();
        void volver();
        Datos d;
        const std::function<std::string()> leerError;
        bool leido = false;
        std::string error;
    };

    /* La cuenta. Sin vincular, el código QR en grande; vinculada, el logo completo
       y el código pequeño debajo (Y lo agranda). */
    class Cuenta : public vista::Vista
    {
    public:
        Cuenta(Datos d, const std::string& url, const std::string& web, const std::string& etiqueta, bool vinculada, std::function<void()> alPulsar);

    protected:
        void pintar(const vista::Pincel& p) override;

    private:
        const Datos d;
        const vista::Qr qr;
        const std::string web, etiqueta;
        const bool vinculada;
        const std::function<void()> alPulsar;
        bool grande;
    };

    // Cómo vincular el usuario de la consola: cuatro pasos con su dibujo.
    class Guia : public vista::Vista
    {
    protected:
        void pintar(const vista::Pincel& p) override;
    };

    void abrirGuia();

}  // namespace openpakPasos
