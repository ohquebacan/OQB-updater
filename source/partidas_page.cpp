#include "partidas_page.hpp"

#include <algorithm>
#include <borealis.hpp>
#include <cmath>

#include "desliz.hpp"
#include "oqb_theme.hpp"

namespace i18n = brls::i18n;
using namespace i18n::literals;

namespace {

    std::string cortar(NVGcontext* vg, const std::string& texto, float ancho)
    {
        if (nvgTextBounds(vg, 0, 0, texto.c_str(), nullptr, nullptr) <= ancho) return texto;
        std::string s = texto;
        while (!s.empty()) {
            do s.pop_back();
            while (!s.empty() && (static_cast<unsigned char>(s.back()) & 0xC0) == 0x80);  // caracter entero
            if (!s.empty()) s.pop_back();
            const std::string prueba = s + "…";
            if (nvgTextBounds(vg, 0, 0, prueba.c_str(), nullptr, nullptr) <= ancho) return prueba;
        }
        return "…";
    }

    class Vista : public brls::View
    {
        static constexpr int COLUMNAS = 4;
        std::vector<partidas::Juego> juegos;
        std::vector<int> imagenes;  // en el orden de `juegos`; 0 = sin icono
        std::string boton;
        std::function<void()> accion;
        int fila = 0;  // la primera que se ve
        Desliz desliz;

        int filas() const { return ((int)this->juegos.size() + COLUMNAS - 1) / COLUMNAS; }

        void mover(int d) { this->fila = std::clamp(this->fila + d, 0, std::max(0, this->filas() - 3)); }  // entran tres

        // Hasta dos lineas centradas; la segunda con «…» si sobra.
        void nombre(NVGcontext* vg, float cx, float y, float ancho, const std::string& t)
        {
            NVGtextRow r[2];
            const char* fin = t.c_str() + t.size();
            const int n = nvgTextBreakLines(vg, t.c_str(), fin, ancho, r, 2);
            for (int i = 0; i < n; ++i) {
                const std::string linea = i == 1 ? cortar(vg, std::string(r[i].start, fin), ancho) : std::string(r[i].start, r[i].end);
                nvgBeginPath(vg);
                nvgText(vg, cx, y + i * 18.0f, linea.c_str(), nullptr);
            }
        }

    public:
        Vista(std::vector<partidas::Juego> juegos, const std::string& boton, std::function<void()> accion)
            : juegos(std::move(juegos)), boton(boton), accion(std::move(accion))
        {
            this->registerAction("", brls::Key::DUP, [this] { this->mover(-1); return true; }, true);
            this->registerAction("", brls::Key::DDOWN, [this] { this->mover(1); return true; }, true);
            this->registerAction(boton, brls::Key::A, [this] { this->accion(); return true; });
        }

        ~Vista() override
        {
            for (const int img : this->imagenes)
                if (img > 0) nvgDeleteImage(brls::Application::getNVGContext(), img);
        }

        brls::View* getDefaultFocus() override { return this; }
        // Sin el recuadro de foco de borealis alrededor de toda la pantalla.
        void onFocusGained() override { this->focused = true; }
        void onFocusLost() override { this->focused = false; }
        bool onTouchDrag(float dx, float dy, bool fin) override
        {
            this->desliz.arrastrar(dy, fin);
            return true;
        }
        void layout(NVGcontext*, brls::Style*, brls::FontStash*) override {}

        void draw(NVGcontext* vg, int x, int y, unsigned width, unsigned height, brls::Style*, brls::FrameContext* ctx) override
        {
            this->touchZones.clear();
            const NVGcolor texto = this->a(ctx->theme->textColor), tenue = this->a(ctx->theme->descriptionColor);
            nvgFontFaceId(vg, ctx->fontStash->regular);
            nvgTextLineHeight(vg, 1.3f);

            // A la izquierda, los juegos.
            const float izq = x + 40.0f, celda = 148.0f, icono = 108.0f, altoFila = 166.0f, fondoLista = y + height;
            nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_TOP);
            nvgFontSize(vg, 18.0f);
            nvgFillColor(vg, this->a(oqb::verdeTexto()));
            nvgBeginPath(vg);
            nvgText(vg, izq + 4.0f, y + 18.0f, "menus/bacan/partidas_tus"_i18n.c_str(), nullptr);

            const float listaY = y + 52.0f, alto = fondoLista - listaY;
            this->desliz.paso(this->filas() * altoFila - alto, this->fila * altoFila, this->fila * altoFila + alto, alto);
            // Con el dedo, la cruceta sigue desde donde quedo.
            if (!this->desliz.libre()) this->fila = std::clamp((int)std::lround(this->desliz.limitada() / altoFila), 0, std::max(0, this->filas() - 3));
            // Un icono por cuadro: leerlos todos de una vez se notaria al abrir.
            if (this->imagenes.size() < this->juegos.size()) {
                const auto& j = this->juegos[this->imagenes.size()];
                std::vector<uint8_t> jpg = j.icono ? j.icono() : std::vector<uint8_t>{};
                this->imagenes.push_back(jpg.empty() ? 0 : std::max(0, nvgCreateImageMem(vg, 0, jpg.data(), jpg.size())));
            }
            nvgSave(vg);
            nvgScissor(vg, izq - 4.0f, listaY, celda * COLUMNAS + 8.0f, alto);
            for (int i = 0; i < (int)this->juegos.size(); ++i) {
                const float ix = izq + (i % COLUMNAS) * celda + (celda - icono) / 2, iy = listaY + (i / COLUMNAS) * altoFila - this->desliz.pos;
                if (iy + altoFila < listaY || iy > fondoLista) continue;
                const int img = i < (int)this->imagenes.size() ? this->imagenes[i] : 0;
                nvgBeginPath(vg);
                nvgRoundedRect(vg, ix, iy, icono, icono, 16.0f);
                if (img > 0) nvgFillPaint(vg, nvgImagePattern(vg, ix, iy, icono, icono, 0, img, this->getAlpha()));
                else nvgFillColor(vg, this->a(oqb::velo(25)));
                nvgFill(vg);
                nvgFontSize(vg, 14.0f);
                nvgFillColor(vg, texto);
                nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_TOP);
                this->nombre(vg, ix + icono / 2, iy + icono + 8.0f, celda - 14.0f, this->juegos[i].nombre);
            }
            nvgRestore(vg);

            // A la derecha, como se ponen: una tarjeta con los colores de JKSV BACAN.
            const float der = izq + celda * COLUMNAS + 36.0f, w = x + width - 40.0f - der, top = y + 18.0f, h = height - 36.0f;
            const NVGcolor celeste = nvgRGB(38, 198, 218), coral = nvgRGB(255, 82, 92);
            auto conAlfa = [this](NVGcolor c, float alfa) {
                c.a = alfa;
                return this->a(c);
            };
            const float fuerza = oqb::oscuro() ? 0.26f : 0.20f;
            nvgBeginPath(vg);
            nvgRoundedRect(vg, der, top, w, h, 18.0f);
            nvgFillColor(vg, this->a(oqb::tarjeta()));
            nvgFill(vg);
            nvgBeginPath(vg);
            nvgRoundedRect(vg, der, top, w, h, 18.0f);
            nvgFillPaint(vg, nvgLinearGradient(vg, der, top, der + w * 0.6f, top + h * 0.6f, conAlfa(celeste, fuerza), conAlfa(celeste, 0.0f)));
            nvgFill(vg);
            nvgBeginPath(vg);
            nvgRoundedRect(vg, der, top, w, h, 18.0f);
            nvgFillPaint(vg, nvgLinearGradient(vg, der + w, top + h, der + w * 0.4f, top + h * 0.4f, conAlfa(coral, fuerza), conAlfa(coral, 0.0f)));
            nvgFill(vg);
            nvgBeginPath(vg);
            nvgRoundedRect(vg, der, top, w, h, 18.0f);
            nvgStrokePaint(vg, nvgLinearGradient(vg, der, top, der + w, top + h, conAlfa(celeste, 0.7f), conAlfa(coral, 0.7f)));
            nvgStrokeWidth(vg, 1.5f);
            nvgStroke(vg);

            const float mx = der + 26.0f, mw = w - 52.0f;
            const int bebas = nvgFindFont(vg, "bebas");
            if (bebas >= 0) nvgFontFaceId(vg, bebas);
            nvgFontSize(vg, 34.0f);
            nvgTextLetterSpacing(vg, 1.0f);
            nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
            nvgFillColor(vg, texto);
            nvgBeginPath(vg);
            nvgText(vg, mx, top + 42.0f, "menus/bacan/partidas_pasos"_i18n.c_str(), nullptr);
            nvgTextLetterSpacing(vg, 0.0f);
            nvgFontFaceId(vg, ctx->fontStash->regular);

            const std::string pasos[3][2] = {
                {"menus/bacan/paso1"_i18n, "menus/bacan/paso1_sub"_i18n},
                {"menus/bacan/paso2"_i18n, "menus/bacan/paso2_sub"_i18n},
                {"menus/bacan/paso3"_i18n, "menus/bacan/paso3_sub"_i18n},
            };
            const float paso0 = top + 98.0f, sep = 74.0f, radio = 19.0f;
            // La linea que une los numeros.
            nvgBeginPath(vg);
            nvgRect(vg, mx + radio - 1.0f, paso0, 2.0f, sep * 2);
            nvgFillColor(vg, this->a(oqb::velo(45)));
            nvgFill(vg);
            for (int i = 0; i < 3; ++i) {
                const float cy = paso0 + i * sep;
                nvgBeginPath(vg);
                nvgCircle(vg, mx + radio, cy, radio);
                nvgFillColor(vg, this->a(oqb::acentoFuerte()));
                nvgFill(vg);
                nvgFontSize(vg, 19.0f);
                nvgFillColor(vg, this->a(oqb::oscuro() ? oqb::sobreAcento() : nvgRGB(255, 255, 255)));
                nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
                nvgBeginPath(vg);
                nvgText(vg, mx + radio, cy + 1, std::to_string(i + 1).c_str(), nullptr);
                const float tx = mx + radio * 2 + 18.0f, tw = mx + mw - tx;
                nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
                nvgFontSize(vg, 19.0f);
                nvgFillColor(vg, texto);
                nvgBeginPath(vg);
                nvgText(vg, tx, cy - 11.0f, cortar(vg, pasos[i][0], tw).c_str(), nullptr);
                nvgFontSize(vg, 15.0f);
                nvgFillColor(vg, tenue);
                nvgBeginPath(vg);
                nvgText(vg, tx, cy + 13.0f, cortar(vg, pasos[i][1], tw).c_str(), nullptr);
            }

            // El boton, abajo del todo, y encima lo que da tranquilidad.
            const float bh = 54.0f, by = top + h - 26.0f - bh, nh = 84.0f, ny = by - 18.0f - nh;
            nvgBeginPath(vg);
            nvgRoundedRect(vg, mx, ny, mw, nh, 13.0f);
            nvgFillColor(vg, this->a(nvgRGBA(52, 213, 131, 40)));
            nvgFill(vg);
            nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_TOP);
            nvgFontSize(vg, 17.0f);
            nvgFillColor(vg, this->a(oqb::verdeTexto()));
            nvgBeginPath(vg);
            nvgText(vg, mx + 18.0f, ny + 11.0f, "menus/bacan/partidas_salvo"_i18n.c_str(), nullptr);
            nvgFontSize(vg, 15.0f);
            nvgFillColor(vg, texto);
            nvgBeginPath(vg);
            nvgTextBox(vg, mx + 18.0f, ny + 35.0f, mw - 36.0f, "menus/bacan/partidas_salvo_sub"_i18n.c_str(), nullptr);

            nvgBeginPath(vg);
            nvgRoundedRect(vg, mx, by, mw, bh, bh / 2);
            nvgFillColor(vg, this->a(oqb::acentoFuerte()));
            nvgFill(vg);
            nvgFontSize(vg, 20.0f);
            nvgFillColor(vg, this->a(oqb::oscuro() ? oqb::sobreAcento() : nvgRGB(255, 255, 255)));
            nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
            nvgBeginPath(vg);
            nvgText(vg, mx + mw / 2, by + bh / 2 + 1, this->boton.c_str(), nullptr);
            nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_TOP);
            this->touchZone(mx, by, mw, bh, [this] { this->accion(); });
        }
    };

}  // namespace

void partidas::abrir(std::vector<Juego> juegos, const std::string& boton, std::function<void()> accion)
{
    brls::AppletFrame* frame = new brls::AppletFrame(true, true);
    frame->setTitle("menus/bacan/partidas"_i18n);
    frame->setContentView(new Vista(std::move(juegos), boton, std::move(accion)));
    brls::Application::pushView(frame);
}
