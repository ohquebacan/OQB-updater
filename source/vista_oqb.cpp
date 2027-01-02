#include "vista_oqb.hpp"

#include <algorithm>
#include <cmath>

#include "oqb_theme.hpp"
#include "texto_marcado.hpp"

namespace vista {

    float Pincel::mide(const std::string& t, float tam) const
    {
        nvgFontSize(vg, tam);
        return nvgTextBounds(vg, 0, 0, t.c_str(), nullptr, nullptr);
    }

    // Deja puesto el tamaño que hace entrar el texto y lo devuelve cortado si ni asi entra.
    static std::string ajustar(NVGcontext* vg, const std::string& t, float tam, float ancho, float& w)
    {
        nvgFontSize(vg, tam);
        w = nvgTextBounds(vg, 0, 0, t.c_str(), nullptr, nullptr);
        if (w <= ancho) return t;
        nvgFontSize(vg, std::max(tam * 0.78f, tam * ancho / w));
        const std::string corto = marcado::cortar(vg, t, ancho);
        w = nvgTextBounds(vg, 0, 0, corto.c_str(), nullptr, nullptr);
        return corto;
    }

    static float escribir(NVGcontext* vg, float x, float cy, const std::string& t, float tam, NVGcolor c, float ancho, int lado)
    {
        float w = 0.0f;
        const std::string s = ajustar(vg, t, tam, ancho, w);
        nvgTextAlign(vg, lado | NVG_ALIGN_MIDDLE);
        nvgFillColor(vg, c);
        nvgBeginPath(vg);
        nvgText(vg, x, cy + 1.0f, s.c_str(), nullptr);
        return w;
    }

    void Pincel::izq(float x, float cy, const std::string& t, float tam, NVGcolor c, float ancho) const { escribir(vg, x, cy, t, tam, c, ancho, NVG_ALIGN_LEFT); }
    float Pincel::der(float x, float cy, const std::string& t, float tam, NVGcolor c, float ancho) const { return escribir(vg, x, cy, t, tam, c, ancho, NVG_ALIGN_RIGHT); }
    void Pincel::centro(float x, float cy, const std::string& t, float tam, NVGcolor c, float ancho) const { escribir(vg, x, cy, t, tam, c, ancho, NVG_ALIGN_CENTER); }

    float Pincel::parrafo(float x, float y, const std::string& t, float tam, NVGcolor c, float ancho, float paso, bool dibujar) const
    {
        nvgFontSize(vg, tam);
        size_t i = 0;
        while (i <= t.size()) {
            const size_t fin = std::min(t.find('\n', i), t.size());
            const std::string linea = t.substr(i, fin - i);
            if (linea.empty()) y += paso * 0.6f;
            // nvgTextBreakLines y no por palabras: parte tambien los idiomas sin espacios.
            const char* s = linea.c_str();
            const char* e = s + linea.size();
            NVGtextRow fila;
            while (s < e && nvgTextBreakLines(vg, s, e, ancho, &fila, 1) > 0) {
                if (dibujar) {
                    nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
                    nvgFillColor(vg, c);
                    nvgBeginPath(vg);
                    nvgText(vg, x, y + paso * 0.5f, fila.start, fila.end);
                }
                y += paso;
                if (fila.next <= s) break;
                s = fila.next;
            }
            i = fin + 1;
        }
        return y;
    }

    void Pincel::raya(float x, float y, float ancho) const { this->rect(x, y, ancho, 1.0f, 0.0f, suave(oqb::velo(45), alfa)); }
    void Pincel::rayaVertical(float x, float y, float alto) const { this->rect(x, y, 1.0f, alto, 0.0f, suave(oqb::velo(45), alfa)); }

    void Pincel::rect(float x, float y, float w, float h, float r, NVGcolor c) const
    {
        if (w <= 0.0f || h <= 0.0f) return;
        nvgBeginPath(vg);
        nvgRoundedRect(vg, x, y, w, h, r);
        nvgFillColor(vg, c);
        nvgFill(vg);
    }

    void Pincel::borde(float x, float y, float w, float h, float r, NVGcolor c, float grosor) const
    {
        nvgBeginPath(vg);
        nvgRoundedRect(vg, x, y, w, h, r);
        nvgStrokeColor(vg, c);
        nvgStrokeWidth(vg, grosor);
        nvgStroke(vg);
    }

    void Pincel::punto(float cx, float cy, float r, NVGcolor c) const
    {
        nvgBeginPath(vg);
        nvgCircle(vg, cx, cy, r);
        nvgFillColor(vg, c);
        nvgFill(vg);
    }

    void Pincel::visto(float cx, float cy, float r, NVGcolor c) const
    {
        this->punto(cx, cy, r, c);
        nvgBeginPath(vg);
        nvgMoveTo(vg, cx - r * 0.46f, cy + r * 0.02f);
        nvgLineTo(vg, cx - r * 0.12f, cy + r * 0.40f);
        nvgLineTo(vg, cx + r * 0.50f, cy - r * 0.38f);
        nvgStrokeColor(vg, sobreVerde);
        nvgStrokeWidth(vg, std::max(2.4f, r * 0.2f));
        nvgLineCap(vg, NVG_ROUND);
        nvgLineJoin(vg, NVG_ROUND);
        nvgStroke(vg);
    }

    void Pincel::aviso(float cx, float cy, float r, NVGcolor c, const std::string& t) const
    {
        this->punto(cx, cy, r, c);
        this->centro(cx, cy, t, r * 1.05f, sobreVerde, r * 1.8f);
    }

    void Pincel::numero(float cx, float cy, int n) const
    {
        this->punto(cx, cy, 22.0f, suave(acento, 0.16f));
        this->centro(cx, cy, std::to_string(n), 22.0f, acento, 40.0f);
    }

    void Pincel::foco(float x, float y, float w, float h) const
    {
        this->rect(x, y, w, h, 10.0f, suave(acento, 0.09f));
        this->borde(x, y, w, h, 10.0f, acento, 3.0f);
    }

    void Pincel::caja(float x, float y, float w, float h, bool elegida, NVGcolor c) const
    {
        this->rect(x, y, w, h, 14.0f, elegida ? suave(c, 0.09f) : suave(oqb::velo(8), alfa));
        this->borde(x, y, w, h, 14.0f, elegida ? c : suave(oqb::velo(55), alfa), elegida ? 3.0f : 1.0f);
    }

    float Pincel::pildora(float x, float cy, const std::string& t, NVGcolor c, bool dibujar) const
    {
        const float w = this->mide(t, 16.0f) + 26.0f;
        if (!dibujar) return w;
        this->rect(x, cy - 15.0f, w, 30.0f, 15.0f, suave(c, 0.17f));
        this->izq(x + 13.0f, cy, t, 16.0f, c, w);
        return w;
    }

    void Pincel::boton(float cx, float cy, const std::string& t, bool elegido, float ancho) const
    {
        const float h = 56.0f;
        this->rect(cx - ancho / 2, cy - h / 2, ancho, h, h / 2, elegido ? fuerte : suave(acento, 0.16f));
        if (elegido) this->borde(cx - ancho / 2 - 6.0f, cy - h / 2 - 6.0f, ancho + 12.0f, h + 12.0f, h / 2 + 6.0f, texto, 2.5f);
        this->centro(cx, cy, t, 21.0f, elegido ? sobreAcento : acento, ancho - 30.0f);
    }

    void Pincel::interruptor(float der, float cy, bool si) const
    {
        const NVGcolor c = si ? verde : tenue;
        this->rect(der - 46.0f, cy - 12.0f, 46.0f, 24.0f, 12.0f, si ? c : suave(c, 0.28f));
        this->punto(si ? der - 12.0f : der - 34.0f, cy, 9.0f, si ? sobreVerde : c);
    }

    void Pincel::nota(float y, const std::string& t, NVGcolor c) const
    {
        this->rect(130.0f, y, 1020.0f, 46.0f, 12.0f, suave(acento, 0.09f));
        this->izq(152.0f, y + 23.0f, t, 17.0f, c, 976.0f);
    }

    Pincel Pincel::de(NVGcontext* vg, brls::FrameContext* ctx, brls::View* v)
    {
        Pincel p;
        p.vg = vg;
        p.alfa = v->getAlpha();
        const auto con = [&p](NVGcolor c) { return suave(c, p.alfa); };
        p.texto = con(ctx->theme->textColor);
        p.tenue = con(ctx->theme->descriptionColor);
        p.claro = nvgLerpRGBA(p.texto, p.tenue, 0.22f);
        p.acento = con(oqb::acentoClaro());
        p.fuerte = con(oqb::acentoFuerte());
        p.verde = con(oqb::verdeTexto());
        p.dorado = con(oqb::doradoTexto());
        p.rojo = con(oqb::rojoTexto());
        p.sobreVerde = con(oqb::oscuro() ? nvgRGB(12, 28, 14) : nvgRGB(255, 255, 255));
        p.sobreAcento = con(oqb::oscuro() ? oqb::sobreAcento() : nvgRGB(255, 255, 255));
        nvgFontFaceId(vg, ctx->fontStash->regular);
        return p;
    }

    void Vista::draw(NVGcontext* vg, int x, int y, unsigned width, unsigned height, brls::Style* style, brls::FrameContext* ctx)
    {
        const Pincel p = Pincel::de(vg, ctx, this);
        this->touchZones.clear();
        this->dx = x - this->x0;
        this->dy = y - this->y0;
        nvgSave(vg);
        nvgTranslate(vg, this->dx, this->dy);
        nvgFontFaceId(vg, ctx->fontStash->regular);
        this->pintar(p);
        nvgRestore(vg);
    }

    void Vista::toque(float x, float y, float w, float h, std::function<void()> fn)
    {
        this->touchZone(x + this->dx, y + this->dy, w, h, std::move(fn));
    }

    void Vista::tecla(brls::Key key, std::function<void()> fn)
    {
        this->registerAction("", key, [fn = std::move(fn)] {
            fn();
            return true;
        }, true);
    }

    void Vista::accion(const std::string& texto, brls::Key key, std::function<void()> fn)
    {
        this->registerAction(texto, key, [fn = std::move(fn)] {
            fn();
            return true;
        });
    }

    void Vista::ayuda(brls::Key key, const std::string& texto)
    {
        for (auto& [k, t] : this->ayudas)
            if (k == key) {
                if (t == texto) return;
                t = texto;
                this->updateActionHint(key, texto);
                return;
            }
        this->ayudas.emplace_back(key, texto);
        this->updateActionHint(key, texto);
    }

    VistaLista::VistaLista()
    {
        const auto mover = [this](int n) {
            if (this->conFoco) this->elegir(this->elegida + n);
            else this->meta = std::clamp(this->meta + n, 0.0f, (float)std::max(0, this->total() - this->caben));
        };
        this->tecla(brls::Key::DUP, [mover] { mover(-1); });
        this->tecla(brls::Key::DDOWN, [mover] { mover(1); });
    }

    void VistaLista::elegir(int i)
    {
        const int n = this->total();
        i = std::clamp(i, 0, std::max(0, n - 1));
        const bool otra = i != this->elegida;
        this->elegida = i;
        if (i < this->meta) this->meta = i;
        if (i > this->meta + this->caben - 1) this->meta = i - this->caben + 1;
        this->meta = std::clamp(this->meta, 0.0f, (float)std::max(0, n - this->caben));
        if (otra) this->cambio();
    }

    bool VistaLista::onTouchDrag(float dx, float dy, bool fin)
    {
        const float maximo = (float)std::max(0, this->total() - this->caben);
        if (maximo <= 0.0f) return false;
        if (this->arrastre == 0.0f) this->arrastre = this->pos + 1.0f;  // + 1: el 0 es «sin arrastrar»
        this->pos = this->meta = std::clamp(this->arrastre - 1.0f - dy / this->altoFila, 0.0f, maximo);
        if (fin) {
            this->arrastre = 0.0f;
            this->meta = std::round(this->pos);
        }
        // Lo elegido sigue a la vista.
        const int primera = (int)std::ceil(this->pos), antes = this->elegida;
        this->elegida = std::clamp(this->elegida, primera, std::max(primera, primera + this->caben - 1));
        this->elegida = std::clamp(this->elegida, 0, std::max(0, this->total() - 1));
        if (this->elegida != antes) this->cambio();
        return true;
    }

    void VistaLista::lista(const Pincel& p, const Zona& z)
    {
        const int n = this->total();
        this->caben = std::max(1, z.visibles);
        this->altoFila = z.alto;
        this->elegida = std::clamp(this->elegida, 0, std::max(0, n - 1));
        const float maximo = (float)std::max(0, n - z.visibles);
        this->meta = std::clamp(this->meta, 0.0f, maximo);
        this->pos += (this->meta - this->pos) * 0.35f;
        if (std::fabs(this->meta - this->pos) < 0.01f) this->pos = this->meta;
        const float altoTotal = z.alto * z.visibles;
        nvgSave(p.vg);
        nvgIntersectScissor(p.vg, z.x - 20.0f, z.y - 3.0f, z.ancho + 40.0f, altoTotal + 6.0f);
        for (int i = std::max(0, (int)std::floor(this->pos)); i < n && i <= (int)std::ceil(this->pos) + z.visibles - 1; ++i) {
            const float y = z.y + (i - this->pos) * z.alto;
            const bool con = this->conFoco && i == this->elegida;
            if (con) p.foco(z.x - 12.0f, y + 1.0f, z.ancho + 24.0f, z.alto - 2.0f);
            else if (!this->conFoco || (i + 1 != this->elegida && i + 1 < n)) p.raya(z.x, y + z.alto, z.ancho);
            this->fila(p, i, y, con);
            const float arriba = std::max(y, z.y), abajo = std::min(y + z.alto, z.y + altoTotal);
            if (abajo > arriba)
                this->toque(z.x - 12.0f, arriba, z.ancho + 24.0f, abajo - arriba, [this, i] {
                    const bool misma = i == this->elegida;
                    this->elegir(i);
                    if (this->tocarAbre || misma) this->aceptar();
                });
        }
        nvgRestore(p.vg);
        // Cuanto queda: una barra fina a la derecha.
        if (maximo > 0.0f) {
            const float h = altoTotal * z.visibles / n, r = altoTotal - h;
            p.rect(z.x + z.ancho + 18.0f, z.y + r * (this->pos / maximo), 4.0f, h, 2.0f, Pincel::suave(p.tenue, 0.55f));
        }
    }

    static int letra(NVGcontext* vg, const char* nombre, const char* ruta)
    {
        int id = nvgFindFont(vg, nombre);
        if (id >= 0) return id;
        id = nvgCreateFont(vg, nombre, ruta);
        // A Upheaval le faltan las tildes: salen de la letra normal.
        if (id >= 0) nvgAddFallbackFontId(vg, id, brls::Application::getFontStash()->regular);
        return id;
    }
    int letraTitulos(NVGcontext* vg) { return letra(vg, "upheaval", "romfs:/fonts/upheavtt.ttf"); }
    int letraGrande(NVGcontext* vg) { return letra(vg, "bebas", "romfs:/fonts/BebasNeue-Regular.ttf"); }

    Imagen::~Imagen()
    {
        if (this->id > 0) nvgDeleteImage(brls::Application::getNVGContext(), this->id);
    }

    void Imagen::poner(std::vector<uint8_t> d)
    {
        this->datos = std::move(d);
    }

    void Imagen::poner(const std::string& r)
    {
        this->ruta = r;
    }

    bool Imagen::dibujar(const Pincel& p, float x, float y, float lado, float radio)
    {
        if (this->id < 0) {
            if (!this->datos.empty()) this->id = nvgCreateImageMem(p.vg, 0, this->datos.data(), (int)this->datos.size());
            else if (!this->ruta.empty()) this->id = nvgCreateImage(p.vg, this->ruta.c_str(), 0);
            this->id = std::max(0, this->id);
            std::vector<uint8_t>().swap(this->datos);
        }
        if (this->id <= 0) return false;
        nvgBeginPath(p.vg);
        nvgRoundedRect(p.vg, x, y, lado, lado, radio);
        nvgFillPaint(p.vg, nvgImagePattern(p.vg, x, y, lado, lado, 0, this->id, p.alfa));
        nvgFill(p.vg);
        return true;
    }

    Marco::Marco(brls::View* v) : AppletFrame(true, true), vista(v)
    {
        this->headerStyle = static_cast<brls::HeaderStyle>(-1);  // ninguno de los dos: no dibuja cabecera
        this->setContentView(v);
    }

    void Marco::layout(NVGcontext* vg, brls::Style* style, brls::FontStash* stash)
    {
        this->vista->setBoundaries(this->x + this->leftPadding, this->y, this->width - this->leftPadding - this->rightPadding, this->height - style->AppletFrame.footerHeight);
        AppletFrame::layout(vg, style, stash);
    }

    brls::AppletFrame* abrir(const std::string& titulo, brls::View* v)
    {
        auto* frame = new brls::AppletFrame(true, true);
        frame->setTitle(titulo);
        frame->setContentView(v);
        brls::Application::pushView(frame);
        return frame;
    }

}  // namespace vista
