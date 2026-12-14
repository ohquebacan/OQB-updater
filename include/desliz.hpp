#pragma once

#include <borealis.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <functional>

/* Desplazamiento suave para las pantallas dibujadas a mano (grillas y listas).
   La posicion va en pixeles: el dedo la arrastra 1:1, al soltar sigue de largo y frena
   sola (inercia), en los bordes estira un poco y vuelve; con el mando se desliza hasta
   dejar a la vista lo elegido.

   Uso en una vista:
     - onTouchDrag(dx, dy, fin)  -> desliz.arrastrar(dy, fin)
     - en draw(), una vez:       desliz.paso(maximo, arriba, abajo)
         maximo: cuanto se puede bajar (alto del contenido - alto visible)
         arriba/abajo: lo que tiene que verse (lo elegido), en px del contenido; -1 si nada
     - se dibuja el contenido corrido -desliz.pos, recortado a la parte visible.
     - mientras desliz.libre() es false (dedo o inercia), lo elegido se acomoda a lo que se ve. */
struct Desliz
{
    float pos = 0.0f; // px desde arriba del contenido

    void arrastrar(float dy, bool fin)
    {
        if (this->inicio < -0.5f) {
            this->inicio = this->pos;
            this->vel = 0.0f;
        }
        float p = this->inicio - dy;
        // Fuera de los bordes estira menos que el dedo.
        if (p < 0.0f) p *= 0.35f;
        else if (p > this->maximo) p = this->maximo + (p - this->maximo) * 0.35f;
        this->pos = p;
        this->dedo = !fin;
        if (fin) {
            this->inicio = -1.0f;
            const float v = -brls::Application::touchVelY;
            this->vel = std::fabs(v) < 120.0f ? 0.0f : std::clamp(v, -6000.0f, 6000.0f);
        }
    }

    /// Avanza la animacion; llamar una vez por cuadro en draw().
    void paso(float maximo_, float arriba = -1.0f, float abajo = -1.0f, float visible = 0.0f)
    {
        const double t = ahora();
        const float dt = std::min(0.05f, (float)(t - this->ultimo));
        this->ultimo = t;
        this->maximo = std::max(0.0f, maximo_);
        if (this->dedo) return;

        if (this->vel != 0.0f) {
            this->pos += this->vel * dt;
            this->vel *= std::exp(-3.2f * dt);
            if (std::fabs(this->vel) < 40.0f) this->vel = 0.0f;
            // Al pasarse del borde, la inercia se frena rapido.
            if (this->pos < 0.0f || this->pos > this->maximo) this->vel *= std::exp(-18.0f * dt);
        }
        const float k = std::min(1.0f, 14.0f * dt);
        if (this->pos < 0.0f) this->pos += (0.0f - this->pos) * k;
        else if (this->pos > this->maximo) this->pos += (this->maximo - this->pos) * k;
        else if (this->vel == 0.0f && arriba >= 0.0f && visible > 0.0f) {
            // Con el mando: lo elegido entra en lo que se ve.
            float objetivo = this->pos;
            if (arriba < this->pos) objetivo = arriba;
            else if (abajo > this->pos + visible) objetivo = abajo - visible;
            objetivo = std::clamp(objetivo, 0.0f, this->maximo);
            this->pos += (objetivo - this->pos) * k;
            if (std::fabs(objetivo - this->pos) < 0.5f) this->pos = objetivo;
        }
        if (std::fabs(this->pos) < 0.3f) this->pos = 0.0f;
    }

    /// La posicion sin el estiron del borde: para decidir que filas se ven.
    float limitada() const { return std::clamp(this->pos, 0.0f, this->maximo); }

    /// false mientras el dedo arrastra o la inercia sigue: ahi manda el toque, no lo elegido.
    bool libre() const { return !this->dedo && this->vel == 0.0f; }

    void cortar()
    {
        this->vel = 0.0f;
        this->dedo = false;
        this->inicio = -1.0f;
    }
    void arriba()
    {
        this->cortar();
        this->pos = 0.0f;
    }

    /// Zona tactil recortada a la parte visible de la lista (de top a bot).
    static void zona(brls::View* v, float x, float y, float w, float h, float top, float bot, std::function<void()> fn)
    {
        const float y2 = std::min(y + h, bot);
        y = std::max(y, top);
        if (y2 > y) v->touchZone(x, y, w, y2 - y, std::move(fn));
    }

  private:
    static double ahora() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
    float inicio = -1.0f, vel = 0.0f, maximo = 0.0f;
    bool dedo = false;
    double ultimo = ahora();
};
