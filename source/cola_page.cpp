#include "cola_page.hpp"

#include <cmath>

#include "cola.hpp"
#include "confirm_page.hpp"
#include "worker_page.hpp"
#include "oqb_theme.hpp"
#include "dialogo_centrado.hpp"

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
        brls::Dialog* d = new DialogoCentrado("menus/cola/pantalla_pregunta"_i18n, 400);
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
        brls::Dialog* d = new DialogoCentrado(fmt::format("menus/cola/pantalla_cambiar"_i18n, ahora), 420);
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
        brls::StagedAppletFrame* frame = new brls::StagedAppletFrame();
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
    this->registerAction("menus/cola/limpiar"_i18n, brls::Key::Y, [] {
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
    this->registerAction("menus/cola/pantalla_como"_i18n, brls::Key::PLUS, [] {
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
    brls::AppletFrame* marco = new brls::AppletFrame(false, false);
    marco->setContentView(new ColaPage());
    brls::PopupFrame::open("menus/cola/titulo"_i18n, marco, "", "");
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
            this->updateActionHint(brls::Key::Y, limpiar ? "menus/cola/limpiar"_i18n : "");
            this->updateActionHint(brls::Key::A, ver ? "menus/cola/ver"_i18n : "");
            this->updateActionHint(brls::Key::X, !quitar ? "" : this->cursor == 0 ? "menus/common/cancel"_i18n : "menus/cola/quitar_corto"_i18n);
        }
    }

    const float lx = x + 50.0f, ancho = width - 100.0f;
    float ly = y + 30.0f;
    const NVGcolor tinta = this->a(ctx->theme->textColor);
    const NVGcolor gris = this->a(oqb::grisTexto());
    const NVGcolor acento = this->a(oqb::acentoFuerte());
    nvgFontFaceId(vg, ctx->fontStash->regular);

    this->touchZones.clear();
    const auto marco = [&](bool sel, float alto, int fila) {
        // Táctil: tocar una fila la elige; tocarla otra vez la abre.
        this->touchZone(lx - 14, ly - 8, ancho + 28, alto, [this, fila] {
            if (this->cursor == fila) brls::Application::onGamepadButtonPressed(GLFW_GAMEPAD_BUTTON_A, false);
            else this->cursor = fila;
        });
        if (!sel) return;
        nvgBeginPath(vg);
        nvgRoundedRect(vg, lx - 14, ly - 8, ancho + 28, alto, 10.0f);
        nvgStrokeColor(vg, acento);
        nvgStrokeWidth(vg, 3.0f);
        nvgStroke(vg);
    };

    // Lo de ahora.
    texto(vg, lx, ly, "menus/cola/ahora"_i18n, 18.0f, gris);
    ly += 30.0f;
    if (e.trabajando) {
        marco(this->cursor == 0, 108.0f, 0);
        texto(vg, lx, ly, e.actual, 24.0f, tinta);
        std::string paso = e.paso;
        if (e.pasos > 1) paso += "  ·  " + std::to_string(e.pasoNum) + "/" + std::to_string(e.pasos);
        texto(vg, lx + ancho, ly + 4, paso, 18.0f, gris, NVG_ALIGN_RIGHT);
        ly += 38.0f;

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
        nvgRoundedRect(vg, lx, ly, ancho, 10, 5);
        nvgFillColor(vg, this->a(oqb::velo(40)));
        nvgFill(vg);
        nvgBeginPath(vg);
        nvgRoundedRect(vg, lx, ly, ancho * frac, 10, 5);
        nvgFillColor(vg, acento);
        nvgFill(vg);
        ly += 20.0f;
        texto(vg, lx, ly, e.detalle.empty() ? cifras : e.detalle, 16.0f, gris);
        texto(vg, lx + ancho, ly, std::to_string((int)std::lround(frac * 100)) + " %", 16.0f, gris, NVG_ALIGN_RIGHT);
        ly += 50.0f;
    }
    else {
        texto(vg, lx, ly, "menus/cola/nada"_i18n, 20.0f, gris);
        ly += 50.0f;
    }

    // Lo que espera.
    texto(vg, lx, ly, fmt::format("menus/cola/en_espera"_i18n, e.espera.size()), 18.0f, gris);
    ly += 32.0f;
    for (size_t i = 0; i < e.espera.size() && ly < y + height - 160; ++i) {
        marco(this->cursor == (int)i + 1, 40.0f, (int)i + 1);
        texto(vg, lx, ly, std::to_string(i + 1) + ".  " + e.espera[i], 20.0f, tinta);
        ly += 44.0f;
    }
    if (e.espera.empty()) ly += 4.0f;
    ly += 16.0f;

    // Lo ultimo terminado.
    if (!e.hechos.empty()) {
        texto(vg, lx, ly, "menus/cola/terminados"_i18n, 18.0f, gris);
        ly += 32.0f;
        for (const auto& h : e.hechos) {
            if (ly > y + height - 40) break;
            const bool bien = h.error.empty() && !h.cancelado;
            const std::string marca;  // la fuente no trae ✓ ni ✗: el color ya lo dice
            const std::string estado = h.cancelado ? "menus/cola/cancelado"_i18n : h.error;
            texto(vg, lx, ly, marca + h.nombre, 18.0f, bien ? this->a(oqb::verdeTexto()) : this->a(oqb::rojoTexto()));
            if (!estado.empty()) texto(vg, lx + ancho, ly, estado, 16.0f, gris, NVG_ALIGN_RIGHT);
            ly += 30.0f;
        }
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
