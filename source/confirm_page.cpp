#include "led.hpp"
#include "confirm_page.hpp"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <string>

#include "fs.hpp"
#include "icono_carga.hpp"
#include "main_frame.hpp"
#include "oqb_theme.hpp"
#include "pantalla_avance.hpp"
#include "utils.hpp"

namespace i18n = brls::i18n;
using namespace i18n::literals;

void MarcoEtapas::draw(NVGcontext* vg, int x, int y, unsigned width, unsigned height, brls::Style* style, brls::FrameContext* ctx)
{
    pantallaAvance::brillo(vg, x, y + style->AppletFrame.headerHeightRegular + 1.0f, width, y + height - style->AppletFrame.footerHeight, y + 250.0f, this->getAlpha());

    brls::AppletFrame::draw(vg, x, y, width, height, style, ctx);

    const unsigned total = this->getStagesCount(), actual = this->getCurrentStage();
    const float alto = 12.0f, largo = 30.0f, hueco = 18.0f;
    float px = x + width - 66.0f - (total ? (total - 1) * (alto + hueco) + largo : 0.0f);
    const float py = y + style->AppletFrame.headerHeightRegular / 2.0f - alto / 2.0f;
    if (total < 2) return;  // con una sola etapa no hay avance que mostrar
    for (unsigned i = 0; i < total; ++i) {
        const float w = i == actual ? largo : alto;
        nvgBeginPath(vg);
        nvgRoundedRect(vg, px, py, w, alto, alto / 2);
        nvgFillColor(vg, this->a(i <= actual ? oqb::acentoFuerte() : oqb::velo(60)));
        nvgFill(vg);
        px += w + hueco;
    }
}

void BotonOqb::draw(NVGcontext* vg, int x, int y, unsigned width, unsigned height, brls::Style* style, brls::FrameContext* ctx)
{
    const bool activo = this->getState() == brls::ButtonState::ENABLED;
    const float r = height / 2.0f;
    nvgBeginPath(vg);
    nvgRoundedRect(vg, x, y, width, height, r);
    nvgFillColor(vg, this->a(activo ? oqb::acentoFuerte() : oqb::velo(30)));
    nvgFill(vg);
    if (this->focused) {
        nvgBeginPath(vg);
        nvgRoundedRect(vg, x - 6.0f, y - 6.0f, width + 12.0f, height + 12.0f, r + 6.0f);
        nvgStrokeColor(vg, this->a(activo ? ctx->theme->textColor : oqb::velo(70)));
        nvgStrokeWidth(vg, 2.5f);
        nvgStroke(vg);
    }
    nvgFontFaceId(vg, ctx->fontStash->regular);
    // Un texto largo (otros idiomas) se achica antes que salirse.
    float tam = 22.0f;
    nvgFontSize(vg, tam);
    const float ancho = nvgTextBounds(vg, 0, 0, this->texto.c_str(), nullptr, nullptr), cabe = width - 36.0f;
    if (ancho > cabe) nvgFontSize(vg, tam = std::max(14.0f, tam * cabe / ancho));
    nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
    nvgFillColor(vg, this->a(activo ? (oqb::oscuro() ? oqb::sobreAcento() : nvgRGB(255, 255, 255)) : ctx->theme->descriptionColor));
    nvgBeginPath(vg);
    nvgText(vg, x + width / 2.0f, y + height / 2.0f + 1.0f, this->texto.c_str(), nullptr);
}

ConfirmPage* ConfirmPage::conIcono(const std::string& ruta, std::vector<uint8_t> bytes, const std::string& titulo, const std::string& sub)
{
    this->iconoRuta = ruta;
    this->iconoBytes = std::move(bytes);
    this->titulo = titulo;
    this->sub = sub;
    return this;
}

ConfirmPage* ConfirmPage::exito(const std::string& titulo, const std::string& sub)
{
    this->trifuerza = true;
    this->titulo = titulo;
    this->sub = sub;
    return this;
}

float ConfirmPage::tamTitulo(NVGcontext* vg, float ancho) const
{
    nvgFontSize(vg, 32.0f);
    const float w = nvgTextBounds(vg, 0, 0, this->titulo.c_str(), nullptr, nullptr);
    return w <= ancho ? 32.0f : std::max(18.0f, 32.0f * ancho / w);
}

// Los tres triangulos se encienden uno tras otro y se quedan; al final, unos rayos.
void ConfirmPage::dibujarTrifuerza(NVGcontext* vg, float cx, float cy)
{
    const auto ahora = std::chrono::steady_clock::now();
    if (this->inicioTrifuerza == std::chrono::steady_clock::time_point{}) this->inicioTrifuerza = ahora;
    const float t = std::chrono::duration<float>(ahora - this->inicioTrifuerza).count() - 0.15f;
    nvgSave(vg);
    nvgGlobalAlpha(vg, this->getAlpha());
    drawTrifuerzaEncendido(vg, cx, cy, t, 3.7f);
    const float p = std::clamp((t - duracionEncendido()) / 0.35f, 0.0f, 1.0f);
    if (p > 0.0f) {
        NVGcolor c = oqb::acentoBase(true);
        c.a = p;
        nvgStrokeColor(vg, c);
        nvgStrokeWidth(vg, 4.0f);
        nvgLineCap(vg, NVG_ROUND);
        for (int i = 0; i < 6; ++i) {
            const float r = (-150.0f + i * 24.0f) * (float)M_PI / 180.0f, de = 86.0f, a = de + 18.0f * p;
            nvgBeginPath(vg);
            nvgMoveTo(vg, cx + std::cos(r) * de, cy + 6.0f + std::sin(r) * de);
            nvgLineTo(vg, cx + std::cos(r) * a, cy + 6.0f + std::sin(r) * a);
            nvgStroke(vg);
        }
    }
    nvgRestore(vg);
}

ConfirmPage::ConfirmPage(brls::StagedAppletFrame* frame, const std::string& text)
{
    this->button = (new BotonOqb())->setLabel("menus/common/back"_i18n);
    this->button->setParent(this);
    this->button->getClickEvent()->subscribe([frame, this](View* view) {
        if (!frame->isLastStage())
            frame->nextStage();
        /* Al terminar se vuelve a donde se estaba (la pestaña y la tarjeta desde
           donde se abrio la accion). Antes se armaba una ventana principal nueva
           encima, que siempre abria en Inicio y apilaba ventanas. Las pestañas se
           actualizan solas al volver (appUpdates::generacionInstalaciones, Recargable). */
        else if (this->goHome)
            brls::Application::popView();
    });

    this->label = new brls::Label(brls::LabelStyle::DIALOG, text, true);
    this->label->setHorizontalAlign(NVG_ALIGN_CENTER);
    this->label->setParent(this);
}

ConfirmPage* ConfirmPage::returnToList()
{
    this->goHome = false;
    this->button->setLabel("menus/common/back_to_list"_i18n);
    this->button->getClickEvent()->subscribe([](View* view) { brls::Application::popView(); });
    return this;
}

ConfirmPage* ConfirmPage::volverDosAtras(const std::string& etiqueta)
{
    this->goHome = false;
    this->button->setLabel(etiqueta);
    // El segundo cierre va en el callback: dos popView seguidos sacarian dos
    // veces la misma vista, porque la primera sigue en la pila mientras se anima.
    this->button->getClickEvent()->subscribe([](View* view) {
        brls::Application::popView(brls::ViewAnimation::FADE, [] { brls::Application::popView(); });
    });
    return this;
}

ConfirmPage_Done::ConfirmPage_Done(brls::StagedAppletFrame* frame, const std::string& text) : ConfirmPage(frame, text)
{
    this->button->setLabel("menus/common/go_home"_i18n);
    this->done = true;
    // Otros textos pueden contar un error: ahi no hay nada que festejar.
    this->trifuerza = text.rfind("menus/common/all_done"_i18n, 0) == 0;
}

ConfirmPage_AppUpdate::ConfirmPage_AppUpdate(brls::StagedAppletFrame* frame, const std::string& text) : ConfirmPage_Done(frame, text)
{
    this->goHome = false;
    this->button->setLabel(util::isForwarder() ? "menus/common/close_app"_i18n : "menus/common/open_new_version"_i18n);
    this->button->getClickEvent()->subscribe([](View* view) {
        if (util::isForwarder()) {
            // Se instala aqui mismo y la app se cierra; se abre de nuevo desde el menu.
            util::installPendingAppUpdate();
            brls::Application::quit();
            return;
        }
        envSetNextLoad(FORWARDER_PATH, FORWARDER_PATH);
        romfsExit();
        brls::Application::quit();
    });
    this->registerAction("", brls::Key::B, [this] { return true; });
}

ConfirmPage_SelfUpdate::ConfirmPage_SelfUpdate(brls::StagedAppletFrame* frame, const std::string& text) : ConfirmPage_Done(frame, text)
{
    this->goHome = false;
    this->button->setLabel("menus/common/ok"_i18n);
    this->button->getClickEvent()->subscribe([](View* view) {
        util::restartApp();
    });
    this->registerAction("", brls::Key::B, [this] { return true; });
}

void ConfirmPage_AmsUpdate::reiniciar(bool erista)
{
    if (erista) {
        util::rebootToPayload(RCM_PAYLOAD_PATH);
    }
    else {
        /* Sin el payload de la app no se aplica el Atmosphère nuevo al
           reiniciar: mejor decirlo que apagar y dejarlo a medias. */
        if (!util::prepareMarikoPayload()) {
            util::showDialogBoxInfo("menus/errors/mariko_payload_failed"_i18n);
            return;
        }
        util::shutDown(true);
    }
}

ConfirmPage_AmsUpdate::ConfirmPage_AmsUpdate(brls::StagedAppletFrame* frame, const std::string& text, bool erista) : ConfirmPage_Done(frame, text)
{
    this->goHome = false;
    this->button->setLabel(erista ? "menus/common/reboot"_i18n : "menus/common/shut_down"_i18n);
    this->button->getClickEvent()->subscribe([erista](View* view) { reiniciar(erista); });
    this->registerAction("", brls::Key::B, [this] { return true; });
};

ConfirmPage_Deferred::ConfirmPage_Deferred(brls::StagedAppletFrame* frame, std::shared_ptr<std::string> message)
    : ConfirmPage_Done(frame, ""), message(std::move(message))
{
}

void ConfirmPage_Deferred::draw(NVGcontext* vg, int x, int y, unsigned width, unsigned height, brls::Style* style, brls::FrameContext* ctx)
{
    if (!this->applied) {
        this->applied = true;
        this->label->setText(*this->message);
        this->invalidate();
    }
    ConfirmPage_Done::draw(vg, x, y, width, height, style, ctx);
}

void ConfirmPage::draw(NVGcontext* vg, int x, int y, unsigned width, unsigned height, brls::Style* style, brls::FrameContext* ctx)
{
    if (!this->done) {
        auto end = std::chrono::high_resolution_clock::now();
        auto missing = std::max(1l - std::chrono::duration_cast<std::chrono::seconds>(end - start).count(), 0l);
        auto text = std::string("menus/common/continue"_i18n);
        if (missing > 0) {
            this->button->setLabel(fmt::format("{} ({})", text, missing));
            this->button->setState(brls::ButtonState::DISABLED);
        }
        else {
            this->button->setLabel(text);
            this->button->setState(brls::ButtonState::ENABLED);
        }
        this->button->invalidate();
    }
    else {
        this->button->setState(brls::ButtonState::ENABLED);
    }
    const float cx = x + width / 2.0f, cy = y + 118.0f;
    if (this->titulo.empty()) {
        // La Trifuerza, si el texto le deja lugar.
        if (this->trifuerza && this->label->getY() >= y + 200) this->dibujarTrifuerza(vg, cx, cy);
        this->label->frame(ctx);
    }
    else {
        if (this->trifuerza)
            this->dibujarTrifuerza(vg, cx, cy);
        else {
            if (this->icono == -1) {
                this->icono = !this->iconoRuta.empty() ? nvgCreateImage(vg, this->iconoRuta.c_str(), 0)
                              : !this->iconoBytes.empty() ? nvgCreateImageMem(vg, 0, this->iconoBytes.data(), this->iconoBytes.size())
                                                          : 0;
                if (this->icono <= 0) this->icono = nvgCreateImage(vg, "romfs:/iconos/generico.png", 0);
                if (this->icono < 0) this->icono = 0;
            }
            if (this->icono > 0) {
                const float lado = 132.0f, ix = cx - lado / 2, iy = cy - lado / 2 + 10.0f;
                nvgBeginPath(vg);
                nvgRoundedRect(vg, ix, iy, lado, lado, 26.0f);
                nvgFillPaint(vg, nvgImagePattern(vg, ix, iy, lado, lado, 0, this->icono, this->getAlpha()));
                nvgFill(vg);
                nvgStrokeColor(vg, this->a(oqb::velo(50)));
                nvgStrokeWidth(vg, 1.5f);
                nvgStroke(vg);
            }
        }
        nvgFontFaceId(vg, ctx->fontStash->regular);
        nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
        nvgFontSize(vg, this->tamTitulo(vg, width - 160.0f));
        nvgFillColor(vg, this->a(ctx->theme->textColor));
        nvgBeginPath(vg);
        nvgText(vg, cx, y + 242.0f, this->titulo.c_str(), nullptr);
        nvgFontSize(vg, 19.0f);
        nvgTextLineHeight(vg, 1.35f);
        nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_TOP);
        nvgFillColor(vg, this->a(ctx->theme->descriptionColor));
        float ancho = std::min(820.0f, width - 160.0f), b[4];
        // Una descripcion larga se achica y se ensancha antes que tocar el boton.
        nvgTextBoxBounds(vg, 0, 0, ancho, this->sub.c_str(), nullptr, b);
        if (b[3] - b[1] > 84.0f) {
            nvgFontSize(vg, 17.0f);
            ancho = std::min(1000.0f, width - 100.0f);
        }
        nvgBeginPath(vg);
        nvgTextBox(vg, cx - ancho / 2, y + 276.0f, ancho, this->sub.c_str(), nullptr);
        nvgTextLineHeight(vg, 1.0f);
        nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_TOP);
    }
    this->button->frame(ctx);
}

brls::View* ConfirmPage::getDefaultFocus()
{
    return this->button;
}

void ConfirmPage::layout(NVGcontext* vg, brls::Style* style, brls::FontStash* stash)
{
    /* Margen a los lados: a todo el ancho el texto llegaba casi al borde de la
       pantalla y costaba leerlo. */
    constexpr unsigned MARGEN = 120;
    this->label->setWidth(this->width > MARGEN * 3 ? this->width - MARGEN * 2 : this->width);
    this->label->invalidate(true);
    // this->label->setBackground(brls::ViewBackground::DEBUG);
    /* Centrado en el espacio que queda sobre el boton, pero nunca por encima del
       borde: un texto largo (la explicacion de la instalacion limpia) quedaba con
       la y negativa, fuera de la vista, y la pantalla se veia vacia. */
    const int zona = (int)this->height - (int)style->CrashFrame.buttonHeight * 3 - 20;
    int arriba = std::max(24, (zona - (int)this->label->getHeight()) / 2);
    // Con la Trifuerza encima, el texto va debajo de ella (si cabe sobre el boton).
    if (this->trifuerza && 224 + (int)this->label->getHeight() <= zona) arriba = std::max(224, arriba);
    this->label->setBoundaries(
        this->x + this->width / 2 - this->label->getWidth() / 2,
        this->y + arriba,
        this->label->getWidth(),
        this->label->getHeight());

    /* Si el texto no cabe sobre el boton, el boton baja hasta quedar debajo
       del texto (sin salirse de la vista) en vez de taparlo. */
    int botonY = (int)this->height - (int)style->CrashFrame.buttonHeight * 3;
    const int finTexto = arriba + (int)this->label->getHeight() + 16;
    if (finTexto > botonY)
        botonY = std::min(finTexto, (int)this->height - (int)style->CrashFrame.buttonHeight - 8);
    this->button->setBoundaries(
        this->x + this->width / 2 - style->CrashFrame.buttonWidth / 2,
        this->y + botonY,
        style->CrashFrame.buttonWidth,
        style->CrashFrame.buttonHeight);
    this->button->invalidate();

    start = std::chrono::high_resolution_clock::now() + std::chrono::milliseconds(150);
}

ConfirmPage::~ConfirmPage()
{
    if (this->icono > 0) nvgDeleteImage(brls::Application::getNVGContext(), this->icono);
    delete this->label;
    delete this->button;
}
void ConfirmPage_AmsUpdate::draw(NVGcontext* vg, int x, int y, unsigned width, unsigned height, brls::Style* style, brls::FrameContext* ctx)
{
    // Al aparecer (no al construirse: el flujo se arma antes de instalar y el
    // pulso de la instalación la taparía): fija y suave hasta que se reinicie.
    if (!this->luzPuesta) {
        this->luzPuesta = true;
        led::reinicio();
    }
    ConfirmPage_Done::draw(vg, x, y, width, height, style, ctx);
}
