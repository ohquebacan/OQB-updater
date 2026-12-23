#include "paginas_comunes.hpp"

#include <algorithm>

#include "qrcodegen.h"

namespace i18n = brls::i18n;
using namespace i18n::literals;

namespace vista {

    Qr::Qr(const std::string& texto) : datos(qrcodegen_BUFFER_LEN_MAX)
    {
        std::vector<uint8_t> temp(qrcodegen_BUFFER_LEN_MAX);
        if (qrcodegen_encodeText(texto.c_str(), temp.data(), this->datos.data(), qrcodegen_Ecc_LOW, qrcodegen_VERSION_MIN,
                                 qrcodegen_VERSION_MAX, qrcodegen_Mask_AUTO, true))
            this->modulos = qrcodegen_getSize(this->datos.data());
    }

    void Qr::dibujar(const Pincel& p, float x, float y, float lado) const
    {
        if (this->modulos <= 0) return;
        // Con el alfa al cuadrado, el blanco se apaga al mismo ritmo a la vista que el resto.
        const unsigned char k = static_cast<unsigned char>(std::clamp(p.alfa * p.alfa, 0.0f, 1.0f) * 255.0f);
        const float celda = lado / (this->modulos + 8);
        p.rect(x, y, lado, lado, std::min(18.0f, celda * 3.0f), nvgRGBA(255, 255, 255, k));
        nvgBeginPath(p.vg);
        for (int fy = 0; fy < this->modulos; ++fy)
            for (int fx = 0; fx < this->modulos; ++fx)
                if (qrcodegen_getModule(this->datos.data(), fx, fy))
                    nvgRect(p.vg, x + (fx + 4) * celda, y + (fy + 4) * celda, celda + 0.4f, celda + 0.4f);
        nvgFillColor(p.vg, nvgRGBA(0, 0, 0, k));
        nvgFill(p.vg);
    }

    PaginaQr::PaginaQr(Datos datos) : d(std::move(datos)), qr(this->d.url)
    {
        if (!this->d.boton.empty()) this->accion(this->d.boton, brls::Key::A, this->d.alPulsar);
    }

    PaginaQr::~PaginaQr()
    {
        if (this->imagen > 0) nvgDeleteImage(brls::Application::getNVGContext(), this->imagen);
    }

    void PaginaQr::pintar(const Pincel& p)
    {
        this->qr.dibujar(p, 130.0f, 150.0f, 340.0f);
        p.centro(300.0f, 524.0f, this->d.pie, 19.0f, p.acento, 350.0f);

        float x = 530.0f;
        if (!this->d.icono.empty()) {
            if (this->imagen < 0) this->imagen = std::max(0, nvgCreateImage(p.vg, this->d.icono.c_str(), 0));
            if (this->imagen > 0) {
                nvgBeginPath(p.vg);
                nvgRect(p.vg, x, 154.0f, 52.0f, 52.0f);
                nvgFillPaint(p.vg, nvgImagePattern(p.vg, x, 154.0f, 52.0f, 52.0f, 0, this->imagen, p.alfa));
                nvgFill(p.vg);
                x += 70.0f;
            }
        }
        const NVGcolor ce = this->d.etiquetaBien ? p.verde : p.dorado;
        const float pw = this->d.etiqueta.empty() ? 0.0f : p.pildora(0, 0, this->d.etiqueta, ce, false) + 18.0f;
        const float libre = 1150.0f - x - pw;
        p.izq(x, 166.0f, this->d.titulo, 28.0f, p.texto, libre);
        if (pw > 0.0f) p.pildora(x + std::min(libre, p.mide(this->d.titulo, 28.0f)) + 18.0f, 166.0f, this->d.etiqueta, ce);
        p.izq(x, 200.0f, this->d.sub, 18.0f, p.tenue, 1150.0f - x);

        const float alto = this->d.boton.empty() ? 92.0f : 84.0f;
        float y = 236.0f;
        int n = 0;
        for (const Paso& paso : this->d.pasos) {
            const float tx = paso.marca == Marca::Nada ? 530.0f : 600.0f;
            p.raya(530.0f, y, 620.0f);
            ++n;
            if (paso.marca == Marca::Hecho) p.visto(554.0f, y + alto / 2, 22.0f);
            else if (paso.marca == Marca::Numero) p.numero(554.0f, y + alto / 2, n);
            p.izq(tx, y + alto / 2 - 14.0f, paso.titulo, 21.0f, p.texto, 1150.0f - tx);
            p.izq(tx, y + alto / 2 + 14.0f, paso.sub, 17.0f, p.tenue, 1150.0f - tx);
            y += alto;
        }
        if (this->d.boton.empty()) return;
        p.boton(840.0f, 560.0f, this->d.boton, true);
        this->toque(662.0f, 532.0f, 356.0f, 56.0f, this->d.alPulsar);
    }

    static NVGcolor tono(const Pincel& p, Explica::Tono t)
    {
        switch (t) {
            case Explica::Tono::Bien: return p.verde;
            case Explica::Tono::Aviso: return p.dorado;
            case Explica::Tono::Mal: return p.rojo;
            default: return p.acento;
        }
    }

    Explica::Explica(brls::StagedAppletFrame* frame, Datos datos) : frame(frame), d(std::move(datos))
    {
        this->accion(this->d.boton, brls::Key::A, [this] { this->seguir(); });
    }

    void Explica::willAppear(bool resetState)
    {
        this->desde = std::chrono::steady_clock::now();
        Vista::willAppear(resetState);
    }

    void Explica::seguir()
    {
        // El toque que abrio esta pantalla no debe pasarla.
        if (std::chrono::steady_clock::now() - this->desde < std::chrono::milliseconds(700)) return;
        this->frame->nextStage();
    }

    void Explica::pintar(const Pincel& p)
    {
        if (this->d.columnas.empty()) {
            const float pw = this->d.etiqueta.empty() ? 0.0f : p.pildora(0, 0, this->d.etiqueta, p.dorado, false) + 20.0f;
            p.izq(130.0f, 134.0f, this->d.titulo, 30.0f, p.texto, 1020.0f - pw);
            if (pw > 0.0f) p.pildora(130.0f + std::min(1020.0f - pw, p.mide(this->d.titulo, 30.0f)) + 20.0f, 134.0f, this->d.etiqueta, p.dorado);
            p.izq(130.0f, 172.0f, this->d.sub, 19.0f, p.tenue);
            float y = 212.0f;
            for (const Fila& f : this->d.filas) {
                const NVGcolor c = tono(p, f.tono);
                p.raya(130.0f, y, 1020.0f);
                p.punto(140.0f, y + 38.0f, 6.0f, c);
                p.izq(166.0f, y + 38.0f, f.titulo, 21.0f, c, 170.0f);
                p.izq(350.0f, y + 38.0f, f.texto, 19.0f, p.claro, 800.0f);
                y += 76.0f;
            }
            p.raya(130.0f, y, 1020.0f);
            if (!this->d.pregunta.empty()) {
                p.izq(130.0f, y + 34.0f, this->d.pregunta, 19.0f, p.texto);
                p.izq(130.0f, y + 63.0f, this->d.respuesta, 17.0f, p.tenue);
            }
        }
        else {
            p.parrafo(130.0f, 114.0f, this->d.sub, 22.0f, p.texto, 1020.0f, 32.0f);
            float x = 130.0f;
            for (const Columna& col : this->d.columnas) {
                const NVGcolor c = tono(p, col.tono);
                p.caja(x, 196.0f, 490.0f, 300.0f);
                p.izq(x + 26.0f, 231.0f, col.titulo, 21.0f, c, 440.0f);
                float y = 272.0f;
                for (const auto& [a, b] : col.lineas) {
                    if (col.vistos) p.visto(x + 38.0f, y + 12.0f, 11.0f, c);
                    else p.punto(x + 38.0f, y + 12.0f, 6.0f, c);
                    p.izq(x + 64.0f, y, a, 20.0f, p.texto, 404.0f);
                    p.izq(x + 64.0f, y + 27.0f, b, 16.0f, p.tenue, 404.0f);
                    y += 72.0f;
                }
                x += 530.0f;
            }
        }
        p.boton(640.0f, 597.0f, this->d.boton, true);
        this->toque(462.0f, 569.0f, 356.0f, 56.0f, [this] { this->seguir(); });
    }

    Comprobacion::Comprobacion(std::function<Datos()> leer, std::function<void()> cerrar) : leer(std::move(leer))
    {
        if (cerrar) {
            this->accion("menus/vista/volver"_i18n, brls::Key::A, cerrar);
            this->accion("brls/hints/back"_i18n, brls::Key::B, cerrar);
        }
        const auto mover = [this](int n) {
            const int filas = this->d.dosColumnas ? ((int)this->d.pruebas.size() + 1) / 2 : (int)this->d.pruebas.size();
            this->desde = std::clamp(this->desde + n, 0.0f, (float)std::max(0, filas - this->caben));
        };
        this->tecla(brls::Key::DUP, [mover] { mover(-1); });
        this->tecla(brls::Key::DDOWN, [mover] { mover(1); });
    }

    NVGcolor Comprobacion::color(const Pincel& p, Estado e)
    {
        return e == Estado::Bien ? p.verde : e == Estado::Revisar ? p.dorado : e == Estado::Mal ? p.rojo : p.tenue;
    }

    void Comprobacion::pintar(const Pincel& p)
    {
        if (!this->leido) {
            this->leido = true;
            this->d = this->leer();
        }
        const NVGcolor c = color(p, this->d.estado);
        if (this->d.estado == Estado::Bien) p.visto(154.0f, 142.0f, 24.0f);
        else p.aviso(154.0f, 142.0f, 24.0f, c);
        p.izq(200.0f, 128.0f, this->d.titulo, 28.0f, this->d.estado == Estado::Bien ? p.texto : c, 950.0f);
        // Hasta dos lineas.
        const float una = p.parrafo(0, 0, this->d.sub, 18.0f, p.tenue, 950.0f, 24.0f, false);
        p.parrafo(200.0f, 150.0f, this->d.sub, una > 48.0f ? 16.0f : 18.0f, p.tenue, 950.0f, una > 48.0f ? 20.0f : 24.0f);

        const int n = (int)this->d.pruebas.size();
        const float arriba = 218.0f;
        if (this->d.dosColumnas) {
            const int filas = (n + 1) / 2;
            this->caben = filas;
            const float alto = std::min(70.0f, 400.0f / std::max(1, filas));
            for (int i = 0; i < n; ++i) {
                const Prueba& q = this->d.pruebas[i];
                const NVGcolor qc = color(p, q.estado);
                const float x = 130.0f + (i / filas) * 530.0f, y = arriba + (i % filas) * alto;
                p.raya(x, y, 490.0f);
                p.punto(x + 10.0f, y + alto / 2, 6.0f, qc);
                const float w = p.der(x + 490.0f, y + alto / 2, q.valor, 17.0f, qc, 230.0f);
                p.izq(x + 34.0f, y + alto / 2, q.nombre, 19.0f, p.texto, 440.0f - w);
            }
            return;
        }
        const float alto = 78.0f;
        this->caben = 5;
        const int primera = (int)this->desde;
        for (int i = primera; i < n && i < primera + this->caben; ++i) {
            const Prueba& q = this->d.pruebas[i];
            const NVGcolor qc = color(p, q.estado);
            const float y = arriba + (i - primera) * alto;
            p.raya(130.0f, y, 1020.0f);
            p.punto(140.0f, y + alto / 2, 6.0f, qc);
            const float w = p.der(1150.0f, y + alto / 2, q.valor, 17.0f, qc, 260.0f);
            p.izq(166.0f, y + 27.0f, q.nombre, 20.0f, p.texto, 960.0f - w);
            p.izq(166.0f, y + 53.0f, q.detalle, 16.0f, p.tenue, 960.0f - w);
        }
        if (n > this->caben) {
            const float h = 390.0f * this->caben / n;
            p.rect(1168.0f, arriba + (390.0f - h) * primera / (n - this->caben), 4.0f, h, 2.0f, Pincel::suave(p.tenue, 0.55f));
        }
    }

    Temas::Temas(std::vector<Tema> t, bool numeros, int inicial) : temas(std::move(t)), numeros(numeros)
    {
        this->tocarAbre = false;
        this->elegida = std::clamp(inicial, 0, std::max(0, (int)this->temas.size() - 1));
    }

    void Temas::fila(const Pincel& p, int i, float y, bool con)
    {
        const Tema& t = this->temas[i];
        const float cy = y + std::min(64.0f, 512.0f / std::max(1, this->total()) < 52.0f ? 64.0f : 512.0f / std::max(1, this->total())) / 2;
        float x = 136.0f;
        if (this->numeros) {
            p.izq(x, cy, std::to_string(i + 1), 19.0f, p.acento, 30.0f);
            x += 30.0f;
        }
        const float w = t.valor.empty() ? 0.0f : p.der(480.0f, cy, t.valor, 17.0f, p.acento, 130.0f) + 14.0f;
        p.izq(x, cy, t.titulo, 19.0f, con ? p.texto : p.claro, 484.0f - x - w);
    }

    void Temas::textoLargo(const Pincel& p, float x, float y, float ancho, float hasta, const std::string& t)
    {
        float tam = 20.0f;
        while (tam > 14.0f && p.parrafo(x, y, t, tam, p.claro, ancho, tam * 1.6f, false) > hasta) tam -= 1.0f;
        p.parrafo(x, y, t, tam, p.claro, ancho, tam * 1.6f);
    }

    void Temas::detalle(const Pincel& p, const Tema& t)
    {
        p.izq(570.0f, 144.0f, t.titulo, 28.0f, p.texto, 580.0f);
        textoLargo(p, 570.0f, 176.0f, 580.0f, t.nota.empty() ? 626.0f : 582.0f, t.texto);
        if (t.nota.empty()) return;
        p.visto(582.0f, 604.0f, 12.0f);
        p.izq(606.0f, 604.0f, t.nota, 17.0f, p.verde, 544.0f);
    }

    void Temas::pintar(const Pincel& p)
    {
        const int n = std::max(1, this->total());
        float alto = std::min(64.0f, 512.0f / n);
        if (alto < 52.0f) alto = 64.0f;
        this->lista(p, {128.0f, 112.0f, 360.0f, alto, (int)(512.0f / alto + 0.01f)});
        p.rayaVertical(530.0f, 112.0f, 512.0f);
        if (this->elegida < this->total()) this->detalle(p, this->temas[this->elegida]);
    }

}  // namespace vista
