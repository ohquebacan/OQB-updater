#pragma once

#include <borealis.hpp>
#include <chrono>
#include <memory>
#include <string>
#include <vector>

// El marco de las tareas por etapas: un brillo muy leve del tema detras y, arriba,
// los puntos con el de la etapa actual alargado.
class MarcoEtapas : public brls::StagedAppletFrame
{
public:
    void draw(NVGcontext* vg, int x, int y, unsigned width, unsigned height, brls::Style* style, brls::FrameContext* ctx) override;
};

// El boton redondo con el color del tema.
class BotonOqb : public brls::Button
{
    std::string texto;

public:
    BotonOqb() : brls::Button(brls::ButtonStyle::REGULAR) { this->setCornerRadius(33.0f); }
    BotonOqb* setLabel(const std::string& t)
    {
        this->texto = t;
        return this;
    }
    void draw(NVGcontext* vg, int x, int y, unsigned width, unsigned height, brls::Style* style, brls::FrameContext* ctx) override;
    // El aro del foco lo dibuja el boton.
    void onFocusGained() override { this->focused = true; }
    void onFocusLost() override { this->focused = false; }
};

class ConfirmPage : public brls::View
{
private:
    // Con titulo: icono (o la Trifuerza), titulo y una linea debajo, en vez del texto.
    std::string titulo, sub, iconoRuta;
    std::vector<uint8_t> iconoBytes;
    int icono = -1;  // textura; -1 sin crear
    std::chrono::steady_clock::time_point inicioTrifuerza{};
    float tamTitulo(NVGcontext* vg, float ancho) const;
    void dibujarTrifuerza(NVGcontext* vg, float cx, float cy);

protected:
    bool trifuerza = false;  // salio bien: la Trifuerza se enciende arriba del texto
    BotonOqb* button = nullptr;
    brls::Label* label = nullptr;
    std::chrono::system_clock::time_point start = std::chrono::high_resolution_clock::now();
    bool done = false;
    // Al terminar, volver a la pantalla de inicio. No, si el boton cierra la app o reinicia.
    bool goHome = true;

public:
    ConfirmPage(brls::StagedAppletFrame* frame, const std::string& text);
    ~ConfirmPage();

    void draw(NVGcontext* vg, int x, int y, unsigned width, unsigned height, brls::Style* style, brls::FrameContext* ctx) override;
    void layout(NVGcontext* vg, brls::Style* style, brls::FontStash* stash) override;
    brls::View* getDefaultFocus() override;

    // Al terminar, volver a la lista desde donde se instaló (una sección del catálogo)
    // en vez de al inicio, para seguir eligiendo cosas de ahí mismo.
    ConfirmPage* returnToList();
    // El icono (archivo, o el JPEG del .nro), una pregunta y una linea que la explica.
    ConfirmPage* conIcono(const std::string& ruta, std::vector<uint8_t> bytes, const std::string& titulo, const std::string& sub);
    // Al terminar bien: la Trifuerza completa con lo que quedo hecho.
    ConfirmPage* exito(const std::string& titulo, const std::string& sub);
    // Al terminar, cierra este marco y el de abajo (la ventana desde la que se
    // abrio) con el boton `etiqueta`: p. ej. bajar la base desde Trucos vuelve a Trucos.
    ConfirmPage* volverDosAtras(const std::string& etiqueta);
    // Texto largo de varios pasos (como la explicacion de la instalacion limpia):
    // letra de lectura, alineado a la izquierda y boton "Continuar".
    ConfirmPage* explicacion()
    {
        this->button->setLabel(brls::i18n::getStr("menus/common/continue"));
        this->label->setFontSize(brls::Application::getStyle()->Label.regularFontSize);
        this->label->setHorizontalAlign(NVG_ALIGN_LEFT);
        return this;
    }
};

class ConfirmPage_Done : public ConfirmPage
{
public:
    ConfirmPage_Done(brls::StagedAppletFrame* frame, const std::string& text);
};

class ConfirmPage_AppUpdate : public ConfirmPage_Done
{
public:
    ConfirmPage_AppUpdate(brls::StagedAppletFrame* frame, const std::string& text);
};

class ConfirmPage_AmsUpdate : public ConfirmPage_Done
{
private:
    bool luzPuesta = false;  // la luz de «hay que reiniciar» se pone al mostrarse, no al armar el flujo

public:
    ConfirmPage_AmsUpdate(brls::StagedAppletFrame* frame, const std::string& text, bool erista = true);
    // Lo que hace su botón: arranca con lo nuevo (o avisa si no se puede).
    static void reiniciar(bool erista);
    void draw(NVGcontext* vg, int x, int y, unsigned width, unsigned height, brls::Style* style, brls::FrameContext* ctx) override;
};

class ConfirmPage_SelfUpdate : public ConfirmPage_Done
{
public:
    ConfirmPage_SelfUpdate(brls::StagedAppletFrame* frame, const std::string& text);
};

// Página cuyo texto se decide recién al dibujarse. La usa el flujo de
// forwarders: el worker corre en otro hilo y deja ahí su resultado, y el texto
// se lee desde el hilo de la UI, que es el único que puede tocar las vistas.
class ConfirmPage_Deferred : public ConfirmPage_Done
{
private:
    std::shared_ptr<std::string> message;
    bool applied = false;

public:
    ConfirmPage_Deferred(brls::StagedAppletFrame* frame, std::shared_ptr<std::string> message);
    void draw(NVGcontext* vg, int x, int y, unsigned width, unsigned height, brls::Style* style, brls::FrameContext* ctx) override;
};