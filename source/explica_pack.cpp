#include "explica_pack.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>

#include "oqb_theme.hpp"
#include "texto_marcado.hpp"

namespace i18n = brls::i18n;
using namespace i18n::literals;
using marcado::linea;

namespace {

    // OQB-HATS-PACK-OC-23.0.zip
    bool esOverclock(std::string clave)
    {
        std::transform(clave.begin(), clave.end(), clave.begin(), [](unsigned char c) { return std::tolower(c); });
        return clave.find("-oc-") != std::string::npos;
    }

    NVGcolor conAlfa(NVGcolor c, float alfa)
    {
        c.a *= alfa;
        return c;
    }

    void punto(NVGcontext* vg, float cx, float cy, float r, NVGcolor color)
    {
        nvgBeginPath(vg);
        nvgCircle(vg, cx, cy, r);
        nvgFillColor(vg, color);
        nvgFill(vg);
    }

    void raya(NVGcontext* vg, float x, float y, float ancho, float alfa)
    {
        nvgBeginPath(vg);
        nvgRect(vg, x, y, ancho, 1.0f);
        nvgFillColor(vg, conAlfa(oqb::velo(45), alfa));
        nvgFill(vg);
    }

    // El circulo verde con el visto.
    void visto(NVGcontext* vg, float cx, float cy, float r, float alfa)
    {
        punto(vg, cx, cy, r, conAlfa(oqb::verdeTexto(), alfa));
        nvgBeginPath(vg);
        nvgMoveTo(vg, cx - r * 0.46f, cy + r * 0.02f);
        nvgLineTo(vg, cx - r * 0.12f, cy + r * 0.40f);
        nvgLineTo(vg, cx + r * 0.50f, cy - r * 0.38f);
        nvgStrokeColor(vg, conAlfa(oqb::oscuro() ? nvgRGB(12, 28, 14) : nvgRGB(255, 255, 255), alfa));
        nvgStrokeWidth(vg, 2.6f);
        nvgLineCap(vg, NVG_ROUND);
        nvgLineJoin(vg, NVG_ROUND);
        nvgStroke(vg);
    }

    // Una etiqueta verde. Devuelve su ancho; con dibujar = false solo lo mide.
    float pildora(NVGcontext* vg, float x, float cy, const std::string& t, float alfa, bool dibujar)
    {
        nvgFontSize(vg, 16.0f);
        const float w = nvgTextBounds(vg, 0, 0, t.c_str(), nullptr, nullptr) + 26.0f;
        if (!dibujar) return w;
        nvgBeginPath(vg);
        nvgRoundedRect(vg, x, cy - 15.0f, w, 30.0f, 15.0f);
        nvgFillColor(vg, conAlfa(oqb::verdeTexto(), 0.17f * alfa));
        nvgFill(vg);
        const NVGcolor verde = conAlfa(oqb::verdeTexto(), alfa);
        marcado::lineaMarcada(vg, x + 13.0f, cy + 1.0f, t, w, verde, verde);
        return w;
    }

}  // namespace

ExplicaPack::ExplicaPack(brls::StagedAppletFrame* frame, Tipo tipo, const std::string& nombre, const std::string& clave, std::function<void()> limpia)
    : ConfirmPage(frame, ""), tipo(tipo), nombre(nombre), oc(esOverclock(clave))
{
    this->button->setLabel(tipo == Tipo::Limpia ? "menus/common/continue"_i18n : "menus/limpia/x_instalar"_i18n);
    if (limpia)
        this->registerAction("menus/inicio/limpia_corto"_i18n, brls::Key::X, [limpia] {
            // La limpia se abre ya cerrada esta ventana.
            brls::Application::popView(brls::ViewAnimation::FADE, limpia);
            return true;
        });
}

void ExplicaPack::layout(NVGcontext* vg, brls::Style* style, brls::FontStash* stash)
{
    this->button->setBoundaries(this->x + this->width / 2 - style->CrashFrame.buttonWidth / 2, this->y + this->height - style->CrashFrame.buttonHeight - 20,
                                style->CrashFrame.buttonWidth, style->CrashFrame.buttonHeight);
    this->button->invalidate();
    this->start = std::chrono::high_resolution_clock::now();
}

void ExplicaPack::draw(NVGcontext* vg, int x, int y, unsigned width, unsigned height, brls::Style* style, brls::FrameContext* ctx)
{
    // El toque que abrio esta pantalla no debe pasarla: el boton espera un segundo.
    const bool lista = std::chrono::high_resolution_clock::now() - this->start > std::chrono::seconds(1);
    this->button->setState(lista ? brls::ButtonState::ENABLED : brls::ButtonState::DISABLED);

    this->texto = this->a(ctx->theme->textColor);
    this->tenue = this->a(ctx->theme->descriptionColor);
    nvgSave(vg);
    nvgFontFaceId(vg, ctx->fontStash->regular);
    const float ix = x + 100.0f, ancho = width - 200.0f;
    this->cabecera(vg, ix, y, ancho);
    if (this->tipo == Tipo::Limpia) this->pasos(vg, ix, y, ancho);
    else if (this->oc) this->overclock(vg, ix, y, ancho);
    else this->normal(vg, ix, y, ancho);
    nvgRestore(vg);
    this->button->frame(ctx);
}

void ExplicaPack::cabecera(NVGcontext* vg, float x, float y, float ancho)
{
    const bool limpia = this->tipo == Tipo::Limpia;
    const std::string titulo = limpia ? "menus/limpia/x_limpia"_i18n : this->oc ? "menus/limpia/x_oc"_i18n : "menus/limpia/x_normal"_i18n;
    const std::string opcional = "menus/limpia/x_oc_opcional"_i18n;
    const float pw = this->oc ? pildora(vg, 0, 0, opcional, 1.0f, false) + 20.0f : 0.0f;
    linea(vg, x, y + 46.0f, titulo, 30.0f, ancho - pw, this->texto, this->texto);
    if (this->oc) {
        const float tw = std::min(nvgTextBounds(vg, 0, 0, titulo.c_str(), nullptr, nullptr), ancho - pw);
        pildora(vg, x + tw + 20.0f, y + 46.0f, opcional, this->getAlpha(), true);
    }
    linea(vg, x, y + 84.0f, limpia ? fmt::format("menus/limpia/x_limpia_sub"_i18n, this->nombre) : this->nombre, 19.0f, ancho, this->tenue, this->tenue);
}

void ExplicaPack::normal(NVGcontext* vg, float x, float y, float ancho)
{
    const NVGcolor acento = this->a(oqb::acentoClaro()), verde = this->a(oqb::verdeTexto()), dorado = this->a(oqb::doradoTexto());
    const struct {
        std::string titulo, que;
        NVGcolor color;
    } filas[] = {{"menus/limpia/x_actualiza"_i18n, "menus/limpia/x_actualiza_que"_i18n, acento},
                 {"menus/limpia/x_queda"_i18n, "menus/limpia/x_queda_que"_i18n, verde},
                 {"menus/limpia/x_quita"_i18n, "menus/limpia/x_quita_que"_i18n, dorado}};
    float fy = y + 124.0f;
    for (const auto& f : filas) {
        raya(vg, x, fy, ancho, this->getAlpha());
        punto(vg, x + 10.0f, fy + 38.0f, 6.0f, f.color);
        linea(vg, x + 36.0f, fy + 39.0f, f.titulo, 21.0f, 170.0f, f.color, f.color);
        linea(vg, x + 220.0f, fy + 39.0f, f.que, 19.0f, ancho - 220.0f, this->texto, this->texto);
        fy += 76.0f;
    }
    raya(vg, x, fy, ancho, this->getAlpha());
    linea(vg, x, fy + 30.0f, "menus/limpia/x_resto"_i18n, 19.0f, ancho, this->texto, this->texto);
    linea(vg, x, fy + 57.0f, "menus/limpia/x_resto_porque"_i18n, 17.0f, ancho, this->tenue, dorado);
    linea(vg, x, fy + 84.0f, "menus/limpia/x_resto_que_hacer"_i18n, 17.0f, ancho, this->tenue, dorado);
}

void ExplicaPack::overclock(NVGcontext* vg, float x, float y, float ancho)
{
    const NVGcolor acento = this->a(oqb::acentoClaro()), verde = this->a(oqb::verdeTexto()), dorado = this->a(oqb::doradoTexto());
    const float arriba = y + 118.0f, abajo = y + 408.0f, medio = x + ancho * 0.6f;
    raya(vg, x, arriba, ancho, this->getAlpha());
    raya(vg, x, abajo, ancho, this->getAlpha());
    nvgBeginPath(vg);
    nvgRect(vg, medio, arriba + 20.0f, 1.0f, abajo - arriba - 46.0f);
    nvgFillColor(vg, this->a(oqb::velo(45)));
    nvgFill(vg);

    // Lo que trae y el normal no.
    const float izq = medio - x - 30.0f;
    linea(vg, x, arriba + 30.0f, "menus/limpia/x_oc_trae"_i18n, 17.0f, izq, acento, acento);
    const std::string trae[][2] = {{"menus/limpia/x_oc_hoc"_i18n, "menus/limpia/x_oc_hoc_sub"_i18n},
                                   {"menus/limpia/x_oc_modo"_i18n, "menus/limpia/x_oc_modo_sub"_i18n},
                                   {"menus/limpia/x_oc_prueba"_i18n, "menus/limpia/x_oc_prueba_sub"_i18n}};
    float fy = arriba + 56.0f;
    for (const auto& t : trae) {
        nvgBeginPath(vg);
        nvgRoundedRect(vg, x, fy + 6.0f, 4.0f, 48.0f, 2.0f);
        nvgFillColor(vg, acento);
        nvgFill(vg);
        linea(vg, x + 22.0f, fy + 18.0f, t[0], 21.0f, izq - 22.0f, this->texto, this->texto);
        linea(vg, x + 22.0f, fy + 45.0f, t[1], 16.0f, izq - 22.0f, this->tenue, this->tenue);
        fy += 70.0f;
    }

    // Lo que pasa al instalar, como en el normal.
    const float dx = medio + 30.0f, der = x + ancho - dx;
    linea(vg, dx, arriba + 30.0f, "menus/limpia/x_oc_igual"_i18n, 17.0f, der, this->tenue, this->tenue);
    const struct {
        std::string titulo, que;
        NVGcolor color;
    } filas[] = {{"menus/limpia/x_actualiza"_i18n, "menus/limpia/x_oc_actualiza_que"_i18n, acento},
                 {"menus/limpia/x_queda"_i18n, "menus/limpia/x_queda_que"_i18n, verde},
                 {"menus/limpia/x_quita"_i18n, "menus/limpia/x_oc_quita_que"_i18n, dorado}};
    fy = arriba + 68.0f;
    for (const auto& f : filas) {
        punto(vg, dx + 6.0f, fy, 5.0f, f.color);
        linea(vg, dx + 24.0f, fy, f.titulo, 17.0f, der - 24.0f, f.color, f.color);
        nvgFontSize(vg, 16.0f);
        fy += 13.0f + marcado::parrafoMarcado(vg, dx + 24.0f, fy + 13.0f, der - 24.0f, 22.0f, f.que, this->texto, dorado, true) + 26.0f;
    }

    visto(vg, x + 12.0f, abajo + 31.0f, 12.0f, this->getAlpha());
    linea(vg, x + 36.0f, abajo + 31.0f, "menus/limpia/x_oc_apagado"_i18n, 17.0f, ancho - 36.0f, this->texto, verde);
}

void ExplicaPack::pasos(NVGcontext* vg, float x, float y, float ancho)
{
    const std::string pasos[][2] = {{"menus/limpia/x_paso1"_i18n, "menus/limpia/x_paso1_sub"_i18n},
                                    {"menus/limpia/x_paso2"_i18n, "menus/limpia/x_paso2_sub"_i18n},
                                    {"menus/limpia/x_paso3"_i18n, "menus/limpia/x_paso3_sub"_i18n}};
    const NVGcolor acento = this->a(oqb::acentoClaro());
    NVGcolor fondo = oqb::acentoClaro();
    fondo.a = 0.16f;
    float fy = y + 124.0f;
    int n = 0;
    for (const auto& p : pasos) {
        raya(vg, x, fy, ancho, this->getAlpha());
        punto(vg, x + 24.0f, fy + 43.0f, 22.0f, this->a(fondo));
        nvgFontSize(vg, 22.0f);
        nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
        nvgFillColor(vg, acento);
        nvgBeginPath(vg);
        nvgText(vg, x + 24.0f, fy + 44.0f, std::to_string(++n).c_str(), nullptr);
        linea(vg, x + 74.0f, fy + 30.0f, p[0], 21.0f, ancho - 74.0f, this->texto, this->texto);
        linea(vg, x + 74.0f, fy + 58.0f, p[1], 17.0f, ancho - 74.0f, this->tenue, this->tenue);
        fy += 86.0f;
    }
    raya(vg, x, fy, ancho, this->getAlpha());
    visto(vg, x + 24.0f, fy + 37.0f, 14.0f, this->getAlpha());
    linea(vg, x + 74.0f, fy + 37.0f, "menus/limpia/x_nunca"_i18n, 18.0f, ancho - 74.0f, this->texto, this->a(oqb::verdeTexto()));
}

EligeLimpieza::EligeLimpieza(std::function<std::string()> nombre, std::function<void(bool)> elegir)
    : nombre(std::move(nombre)), elegir(std::move(elegir))
{
    const auto mover = [this](int a) {
        this->elegida = a;
        return true;
    };
    this->registerAction("", brls::Key::DLEFT, [mover] { return mover(0); }, true);
    this->registerAction("", brls::Key::DRIGHT, [mover] { return mover(1); }, true);
    this->registerAction("brls/hints/ok"_i18n, brls::Key::A, [this] {
        this->aceptar();
        return true;
    });
    this->registerAction("menus/limpia/cancelar"_i18n, brls::Key::B, [] {
        brls::Application::popView();
        return true;
    });
}

void EligeLimpieza::willAppear(bool resetState)
{
    this->desde = std::chrono::steady_clock::now();
    brls::View::willAppear(resetState);
}

void EligeLimpieza::aceptar()
{
    // El mismo toque que paso la explicacion no debe elegir: se ignora lo que
    // llegue en el primer medio segundo.
    if (std::chrono::steady_clock::now() - this->desde < std::chrono::milliseconds(500)) return;
    this->elegir(this->elegida == 0);
}

void EligeLimpieza::draw(NVGcontext* vg, int x, int y, unsigned width, unsigned height, brls::Style* style, brls::FrameContext* ctx)
{
    const float alfa = this->getAlpha(), ix = x + 100.0f, ancho = width - 200.0f;
    const NVGcolor texto = this->a(ctx->theme->textColor), tenue = this->a(ctx->theme->descriptionColor);
    const NVGcolor acento = this->a(oqb::acentoClaro()), verde = this->a(oqb::verdeTexto()), dorado = this->a(oqb::doradoTexto());
    nvgSave(vg);
    nvgFontFaceId(vg, ctx->fontStash->regular);
    linea(vg, ix, y + 46.0f, "menus/limpia/modo_titulo"_i18n, 30.0f, ancho, texto, texto);
    linea(vg, ix, y + 84.0f, fmt::format("menus/limpia/modo_para"_i18n, this->nombre()), 19.0f, ancho, tenue, tenue);

    const struct {
        std::string titulo, etiqueta, cuando, queda, quita, decides;
    } ops[] = {{"menus/limpia/modo_cero"_i18n, "menus/limpia/modo_recomendada"_i18n, "menus/limpia/modo_cero_cuando"_i18n, "menus/limpia/modo_queda"_i18n,
                "menus/limpia/modo_cero_quita"_i18n, "menus/limpia/modo_cero_decides"_i18n},
               {"menus/limpia/modo_elegir"_i18n, "", "menus/limpia/modo_elegir_cuando"_i18n, "menus/limpia/modo_queda"_i18n,
                "menus/limpia/modo_elegir_quita"_i18n, "menus/limpia/modo_elegir_decides"_i18n}};
    const float w = (ancho - 20.0f) / 2.0f, h = 346.0f, top = y + 118.0f;
    this->touchZones.clear();
    for (int i = 0; i < 2; ++i) {
        const auto& o = ops[i];
        const bool con = i == this->elegida;
        const float px = ix + i * (w + 20.0f), tx = px + 26.0f, tw = w - 52.0f;
        nvgBeginPath(vg);
        nvgRoundedRect(vg, px, top, w, h, 14.0f);
        nvgFillColor(vg, con ? conAlfa(oqb::acentoClaro(), 0.08f * alfa) : this->a(oqb::velo(8)));
        nvgFill(vg);
        nvgStrokeColor(vg, con ? acento : this->a(oqb::velo(55)));
        nvgStrokeWidth(vg, con ? 3.0f : 1.0f);
        nvgStroke(vg);

        const float pw = o.etiqueta.empty() ? 0.0f : pildora(vg, 0, 0, o.etiqueta, 1.0f, false) + 16.0f;
        linea(vg, tx, top + 36.0f, o.titulo, 25.0f, tw - pw, texto, texto);
        if (pw > 0.0f) {
            const float largo = std::min(nvgTextBounds(vg, 0, 0, o.titulo.c_str(), nullptr, nullptr), tw - pw);
            pildora(vg, tx + largo + 16.0f, top + 36.0f, o.etiqueta, alfa, true);
        }
        linea(vg, tx, top + 68.0f, o.cuando, 17.0f, tw, tenue, tenue);
        raya(vg, tx, top + 94.0f, tw, alfa);

        const auto fila = [&](float fy, const std::string& titulo, const std::string& que, NVGcolor color) {
            punto(vg, tx + 5.0f, fy, 5.0f, color);
            linea(vg, tx + 22.0f, fy, titulo, 18.0f, tw - 22.0f, color, color);
            nvgFontSize(vg, 17.0f);
            marcado::parrafoMarcado(vg, tx + 22.0f, fy + 14.0f, tw - 22.0f, 23.0f, que, texto, texto, true);
        };
        fila(top + 120.0f, "menus/limpia/x_queda"_i18n, o.queda, verde);
        fila(top + 192.0f, "menus/limpia/x_quita"_i18n, o.quita, dorado);
        fila(top + 280.0f, "menus/limpia/tu_decides"_i18n, o.decides, acento);
        this->touchZone(px, top, w, h, [this, i] {
            this->elegida = i;
            this->aceptar();
        });
    }
    visto(vg, ix + 12.0f, y + 505.0f, 12.0f, alfa);
    linea(vg, ix + 36.0f, y + 505.0f, "menus/limpia/modo_todavia"_i18n, 18.0f, ancho - 36.0f, texto, verde);
    nvgRestore(vg);
}
