#pragma once

#include <borealis.hpp>
#include <atomic>
#include <chrono>
#include <deque>
#include <string>
#include <thread>

typedef std::function<void()> worker_func_t;

class WorkerPage : public brls::View
{
private:
    brls::StagedAppletFrame* frame;
    brls::Button* button;
    brls::Label* label;
    std::chrono::steady_clock::time_point inicioAnimacion;
    // Las tres lineas en cascada: la mas nueva primero; una cuarta mientras
    // sale. `cambio` es cuando entro la ultima, para la animacion.
    std::deque<std::string> cascada;
    std::chrono::steady_clock::time_point cambio {};
    void drawCascada(NVGcontext* vg, float cx, float y, float ancho, brls::FrameContext* ctx);
    void drawAvance(NVGcontext* vg, const std::string& paso, brls::FrameContext* ctx);
    void drawTrifuerza(NVGcontext* vg);
    void drawCola(NVGcontext* vg, int x, int y, unsigned width, unsigned height, brls::Style* style, brls::FrameContext* ctx);
    std::string text;
    float avance = 0.0f;  // 0 a 1
    bool workStarted = false;
    bool exclusiva = false;  // tiene la consola tomada frente a la cola de descargas
    bool esperandoCola = false;
    // La tarea termino de verdad (su funcion volvio), no solo la barra llena.
    std::atomic<bool> workDone{false};
    bool draw_page = true;
    int nivelesAlVolver = 1;
    std::thread* workerThread = nullptr;
    int colaId = 0;  // 5.0.0: en vez de su propia tarea, muestra la de la cola con este id (-1: aun sin agregar)
    std::function<int()> colaAgregar;  // la agrega a la cola al mostrarse; devuelve su id
    worker_func_t workerFunc;

protected:
    // Lo que se ve mientras la tarea corre. Otra pantalla puede dibujarlo a su modo.
    virtual void dibujarTrabajo(NVGcontext* vg, brls::FrameContext* ctx);
    /* El avance de la barra (0 a 1). Si se sabe el tamaño: en `izq` lo que va y en
       `der` la velocidad y el tiempo que queda; si no, quedan como estaban. */
    float medir(std::string& izq, std::string& der);

public:
    WorkerPage(brls::StagedAppletFrame* frame, const std::string& text, worker_func_t worker_func);

    /* Cuantas vistas cerrar si falla o se cancela, para volver al punto desde
       el que se abrio el flujo (1: solo este marco). */
    WorkerPage* volverNiveles(int n)
    {
        this->nivelesAlVolver = n;
        return this;
    }
    ~WorkerPage();

    /* La misma pantalla para un trabajo de la cola (los ports, 5.0.0): muestra
       su avance con la Trifuerza, la barra y la cascada; B lo manda a la cola
       y se sigue usando la app; X lo cancela. */
    static WorkerPage* deCola(brls::StagedAppletFrame* frame, std::function<int()> agregar, bool apagarPantalla = false);

    void draw(NVGcontext* vg, int x, int y, unsigned width, unsigned height, brls::Style* style, brls::FrameContext* ctx) override;
    void layout(NVGcontext* vg, brls::Style* style, brls::FontStash* stash) override;
    void doWork();
    brls::View* getDefaultFocus() override;
};