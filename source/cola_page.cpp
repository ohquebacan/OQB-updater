#include "cola_page.hpp"

#include <algorithm>
#include <cmath>

#include "cola.hpp"
#include "confirm_page.hpp"
#include "icono_carga.hpp"
#include "worker_page.hpp"
#include "oqb_theme.hpp"
#include "ventana_aviso.hpp"

#include <switch.h>
#include <fstream>
#include <chrono>

namespace i18n = brls::i18n;
using namespace i18n::literals;

namespace {

    std::string mb(double b)
    {
        char t[32];
        if (b >= 1024.0 * 1024 * 1024)
            snprintf(t, sizeof(t), "%.2f GB", b / (1024.0 * 1024 * 1024));
        else
            snprintf(t, sizeof(t), "%.1f MB", b / (1024.0 * 1024));
        return t;
    }

    void texto(NVGcontext* vg, float x, float y, const std::string& s, float tam, NVGcolor c, int alinear = NVG_ALIGN_LEFT)
    {
        nvgFontSize(vg, tam);
        nvgFillColor(vg, c);
        nvgTextAlign(vg, alinear | NVG_ALIGN_TOP);
        nvgBeginPath(vg);
        nvgText(vg, x, y, s.c_str(), nullptr);
    }

    std::string cortar(NVGcontext* vg, const std::string& t, float ancho)
    {
        if (nvgTextBounds(vg, 0, 0, t.c_str(), nullptr, nullptr) <= ancho) return t;
        std::string s = t;
        while (!s.empty()) {
            while (!s.empty() && (static_cast<unsigned char>(s.back()) & 0xC0) == 0x80) s.pop_back();
            if (!s.empty()) s.pop_back();
            const std::string prueba = s + "…";
            if (nvgTextBounds(vg, 0, 0, prueba.c_str(), nullptr, nullptr) <= ancho) return prueba;
        }
        return "…";
    }

    /* Pantalla negra mientras baja un port (como en Bacán Shop): negra con una
       Trifuerza tenue que respira y cambia de lugar cada minuto (para no marcar
       una OLED), o con la luz apagada del todo. Cualquier boton la enciende, y
       se enciende sola cuando ese trabajo termina. */
    const char PREF_PANTALLA[] = "/config/aio-switch-updater/pantalla_descarga.txt";

    std::string prefPantalla()
    {
        std::ifstream f(PREF_PANTALLA);
        std::string s;
        std::getline(f, s);
        return s;
    }

    class PantallaNegra : public brls::View
    {
    public:
        PantallaNegra(int id, bool apagar) : id(id), apagada(apagar), inicio(std::chrono::steady_clock::now())
        {
            if (this->apagada && R_FAILED(appletSetLcdBacklightOffEnabled(true))) this->apagada = false;
            for (brls::Key k : {brls::Key::A, brls::Key::B, brls::Key::X, brls::Key::Y, brls::Key::L, brls::Key::R, brls::Key::PLUS,
                                brls::Key::MINUS, brls::Key::LSTICK, brls::Key::RSTICK, brls::Key::DUP, brls::Key::DDOWN, brls::Key::DLEFT,
                                brls::Key::DRIGHT})
                this->registerAction("", k, [this] { this->encender(); return true; }, true);
        }
        ~PantallaNegra() override
        {
            if (this->apagada) appletSetLcdBacklightOffEnabled(false);
        }
        brls::View* getDefaultFocus() override { return this; }
        void layout(NVGcontext* vg, brls::Style* style, brls::FontStash* stash) override {}
        void onFocusGained() override { this->focused = true; }
        void onFocusLost() override { this->focused = false; }

        void draw(NVGcontext* vg, int x, int y, unsigned width, unsigned height, brls::Style* style, brls::FrameContext* ctx) override
        {
            nvgSave(vg);
            nvgGlobalAlpha(vg, this->getAlpha());
            this->dibujar(vg, x, y, width, height, ctx);
            nvgRestore(vg);
        }

        void dibujar(NVGcontext* vg, int x, int y, unsigned width, unsigned height, brls::FrameContext* ctx)
        {
            nvgBeginPath(vg);
            nvgRect(vg, x, y, width, height);
            nvgFillColor(vg, nvgRGB(0, 0, 0));
            nvgFill(vg);
            // Termino (o se cancelo): se enciende sola y queda el resultado a la vista.
            const cola::Estado e = cola::estado();
            // id 0: toda la cola (desde Descargas); si no, ese trabajo.
            bool sigue = this->id == 0 ? (e.trabajando || !e.esperaIds.empty()) : e.actualId == this->id;
            if (this->id != 0)
                for (int w : e.esperaIds) sigue = sigue || w == this->id;
            if (!sigue) {
                this->encender();
                return;
            }
            if (this->apagada) return;
            const float t = std::chrono::duration<float>(std::chrono::steady_clock::now() - this->inicio).count();
            // Lo que se ve, como en Bacan Shop: el juego, en que va, % y velocidad.
            std::string l1, l2;
            if (e.trabajando && (this->id == 0 || e.actualId == this->id)) {
                l1 = e.actual;
                double frac = e.total > 0 ? e.ahora / e.total : (e.max > 0 ? (double)e.step / e.max : 0);
                frac = std::max(0.0, std::min(1.0, frac));
                l2 = e.paso;
                l2 += " · " + std::to_string((int)std::lround(frac * 100)) + " %";
                if (e.velocidad > 0) l2 += " · " + mb(e.velocidad) + "/s";
                const int mas = (int)e.esperaIds.size();
                if (mas > 0) l2 += " · " + fmt::format("menus/cola/aod_mas"_i18n, mas);
            }
            else {
                l1 = fmt::format("menus/cola/aod_espera"_i18n, e.actual);
                l2 = "menus/cola/aod_despertar"_i18n;
            }
            // Respira despacio, siempre tenue; todo el bloque cambia de lugar cada
            // minuto para no marcar una OLED.
            const float alfa = 0.135f + 0.065f * std::sin(t * 2.0f * (float)M_PI / 5.0f);
            const float blockW = 640.0f, side = 84.0f, blockH = side + 90.0f, margen = 60.0f;
            const uint32_t minuto = (uint32_t)(t / 60.0f);
            uint32_t h = minuto * 2654435761u + 0x9E3779B9u;
            h ^= h >> 15;
            const float fx = minuto == 0 ? 0.5f : (h & 0xFFFF) / 65535.0f;
            const float fy = minuto == 0 ? 0.5f : ((h >> 16) & 0xFFFF) / 65535.0f;
            const float bx = x + margen + fx * std::max(1.0f, width - 2 * margen - blockW);
            const float by = y + margen + fy * std::max(1.0f, height - 2 * margen - blockH);
            const float cx = bx + blockW / 2;
            const float s = side / 2.0f, th = s * std::sqrt(3.0f) / 2;
            auto tri = [&](float tcx, float top) {
                nvgMoveTo(vg, tcx, top);
                nvgLineTo(vg, tcx + s / 2, top + th);
                nvgLineTo(vg, tcx - s / 2, top + th);
                nvgClosePath(vg);
            };
            NVGcolor c = oqb::acentoBase(false);
            c.a = alfa;
            nvgBeginPath(vg);
            tri(cx, by);
            tri(cx - s / 2, by + th);
            tri(cx + s / 2, by + th);
            nvgFillColor(vg, c);
            nvgFill(vg);
            nvgFontFaceId(vg, ctx->fontStash->regular);
            nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_TOP);
            float ty = by + 2 * th + 22.0f;
            nvgFontSize(vg, 22.0f);
            nvgFillColor(vg, nvgRGBAf(0.93f, 0.93f, 0.90f, 0.30f));
            nvgBeginPath(vg);
            nvgText(vg, cx, ty, l1.c_str(), nullptr);
            ty += 32.0f;
            nvgFontSize(vg, 18.0f);
            nvgFillColor(vg, nvgRGBAf(0.93f, 0.93f, 0.90f, 0.24f));
            nvgBeginPath(vg);
            nvgText(vg, cx, ty, l2.c_str(), nullptr);
        }

    private:
        int id;
        bool apagada;
        bool cerrando = false;
        std::chrono::steady_clock::time_point inicio;

        void encender()
        {
            if (this->cerrando) return;
            this->cerrando = true;
            if (this->apagada) {
                appletSetLcdBacklightOffEnabled(false);
                this->apagada = false;
            }
            brls::Application::popView(brls::ViewAnimation::FADE);
        }
    };

    void apagarPantalla(int id)
    {
        auto abrir = [id](bool apagar) { brls::Application::pushView(new PantallaNegra(id, apagar), brls::ViewAnimation::FADE); };
        const std::string pref = prefPantalla();
        if (pref == "tenue" || pref == "apagada") {
            abrir(pref == "apagada");
            return;
        }
        // La primera vez se pregunta y se recuerda.
        VentanaAviso* d = new VentanaAviso("menus/cola/pantalla_pregunta"_i18n);
        for (const bool apagar : {false, true})
            d->addButton(apagar ? "menus/cola/pantalla_apagada"_i18n : "menus/cola/pantalla_tenue"_i18n, [d, apagar, abrir](brls::View*) {
                std::ofstream(PREF_PANTALLA) << (apagar ? "apagada" : "tenue");
                d->close([abrir, apagar] { abrir(apagar); });
            });
        d->open();
    }

    /* +: cambia cómo se ve la pantalla al apagarla (como en Bacán Shop). Antes
       solo se preguntaba la primera vez y no había forma de cambiarlo. */
    void elegirPantalla()
    {
        const bool apagada = prefPantalla() == "apagada";
        const std::string ahora = apagada ? "menus/cola/pantalla_apagada"_i18n : "menus/cola/pantalla_tenue"_i18n;
        VentanaAviso* d = new VentanaAviso(fmt::format("menus/cola/pantalla_cambiar"_i18n, ahora));
        for (const bool apagar : {false, true})
            d->addButton(apagar ? "menus/cola/pantalla_apagada"_i18n : "menus/cola/pantalla_tenue"_i18n, [d, apagar](brls::View*) {
                std::ofstream(PREF_PANTALLA) << (apagar ? "apagada" : "tenue");
                d->close([] { brls::Application::notify("menus/cola/pantalla_guardada"_i18n); });
            });
        d->open();
    }

}  // namespace

void apagarPantallaDescarga(int id) { apagarPantalla(id); }
void elegirPantallaDescarga() { elegirPantalla(); }

ColaPage::ColaPage()
{
    this->registerAction("", brls::Key::DUP, [this] { this->mover(-1); return true; }, true);
    this->registerAction("", brls::Key::DDOWN, [this] { this->mover(1); return true; }, true);
    // A: vuelve a la pantalla de descarga de siempre (Trifuerza, barra, cascada).
    this->registerAction("menus/cola/ver"_i18n, brls::Key::A, [this] {
        const cola::Estado e = cola::estado();
        int id = 0;
        std::string nombre;
        if (this->cursor == 0 && e.trabajando) {
            id = e.actualId;
            nombre = e.actual;
        }
        else if (this->cursor >= 1 && this->cursor <= (int)e.esperaIds.size()) {
            id = e.esperaIds[this->cursor - 1];
            nombre = e.espera[this->cursor - 1];
        }
        if (!id) return true;
        brls::StagedAppletFrame* frame = new MarcoEtapas();
        frame->setTitle(nombre);
        frame->addStage(WorkerPage::deCola(frame, [id]() { return id; }, true));
        frame->addStage((new ConfirmPage_Done(frame, "menus/common/all_done"_i18n))->returnToList());
        brls::Application::pushView(frame);
        return true;
    });
    this->registerAction("menus/cola/quitar"_i18n, brls::Key::X, [this] {
        const cola::Estado e = cola::estado();
        if (this->cursor == 0) {
            if (e.trabajando) cola::cancelarActual();
        }
        else
            cola::quitar(this->cursor - 1);
        this->mover(0);
        return true;
    });
    this->registerAction("", brls::Key::L, [this] {
        if (this->cursor > 1) {
            cola::mover(this->cursor - 1, -1);
            --this->cursor;
        }
        return true;
    }, true);
    this->registerAction("", brls::Key::R, [this] {
        const cola::Estado e = cola::estado();
        if (this->cursor >= 1 && this->cursor < (int)e.espera.size()) {
            cola::mover(this->cursor - 1, 1);
            ++this->cursor;
        }
        return true;
    }, true);
    this->registerAction("menus/cola/limpiar_corto"_i18n, brls::Key::Y, [] {
        cola::limpiarHechos();
        return true;
    });
    /* −: mientras algo se instala, pantalla tenue con el avance (o apagada)
       hasta que termine toda la cola; si no hay nada, la cierra (si no,
       borealis lo usa para el contador de FPS). */
    this->registerAction("menus/cola/apagar_pantalla"_i18n, brls::Key::MINUS, [] {
        if (cola::estado().trabajando)
            apagarPantalla(0);
        else
            brls::Application::popView();
        return true;
    });
    this->registerAction("menus/cola/pantalla_corto"_i18n, brls::Key::PLUS, [] {
        elegirPantalla();
        return true;
    });
}

void ColaPage::mover(int d)
{
    const cola::Estado e = cola::estado();
    this->cursor = std::max(0, std::min((int)e.espera.size(), this->cursor + d));
}

void ColaPage::abrir()
{
    // A pantalla completa: en una ventana la barra de abajo no cabia y B quedaba cortado.
    brls::AppletFrame* marco = new brls::AppletFrame(true, true);
    marco->setTitle("menus/cola/titulo"_i18n);
    marco->setContentView(new ColaPage());
    brls::Application::pushView(marco);
}

void ColaPage::draw(NVGcontext* vg, int x, int y, unsigned width, unsigned height, brls::Style* style, brls::FrameContext* ctx)
{
    {
        std::string linea;
        while (cola::siguienteLinea(linea)) {}
    }
    const cola::Estado e = cola::estado();
    if (this->cursor > (int)e.espera.size()) this->cursor = e.espera.size();
    /* La barra de abajo solo con lo que aplica: si no, no cabia y el ultimo
       boton (A Ver) quedaba cortado. */
    {
        const bool limpiar = !e.hechos.empty();
        const bool quitar = this->cursor > 0 || e.trabajando;
        const bool ver = this->cursor > 0 || e.trabajando;
        const int estado = e.trabajando | (limpiar << 1) | (quitar << 2) | (ver << 3) | ((this->cursor == 0) << 4);
        if (estado != this->hints) {
            this->hints = estado;
            // −: con algo instalandose se ve "Apagar pantalla"; sin nada, cierra sin mostrarse.
            this->registerAction(e.trabajando ? "menus/cola/apagar_pantalla"_i18n : "", brls::Key::MINUS, [] {
                if (cola::estado().trabajando)
                    apagarPantalla(0);
                else
                    brls::Application::popView();
                return true;
            }, !e.trabajando);
            brls::Application::getGlobalHintsUpdateEvent()->fire();
            // La barra no mira "available": un texto vacio es lo que la oculta.
            this->setActionAvailable(brls::Key::Y, limpiar);
            this->setActionAvailable(brls::Key::X, quitar);
            this->setActionAvailable(brls::Key::A, ver);
            this->updateActionHint(brls::Key::Y, limpiar ? "menus/cola/limpiar_corto"_i18n : "");
            this->updateActionHint(brls::Key::A, ver ? "menus/cola/ver"_i18n : "");
            this->updateActionHint(brls::Key::X, !quitar ? "" : this->cursor == 0 ? "menus/common/cancel"_i18n : "menus/cola/quitar_corto"_i18n);
        }
    }

    const NVGcolor tinta = this->a(ctx->theme->textColor), gris = this->a(oqb::grisTexto()), acento = this->a(oqb::acentoFuerte());
    const int normal = ctx->fontStash->regular;
    int fuerte = nvgFindFont(vg, "bebas");
    if (fuerte < 0) fuerte = nvgCreateFont(vg, "bebas", "romfs:/fonts/BebasNeue-Regular.ttf");
    if (fuerte < 0) fuerte = normal;
    this->touchZones.clear();

    const auto caja = [vg](float cx, float cy, float w, float h, float r, NVGcolor c) {
        nvgBeginPath(vg);
        nvgRoundedRect(vg, cx, cy, w, h, r);
        nvgFillColor(vg, c);
        nvgFill(vg);
    };
    const auto linea = [vg](float tx, float ty, const std::string& t, int fuente, float tam, NVGcolor c, float ancho, int alin = NVG_ALIGN_LEFT) {
        nvgFontFaceId(vg, fuente);
        nvgFontSize(vg, tam);
        nvgTextAlign(vg, alin | NVG_ALIGN_MIDDLE);
        nvgFillColor(vg, c);
        nvgBeginPath(vg);
        nvgText(vg, tx, ty, cortar(vg, t, ancho).c_str(), nullptr);
    };
    const auto con = [this](NVGcolor c, float alfa) {
        c.a = alfa;
        return this->a(c);
    };
    // Una tarjeta que se elige: tocarla la elige; tocarla otra vez la abre.
    const auto elegible = [&](float cx, float cy, float w, float h, float r, int fila) {
        const bool sel = this->cursor == fila;
        caja(cx, cy, w, h, r, this->a(sel ? oqb::tarjetaElegida() : oqb::tarjeta()));
        if (sel) {
            nvgBeginPath(vg);
            nvgRoundedRect(vg, cx + 1.5f, cy + 1.5f, w - 3.0f, h - 3.0f, r - 1.0f);
            nvgStrokeColor(vg, acento);
            nvgStrokeWidth(vg, 3.0f);
            nvgStroke(vg);
        }
        this->touchZone(cx, cy, w, h, [this, fila] {
            if (this->cursor == fila) brls::Application::onGamepadButtonPressed(GLFW_GAMEPAD_BUTTON_A, false);
            else this->cursor = fila;
        });
    };
    const float izq = x + 40.0f, total = width - 80.0f, medio = (total - 40.0f) / 2, der = izq + medio + 40.0f;

    // Lo de ahora.
    {
        const float cy = y + 20.0f, ch = 196.0f, tx = izq + 164.0f, fin = izq + total - 32.0f;
        if (e.trabajando) {
            elegible(izq, cy, total, ch, 20.0f, 0);
            const float t = std::chrono::duration<float>(std::chrono::steady_clock::now() - this->inicio).count();
            nvgSave(vg);
            nvgGlobalAlpha(vg, this->getAlpha());
            drawIconoCarga(vg, izq + 82.0f, cy + ch / 2, t, 2.7f);
            nvgRestore(vg);

            double frac = 0;
            std::string cifras, resto;
            if (e.total > 0) {
                frac = e.ahora / e.total;
                cifras = fmt::format("menus/worker/va_de"_i18n, mb(e.ahora), mb(e.total));
                if (e.velocidad > 0) {
                    const long s = std::max(0L, (long)((e.total - e.ahora) / e.velocidad));
                    const std::string falta = s >= 3600 ? fmt::format("{}h {}m", s / 3600, s % 3600 / 60) : s >= 60 ? fmt::format("{}m {}s", s / 60, s % 60) : fmt::format("{}s", s);
                    resto = mb(e.velocidad) + "/s  ·  " + fmt::format("menus/worker/quedan"_i18n, falta);
                }
            }
            else if (e.max > 0)
                frac = (double)e.step / e.max;
            frac = std::max(0.0, std::min(1.0, frac));

            linea(fin, cy + 56.0f, std::to_string((int)(frac * 100)) + "%", fuerte, 64.0f, tinta, 160.0f, NVG_ALIGN_RIGHT);
            linea(tx, cy + 42.0f, e.actual, normal, 30.0f, tinta, fin - tx - 170.0f);
            std::string paso = e.paso;
            if (e.pasos > 1) paso += "  ·  " + std::to_string(e.pasoNum) + "/" + std::to_string(e.pasos);
            linea(tx, cy + 78.0f, paso, normal, 18.0f, gris, fin - tx - 170.0f);
            caja(tx, cy + 106.0f, fin - tx, 12.0f, 6.0f, this->a(oqb::velo(40)));
            if (frac > 0) caja(tx, cy + 106.0f, std::max(12.0f, (float)((fin - tx) * frac)), 12.0f, 6.0f, acento);
            if (!cifras.empty()) linea(tx, cy + 143.0f, cifras, normal, 18.0f, tinta, 420.0f);
            if (!resto.empty()) linea(fin, cy + 143.0f, resto, normal, 18.0f, gris, 420.0f, NVG_ALIGN_RIGHT);
            if (!e.detalle.empty()) linea(tx, cy + (cifras.empty() ? 143.0f : 171.0f), e.detalle, normal, 15.0f, gris, fin - tx);
        }
        else {
            caja(izq, cy, total, ch, 20.0f, this->a(oqb::tarjeta()));
            linea(izq + total / 2, cy + ch / 2, "menus/cola/nada"_i18n, normal, 21.0f, gris, total - 60.0f, NVG_ALIGN_CENTER);
        }
    }

    const float titulos = y + 254.0f, filasY = y + 276.0f, alto = 60.0f, paso = 68.0f;
    const int caben = std::max(1, (int)((y + height - 8.0f - filasY) / paso));

    // A la izquierda, lo que espera.
    linea(izq + 4.0f, titulos, "menus/cola/espera_titulo"_i18n, fuerte, 28.0f, acento, 300.0f);
    if (e.espera.empty()) {
        caja(izq, filasY, medio, 96.0f, 14.0f, this->a(oqb::tarjeta()));
        linea(izq + medio / 2, filasY + 36.0f, "menus/cola/espera_nada"_i18n, normal, 19.0f, tinta, medio - 40.0f, NVG_ALIGN_CENTER);
        linea(izq + medio / 2, filasY + 65.0f, "menus/cola/espera_nada_sub"_i18n, normal, 16.0f, gris, medio - 40.0f, NVG_ALIGN_CENTER);
    }
    else {
        if (e.espera.size() > 1) linea(izq + medio - 4.0f, titulos + 1.0f, "menus/cola/orden"_i18n, normal, 15.0f, gris, 260.0f, NVG_ALIGN_RIGHT);
        const int n = e.espera.size();
        // La lista sigue a lo elegido.
        const int primera = std::clamp(this->cursor - caben, 0, std::max(0, n - caben));
        for (int i = primera; i < n && i < primera + caben; ++i) {
            const float fy = filasY + (i - primera) * paso;
            elegible(izq, fy, medio, alto, 14.0f, i + 1);
            nvgBeginPath(vg);
            nvgCircle(vg, izq + 30.0f, fy + alto / 2, 16.0f);
            nvgFillColor(vg, con(oqb::acentoFuerte(), 0.18f));
            nvgFill(vg);
            linea(izq + 30.0f, fy + alto / 2 + 1.0f, std::to_string(i + 1), normal, 17.0f, acento, 30.0f, NVG_ALIGN_CENTER);
            linea(izq + 64.0f, fy + alto / 2 + 1.0f, e.espera[i], normal, 20.0f, tinta, medio - 84.0f);
        }
    }

    // A la derecha, lo ultimo terminado.
    if (e.hechos.empty()) return;
    linea(der + 4.0f, titulos, "menus/cola/terminados"_i18n, fuerte, 28.0f, acento, 300.0f);
    for (int i = 0; i < (int)e.hechos.size() && i < caben; ++i) {
        const auto& h = e.hechos[i];
        const float fy = filasY + i * paso, cx = der + 30.0f, cy = fy + alto / 2;
        const bool bien = h.error.empty() && !h.cancelado;
        const NVGcolor c = bien ? oqb::verdeTexto() : oqb::rojoTexto();
        caja(der, fy, medio, alto, 14.0f, this->a(oqb::tarjeta()));
        nvgBeginPath(vg);
        nvgCircle(vg, cx, cy, 16.0f);
        nvgFillColor(vg, con(c, 0.18f));
        nvgFill(vg);
        // La fuente no trae ✓ ni ✗: se dibujan.
        nvgBeginPath(vg);
        if (bien) {
            nvgMoveTo(vg, cx - 7.0f, cy);
            nvgLineTo(vg, cx - 2.0f, cy + 5.5f);
            nvgLineTo(vg, cx + 7.5f, cy - 5.0f);
        }
        else {
            nvgMoveTo(vg, cx - 5.5f, cy - 5.5f);
            nvgLineTo(vg, cx + 5.5f, cy + 5.5f);
            nvgMoveTo(vg, cx + 5.5f, cy - 5.5f);
            nvgLineTo(vg, cx - 5.5f, cy + 5.5f);
        }
        nvgStrokeColor(vg, this->a(c));
        nvgStrokeWidth(vg, 3.0f);
        nvgLineCap(vg, NVG_ROUND);
        nvgLineJoin(vg, NVG_ROUND);
        nvgStroke(vg);
        const std::string estado = h.cancelado ? "menus/cola/cancelado"_i18n : bien ? "menus/cola/instalado"_i18n : h.error;
        nvgFontFaceId(vg, normal);
        nvgFontSize(vg, 16.0f);
        const float we = std::min(medio * 0.5f, nvgTextBounds(vg, 0, 0, estado.c_str(), nullptr, nullptr) + 2.0f);
        linea(der + medio - 18.0f, cy + 1.0f, estado, normal, 16.0f, this->a(c), we, NVG_ALIGN_RIGHT);
        linea(der + 64.0f, cy + 1.0f, h.nombre, normal, 20.0f, tinta, medio - 64.0f - 34.0f - we);
    }
}

// ------------------------------------------------------- un port en la cola

InstalacionPage::InstalacionPage(int id, const std::string& nombre) : id(id), nombre(nombre)
{
    this->registerAction("menus/cola/segundo_plano"_i18n, brls::Key::B, [] {
        brls::Application::popView();
        return true;
    });
    this->registerAction("menus/common/cancel"_i18n, brls::Key::X, [this] {
        const cola::Estado e = cola::estado();
        if (e.actualId == this->id)
            cola::cancelarActual();
        else
            for (size_t i = 0; i < e.esperaIds.size(); ++i)
                if (e.esperaIds[i] == this->id) cola::quitar(i);
        brls::Application::popView();
        return true;
    });
    // − apaga la pantalla mientras baja; al terminar ya no hace falta.
    this->registerAction("menus/cola/apagar_pantalla"_i18n, brls::Key::MINUS, [this] {
        if (this->fase != 2) apagarPantalla(this->id);
        return true;
    });
    this->registerAction("menus/cola/pantalla_como"_i18n, brls::Key::PLUS, [] {
        elegirPantalla();
        return true;
    });
}

void InstalacionPage::abrir(int id, const std::string& nombre)
{
    brls::AppletFrame* marco = new brls::AppletFrame(true, true);
    marco->setTitle(nombre);
    marco->setContentView(new InstalacionPage(id, nombre));
    brls::Application::pushView(marco);
}

void InstalacionPage::draw(NVGcontext* vg, int x, int y, unsigned width, unsigned height, brls::Style* style, brls::FrameContext* ctx)
{
    const cola::Estado e = cola::estado();
    const NVGcolor tinta = this->a(ctx->theme->textColor);
    const NVGcolor gris = this->a(oqb::grisTexto());
    const NVGcolor acento = this->a(oqb::acentoFuerte());
    nvgFontFaceId(vg, ctx->fontStash->regular);
    const float cx = x + width / 2.0f, ancho = std::min(760.0f, width - 120.0f), lx = cx - ancho / 2;
    float cy = y + height / 2.0f - 70.0f;

    int antes = -1;
    for (size_t i = 0; i < e.esperaIds.size(); ++i)
        if (e.esperaIds[i] == this->id) antes = i;
    const cola::Hecho* hecho = nullptr;
    for (const auto& h : e.hechos)
        if (h.id == this->id) hecho = &h;

    if (e.actualId == this->id) {
        this->fase = 1;
        std::string titulo = e.paso;
        if (e.pasos > 1) titulo += "  (" + std::to_string(e.pasoNum) + "/" + std::to_string(e.pasos) + ")";
        texto(vg, cx, cy, titulo, 26.0f, tinta, NVG_ALIGN_CENTER);
        cy += 56.0f;
        double frac = 0;
        std::string cifras;
        if (e.total > 0) {
            frac = e.ahora / e.total;
            cifras = mb(e.ahora) + " / " + mb(e.total);
            if (e.velocidad > 0) cifras += "  ·  " + mb(e.velocidad) + "/s";
        }
        else if (e.max > 0)
            frac = (double)e.step / e.max;
        frac = std::max(0.0, std::min(1.0, frac));
        nvgBeginPath(vg);
        nvgRoundedRect(vg, lx, cy, ancho, 12, 6);
        nvgFillColor(vg, this->a(oqb::velo(40)));
        nvgFill(vg);
        nvgBeginPath(vg);
        nvgRoundedRect(vg, lx, cy, ancho * frac, 12, 6);
        nvgFillColor(vg, acento);
        nvgFill(vg);
        cy += 26.0f;
        texto(vg, lx, cy, cifras, 18.0f, gris);
        texto(vg, lx + ancho, cy, std::to_string((int)std::lround(frac * 100)) + " %", 18.0f, gris, NVG_ALIGN_RIGHT);
        cy += 62.0f;
        // Las lineas en cascada, como en todas las descargas.
        this->cascada.dibujar(vg, cx, cy, ancho, ctx, this->getAlpha(), [](std::string& l) { return cola::siguienteLinea(l); });
        texto(vg, cx, y + height - 56.0f, "menus/cola/puedes_salir"_i18n, 17.0f, gris, NVG_ALIGN_CENTER);
    }
    else if (antes >= 0) {
        this->fase = 0;
        texto(vg, cx, cy, fmt::format("menus/cola/en_cola"_i18n, antes + (e.trabajando ? 1 : 0)), 26.0f, tinta, NVG_ALIGN_CENTER);
        cy += 50.0f;
        if (e.trabajando) texto(vg, cx, cy, fmt::format("menus/cola/instalando_otro"_i18n, e.actual), 18.0f, gris, NVG_ALIGN_CENTER);
        texto(vg, cx, y + height - 56.0f, "menus/cola/puedes_salir"_i18n, 17.0f, gris, NVG_ALIGN_CENTER);
    }
    else if (hecho) {
        if (this->fase != 2) {
            this->fase = 2;
            this->updateActionHint(brls::Key::B, "menus/common/back"_i18n);
            this->setActionAvailable(brls::Key::X, false);
            this->setActionAvailable(brls::Key::MINUS, false);
            this->registerAction("menus/common/ok"_i18n, brls::Key::A, [] {
                brls::Application::popView();
                return true;
            });
        }
        const bool bien = hecho->error.empty() && !hecho->cancelado;
        const std::string t = bien ? fmt::format("menus/cola/listo"_i18n, this->nombre)
                                   : hecho->cancelado ? "menus/cola/cancelado"_i18n
                                                      : hecho->error;
        texto(vg, cx, cy, t, 26.0f, bien ? this->a(oqb::verdeTexto()) : this->a(oqb::rojoTexto()), NVG_ALIGN_CENTER);
    }
}
