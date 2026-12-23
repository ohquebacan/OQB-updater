#pragma once

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>

/* Dos hilos para una descarga que se instala mientras baja: el que llama a
   entregar() recibe de la red y otro usa los bytes (descomprimir y escribir en la
   SD). Entre los dos hay unos bloques de reserva, en orden. Asi una escritura
   lenta no frena la red, y al reves. */
class Relevo
{
public:
    using Recibir = std::function<bool(const std::uint8_t*, std::size_t)>;

    // `cancelado`: si pasa a true, lo que quede en la reserva se tira.
    // `alEmpezar`: lo primero que corre en el hilo que escribe.
    Relevo(const Recibir& recibir, std::function<bool()> cancelado, std::function<void()> alEmpezar, std::size_t tamBloque = 512 * 1024, std::size_t cuantos = 16)
        : recibir(recibir), cancelado(std::move(cancelado)), alEmpezar(std::move(alEmpezar))
    {
        try {
            this->bloques.resize(cuantos);
            for (auto& b : this->bloques) b.datos.resize(tamBloque);
            this->hilo = std::thread([this] { this->bucle(); });
        }
        catch (...) {
            // Sin memoria o sin hilo: todo en el mismo, como antes.
            this->bloques.clear();
            this->directo = true;
        }
    }
    ~Relevo() { this->terminar(); }
    Relevo(const Relevo&) = delete;
    Relevo& operator=(const Relevo&) = delete;

    // Desde el hilo de la red. false: el otro lado fallo, hay que cortar.
    bool entregar(const std::uint8_t* d, std::size_t n)
    {
        if (this->directo) {
            if (!this->malo && !this->usar(d, n)) this->malo = true;
            return !this->malo;
        }
        while (n > 0) {
            Bloque& b = this->bloques[this->escribe];
            if (this->nuevo) {
                std::unique_lock<std::mutex> l(this->candado);
                if (this->llenos == this->bloques.size() && !this->malo) {
                    const auto t = Reloj::now();
                    this->hayLugar.wait(l, [this] { return this->llenos < this->bloques.size() || this->malo; });
                    this->esperaSd += segundos(t);
                }
                if (this->malo) return false;
                b.usado = 0;
                this->nuevo = false;
            }
            const std::size_t k = std::min(n, b.datos.size() - b.usado);
            std::memcpy(b.datos.data() + b.usado, d, k);
            b.usado += k;
            d += k;
            n -= k;
            if (b.usado == b.datos.size()) this->pasar();
        }
        return true;
    }

    /* Pasa lo que quede, espera al otro hilo y dice si uso todo. Despues de
       esto ya nadie toca lo que usa `recibir`. */
    bool terminar()
    {
        if (this->hilo.joinable()) {
            if (!this->nuevo && this->bloques[this->escribe].usado > 0) this->pasar();
            {
                std::lock_guard<std::mutex> l(this->candado);
                this->fin = true;
            }
            this->hayDatos.notify_one();
            this->hilo.join();
        }
        return !this->malo;
    }

    // Segundos, para el registro. Se leen despues de terminar().
    double esperaSd = 0;   // la red parada porque la reserva estaba llena
    double esperaRed = 0;  // el que escribe parado porque no habia datos
    double trabajo = 0;    // descomprimir y escribir
    bool enDosHilos() const { return !this->directo; }

private:
    using Reloj = std::chrono::steady_clock;
    struct Bloque {
        std::vector<std::uint8_t> datos;
        std::size_t usado = 0;
    };

    const Recibir& recibir;
    std::function<bool()> cancelado;
    std::function<void()> alEmpezar;
    std::vector<Bloque> bloques;
    std::size_t escribe = 0, lee = 0, llenos = 0;
    bool nuevo = true, directo = false, fin = false, malo = false;
    std::mutex candado;
    std::condition_variable hayDatos, hayLugar;
    std::thread hilo;

    static double segundos(Reloj::time_point desde) { return std::chrono::duration<double>(Reloj::now() - desde).count(); }

    bool usar(const std::uint8_t* d, std::size_t n)
    {
        const auto t = Reloj::now();
        bool bien = false;
        try {
            bien = this->recibir(d, n);
        }
        catch (...) {
        }
        this->trabajo += segundos(t);
        return bien;
    }

    void pasar()
    {
        {
            std::lock_guard<std::mutex> l(this->candado);
            ++this->llenos;
        }
        this->escribe = (this->escribe + 1) % this->bloques.size();
        this->nuevo = true;
        this->hayDatos.notify_one();
    }

    void bucle()
    {
        if (this->alEmpezar) this->alEmpezar();
        for (;;) {
            {
                std::unique_lock<std::mutex> l(this->candado);
                if (this->llenos == 0 && !this->fin) {
                    const auto t = Reloj::now();
                    this->hayDatos.wait(l, [this] { return this->llenos > 0 || this->fin; });
                    this->esperaRed += segundos(t);
                }
                if (this->llenos == 0) return;
            }
            const Bloque& b = this->bloques[this->lee];
            const bool bien = !this->cancelado() && this->usar(b.datos.data(), b.usado);
            {
                std::lock_guard<std::mutex> l(this->candado);
                if (!bien) this->malo = true;
                --this->llenos;
            }
            this->hayLugar.notify_one();
            if (!bien) return;
            this->lee = (this->lee + 1) % this->bloques.size();
        }
    }
};
