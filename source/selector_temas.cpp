#include "selector_temas.hpp"

#include <algorithm>

#include "oqb_theme.hpp"
#include "textos.hpp"

namespace i18n = brls::i18n;
using namespace i18n::literals;

namespace {
    constexpr int COLUMNAS = 4;
    constexpr float CARTA_W = 248, CARTA_H = 138, HUECO = 14;

    NVGcolor conAlfa(NVGcolor c, float a)
    {
        c.a = a;
        return c;
    }
}  // namespace

SelectorTemas::SelectorTemas(std::function<void()> alCambiar) : alCambiar(std::move(alCambiar))
{
    this->original = this->elegido = oqb::temaActual();
    this->oledOriginal = oqb::oled();
    this->registerAction("", brls::Key::DLEFT, [this] { return this->mover(-1); }, true);
    this->registerAction("", brls::Key::DRIGHT, [this] { return this->mover(1); }, true);
    this->registerAction("", brls::Key::DUP, [this] { return this->mover(-COLUMNAS); }, true);
    this->registerAction("", brls::Key::DDOWN, [this] { return this->mover(COLUMNAS); }, true);
    this->registerAction("menus/tools/tema_usar"_i18n, brls::Key::A, [this] {
        oqb::elegirTema(this->elegido);
        if (this->alCambiar) this->alCambiar();
        brls::Application::popView();
        return true;
    });
    // X: negro puro (OLED) encima del tema, en vivo como el tema.
    this->registerAction("", brls::Key::X, [this] {
        oqb::ponerOled(!oqb::oled());
        this->textoOled();
        return true;
    });
    this->textoOled();
    this->registerAction("menus/common/cancel"_i18n, brls::Key::B, [this] {
        if (oqb::oled() != this->oledOriginal) oqb::ponerOled(this->oledOriginal);
        if (oqb::temaActual() != this->original) oqb::elegirTema(this->original);
        brls::Application::popView();
        return true;
    });
}

void SelectorTemas::textoOled()
{
    this->updateActionHint(brls::Key::X, oqb::oled() ? "menus/tools/oled_quitar"_i18n : "menus/tools/oled_poner"_i18n);
}

bool SelectorTemas::mover(int delta)
{
    const int n = oqb::cantidadTemas();
    const int nuevo = this->elegido + delta;
    if (nuevo < 0 || nuevo >= n) return true;
    this->elegido = nuevo;
    oqb::elegirTema(nuevo);  // en vivo: la app entera toma los colores
    return true;
}

void SelectorTemas::draw(NVGcontext* vg, int x, int y, unsigned width, unsigned height, brls::Style* style, brls::FrameContext* ctx)
{
    const int n = oqb::cantidadTemas();
    const int filas = (n + COLUMNAS - 1) / COLUMNAS;
    const float gridW = COLUMNAS * CARTA_W + (COLUMNAS - 1) * HUECO;
    const float gridH = filas * CARTA_H + (filas - 1) * HUECO;
    const float x0 = x + (width - gridW) / 2.0f;
    const float y0 = y + std::max(20.0f, (height - gridH) / 2.0f - 10.0f);

    for (int i = 0; i < n; ++i) {
        const oqb::Muestra m = oqb::muestraTema(i);
        const float cx = x0 + (i % COLUMNAS) * (CARTA_W + HUECO);
        const float cy = y0 + (i / COLUMNAS) * (CARTA_H + HUECO);
        const bool sel = i == this->elegido;

        // La carta: el fondo del tema con su borde.
        nvgBeginPath(vg);
        nvgRoundedRect(vg, cx, cy, CARTA_W, CARTA_H, 12);
        nvgFillColor(vg, a(m.fondo));
        nvgFill(vg);
        nvgStrokeWidth(vg, sel ? 3.0f : 1.0f);
        nvgStrokeColor(vg, a(sel ? m.claro : m.linea));
        nvgStroke(vg);

        // Una app en miniatura: barra lateral con la pestaña elegida, dos filas y un botón.
        nvgBeginPath(vg);
        nvgRoundedRect(vg, cx + 10, cy + 10, 56, CARTA_H - 54, 6);
        nvgFillColor(vg, a(m.panel));
        nvgFill(vg);
        nvgBeginPath(vg);
        nvgRoundedRect(vg, cx + 16, cy + 20, 4, 14, 2);
        nvgFillColor(vg, a(m.claro));
        nvgFill(vg);
        for (int f = 0; f < 3; ++f) {
            nvgBeginPath(vg);
            nvgRoundedRect(vg, cx + 26, cy + 22 + f * 20, 32 - f * 6, 6, 3);
            nvgFillColor(vg, a(conAlfa(nvgRGB(255, 255, 255), f == 0 ? 0.85f : 0.35f)));
            nvgFill(vg);
        }
        for (int f = 0; f < 2; ++f) {
            const float fy = cy + 10 + f * 30;
            nvgBeginPath(vg);
            nvgRoundedRect(vg, cx + 76, fy, CARTA_W - 86, 24, 5);
            nvgFillColor(vg, a(f == 0 ? m.panel : m.fondo));
            nvgFill(vg);
            nvgStrokeWidth(vg, 1.0f);
            nvgStrokeColor(vg, a(f == 0 ? m.claro : m.linea));
            nvgStroke(vg);
            nvgBeginPath(vg);
            nvgRoundedRect(vg, cx + 86, fy + 9, 70 - f * 20, 6, 3);
            nvgFillColor(vg, a(conAlfa(nvgRGB(255, 255, 255), 0.7f)));
            nvgFill(vg);
        }
        nvgBeginPath(vg);
        nvgRoundedRect(vg, cx + CARTA_W - 74, cy + 70, 64, 14, 7);
        nvgFillColor(vg, a(m.fuerte));
        nvgFill(vg);

        // El nombre abajo, y una marca en el que está en uso.
        nvgFontFaceId(vg, ctx->fontStash->regular);
        nvgFontSize(vg, 20);
        nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
        nvgFillColor(vg, a(nvgRGB(240, 242, 238)));
        nvgText(vg, cx + 14, cy + CARTA_H - 22, textos::catalogo(oqb::nombreTema(i)).c_str(), nullptr);
        if (i == this->original) {
            nvgFontSize(vg, 16);
            nvgTextAlign(vg, NVG_ALIGN_RIGHT | NVG_ALIGN_MIDDLE);
            nvgFillColor(vg, a(m.claro));
            nvgText(vg, cx + CARTA_W - 14, cy + CARTA_H - 22, "menus/tools/tema_actual"_i18n.c_str(), nullptr);
        }
    }
}

void SelectorTemas::abrir(std::function<void()> alCambiar)
{
    brls::AppletFrame* frame = new brls::AppletFrame(true, true);
    frame->setTitle("menus/tools/tema"_i18n);
    frame->setContentView(new SelectorTemas(std::move(alCambiar)));
    brls::Application::pushView(frame);
}
