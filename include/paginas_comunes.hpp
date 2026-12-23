#pragma once

#include <chrono>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "vista_oqb.hpp"

/* Las formas de pantalla que se repiten: un codigo QR con sus pasos, la
   explicacion antes de hacer algo, el resultado de una comprobacion y los temas
   con su texto al lado. */
namespace vista {

    // Un QR en una caja blanca, con el margen de 4 modulos que piden los lectores.
    class Qr
    {
    public:
        explicit Qr(const std::string& texto);
        void dibujar(const Pincel& p, float x, float y, float lado) const;

    private:
        std::vector<uint8_t> datos;
        int modulos = 0;
    };

    // El QR a la izquierda y a la derecha que es y que hacer con el.
    class PaginaQr : public Vista
    {
    public:
        enum class Marca { Numero, Hecho, Nada };
        struct Paso {
            std::string titulo, sub;
            Marca marca = Marca::Numero;
        };
        struct Datos {
            std::string url, pie;             // lo que lleva el codigo y lo que se lee debajo
            std::string titulo, sub;
            std::string etiqueta;             // junto al titulo; bien = verde, si no dorada
            bool etiquetaBien = true;
            std::string icono;                // archivo, a la izquierda del titulo
            std::vector<Paso> pasos;
            std::string boton;                // vacio = sin boton
            std::function<void()> alPulsar;
        };
        explicit PaginaQr(Datos d);
        ~PaginaQr() override;

    protected:
        void pintar(const Pincel& p) override;

    private:
        const Datos d;
        const Qr qr;
        int imagen = -1;
    };

    /* La primera etapa de un trabajo: que se va a hacer, en filas («Se quita»,
       «Se queda»…) o en dos columnas, y su boton. */
    class Explica : public Vista
    {
    public:
        enum class Tono { Acento, Bien, Aviso, Mal };
        struct Fila {
            std::string titulo;
            Tono tono;
            std::string texto;
        };
        struct Columna {
            std::string titulo;
            Tono tono;
            bool vistos;  // con el visto en cada linea, no un punto
            std::vector<std::pair<std::string, std::string>> lineas;
        };
        struct Datos {
            std::string titulo, etiqueta, sub;
            std::vector<Fila> filas;
            std::vector<Columna> columnas;    // si hay, en vez de las filas
            std::string pregunta, respuesta;  // debajo de todo (que pasa si no convence)
            std::string boton;
            Tono tonoBoton = Tono::Acento;
        };
        Explica(brls::StagedAppletFrame* frame, Datos d);
        void willAppear(bool resetState = false) override;

    protected:
        void pintar(const Pincel& p) override;

    private:
        void seguir();
        brls::StagedAppletFrame* frame;
        const Datos d;
        std::chrono::steady_clock::time_point desde = std::chrono::steady_clock::now();
    };

    // La conclusion arriba y cada cosa comprobada con su estado.
    class Comprobacion : public Vista
    {
    public:
        enum class Estado { Bien, Revisar, Mal, SinDatos };
        struct Prueba {
            std::string nombre, detalle, valor;
            Estado estado;
        };
        struct Datos {
            Estado estado;
            std::string titulo, sub;
            std::vector<Prueba> pruebas;
            bool dosColumnas = false;   // sin detalle, cinco por columna
        };
        // `leer` se llama al dibujar por primera vez: el resultado sale de otra etapa.
        Comprobacion(std::function<Datos()> leer, std::function<void()> cerrar = nullptr);
        static NVGcolor color(const Pincel& p, Estado e);

    protected:
        void pintar(const Pincel& p) override;

    private:
        const std::function<Datos()> leer;
        bool leido = false;
        Datos d;
        float desde = 0.0f;  // primera prueba que se ve, si no entran todas
        int caben = 5;
    };

    // Los temas a la izquierda y el elegido, entero, a la derecha.
    class Temas : public VistaLista
    {
    public:
        struct Tema {
            std::string titulo, texto, nota;
            std::string valor;  // a la derecha del titulo, en la lista
        };
        Temas(std::vector<Tema> temas, bool numeros, int inicial = 0);

    protected:
        int total() const override { return (int)this->temas.size(); }
        void fila(const Pincel& p, int i, float y, bool con) override;
        void pintar(const Pincel& p) override;
        virtual void detalle(const Pincel& p, const Tema& t);
        // Achica la letra hasta que el texto entre entre `y` y `hasta`.
        static void textoLargo(const Pincel& p, float x, float y, float ancho, float hasta, const std::string& t);
        std::vector<Tema> temas;

    private:
        const bool numeros;
    };

}  // namespace vista
