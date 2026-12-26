#include "cola.hpp"

#include <atomic>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>
#include <chrono>

#include <switch.h>

#include "actividad.hpp"
#include "forwarder.hpp"
#include "led.hpp"
#include "list_download_tab.hpp"
#include "progress_event.hpp"
#include "utils.hpp"

namespace i18n = brls::i18n;
using namespace i18n::literals;

namespace cola {

    namespace {

        struct Trabajo {
            int id = 0;
            std::string nombre;
            std::vector<Paso> pasos;
            std::function<std::vector<std::string>()> accesos;
            long long bytes = 0;
        };

        std::mutex m;
        std::condition_variable cv;
        std::deque<Trabajo> espera;
        std::vector<Hecho> hechos;
        std::deque<Acceso> creados;
        std::deque<Hecho> fallos;
        long long bytesActual = 0;
        int miradoId = 0;
        std::chrono::steady_clock::time_point miradoCuando{};
        std::thread* hilo = nullptr;
        bool parar = false;
        bool trabajando = false;
        int exclusivas = 0;
        int ultimoId = 0;
        int actualId = 0;

        // Lo que se ve de lo actual (bajo m).
        std::string actual, pasoTexto, detalle;
        int pasoNum = 0, pasosTotal = 0;

        void anotar(Hecho h)
        {
            hechos.insert(hechos.begin(), std::move(h));
            if (hechos.size() > 20) hechos.resize(20);
        }

        void bucle()
        {
            for (;;) {
                Trabajo t;
                {
                    std::unique_lock<std::mutex> l(m);
                    // Espera algo que hacer y que ninguna pantalla completa tenga la consola.
                    cv.wait(l, [] { return parar || (!espera.empty() && exclusivas == 0); });
                    if (parar) return;
                    t = std::move(espera.front());
                    espera.pop_front();
                    trabajando = true;
                    actual = t.nombre;
                    actualId = t.id;
                    bytesActual = t.bytes;
                    pasoTexto.clear();
                    detalle.clear();
                    pasoNum = 0;
                    pasosTotal = 0;
                    for (const auto& p : t.pasos) pasosTotal += !p.texto.empty();
                }
                // Que la consola no se duerma a mitad de una descarga.
                appletSetMediaPlaybackState(true);
                led::pulso();

                std::vector<std::function<void()>> despues;
                Hecho h;
                h.id = t.id;
                h.nombre = t.nombre;
                for (size_t i = 0; i < t.pasos.size(); ++i) {
                    /* Un paso sin texto es interno (precalentar): corre despues de dar
                       por terminado el trabajo, para que la pantalla diga listo ya. */
                    if (t.pasos[i].texto.empty()) {
                        if (t.pasos[i].fn) despues.push_back(t.pasos[i].fn);
                        continue;
                    }
                    {
                        std::lock_guard<std::mutex> l(m);
                        pasoTexto = t.pasos[i].texto;
                        ++pasoNum;
                    }
                    auto& p = ProgressEvent::instance();
                    p.reset();
                    actividad::limpiar();
                    if (t.pasos[i].fn) t.pasos[i].fn();
                    p.setStep(p.getMax());
                    if (p.getInterupt()) {
                        h.cancelado = true;
                        break;
                    }
                    if (p.getStatusCode() > 399) {
                        h.error = util::getErrorMessage(p.getStatusCode());
                        break;
                    }
                }
                ProgressEvent::instance().setInterupt(false);
                ProgressEvent::instance().setStatusCode(0);

                std::vector<std::string> nros;
                if (h.error.empty() && !h.cancelado && t.accesos) nros = t.accesos();
                /* El acceso directo, antes de dar el trabajo por terminado: aqui no
                   hay otra descarga en curso ni otra pantalla con la consola. */
                bool accesoBien = true;
                if (!nros.empty()) {
                    {
                        std::lock_guard<std::mutex> l(m);
                        pasoTexto = "menus/apps/forwarder_creating"_i18n;
                        detalle.clear();
                    }
                    for (const auto& n : nros) {
                        fwd::precargarIcono(n);
                        accesoBien = ListDownloadTab::crearAcceso(n, true) == "menus/common/all_done"_i18n && accesoBien;
                    }
                    ProgressEvent::instance().setInterupt(false);
                    ProgressEvent::instance().setStatusCode(0);
                }
                bool vacia;
                {
                    std::lock_guard<std::mutex> l(m);
                    anotar(h);
                    if (!nros.empty()) creados.push_back({h.nombre, accesoBien});
                    // Fallo sin su pantalla a la vista: se avisa (main.cpp).
                    const bool mirado = miradoId == h.id && std::chrono::steady_clock::now() - miradoCuando < std::chrono::seconds(1);
                    if (!h.error.empty() && !h.cancelado && !mirado) fallos.push_back(h);
                    bytesActual = 0;
                    trabajando = false;
                    actual.clear();
                    actualId = 0;
                    vacia = espera.empty();
                }
                if (h.error.empty() && !h.cancelado)
                    for (auto& fn : despues) fn();
                cv.notify_all();  // una pantalla completa puede estar esperando
                if (vacia) {
                    appletSetMediaPlaybackState(false);
                    if (h.error.empty() && !h.cancelado)
                        led::exito();
                    else
                        led::apagar();
                }
            }
        }

    }  // namespace

    int agregar(const std::string& nombre, std::vector<Paso> pasos, std::function<std::vector<std::string>()> accesos, long long bytes)
    {
        int id;
        {
            std::lock_guard<std::mutex> l(m);
            id = ++ultimoId;
            espera.push_back({id, nombre, std::move(pasos), std::move(accesos), bytes});
            if (!hilo) {
                parar = false;
                hilo = new std::thread(bucle);
            }
        }
        cv.notify_all();
        return id;
    }

    bool siguienteAcceso(Acceso& out)
    {
        std::lock_guard<std::mutex> l(m);
        if (creados.empty()) return false;
        out = std::move(creados.front());
        creados.pop_front();
        return true;
    }

    int idDe(const std::string& nombre)
    {
        std::lock_guard<std::mutex> l(m);
        if (trabajando && actual == nombre) return actualId;
        for (const auto& t : espera)
            if (t.nombre == nombre) return t.id;
        return 0;
    }

    long long reservado()
    {
        std::lock_guard<std::mutex> l(m);
        long long total = trabajando ? bytesActual : 0;
        for (const auto& t : espera) total += t.bytes;
        return total;
    }

    void mirando(int id)
    {
        std::lock_guard<std::mutex> l(m);
        miradoId = id;
        miradoCuando = std::chrono::steady_clock::now();
    }

    bool siguienteFallo(Hecho& out)
    {
        std::lock_guard<std::mutex> l(m);
        if (fallos.empty()) return false;
        out = fallos.front();
        fallos.pop_front();
        return true;
    }

    bool ocupada()
    {
        std::lock_guard<std::mutex> l(m);
        return trabajando || !espera.empty();
    }

    Estado estado()
    {
        Estado e;
        std::lock_guard<std::mutex> l(m);
        e.trabajando = trabajando;
        e.actual = actual;
        e.actualId = actualId;
        e.paso = pasoTexto;
        e.detalle = detalle;
        e.pasoNum = pasoNum;
        e.pasos = pasosTotal;
        if (trabajando) {
            auto& p = ProgressEvent::instance();
            e.ahora = p.getNow();
            e.total = p.getTotal();
            e.velocidad = p.getSpeed();
            e.step = p.getStep();
            e.max = p.getMax();
        }
        for (const auto& t : espera) {
            e.espera.push_back(t.nombre);
            e.esperaIds.push_back(t.id);
        }
        e.hechos = hechos;
        return e;
    }

    bool siguienteLinea(std::string& out)
    {
        {
            std::lock_guard<std::mutex> l(m);
            if (!trabajando) return false;
        }
        if (!actividad::siguiente(out)) return false;
        std::lock_guard<std::mutex> l(m);
        detalle = out;
        return true;
    }

    void cancelarActual()
    {
        std::lock_guard<std::mutex> l(m);
        if (trabajando) ProgressEvent::instance().setInterupt(true);
    }

    void quitar(std::size_t i)
    {
        std::lock_guard<std::mutex> l(m);
        if (i < espera.size()) espera.erase(espera.begin() + i);
    }

    void mover(std::size_t i, int hacia)
    {
        std::lock_guard<std::mutex> l(m);
        const long j = (long)i + hacia;
        if (i < espera.size() && j >= 0 && j < (long)espera.size()) std::swap(espera[i], espera[j]);
    }

    void limpiarHechos()
    {
        std::lock_guard<std::mutex> l(m);
        hechos.clear();
    }

    bool tomarExclusiva()
    {
        std::lock_guard<std::mutex> l(m);
        if (trabajando || !espera.empty()) return false;
        ++exclusivas;
        return true;
    }

    void soltarExclusiva()
    {
        {
            std::lock_guard<std::mutex> l(m);
            if (exclusivas > 0) --exclusivas;
        }
        cv.notify_all();
    }

    void detener()
    {
        std::thread* h;
        {
            std::lock_guard<std::mutex> l(m);
            parar = true;
            espera.clear();
            if (trabajando) ProgressEvent::instance().setInterupt(true);
            h = hilo;
            hilo = nullptr;
        }
        cv.notify_all();
        if (h) {
            if (h->joinable()) h->join();
            delete h;
        }
        appletSetMediaPlaybackState(false);
    }

}  // namespace cola
