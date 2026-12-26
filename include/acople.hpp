#pragma once

#include <chrono>
#include <memory>
#include <string>
#include <vector>

#include "openpak_oqb.hpp"
#include "vista_oqb.hpp"

/* Un pack o Nexus traen su propio Atmosphère y pisan lo que ya estaba (Nexus Bacán,
   OpenPak). Antes de instalar se elige qué se vuelve a poner, y se hace en la misma
   instalación, antes de reiniciar. */
namespace acople {

    /* El archivo que va a quedar al reiniciar: package3 y stratosphere.romfs esperan
       como .aio, y el de la SD todavía es el anterior. */
    std::string vigente(const std::string& ruta);
    // Copia el vigente y comprueba el tamaño.
    bool respaldar(const std::string& ruta, const std::string& copia);
    // Vuelve a poner la copia; package3 y stratosphere.romfs quedan como .aio.
    bool deshacer(const std::string& copia, const std::string& ruta);

    struct Tarjeta {
        enum class Que { Nexus, OpenPak, Remoto } que;
        std::string si, no;               // lo que pasa si se vuelve a poner y si no
        std::string motivo;               // por qué esta vez no se puede; vacío = se puede
        std::shared_ptr<bool> elegida;
    };

    struct Datos {
        std::string sub;
        std::string base;                 // lo que se instala: el pack o Nexus Bacán
        std::vector<Tarjeta> tarjetas;
        std::string boton;
    };

    // Qué se vuelve a poner. Abajo, cómo va a quedar la consola.
    class Elegir : public vista::Vista
    {
    public:
        Elegir(brls::StagedAppletFrame* frame, Datos d);
        void willAppear(bool resetState = false) override;

    protected:
        void pintar(const vista::Pincel& p) override;

    private:
        void aceptar();
        void mover(int dy);
        brls::StagedAppletFrame* frame;
        const Datos d;
        int foco;  // una tarjeta, o tarjetas.size() = el botón
        std::chrono::steady_clock::time_point desde = std::chrono::steady_clock::now();
    };

    // Lo que no se pudo volver a poner, antes de reiniciar. Sin nada que decir, se saltea sola.
    class Fallos : public vista::Vista
    {
    public:
        Fallos(brls::StagedAppletFrame* frame, std::shared_ptr<std::vector<std::string>> fallos);
        void draw(NVGcontext* vg, int x, int y, unsigned width, unsigned height, brls::Style* style, brls::FrameContext* ctx) override;

    protected:
        void pintar(const vista::Pincel& p) override;

    private:
        void seguir();
        brls::StagedAppletFrame* frame;
        const std::shared_ptr<std::vector<std::string>> fallos;
        bool pasado = false;
    };

    /* Dentro de un trabajo, con el pack o Nexus ya puestos: vuelve a poner el
       Atmosphère con OpenPak. Un fallo queda en `fallos` y no corta la instalación. */
    void ponerOpenPak(const openpakOqb::Reponer& plan, std::vector<std::string>& fallos);

    // El error que dejó el último trabajo, si hubo; lo limpia para que se pueda seguir.
    std::string tomarError();

}  // namespace acople
