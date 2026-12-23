#include "colores_page.hpp"

#include <switch.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <memory>

#include "color_swapper.hpp"
#include "confirm_page.hpp"
#include "constants.hpp"
#include "oqb_theme.hpp"
#include "progress_event.hpp"
#include "utils.hpp"
#include "vista_oqb.hpp"
#include "worker_page.hpp"

namespace i18n = brls::i18n;
using namespace i18n::literals;

namespace {
    /* Las cuatro partes de un mando, en RGB.
       Joy-Con: izquierdo cuerpo y botones, derecho cuerpo y botones.
       Pro: cuerpo, botones, grip izquierdo y grip derecho. */
    using Color = std::array<int, 3>;
    using Colores = std::array<Color, 4>;

    // El entero del mando es 0xBBGGRR.
    Color separar(u32 v) { return {int(v & 0xFF), int((v >> 8) & 0xFF), int((v >> 16) & 0xFF)}; }
    int juntar(const Color& c) { return (c[2] << 16) | (c[1] << 8) | c[0]; }
    NVGcolor pintura(const Color& c, float alfa) { return nvgRGBAf(c[0] / 255.0f, c[1] / 255.0f, c[2] / 255.0f, alfa); }

    std::string t(const char* clave) { return i18n::getStr(std::string("menus/color_picker/") + clave); }

    /* El mando se arma con capas en grises (cada parte por separado) que se tiñen
       con su color, y encima los brillos. Vienen de 640x480. */
    class Mando
    {
    public:
        explicit Mando(bool pro) : pro(pro) {}
        Mando(const Mando&) = delete;
        Mando& operator=(const Mando&) = delete;
        ~Mando()
        {
            for (int id : this->capas)
                if (id > 0) nvgDeleteImage(brls::Application::getNVGContext(), id);
        }

        void dibujar(const vista::Pincel& p, float x, float y, float w, const Colores& c)
        {
            if (!this->leidas) {
                this->leidas = true;
                const std::string base = this->pro ? "romfs:/mandos/pro_" : "romfs:/mandos/joy_";
                for (int i = 0; i < (this->pro ? 4 : 5); ++i) this->capas[i] = nvgCreateImage(p.vg, (base + std::to_string(i) + ".png").c_str(), 0);
                this->capas[BRILLO] = nvgCreateImage(p.vg, (base + "brillo.png").c_str(), 0);
            }
            const auto capa = [&](int i, NVGcolor color) {
                if (this->capas[i] <= 0) return;
                NVGpaint tinta = nvgImagePattern(p.vg, x, y, w, w * 0.75f, 0, this->capas[i], 1.0f);
                tinta.innerColor = tinta.outerColor = color;
                nvgBeginPath(p.vg);
                nvgRect(p.vg, x, y, w, w * 0.75f);
                nvgFillPaint(p.vg, tinta);
                nvgFill(p.vg);
            };
            // Pro: los grips antes que el cuerpo. Joy-Con: primero el riel, que siempre es negro.
            if (!this->pro) capa(4, nvgRGBAf(0.149f, 0.149f, 0.165f, p.alfa));
            static const int ORDEN[2][4] = {{0, 2, 1, 3}, {2, 3, 0, 1}};
            for (int i : ORDEN[this->pro]) capa(i, pintura(c[i], p.alfa));
            capa(BRILLO, nvgRGBAf(1.0f, 1.0f, 1.0f, p.alfa));
        }

    private:
        static constexpr int BRILLO = 5;
        const bool pro;
        bool leidas = false;
        int capas[6] = {};
    };

    // La caja del mando, un poco mas clara que las demas: los mandos negros se distinguen.
    void cajaMando(const vista::Pincel& p, float x, float y, float w, float h)
    {
        p.caja(x, y, w, h);
        if (oqb::oscuro()) p.rect(x + 1.0f, y + 1.0f, w - 2.0f, h - 2.0f, 13.0f, nvgRGBAf(0.106f, 0.110f, 0.133f, p.alfa));
    }

    // 0 si se pudo.
    int aplicar(bool pro, const std::vector<int>& valores)
    {
        hiddbgInitialize();
        hidsysInitialize();
        const int res = pro ? PC::setColor(valores) : JC::setColor(valores);
        hiddbgExit();
        hidsysExit();
        return res;
    }

    constexpr Color BOTON_NEGRO{22, 22, 24};

    /* Los Pro de fábrica tienen los botones negros, pero traen grabado un tono claro,
       que es el que usa la consola en su icono. Se dibujan como son de verdad; lo que
       se aplica y lo que se edita sigue siendo el valor grabado. */
    Colores comoSeVe(bool pro, Colores c)
    {
        const bool claro = c[1] == Color{0xE6, 0xE6, 0xE6} || c[1] == Color{0xFF, 0xFF, 0xFF};
        const bool negro = c[0] == Color{0x2D, 0x2D, 0x2D} || c[0] == Color{0x31, 0x32, 0x32} || c[0] == Color{0x32, 0x31, 0x32} || c[0] == Color{0x32, 0x32, 0x32};
        if (pro && claro && negro) c[1] = BOTON_NEGRO;
        return c;
    }

    std::string fallo(bool pro, int res)
    {
        return fmt::format("menus/color_picker/apply_failed"_i18n, pro ? t("the_pro_controller") : t("the_joycons"), res);
    }

    /* Los del mando. Sin mando que leer (o si responde todo en cero) van los de
       fabrica, con los botones distintos del cuerpo, y `leidos` queda en false. */
    Colores actuales(bool pro, bool& leidos)
    {
        const auto sirve = [&leidos](const Colores& c) {
            leidos = std::any_of(c.begin(), c.end(), [](const Color& x) { return x != Color{0, 0, 0}; });
            return leidos;
        };
        if (!pro) {
            HidNpadControllerColor izq, der;
            if (R_SUCCEEDED(hidGetNpadControllerColorSplit(HidNpadIdType_Handheld, &izq, &der))) {
                const Colores c = {separar(izq.main), separar(izq.sub), separar(der.main), separar(der.sub)};
                if (sirve(c)) return c;
            }
            leidos = false;
            return {Color{130, 130, 130}, Color{15, 15, 15}, Color{130, 130, 130}, Color{15, 15, 15}};
        }
        // La memoria del mando es la unica que trae los grips; si no se deja leer, van como el cuerpo.
        int v[4][3];
        hiddbgInitialize();
        hidsysInitialize();
        const bool bien = PC::readColors(v);
        hiddbgExit();
        hidsysExit();
        if (bien) {
            Colores c;
            for (int i = 0; i < 4; ++i) c[i] = {v[i][0], v[i][1], v[i][2]};
            if (sirve(c)) return c;
        }
        HidNpadControllerColor uno;
        if (R_SUCCEEDED(hidGetNpadControllerColorSingle(HidNpadIdType_No1, &uno))) {
            const Colores c = {separar(uno.main), separar(uno.sub), separar(uno.main), separar(uno.main)};
            if (sirve(c)) return c;
        }
        leidos = false;
        return {Color{45, 45, 45}, BOTON_NEGRO, Color{45, 45, 45}, Color{45, 45, 45}};
    }

    // Los nombres vienen en ingles del catalogo; los conocidos se traducen.
    std::string nombreColor(const std::string& nombre)
    {
        std::string clave;
        for (unsigned char l : nombre) {
            if (std::isalnum(l)) clave += (char)std::tolower(l);
            else if (!clave.empty() && clave.back() != '_') clave += '_';
        }
        while (!clave.empty() && clave.back() == '_') clave.pop_back();
        if (clave.empty()) return nombre;
        const std::string ruta = "menus/colores/" + clave, texto = i18n::getStr(ruta);
        return texto.empty() || texto == ruta ? nombre : texto;
    }

    // Personalizado: el mando a la izquierda; la parte y sus tres colores a la derecha.
    class Gusto : public vista::Vista
    {
    public:
        Gusto(bool pro, const Colores& c) : pro(pro), c(c), dibujo(pro)
        {
            this->accion(t("apply"), brls::Key::A, [this] { this->poner(); });
            this->accion(t("otra_parte"), brls::Key::X, [this] { this->parte = (this->parte + 1) % 4; });
            this->accion("+16", brls::Key::R, [this] { this->mover(16); });
            this->accion("-16", brls::Key::L, [this] { this->mover(-16); });
            this->tecla(brls::Key::DUP, [this] { this->canal = (this->canal + 2) % 3; });
            this->tecla(brls::Key::DDOWN, [this] { this->canal = (this->canal + 1) % 3; });
            this->tecla(brls::Key::DLEFT, [this] { this->mover(-1); });
            this->tecla(brls::Key::DRIGHT, [this] { this->mover(1); });
        }

        // Arrastrar una barra pone ese color en ese valor.
        bool onTouchDrag(float dx, float dy, bool fin) override
        {
            const float y = brls::Application::touchStartY, x = brls::Application::touchStartX;
            const int i = (int)std::floor((y - 334.0f) / 68.0f);
            if (x < 730.0f || x > 1100.0f || i < 0 || i > 2 || y - 334.0f - i * 68.0f > 60.0f) return false;
            this->fijar(i, x + dx);
            return true;
        }

    protected:
        void pintar(const vista::Pincel& p) override
        {
            cajaMando(p, 130.0f, 112.0f, 500.0f, 440.0f);
            this->dibujo.dibujar(p, 145.0f, 150.0f, 470.0f, this->c);

            static const char* const PARTES[2][4] = {{"ji", "jib", "jd", "jdb"}, {"pb", "pbb", "pi", "pd"}};
            for (int i = 0; i < 4; ++i) {
                const float x = 670.0f + (i % 2) * 246.0f, y = 112.0f + (i / 2) * 62.0f;
                const bool con = i == this->parte;
                p.rect(x, y, 234.0f, 50.0f, 25.0f, con ? p.fuerte : vista::Pincel::suave(p.acento, 0.13f));
                p.centro(x + 128.0f, y + 25.0f, t(PARTES[this->pro][i]), 18.0f, con ? p.sobreAcento : p.acento, 172.0f);
                p.punto(x + 25.0f, y + 25.0f, 12.0f, nvgRGBAf(0.59f, 0.59f, 0.61f, p.alfa));
                p.punto(x + 25.0f, y + 25.0f, 10.5f, pintura(this->c[i], p.alfa));
                this->toque(x, y, 234.0f, 50.0f, [this, i] { this->parte = i; });
            }

            const Color& v = this->c[this->parte];
            p.rect(670.0f, 258.0f, 80.0f, 52.0f, 10.0f, pintura(v, p.alfa));
            p.borde(670.0f, 258.0f, 80.0f, 52.0f, 10.0f, vista::Pincel::suave(p.tenue, 0.7f), 1.5f);
            p.izq(770.0f, 284.0f, fmt::format("#{:02X}{:02X}{:02X}", v[0], v[1], v[2]), 24.0f, p.texto);

            static const char* const CANALES[3] = {"rojo", "verde", "azul"};
            const NVGcolor tonos[3] = {nvgRGBAf(0.90f, 0.22f, 0.21f, p.alfa), nvgRGBAf(0.26f, 0.63f, 0.28f, p.alfa), nvgRGBAf(0.12f, 0.53f, 0.90f, p.alfa)};
            for (int i = 0; i < 3; ++i) {
                const float y = 364.0f + i * 68.0f, x = 750.0f + 330.0f * v[i] / 255.0f;
                if (i == this->canal) p.foco(658.0f, y - 30.0f, 504.0f, 60.0f);
                p.izq(672.0f, y, t(CANALES[i]), 19.0f, p.texto, 66.0f);
                p.rect(750.0f, y - 7.0f, 330.0f, 14.0f, 7.0f, vista::Pincel::suave(p.tenue, 0.28f));
                p.rect(750.0f, y - 7.0f, std::max(14.0f, x - 750.0f), 14.0f, 7.0f, tonos[i]);
                p.punto(x, y, 13.0f, tonos[i]);
                p.punto(x, y, 10.0f, nvgRGBAf(1.0f, 1.0f, 1.0f, p.alfa));
                p.der(1146.0f, y, std::to_string(v[i]), 20.0f, p.texto, 56.0f);
                this->toque(658.0f, y - 30.0f, 504.0f, 60.0f, [this, i] {
                    if (brls::Application::touchStartX >= 730.0f && brls::Application::touchStartX <= 1100.0f) this->fijar(i, brls::Application::touchStartX);
                    else this->canal = i;
                });
            }
            p.izq(130.0f, 592.0f, t("ayuda"), 17.0f, p.tenue);
        }

    private:
        void mover(int d)
        {
            int& v = this->c[this->parte][this->canal];
            v = std::clamp(v + d, 0, 255);
        }
        void fijar(int i, float x)
        {
            this->canal = i;
            this->c[this->parte][i] = (int)std::lround(std::clamp((x - 750.0f) / 330.0f, 0.0f, 1.0f) * 255.0f);
        }
        void poner()
        {
            const int res = aplicar(this->pro, {juntar(this->c[0]), juntar(this->c[1]), juntar(this->c[2]), juntar(this->c[3])});
            if (res) util::showDialogBoxInfo(fallo(this->pro, res));
            else brls::Application::notify(t("puesto"));
        }

        const bool pro;
        Colores c;
        Mando dibujo;
        int parte = 0, canal = 0;
    };

    // Los colores listos para poner, con el mando pintado al lado.
    class Lista : public vista::VistaLista
    {
    public:
        explicit Lista(bool pro) : pro(pro), dibujo(pro)
        {
            this->tocarAbre = false;
            this->leer();
            this->accion(t("apply"), brls::Key::A, [this] { this->aceptar(); });
            this->accion(t("guardar"), brls::Key::Y, [this] { this->guardar(); });
        }

        void willAppear(bool resetState) override
        {
            if (this->guardando) {
                this->guardando = false;
                this->leer();
                this->elegir(1);  // el recien guardado
            }
            // Al volver de aplicar pueden ser otros.
            this->ahora = actuales(this->pro, this->leidos);
            VistaLista::willAppear(resetState);
        }

    protected:
        int total() const override { return 1 + (int)this->perfiles.size(); }

        void fila(const vista::Pincel& p, int i, float y, bool) override
        {
            if (i == 0) {
                p.izq(146.0f, y + 26.0f, t("personalizado"), 21.0f, p.acento, 360.0f);
                p.izq(146.0f, y + 51.0f, t("personalizado_sub"), 15.0f, p.tenue, 360.0f);
                constexpr int GAJOS = 36;
                for (int g = 0; g < GAJOS; ++g) {
                    const float desde = 2.0f * NVG_PI * g / GAJOS;
                    nvgBeginPath(p.vg);
                    nvgMoveTo(p.vg, 562.0f, y + 37.0f);
                    nvgArc(p.vg, 562.0f, y + 37.0f, 14.0f, desde, desde + 2.6f * NVG_PI / GAJOS, NVG_CW);
                    nvgClosePath(p.vg);
                    nvgFillColor(p.vg, nvgHSLA((float)g / GAJOS, 0.9f, 0.58f, (unsigned char)(255.0f * p.alfa)));
                    nvgFill(p.vg);
                }
                return;
            }
            const Colores& c = this->perfiles[i - 1].c;
            p.izq(146.0f, y + 37.0f, this->perfiles[i - 1].nombre, 21.0f, p.texto, 330.0f);
            // Como se ve el mando de izquierda a derecha. Joy-Con: los dos cuerpos.
            // Pro: grip, cuerpo y grip, que es en lo que cambian sus ediciones.
            const std::vector<int> partes = this->pro ? std::vector<int>{2, 0, 3} : std::vector<int>{0, 2};
            float x = 562.0f - 30.0f * (partes.size() - 1);
            for (const int parte : partes) {
                p.punto(x, y + 37.0f, 12.5f, vista::Pincel::suave(p.tenue, 0.8f));
                p.punto(x, y + 37.0f, 11.0f, pintura(c[parte], p.alfa));
                x += 30.0f;
            }
        }

        void pintar(const vista::Pincel& p) override
        {
            const bool propio = this->elegida == 0;
            this->ayuda(brls::Key::A, t(propio ? "personalizar" : "apply"));
            cajaMando(p, 630.0f, 112.0f, 520.0f, 390.0f);
            this->lista(p, {130.0f, 108.0f, 460.0f, 74.0f, 7});
            this->dibujo.dibujar(p, 670.0f, 128.0f, 440.0f, comoSeVe(this->pro, propio ? this->ahora : this->perfiles[this->elegida - 1].c));
            p.centro(890.0f, 482.0f, !propio ? this->perfiles[this->elegida - 1].nombre : t(!this->leidos ? "personalizado" : this->pro ? "asi_pc" : "asi_jc"), 20.0f, p.claro, 480.0f);
            p.izq(630.0f, 532.0f, t(this->pro ? "pc_antes" : "jc_antes"), 19.0f, p.texto, 520.0f);
            p.parrafo(630.0f, 554.0f, t(this->pro ? "pc_despues" : "jc_despues"), 16.0f, p.tenue, 520.0f, 24.0f);
        }

        void aceptar() override
        {
            if (this->elegida >= this->total()) return;
            const bool pro = this->pro;
            if (this->elegida == 0) {
                vista::abrir(t(pro ? "pc_titulo" : "jc_titulo") + " · " + t("personalizado"), new Gusto(pro, this->ahora));
                return;
            }
            const std::vector<int> valores = this->perfiles[this->elegida - 1].valores;
            brls::StagedAppletFrame* frame = new MarcoEtapas();
            frame->setTitle(t(pro ? "pc_titulo" : "jc_titulo"));
            auto mensaje = std::make_shared<std::string>();
            frame->addStage(new WorkerPage(frame, pro ? "menus/pro_con/changing"_i18n : "menus/joy_con/changing"_i18n, [mensaje, valores, pro]() {
                ProgressEvent::instance().setStep(1);
                const int res = aplicar(pro, valores);
                *mensaje = res ? fallo(pro, res) : pro ? "menus/pro_con/all_done"_i18n : "menus/joy_con/all_done"_i18n;
                ProgressEvent::instance().setStep(ProgressEvent::instance().getMax());
            }));
            frame->addStage(new ConfirmPage_Deferred(frame, mensaje));
            brls::Application::pushView(frame);
        }

    private:
        struct Perfil {
            std::string nombre;
            std::vector<int> valores;
            Colores c;
        };

        void leer()
        {
            this->perfiles.clear();
            for (const auto& [nombre, v] : this->pro ? PC::getProfiles(PC_COLOR_PATH) : JC::getProfiles(JC_COLOR_PATH)) {
                if (v.size() < 2) continue;
                // Los del Pro traen dos: los grips se dibujan como el cuerpo.
                const Colores c = v.size() >= 4 ? Colores{separar(v[0]), separar(v[1]), separar(v[2]), separar(v[3])}
                                                : Colores{separar(v[0]), separar(v[1]), separar(v[0]), separar(v[0])};
                this->perfiles.push_back({nombre == "_backup" ? t("guardado") : nombreColor(nombre), v, c});
            }
        }

        void guardar()
        {
            const bool pro = this->pro;
            this->guardando = true;
            brls::StagedAppletFrame* frame = new MarcoEtapas();
            frame->setTitle(t("guardar"));
            frame->addStage(new WorkerPage(frame, t(pro ? "pc_guardando" : "jc_guardando"), [pro]() {
                if (pro) PC::backupPCColor(PC_COLOR_PATH);
                else JC::backupJCColor(JC_COLOR_PATH);
            }));
            frame->addStage(new ConfirmPage_Done(frame, "menus/common/all_done"_i18n));
            brls::Application::pushView(frame);
        }

        const bool pro;
        Mando dibujo;
        Colores ahora{};
        bool leidos = false;
        bool guardando = false;
        std::vector<Perfil> perfiles;
    };
}  // namespace

namespace colores {
    void abrir(bool pro) { vista::abrir(t(pro ? "pc_titulo" : "jc_titulo"), new Lista(pro)); }
}  // namespace colores
