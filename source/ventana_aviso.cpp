#include "ventana_aviso.hpp"

#include <algorithm>
#include <cctype>

#include "oqb_theme.hpp"

namespace i18n = brls::i18n;
using namespace i18n::literals;

namespace {

    constexpr float ANCHO = 680.0f, MARGEN = 40.0f, ALTO_BOTON = 54.0f, ALTO_MAXIMO = 664.0f;
    constexpr size_t TITULO_MAXIMO = 90;

    size_t letras(const std::string& t)
    {
        return std::count_if(t.begin(), t.end(), [](char c) { return (static_cast<unsigned char>(c) & 0xC0) != 0x80; });
    }

    bool terminaEn(const std::string& t, const std::string& fin)
    {
        return t.size() >= fin.size() && t.compare(t.size() - fin.size(), fin.size(), fin) == 0;
    }

    std::string recortar(const std::string& t)
    {
        const size_t a = t.find_first_not_of(" \n"), b = t.find_last_not_of(" \n");
        return a == std::string::npos ? "" : t.substr(a, b - a + 1);
    }

    // Un titulo no lleva punto ni dos puntos al final (los suspensivos si).
    std::string comoTitulo(std::string t)
    {
        t = recortar(t);
        if (terminaEn(t, "。")) t.erase(t.size() - 3);
        else if (!terminaEn(t, "..") && (terminaEn(t, ".") || terminaEn(t, ":"))) t.pop_back();
        return t;
    }

    // Donde termina la primera frase, o npos.
    size_t finFrase(const std::string& t)
    {
        const bool pregunta = t.rfind("¿", 0) == 0;
        for (size_t i = 0; i < t.size(); ++i) {
            if (t.compare(i, 3, "。") == 0 || t.compare(i, 3, "？") == 0) return i + 3;
            if (t[i] == '\n') return i;
            if (i + 1 < t.size() && t[i + 1] != ' ' && t[i + 1] != '\n') continue;
            if (t[i] == '?') return i + 1;
            if (pregunta) continue;  // un punto en medio es de un nombre: «¿Eliminar Dr. Mario?»
            if (t[i] == '!') return i + 1;
            if (t[i] != '.') continue;
            // «Dr.» no cierra una frase; «la SD.» y «en uso.» si.
            size_t ini = i;
            while (ini > 0 && t[ini - 1] != ' ' && t[ini - 1] != '\n') --ini;
            const auto letra = [&](size_t n) { return static_cast<unsigned char>(t[n]); };
            const bool abreviatura = i - ini < 2 || (i - ini < 4 && std::isupper(letra(ini)) && std::islower(letra(i - 1)));
            if (!abreviatura) return i + 1;
        }
        return std::string::npos;
    }

    void separar(const std::string& texto, std::string& titulo, std::string& cuerpo)
    {
        const std::string t = recortar(texto);
        cuerpo = t;
        // Una lista de pasos no tiene titulo.
        if (t.empty() || std::isdigit(static_cast<unsigned char>(t[0]))) return;
        const size_t fin = finFrase(t);
        titulo = comoTitulo(t.substr(0, fin));
        if (letras(titulo) > TITULO_MAXIMO) titulo.clear();
        else cuerpo = fin == std::string::npos ? "" : recortar(t.substr(fin));
    }

    // Los renglones de un parrafo sin marcas (tambien parte idiomas sin espacios).
    std::vector<marcado::Trozos> renglonesSimples(NVGcontext* vg, const std::string& texto, float ancho)
    {
        std::vector<marcado::Trozos> out;
        const char* p = texto.c_str();
        const char* fin = p + texto.size();
        NVGtextRow filas[4];
        while (p < fin) {
            const int n = nvgTextBreakLines(vg, p, fin, ancho, filas, 4);
            if (n <= 0) break;
            for (int i = 0; i < n; ++i) out.push_back({{std::string(filas[i].start, filas[i].end), false}});
            p = filas[n - 1].next;
        }
        return out;
    }

}  // namespace

class VentanaAviso::Boton : public brls::Button
{
public:
    enum class Clase { Normal, Principal, Peligro };

    Boton(const std::string& texto) : brls::Button(brls::ButtonStyle::REGULAR), texto(texto) {}

    // El aro de la seleccion lo dibuja el boton.
    void onFocusGained() override { this->focused = true; }
    void onFocusLost() override { this->focused = false; }

    void draw(NVGcontext* vg, int x, int y, unsigned width, unsigned height, brls::Style* style, brls::FrameContext* ctx) override
    {
        const bool acento = this->clase == Clase::Principal, rojo = this->clase == Clase::Peligro;
        const float r = height / 2.0f;
        nvgBeginPath(vg);
        nvgRoundedRect(vg, x, y, width, height, r);
        nvgFillColor(vg, this->a(acento ? oqb::acentoFuerte() : rojo ? nvgRGB(190, 62, 62) : oqb::velo(38)));
        nvgFill(vg);
        if (this->focused) {
            nvgBeginPath(vg);
            nvgRoundedRect(vg, x - 5.0f, y - 5.0f, width + 10.0f, height + 10.0f, r + 5.0f);
            nvgStrokeColor(vg, this->a(acento ? ctx->theme->textColor : oqb::acentoFuerte()));
            nvgStrokeWidth(vg, 2.5f);
            nvgStroke(vg);
        }
        nvgFontFaceId(vg, ctx->fontStash->regular);
        nvgFontSize(vg, TAM);
        // Un texto largo (otros idiomas) se achica antes que salirse.
        const float w = nvgTextBounds(vg, 0, 0, this->texto.c_str(), nullptr, nullptr), cabe = width - 32.0f;
        if (w > cabe) nvgFontSize(vg, std::max(13.0f, TAM * cabe / w));
        nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
        nvgFillColor(vg, this->a(rojo ? nvgRGB(255, 255, 255) : !acento ? ctx->theme->textColor : oqb::oscuro() ? oqb::sobreAcento() : nvgRGB(255, 255, 255)));
        nvgBeginPath(vg);
        nvgText(vg, x + width / 2.0f, y + height / 2.0f + 1.0f, this->texto.c_str(), nullptr);
    }

    static constexpr float TAM = 20.0f;
    const std::string texto;
    Clase clase = Clase::Normal;
};

VentanaAviso::VentanaAviso(const std::string& texto)
{
    separar(texto, this->titulo, this->cuerpo);
    this->iniciar();
}

VentanaAviso::VentanaAviso(const std::string& titulo, const std::string& cuerpo) : titulo(titulo), cuerpo(cuerpo)
{
    this->iniciar();
}

VentanaAviso::~VentanaAviso()
{
    for (Boton* b : this->botones) delete b;
}

void VentanaAviso::iniciar()
{
    this->registerAction("brls/hints/back"_i18n, brls::Key::B, [this] {
        if (this->cancelable) this->close();
        return this->cancelable;
    });
}

void VentanaAviso::addButton(const std::string& etiqueta, brls::GenericEvent::Callback cb)
{
    Boton* b = new Boton(etiqueta);
    b->setParent(this);
    b->getClickEvent()->subscribe(cb);
    if (this->botones.empty()) b->clase = Boton::Clase::Principal;
    this->botones.push_back(b);
}

void VentanaAviso::principal(size_t indice, bool elegido)
{
    if (indice >= this->botones.size()) return;
    for (size_t i = 0; i < this->botones.size(); ++i) this->botones[i]->clase = i == indice ? Boton::Clase::Principal : Boton::Clase::Normal;
    if (elegido) this->elegido = indice;
}

void VentanaAviso::peligro(size_t indice)
{
    if (indice >= this->botones.size()) return;
    for (size_t i = 0; i < this->botones.size(); ++i) this->botones[i]->clase = i == indice ? Boton::Clase::Peligro : Boton::Clase::Normal;
    this->elegido = indice == 0 && this->botones.size() > 1 ? 1 : 0;
}

void VentanaAviso::open() { brls::Application::pushView(this); }

void VentanaAviso::close(std::function<void(void)> cb) { brls::Application::popView(brls::ViewAnimation::FADE, cb); }

brls::View* VentanaAviso::getDefaultFocus() { return this->botones.empty() ? nullptr : this->botones[this->elegido]; }

brls::View* VentanaAviso::getNextFocus(brls::FocusDirection direction, brls::View* currentView)
{
    const auto it = std::find(this->botones.begin(), this->botones.end(), currentView);
    if (it == this->botones.end()) return nullptr;
    if (direction == brls::FocusDirection::LEFT && it != this->botones.begin()) return *(it - 1);
    if (direction == brls::FocusDirection::RIGHT && it + 1 != this->botones.end()) return *(it + 1);
    return nullptr;
}

// Reparte los textos en renglones y devuelve el alto de la ventana.
float VentanaAviso::armar(NVGcontext* vg, float tamCuerpo)
{
    const float ancho = ANCHO - 2 * MARGEN;
    this->lineas.clear();
    float y = 36.0f;
    const auto poner = [&](const std::string& texto, float tam, float paso, bool titulo) {
        nvgFontSize(vg, tam);
        nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
        for (auto& r : this->marcas ? marcado::renglones(vg, texto, ancho) : renglonesSimples(vg, texto, ancho)) {
            this->lineas.push_back({std::move(r), y + paso / 2, tam, titulo});
            y += paso;
        }
    };
    if (!this->titulo.empty()) {
        poner(this->titulo, 25.0f, 34.0f, true);
        if (!this->cuerpo.empty()) y += 10.0f;
    }
    const float paso = tamCuerpo * 1.47f;
    for (size_t i = 0; i < this->cuerpo.size();) {
        const size_t fin = std::min(this->cuerpo.find('\n', i), this->cuerpo.size());
        if (fin == i) y += 12.0f;  // renglon vacio: separa parrafos
        else poner(this->cuerpo.substr(i, fin - i), tamCuerpo, paso, false);
        i = fin + 1;
    }
    return y + 30.0f + ALTO_BOTON + 34.0f;
}

void VentanaAviso::layout(NVGcontext* vg, brls::Style* style, brls::FontStash* stash)
{
    nvgSave(vg);
    nvgFontFaceId(vg, stash->regular);
    // Un texto muy largo se achica para que los botones no queden fuera.
    for (float tam = 19.0f; tam >= 14.0f; tam -= 1.0f)
        if ((this->alto = this->armar(vg, tam)) <= ALTO_MAXIMO) break;
    this->vx = this->x + (this->width - ANCHO) / 2;
    this->vy = this->y + std::max(8.0f, (this->height - this->alto) / 2);

    // Botones a la derecha; si no entran, se reparten el ancho.
    constexpr float SEPARA = 16.0f;
    std::vector<float> anchos;
    float total = 0.0f;
    nvgFontSize(vg, Boton::TAM);
    for (const Boton* b : this->botones) {
        anchos.push_back(std::max(150.0f, nvgTextBounds(vg, 0, 0, b->texto.c_str(), nullptr, nullptr) + 56.0f));
        total += anchos.back();
    }
    nvgRestore(vg);
    if (this->botones.empty()) return;
    const float cabe = ANCHO - 2 * MARGEN - SEPARA * (this->botones.size() - 1);
    if (total > cabe) {
        for (float& w : anchos) w *= cabe / total;
        total = cabe;
    }
    float bx = this->vx + ANCHO - MARGEN - total - SEPARA * (this->botones.size() - 1);
    for (size_t i = 0; i < this->botones.size(); ++i) {
        this->botones[i]->setBoundaries(bx, this->vy + this->alto - 34.0f - ALTO_BOTON, anchos[i], ALTO_BOTON);
        this->botones[i]->invalidate();
        bx += anchos[i] + SEPARA;
    }
}

void VentanaAviso::draw(NVGcontext* vg, int x, int y, unsigned width, unsigned height, brls::Style* style, brls::FrameContext* ctx)
{
    nvgBeginPath(vg);
    nvgRect(vg, x, y, width, height);
    nvgFillColor(vg, this->a(nvgRGBA(0, 0, 0, 180)));
    nvgFill(vg);

    nvgBeginPath(vg);
    nvgRoundedRect(vg, this->vx, this->vy, ANCHO, this->alto, 26.0f);
    nvgFillColor(vg, this->a(oqb::tarjeta()));
    nvgFill(vg);
    nvgStrokeColor(vg, this->a(oqb::velo(40)));
    nvgStrokeWidth(vg, 1.5f);
    nvgStroke(vg);

    nvgFontFaceId(vg, ctx->fontStash->regular);
    const NVGcolor texto = ctx->theme->textColor, rojo = this->a(oqb::rojoTexto());
    NVGcolor suave = texto;
    suave.a *= 0.8f;
    for (const Renglon& r : this->lineas) {
        nvgFontSize(vg, r.tam);
        marcado::dibujarTrozos(vg, this->vx + MARGEN, this->vy + r.cy, r.trozos, this->a(r.titulo ? texto : suave), rojo);
    }

    for (Boton* b : this->botones) b->frame(ctx);
}
