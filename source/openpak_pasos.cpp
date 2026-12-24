#include "openpak_pasos.hpp"

#include <algorithm>
#include <cmath>

#include "actividad.hpp"
#include "led.hpp"
#include "openpak_tab.hpp"
#include "oqb_theme.hpp"
#include "progress_event.hpp"
#include "texto_marcado.hpp"
#include "utils.hpp"

namespace i18n = brls::i18n;
using namespace i18n::literals;
using vista::Pincel;

namespace openpakPasos {

    namespace {

        std::string t(const std::string& clave) { return i18n::getStr("menus/openpak/" + clave); }

        // Las mitades del logo, en blanco para teñirlas. Una vez por sesión.
        int pieza(NVGcontext* vg, bool verde, bool borde)
        {
            static int ids[4] = {-1, -1, -1, -1};
            int& id = ids[verde * 2 + borde];
            if (id < 0) id = std::max(0, nvgCreateImage(vg, (std::string("romfs:/openpak/pieza_") + (verde ? "verde" : "blanca") + (borde ? "_borde" : "") + ".png").c_str(), NVG_IMAGE_GENERATE_MIPMAPS));
            return id;
        }

        void imagen(const Pincel& p, int id, float x, float y, float lado, float desde, NVGcolor c)
        {
            if (id <= 0 || desde >= 1.0f) return;
            NVGpaint tinta = nvgImagePattern(p.vg, x, y, lado, lado, 0, id, 1.0f);
            tinta.innerColor = tinta.outerColor = c;
            nvgBeginPath(p.vg);
            nvgRect(p.vg, x, y + lado * desde, lado, lado * (1.0f - desde));
            nvgFillPaint(p.vg, tinta);
            nvgFill(p.vg);
        }

        // Título, línea de abajo y las filas, a la derecha.
        void columna(const Pincel& p, const std::string& titulo, const std::string& etiqueta, bool bien, const std::string& sub, const std::vector<Fila>& filas, float ancho)
        {
            const float x = 530.0f;
            const NVGcolor ce = bien ? p.verde : p.dorado;
            const float pw = etiqueta.empty() ? 0.0f : p.pildora(0, 0, etiqueta, ce, false) + 18.0f;
            const float libre = ancho - pw;
            const float w = std::min(libre, p.mide(titulo, 28.0f));
            p.izq(x, 166.0f, titulo, 28.0f, p.texto, libre);
            if (pw > 0.0f) p.pildora(x + w + 18.0f, 166.0f, etiqueta, ce);
            p.izq(x, 200.0f, sub, 18.0f, p.tenue, ancho);

            float y = 236.0f;
            int n = 0;
            for (const Fila& f : filas) {
                const float cy = y + 42.0f, apagado = f.marca == Marca::Luego ? 0.5f : 1.0f;
                p.raya(x, y, 620.0f);
                ++n;
                if (f.marca == Marca::Hecha) p.visto(554.0f, cy, 22.0f);
                else if (f.marca == Marca::Toca) p.numero(554.0f, cy, n);
                else {
                    p.punto(554.0f, cy, 22.0f, Pincel::suave(p.tenue, 0.15f));
                    p.centro(554.0f, cy, std::to_string(n), 21.0f, Pincel::suave(p.claro, apagado), 40.0f);
                }
                p.izq(600.0f, cy - 14.0f, f.titulo, 21.0f, Pincel::suave(p.texto, apagado), 550.0f);
                p.izq(600.0f, cy + 14.0f, f.sub, 17.0f, Pincel::suave(p.tenue, apagado), 550.0f);
                y += 84.0f;
            }
        }

        void logoGrande(const Pincel& p, const Datos& d, float lleno = 0.0f)
        {
            dibujarLogo(p, 105.0f, 125.0f, 390.0f, d.logo, lleno);
        }

        constexpr float BOTON = 714.0f, BOTON_Y = 560.0f;

    }  // namespace

    void dibujarLogo(const Pincel& p, float x, float y, float lado, const Logo& logo, float lleno)
    {
        NVGcolor verde = OpenPakTab::colorTitulos();
        verde.a *= p.alfa;
        const NVGcolor tonos[2] = {p.texto, verde};
        for (int i = 0; i < 2; ++i) {
            const NVGcolor c = tonos[i];
            const int id = pieza(p.vg, i == 1, false);
            if (logo[i] == Pieza::Hecha) {
                imagen(p, id, x, y, lado, 0.0f, c);
                continue;
            }
            imagen(p, id, x, y, lado, 0.0f, Pincel::suave(c, 0.12f));
            if (logo[i] != Pieza::Toca) continue;
            imagen(p, pieza(p.vg, i == 1, true), x, y, lado, 0.0f, c);
            // Donde empieza y termina cada mitad dentro de la imagen.
            const float arriba = i == 0 ? 0.195f : 0.121f, abajo = i == 0 ? 0.879f : 0.805f;
            if (lleno > 0.0f) imagen(p, id, x, y, lado, abajo - (abajo - arriba) * std::min(1.0f, lleno), c);
        }
        // Los dos puntos, la cuenta.
        const float r = lado * 0.0675f;
        const float puntos[2][2] = {{0.576f, 0.445f}, {0.424f, 0.555f}};
        for (int i = 0; i < 2; ++i) {
            const float cx = x + lado * puntos[i][0], cy = y + lado * puntos[i][1];
            p.punto(cx, cy, r, logo[2] == Pieza::Hecha ? tonos[i] : Pincel::suave(tonos[i], 0.12f));
            if (logo[2] != Pieza::Toca) continue;
            const float grosor = std::max(1.5f, lado * 0.0075f);
            nvgBeginPath(p.vg);
            nvgCircle(p.vg, cx, cy, r - grosor / 2);
            nvgStrokeColor(p.vg, tonos[i]);
            nvgStrokeWidth(p.vg, grosor);
            nvgStroke(p.vg);
        }
    }

    void Marco::draw(NVGcontext* vg, int x, int y, unsigned width, unsigned height, brls::Style* style, brls::FrameContext* ctx)
    {
        // Sin los puntos de las etapas: aquí cuentan los pasos.
        brls::AppletFrame::draw(vg, x, y, width, height, style, ctx);
        const float cy = y + style->AppletFrame.headerHeightRegular / 2.0f;
        const float ancho = 34.0f, hueco = 12.0f;
        float px = x + width - 60.0f - ancho * 3 - hueco * 2;
        nvgFontFaceId(vg, ctx->fontStash->regular);
        nvgFontSize(vg, 18.0f);
        nvgTextAlign(vg, NVG_ALIGN_RIGHT | NVG_ALIGN_MIDDLE);
        nvgFillColor(vg, this->a(ctx->theme->descriptionColor));
        nvgBeginPath(vg);
        nvgText(vg, px - hueco, cy + 1.0f, i18n::getStr("menus/openpak/pa_de", std::to_string(this->paso + 1)).c_str(), nullptr);
        for (int i = 0; i < 3; ++i) {
            nvgBeginPath(vg);
            nvgRoundedRect(vg, px, cy - 4.0f, ancho, 8.0f, 4.0f);
            // Como en la portada: lo que falta, en coral; el de esta pantalla, más vivo.
            NVGcolor c = this->logo[i] == Pieza::Hecha ? oqb::verdeTexto() : OpenPakTab::colorAviso();
            if (this->logo[i] != Pieza::Hecha && i != this->paso) c.a = 0.35f;
            nvgFillColor(vg, this->a(c));
            nvgFill(vg);
            px += ancho + hueco;
        }
    }

    Antes::Antes(brls::StagedAppletFrame* frame, Datos datos) : frame(frame), d(std::move(datos))
    {
        this->accion(this->d.boton, brls::Key::A, [this] { this->seguir(); });
    }

    void Antes::willAppear(bool resetState)
    {
        this->desde = std::chrono::steady_clock::now();
        Vista::willAppear(resetState);
    }

    void Antes::seguir()
    {
        // El toque que abrió esta pantalla no debe pasarla.
        if (std::chrono::steady_clock::now() - this->desde < std::chrono::milliseconds(700)) return;
        this->frame->nextStage();
    }

    void Antes::pintar(const Pincel& p)
    {
        logoGrande(p, this->d);
        p.centro(300.0f, 524.0f, this->d.pie, 17.0f, p.tenue, 350.0f);
        columna(p, this->d.titulo, "", true, this->d.sub, this->d.filas, 620.0f);
        p.boton(BOTON, BOTON_Y, this->d.boton, true);
        this->toque(BOTON - 178.0f, BOTON_Y - 28.0f, 356.0f, 56.0f, [this] { this->seguir(); });
    }

    Durante::Durante(brls::StagedAppletFrame* frame, Datos datos, worker_func_t trabajo, Mirar mirar)
        : WorkerPage(frame, "menus/openpak/working"_i18n, trabajo), d(std::move(datos)), mirar(std::move(mirar))
    {
    }

    void Durante::dibujarTrabajo(NVGcontext* vg, brls::FrameContext* ctx)
    {
        std::string izq, der;
        const float barra = this->medir(izq, der);
        // Nunca hacia atrás: la barra vuelve a cero entre la descarga y la copia.
        this->total = std::clamp(std::max(this->total, this->mirar(barra, this->d.filas)), 0.0f, 1.0f);

        const auto ahora = std::chrono::steady_clock::now();
        if (ahora - this->cambio >= std::chrono::milliseconds(150)) {
            std::string nueva;
            if (actividad::siguiente(nueva)) {
                this->linea = nueva;
                this->cambio = ahora;
            }
        }

        nvgSave(vg);
        const Pincel p = Pincel::de(vg, ctx, this);
        nvgTranslate(vg, this->x - 30.0f, this->y - 88.0f);
        logoGrande(p, this->d, this->total);
        const int grande = vista::letraGrande(vg);
        if (grande >= 0) nvgFontFaceId(vg, grande);
        p.centro(300.0f, 535.0f, std::to_string((int)(this->total * 100.0f)) + "%", 58.0f, p.texto, 350.0f);
        nvgFontFaceId(vg, ctx->fontStash->regular);
        columna(p, this->d.titulo, "", true, this->d.sub, this->d.filas, 620.0f);
        nvgFontSize(vg, 17.0f);
        p.izq(530.0f, 530.0f, marcado::cortar(vg, this->linea, 610.0f), 17.0f, p.claro, 620.0f);
        // Al terminar la descarga, su velocidad ya no dice nada.
        const bool bajando = ProgressEvent::instance().getNow() < ProgressEvent::instance().getTotal();
        if (bajando && !der.empty()) p.izq(530.0f, 560.0f, izq + "  ·  " + der, 17.0f, p.tenue, 620.0f);
        nvgRestore(vg);
    }

    Despues::Despues(Datos datos, std::function<std::string()> error) : d(std::move(datos)), leerError(std::move(error))
    {
        this->accion(this->d.boton, brls::Key::A, [this] { this->aceptar(); });
        this->accion(t("pa_luego"), brls::Key::B, [this] { this->volver(); });
    }

    void Despues::aceptar()
    {
        if (!this->leido) return;
        if (!this->error.empty()) this->volver();
        else ConfirmPage_AmsUpdate::reiniciar(util::isErista());
    }

    void Despues::volver()
    {
        // Con la luz de «hay que reiniciar» no: sigue haciendo falta.
        if (!this->error.empty()) led::apagar();
        brls::Application::popView();
    }

    void Despues::pintar(const Pincel& p)
    {
        // Al aparecer, no al construirse: el flujo se arma antes de trabajar.
        if (!this->leido) {
            this->leido = true;
            this->error = this->leerError ? this->leerError() : "";
            if (this->error.empty()) led::reinicio();
            else {
                led::error();
                this->d.logo[this->d.paso] = Pieza::Toca;
                this->ayuda(brls::Key::A, "menus/common/back"_i18n);
                this->ayuda(brls::Key::B, "menus/common/back"_i18n);
            }
        }
        logoGrande(p, this->d);
        p.centro(300.0f, 524.0f, this->d.pie, 17.0f, p.tenue, 350.0f);
        const bool mal = !this->error.empty();
        if (mal) {
            p.izq(530.0f, 166.0f, t("pa_mal"), 28.0f, p.rojo, 620.0f);
            p.raya(530.0f, 206.0f, 620.0f);
            p.parrafo(530.0f, 226.0f, this->error + "\n\n" + t("pa_mal_sub"), 19.0f, p.claro, 620.0f, 28.0f);
        }
        else columna(p, this->d.titulo, "", true, this->d.sub, this->d.filas, 620.0f);
        p.boton(BOTON, BOTON_Y, mal ? "menus/common/back"_i18n : this->d.boton, true);
        this->toque(BOTON - 178.0f, BOTON_Y - 28.0f, 356.0f, 56.0f, [this] { this->aceptar(); });
    }

    Cuenta::Cuenta(Datos datos, const std::string& url, const std::string& web, const std::string& etiqueta, bool vinculada, std::function<void()> alPulsar)
        : d(std::move(datos)), qr(url), web(web), etiqueta(etiqueta), vinculada(vinculada), alPulsar(std::move(alPulsar)), grande(!vinculada)
    {
        if (!this->d.boton.empty()) this->accion(this->d.boton, brls::Key::A, this->alPulsar);
        if (vinculada)
            this->accion(t("pa_ver_codigo"), brls::Key::Y, [this] {
                this->grande = !this->grande;
                this->ayuda(brls::Key::Y, t(this->grande ? "pa_ver_menos" : "pa_ver_codigo"));
            });
        else if (this->d.boton.empty()) this->accion(t("cu_ver_como"), brls::Key::A, abrirGuia);
    }

    void Cuenta::pintar(const Pincel& p)
    {
        if (this->grande) {
            this->qr.dibujar(p, 130.0f, 150.0f, 340.0f);
            p.centro(300.0f, 524.0f, this->web, 19.0f, p.acento, 350.0f);
            // El logo, pequeño, a la derecha del título.
            dibujarLogo(p, 1055.0f, 126.0f, 106.0f, this->d.logo);
        }
        else {
            dibujarLogo(p, 135.0f, 112.0f, 330.0f, this->d.logo);
            // El código sigue a mano, para entrar a la cuenta.
            const float lado = 132.0f, y = 434.0f;
            const float ancho = std::min(170.0f, std::max(p.mide(this->web, 19.0f), p.mide(this->d.pie, 16.0f)));
            const float x = 300.0f - (lado + 20.0f + ancho) / 2;
            this->qr.dibujar(p, x, y, lado);
            p.izq(x + lado + 20.0f, y + lado / 2 - 13.0f, this->web, 19.0f, p.acento, 170.0f);
            p.izq(x + lado + 20.0f, y + lado / 2 + 14.0f, this->d.pie, 16.0f, p.tenue, 170.0f);
        }
        columna(p, this->d.titulo, this->etiqueta, this->vinculada, this->d.sub, this->d.filas, this->grande ? 510.0f : 620.0f);
        if (!this->vinculada && this->d.boton.empty()) {
            // El paso 2, resaltado, con lo que abre la guía.
            const float y = 324.0f, h = 76.0f, der = 1150.0f;
            p.borde(512.0f, y, der - 512.0f + 8.0f, h, 12.0f, p.acento, 2.0f);
            const std::string ver = "\uE0E0 " + t("cu_ver_como");
            const float w = p.pildora(0, 0, ver, p.acento, false);
            p.pildora(der - 14.0f - w, y + h / 2, ver, p.acento);
            this->toque(512.0f, y, der - 504.0f, h, abrirGuia);
            return;
        }
        if (this->d.boton.empty()) return;
        p.boton(BOTON, BOTON_Y, this->d.boton, true);
        this->toque(BOTON - 178.0f, BOTON_Y - 28.0f, 356.0f, 56.0f, this->alPulsar);
    }

    void Guia::pintar(const Pincel& p)
    {
        p.izq(130.0f, 140.0f, t("gu_titulo"), 28.0f, p.texto);
        p.izq(130.0f, 176.0f, t("gu_sub"), 18.0f, p.tenue);
        const NVGcolor fondo = Pincel::suave(p.claro, 0.08f), linea = Pincel::suave(p.claro, 0.18f);
        for (int i = 0; i < 4; ++i) {
            const float x = 130.0f + i * 262.0f, y = 210.0f, w = 242.0f, h = 160.0f, cx = x + w / 2;
            p.rect(x, y, w, h, 14.0f, fondo);
            if (i == 0) {
                // Ajustes del sistema › Usuarios › Vincular cuenta Nintendo.
                p.izq(x + 14.0f, y + 20.0f, t("gu_ajustes"), 13.0f, p.tenue, w - 28.0f);
                p.borde(x + 14.0f, y + 36.0f, 92.0f, 26.0f, 6.0f, p.acento, 2.0f);
                p.izq(x + 22.0f, y + 49.0f, t("gu_usuarios"), 14.0f, p.texto, 80.0f);
                for (int k = 0; k < 3; ++k) p.rect(x + 22.0f, y + 76.0f + k * 22.0f, 60.0f, 8.0f, 4.0f, linea);
                p.rect(x + 116.0f, y + 36.0f, w - 130.0f, 26.0f, 6.0f, linea);
                p.izq(x + 124.0f, y + 49.0f, t("gu_tu_usuario"), 14.0f, p.texto, w - 146.0f);
                p.borde(x + 116.0f, y + 72.0f, w - 130.0f, 46.0f, 6.0f, p.acento, 2.0f);
                p.parrafo(x + 124.0f, y + 78.0f, t("gu_vincular"), 13.0f, p.texto, w - 146.0f, 17.0f);
            }
            else if (i == 1) {
                p.centro(cx, y + 28.0f, "OpenPak", 15.0f, p.acento, w);
                p.rect(cx - 46.0f, y + 46.0f, 92.0f, 92.0f, 8.0f, p.texto);
                for (int a = 0; a < 3; ++a)
                    for (int b = 0; b < 3; ++b)
                        if ((a + b) % 2 == 0) p.rect(cx - 38.0f + a * 26.0f, y + 54.0f + b * 26.0f, 24.0f, 24.0f, 3.0f, Pincel::suave(p.tenue, 0.9f));
            }
            else if (i == 2) {
                p.borde(cx - 40.0f, y + 14.0f, 80.0f, 132.0f, 14.0f, Pincel::suave(p.claro, 0.4f), 3.0f);
                p.centro(cx, y + 42.0f, "OpenPak", 12.0f, p.acento, 70.0f);
                p.rect(cx - 28.0f, y + 60.0f, 56.0f, 10.0f, 3.0f, linea);
                p.rect(cx - 28.0f, y + 78.0f, 56.0f, 10.0f, 3.0f, linea);
                p.rect(cx - 28.0f, y + 98.0f, 56.0f, 18.0f, 9.0f, p.acento);
            }
            else {
                p.centro(cx, y + 62.0f, "482 913", 36.0f, p.texto, w);
                p.pildora(cx - p.pildora(0, 0, t("gu_aceptar"), p.acento, false) / 2, y + 112.0f, t("gu_aceptar"), p.acento);
            }
            const std::string n = std::to_string(i + 1);
            if (i == 0) p.numero(x + 16.0f, y + h + 32.0f, 1);
            else {
                p.punto(x + 16.0f, y + h + 32.0f, 16.0f, Pincel::suave(p.tenue, 0.15f));
                p.centro(x + 16.0f, y + h + 32.0f, n, 16.0f, p.claro, 30.0f);
            }
            p.izq(x + 42.0f, y + h + 32.0f, t("gu_" + n), 18.0f, p.texto, w - 42.0f);
            p.parrafo(x, y + h + 56.0f, t("gu_" + n + "b"), 15.0f, p.tenue, w, 21.0f);
        }
        p.parrafo(130.0f, 572.0f, t("gu_nuevo"), 15.0f, p.tenue, 1020.0f, 21.0f);
    }

    void abrirGuia() { vista::abrir(t("gu_ventana"), new Guia()); }

}  // namespace openpakPasos
