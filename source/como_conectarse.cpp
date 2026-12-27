#include "como_conectarse.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <memory>
#include <numeric>
#include <random>
#include <utility>

#include "paginas_comunes.hpp"
#include "remoto_dibujo.hpp"

namespace i18n = brls::i18n;
using namespace i18n::literals;
using namespace remoto;

namespace {
    using comoConectarse::Fuente;
    using comoConectarse::Sala;

    constexpr const char DESCARGAS[] = "https://github.com/ohquebacan/NX-Remote-Play/releases/latest";

    // La página publicada: con el ID y la clave detrás del «#», que el navegador no manda a ningún sitio.
    constexpr const char PAGINA[] = "https://ohquebacan.github.io/NX-Remote-Play/#s=";

    enum { Android, Windows, Mac, IPhone, Switch, EQUIPOS };
    struct Equipo {
        const char* nombre;  // el de sus imágenes y sus textos (c_<nombre>_...)
        const char* url;     // lo que abre su código; nullptr si no hay nada que bajar (el de un teléfono sale de la sala)
    };
    constexpr Equipo LISTA[EQUIPOS] = {{"android", nullptr}, {"windows", DESCARGAS}, {"mac", DESCARGAS}, {"iphone", nullptr}, {"switch", nullptr}};

    // Un teléfono no instala nada: entra por la página, directo a la consola.
    bool telefono(int equipo) { return equipo == Android || equipo == IPhone; }

    std::string texto(int equipo, const char* cual) { return t(fmt::format("c_{}_{}", LISTA[equipo].nombre, cual)); }

    // Un paso: su título y lo que explica. Los de un teléfono dependen de cómo está la sala.
    struct Paso {
        std::string titulo, sub;
        bool hecho = false;
    };
    Paso paso(int equipo, int n, Sala::Estado estado)
    {
        const std::string num = std::to_string(n);
        if (!telefono(equipo)) return {texto(equipo, num.c_str()), texto(equipo, (num + "b").c_str())};
        const bool vieja = estado == Sala::Vieja;
        if (n == 1 && estado == Sala::Abierta) return {t("c_abierta"), t("c_tel_1_abierta"), true};
        if (n == 1 && !vieja) return {t("c_tel_1"), t(estado == Sala::Cerrada ? "c_tel_1b" : estado == Sala::SinServicio ? "c_tel_1_reinicia" : "c_tel_1_abriendo")};
        const std::string clave = "c_tel_" + num + (vieja && n < 3 ? "_vieja" : "");
        return {t(clave), t(clave + "b")};
    }

    // La sala, consultada una vez por segundo entre todas las ventanas de aquí.
    class Mirador
    {
    public:
        explicit Mirador(Fuente fuente) : fuente(std::move(fuente)) {}
        const Sala& mirar()
        {
            const auto ahora = std::chrono::steady_clock::now();
            if (ahora - this->ultima > std::chrono::seconds(1)) {
                this->ultima = ahora;
                this->sala = this->fuente.mirar();
            }
            return this->sala;
        }
        void abrir()
        {
            this->fuente.abrir();
            this->ultima = {};
        }
        const Fuente fuente;

    private:
        Sala sala;
        std::chrono::steady_clock::time_point ultima{};
    };

    // El código con el que un teléfono entra a la sala, rehecho cuando cambian el ID o la clave. Nada si todavía no puede entrar.
    class QrSala
    {
    public:
        const vista::Qr* de(const Sala& sala)
        {
            if (sala.telefono != Sala::Abierta) return nullptr;
            const std::string codigo = sala.id + sala.clave;
            if (!this->qr || codigo != this->puesto) {
                this->puesto = codigo;
                this->qr = std::make_unique<vista::Qr>(PAGINA + codigo);
            }
            return this->qr.get();
        }

    private:
        std::string puesto;
        std::unique_ptr<vista::Qr> qr;
    };

    // Una ventana sin título ni raya arriba: la vista ocupa todo menos la barra de abajo.
    class Marco : public brls::AppletFrame
    {
    public:
        explicit Marco(brls::View* v) : AppletFrame(true, true), vista(v)
        {
            this->headerStyle = static_cast<brls::HeaderStyle>(-1);  // ninguno de los dos: no dibuja cabecera
            this->setContentView(v);
        }

    protected:
        void layout(NVGcontext* vg, brls::Style* style, brls::FontStash* stash) override
        {
            this->vista->setBoundaries(this->x + this->leftPadding, this->y, this->width - this->leftPadding - this->rightPadding, this->height - style->AppletFrame.footerHeight);
            AppletFrame::layout(vg, style, stash);
        }

    private:
        brls::View* const vista;
    };

    // El ID y la clave, en teclas.
    void pintarCodigos(const vista::Pincel& p, const Sala& sala, float x, float y)
    {
        const NVGcolor orilla = vista::Pincel::suave(celeste(), p.alfa);
        const std::pair<const char*, const std::string&> grupos[2] = {{"id", sala.id}, {"clave", sala.clave}};
        for (const auto& [nombre, codigo] : grupos) {
            conLetra(p, -1, 1.5f, [&, n = nombre] { p.izq(x, y, t(n), 13.0f, orilla, 190.0f); });
            for (size_t i = 0; i < codigo.size(); ++i) {
                const float tx = x + i * 39.0f;
                p.rect(tx, y + 13.0f, 34.0f, 42.0f, 7.0f, vista::Pincel::suave(p.sobreAcento, 0.80f));
                p.borde(tx, y + 13.0f, 34.0f, 42.0f, 7.0f, vista::Pincel::suave(orilla, 0.70f), 1.2f);
                conLetra(p, vista::letraGrande(p.vg), 0.0f, [&, &c = codigo] { p.centro(tx + 17.0f, y + 36.0f, std::string(1, c[i]), 32.0f, p.texto, 32.0f); });
            }
            x += 222.0f;
        }
    }

    // Qué juego sale en la pantalla de cada equipo (1 a 5): al azar cada vez que se abre, sin repetir.
    using Escenas = std::array<int, EQUIPOS>;
    Escenas sortear()
    {
        Escenas e;
        std::iota(e.begin(), e.end(), 1);
        std::mt19937_64 motor(std::chrono::system_clock::now().time_since_epoch().count());
        std::shuffle(e.begin(), e.end(), motor);
        return e;
    }

    /* El equipo con el juego puesto en su pantalla. Los marcos están dibujados en
       una caja de 240 x 140; la Switch, que está de lado, ya trae el juego puesto. */
    void pintarEquipo(const vista::Pincel& p, int equipo, int escena, float x, float y, float w, bool grande = false)
    {
        const float k = w / 240.0f;
        if (equipo == Switch) return imagen(p, fmt::format("eq_switch_{}", escena), x, y, w, 140.0f * k);
        // El marco del iPhone ya es grande: no tiene otro.
        imagen(p, fmt::format("eq_{}{}", LISTA[equipo].nombre, grande && equipo != IPhone ? "_g" : ""), x, y, w, 140.0f * k);

        const int id = textura(p.vg, fmt::format("esc_{}.jpg", escena), NVG_IMAGE_GENERATE_MIPMAPS);
        if (id <= 0) return;
        const bool celular = telefono(equipo);
        // El teléfono es más ancho que el juego: se recorta un poco por arriba y por abajo.
        const float px = x + (celular ? 13.5f : 36.0f) * k, py = y + (celular ? 21.5f : 14.7f) * k;
        const float pw = (celular ? 213.0f : 168.0f) * k, ph = (celular ? 95.0f : 92.5f) * k;
        const float alto = celular ? ph * 298.0f / 264.0f : ph;
        nvgBeginPath(p.vg);
        nvgRoundedRect(p.vg, px, py, pw, ph, (equipo == IPhone ? 14.0f : equipo == Android ? 9.0f : 2.0f) * k);
        nvgFillPaint(p.vg, nvgImagePattern(p.vg, px, py - (alto - ph) / 2, pw, alto, 0, id, p.alfa));
        nvgFill(p.vg);

        // El reflejo del vidrio.
        nvgBeginPath(p.vg);
        nvgMoveTo(p.vg, px + pw * 0.55f, py);
        nvgLineTo(p.vg, px + pw * 0.80f, py);
        nvgLineTo(p.vg, px + pw * 0.45f, py + ph);
        nvgLineTo(p.vg, px + pw * 0.20f, py + ph);
        nvgClosePath(p.vg);
        nvgFillColor(p.vg, nvgRGBAf(1.0f, 1.0f, 1.0f, 0.05f * p.alfa));
        nvgFill(p.vg);

        // La cámara queda encima del juego.
        const NVGcolor negro = vista::Pincel::suave(nvgRGB(5, 5, 6), p.alfa);
        if (equipo == IPhone) p.rect(x + 19.0f * k, y + 55.0f * k, 8.0f * k, 28.0f * k, 4.0f * k, negro);
        else if (equipo == Android) {
            p.punto(x + 23.0f * k, y + 69.0f * k, 4.0f * k, negro);
            p.punto(x + 23.0f * k, y + 69.0f * k, 1.6f * k, vista::Pincel::suave(nvgRGB(28, 43, 69), p.alfa));
        }
        else if (equipo == Mac) p.rect(x + 108.0f * k, y + 9.0f * k, 24.0f * k, 9.5f * k, 2.5f * k, negro);
    }

    // El código en grande, para leerlo de lejos.
    class Ampliado : public vista::Vista
    {
    public:
        Ampliado(int equipo, int escena, std::shared_ptr<Mirador> mirador) : Vista(30.0f, 0.0f), equipo(equipo), escena(escena), mirador(std::move(mirador)), qr(LISTA[equipo].url ? LISTA[equipo].url : "") {}

    protected:
        void pintar(const vista::Pincel& p) override
        {
            const Sala& sala = this->mirador->mirar();
            if (const vista::Qr* q = telefono(this->equipo) ? this->entrada.de(sala) : &this->qr) q->dibujar(p, 150.0f, 90.0f, 500.0f);
            conLetra(p, vista::letraGrande(p.vg), 1.0f, [&] { p.izq(730.0f, 173.0f, texto(this->equipo, "titulo"), 62.0f, p.texto, 490.0f); });
            p.izq(730.0f, 222.0f, t(telefono(this->equipo) ? "c_apunta_sala" : "c_apunta_pagina"), 20.0f, p.texto, 490.0f);
            const bool hay = sala.estado == Sala::Abierta;
            pintarEquipo(p, this->equipo, this->escena, 730.0f, hay ? 262.0f : 300.0f, 360.0f, true);
            if (hay) pintarCodigos(p, sala, 730.0f, 522.0f);
        }

    private:
        const int equipo, escena;
        const std::shared_ptr<Mirador> mirador;
        const vista::Qr qr;
        QrSala entrada;
    };

    class Pagina : public vista::Vista
    {
    public:
        Pagina(Fuente fuente, bool invitar) : Vista(30.0f, 0.0f), mirador(std::make_shared<Mirador>(std::move(fuente))), descargas(DESCARGAS), equipo(invitar ? IPhone : Android)
        {
            this->accion("", brls::Key::A, [this] { this->pulsar(); });
            // La cruceta recorre la lista; a la derecha está el botón. A hace lo mismo desde los dos lados.
            this->tecla(brls::Key::DUP, [this] { if (!this->conBoton()) this->elegir(this->equipo - 1); });
            this->tecla(brls::Key::DDOWN, [this] { if (!this->conBoton()) this->elegir(this->equipo + 1); });
            this->tecla(brls::Key::DRIGHT, [this] { this->enBoton = this->hacer() != Hacer::Nada; });
            this->tecla(brls::Key::DLEFT, [this] { this->enBoton = false; });
        }

        void willDisappear(bool resetState = false) override
        {
            this->cerrando = true;  // mientras se desvanece no vuelve a llamar al servicio
            this->mirador->fuente.soltar();
            Vista::willDisappear(resetState);
        }

    protected:
        void pintar(const vista::Pincel& p) override
        {
            if (!this->cerrando) this->sala = this->mirador->mirar();
            conLetra(p, vista::letraTitulos(p.vg), 1.0f, [&] { p.izq(56.0f, 50.0f, t("c_grande"), 40.0f, p.texto, 760.0f); });
            p.der(1222.0f, 52.0f, t("c_pregunta"), 19.0f, p.tenue, 380.0f);
            this->pintarLista(p);
            this->pintarPasos(p);
            this->pintarSala(p);
            this->ayuda(brls::Key::A, this->textoA());
        }

    private:
        // Lo que hace A (y el botón) con este equipo y la sala como está.
        enum class Hacer { Nada, Reiniciar, Actualizar, Abrir, Ampliar };
        Sala::Estado estado() const { return telefono(this->equipo) ? this->sala.telefono : this->sala.estado; }
        Hacer hacer() const
        {
            switch (this->estado()) {
                case Sala::SinServicio: return Hacer::Reiniciar;
                case Sala::Vieja: return Hacer::Actualizar;
                case Sala::Cerrada: return Hacer::Abrir;
                case Sala::Abierta:
                    if (telefono(this->equipo)) return Hacer::Ampliar;
                    break;
                default: break;
            }
            return LISTA[this->equipo].url ? Hacer::Ampliar : Hacer::Nada;
        }

        std::string textoA() const
        {
            switch (this->hacer()) {
                case Hacer::Reiniciar: return "menus/common/reboot"_i18n;
                case Hacer::Actualizar: return t("o_actualizar");
                case Hacer::Abrir: return t("abrir_sala");
                case Hacer::Ampliar: return t("c_ampliar");
                default: return "";
            }
        }

        void pulsar()
        {
            switch (this->hacer()) {
                case Hacer::Reiniciar: this->mirador->fuente.reiniciar(); break;
                case Hacer::Actualizar: this->mirador->fuente.actualizar(); break;
                case Hacer::Abrir: this->mirador->abrir(); break;
                case Hacer::Ampliar: this->ampliar(); break;
                default: break;
            }
        }

        void ampliar() { brls::Application::pushView(new Marco(new Ampliado(this->equipo, this->escenas[this->equipo], this->mirador))); }

        void elegir(int i)
        {
            this->equipo = std::clamp(i, 0, EQUIPOS - 1);
            this->enBoton = false;
        }
        // Lo elegido es el botón, si ahora hay uno (mientras se abre la sala no lo hay).
        bool conBoton() const { return this->enBoton && this->hacer() != Hacer::Nada; }

        void pintarLista(const vista::Pincel& p)
        {
            for (int i = 0; i < EQUIPOS; ++i) {
                const float y = 92.0f + i * 108.0f;
                tarjeta(p, 56.0f, y, 366.0f, 98.0f, 16.0f);
                if (i == this->equipo) {
                    if (this->conBoton()) p.borde(56.0f, y, 366.0f, 98.0f, 16.0f, vista::Pincel::suave(p.acento, 0.55f), 1.5f);
                    else elegido(p, 56.0f, y, 366.0f, 98.0f, 16.0f);
                }
                // La manzana es blanca: en el tema claro se oscurece para que se vea.
                imagen(p, std::string("ic_") + LISTA[i].nombre, 80.0f, y + 13.0f, 72.0f, 72.0f, i == Mac && !oqb::oscuro() ? nvgRGB(52, 54, 60) : nvgRGB(255, 255, 255));
                p.izq(190.0f, y + 37.0f, texto(i, "nombre"), 21.0f, p.texto, 216.0f);
                p.izq(190.0f, y + 64.0f, texto(i, "que"), 15.0f, p.tenue, 216.0f);
                this->toque(56.0f, y, 366.0f, 98.0f, [this, i] { this->elegir(i); });
            }
        }

        void pintarPasos(const vista::Pincel& p)
        {
            const Equipo& e = LISTA[this->equipo];
            const NVGcolor ce = vista::Pincel::suave(celeste(), p.alfa);
            ficha(p, 446.0f, 92.0f, 778.0f, 530.0f, true, 1080.0f, 240.0f, 220.0f);
            const vista::Qr* const qr = telefono(this->equipo) ? this->entrada.de(this->sala) : e.url ? &this->descargas : nullptr;
            const float libre = (qr ? 950.0f : 915.0f) - 480.0f;  // hasta el código o la imagen
            conLetra(p, vista::letraGrande(p.vg), 1.0f, [&] { p.izq(480.0f, 144.0f, texto(this->equipo, "titulo"), 54.0f, p.texto, libre); });
            p.izq(480.0f, 183.0f, texto(this->equipo, "sub"), 18.0f, p.texto, libre);
            for (int i = 0; i < 3; ++i) {
                const float y = 242.0f + i * 84.0f;
                const Paso s = paso(this->equipo, i + 1, this->estado());
                if (s.hecho) p.visto(500.0f, y + 10.0f, 20.0f);
                else {
                    p.punto(500.0f, y + 10.0f, 20.0f, tono(p, AZUL, 0.22f));
                    p.borde(480.0f, y - 10.0f, 40.0f, 40.0f, 20.0f, vista::Pincel::suave(ce, 0.70f), 1.5f);
                    conLetra(p, vista::letraGrande(p.vg), 0.0f, [&] { p.centro(500.0f, y + 12.0f, std::to_string(i + 1), 26.0f, ce, 30.0f); });
                }
                p.izq(536.0f, y, s.titulo, 21.0f, p.texto, libre - 56.0f);
                p.izq(536.0f, y + 27.0f, s.sub, 16.0f, s.sub.rfind("github.com", 0) == 0 ? ce : p.tenue, libre - 56.0f);
            }
            if (!qr) {
                pintarEquipo(p, this->equipo, this->escenas[this->equipo], 926.0f, 170.0f, 274.0f);
                return;
            }
            qr->dibujar(p, 970.0f, 126.0f, 220.0f);
            this->toque(970.0f, 126.0f, 220.0f, 220.0f, [this] { this->ampliar(); });
            p.centro(1080.0f, 370.0f, t(telefono(this->equipo) ? "c_entra" : "c_pagina"), 16.0f, p.texto, 230.0f);
            pintarEquipo(p, this->equipo, this->escenas[this->equipo], 999.5f, 392.0f, 161.0f);
        }

        void pintarSala(const vista::Pincel& p)
        {
            constexpr float x = 464.0f, y = 502.0f, w = 742.0f, h = 102.0f;
            p.rect(x, y, w, h, 16.0f, vista::Pincel::suave(p.sobreAcento, 0.62f));
            p.borde(x, y, w, h, 16.0f, vista::Pincel::suave(oqb::velo(26), p.alfa), 1.0f);
            const auto escribir = [&](const char* titulo, const char* sub, NVGcolor c, float ancho) {
                p.izq(488.0f, 540.0f, t(titulo), 20.0f, p.texto, ancho);
                p.izq(488.0f, 569.0f, t(sub), 15.5f, c, ancho);
            };
            const std::string boton = this->textoA();
            const float ancho = boton.empty() ? 694.0f : 450.0f;
            const Sala::Estado estado = this->estado();
            switch (estado) {
                case Sala::SinServicio: escribir("c_reinicia", "s_reinicia_sub", p.tenue, ancho); break;
                case Sala::Vieja: escribir("c_vieja", "c_vieja_sub", p.tenue, ancho); break;
                case Sala::Cerrada: escribir("c_cerrada", "c_cerrada_sub", p.tenue, ancho); break;
                case Sala::Abriendo: escribir("c_abriendo", "s_abriendo_sub", p.tenue, ancho); break;
                case Sala::SinRed: escribir("c_abierta", "s_error_sub", p.dorado, ancho); break;
                case Sala::Abierta: pintarCodigos(p, this->sala, 488.0f, 522.0f); break;
            }
            if (!boton.empty()) {
                p.rect(960.0f, 525.0f, 220.0f, 56.0f, 28.0f, p.fuerte);
                if (this->conBoton()) p.borde(954.0f, 519.0f, 232.0f, 68.0f, 34.0f, p.texto, 2.5f);
                p.centro(1070.0f, 553.0f, boton, 21.0f, p.sobreAcento, 190.0f);
                this->toque(960.0f, 525.0f, 220.0f, 56.0f, [this] { this->pulsar(); });
            }
            else if (estado == Sala::Abierta) {
                const std::string s = t("c_pildora");
                p.pildora(1070.0f - p.pildora(0, 0, s, p.verde, false) / 2, 553.0f, s, p.verde);
            }
        }

        const std::shared_ptr<Mirador> mirador;
        const vista::Qr descargas;
        QrSala entrada;
        const Escenas escenas = sortear();
        Sala sala;
        int equipo;
        bool enBoton = false, cerrando = false;
    };
}  // namespace

namespace comoConectarse {
    void mostrar(Fuente fuente, bool invitar) { brls::Application::pushView(new Marco(new Pagina(std::move(fuente), invitar))); }
}  // namespace comoConectarse
