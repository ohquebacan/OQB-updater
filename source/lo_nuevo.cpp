#include "lo_nuevo.hpp"

#include <algorithm>
#include <array>
#include <string>
#include <string_view>

#include "constants.hpp"
#include "fs.hpp"
#include "oqb_theme.hpp"
#include "vista_oqb.hpp"

namespace i18n = brls::i18n;
using namespace i18n::literals;

namespace {

    /* La novedad que se cuenta. Se cambia solo cuando haya otra que contar, no en
       cada version: quien ya la vio no la vuelve a ver. */
    constexpr const char NOVEDAD[] = "7.0";
    constexpr const char VISTO_PATH[] = "/config/aio-switch-updater/lo_nuevo.json";
    constexpr int PAGINAS = 3;

    std::string tr(const std::string& clave) { return i18n::getStr("menus/lo_nuevo/" + clave); }

    class Pantallas : public vista::Vista
    {
    public:
        Pantallas()
        {
            this->tecla(brls::Key::DLEFT, [this] { this->ir(this->pagina - 1); });
            this->tecla(brls::Key::DRIGHT, [this] { this->ir(this->pagina + 1); });
            this->ir(0);
        }

    protected:
        void pintar(const vista::Pincel& p) override
        {
            const std::string pre = "p" + std::to_string(this->pagina + 1) + "_";
            p.der(1150.0f, 47.0f, fmt::format("menus/lo_nuevo/version"_i18n, APP_VERSION), 18.0f, p.tenue, 400.0f);

            nvgSave(p.vg);
            const int letra = vista::letraTitulos(p.vg);
            if (letra >= 0) nvgFontFaceId(p.vg, letra);
            p.izq(80.0f, 136.0f, tr(pre + "titulo"), 46.0f, p.texto, 1120.0f);
            nvgRestore(p.vg);
            p.izq(80.0f, 180.0f, tr(pre + "sub"), 21.0f, p.tenue, 1120.0f);

            for (int i = 0; i < 3; ++i) {
                const float x = 80.0f + i * 380.0f, y = 212.0f, w = 360.0f;
                const std::string carta = pre + std::to_string(i + 1);
                p.rect(x, y, w, 360.0f, 20.0f, this->a(oqb::tarjeta()));
                p.borde(x, y, w, 360.0f, 20.0f, this->velo(p, 40), 1.0f);
                p.rect(x + 20.0f, y + 20.0f, 320.0f, 200.0f, 14.0f, this->velo(p, 14));
                nvgSave(p.vg);
                nvgTranslate(p.vg, x + 20.0f, y + 20.0f);
                this->dibujo(p, this->pagina * 3 + i);
                nvgRestore(p.vg);
                p.izq(x + 24.0f, y + 246.0f, tr(carta), 23.0f, p.texto, w - 48.0f);
                p.parrafo(x + 24.0f, y + 268.0f, tr(carta + "b"), 17.5f, p.claro, w - 46.0f, 25.0f);
            }

            p.izq(80.0f, 609.0f, tr(pre + "nota"), 17.0f, p.tenue, 900.0f);
            float px = 1200.0f;
            for (int i = PAGINAS - 1; i >= 0; --i) {
                const float w = i == this->pagina ? 24.0f : 9.0f;
                p.rect(px - w, 605.0f, w, 9.0f, 4.5f, i == this->pagina ? p.acento : this->velo(p, 70));
                px -= w + 9.0f;
            }
            this->toque(80.0f, 212.0f, 1120.0f, 360.0f, [this] { this->ir(this->pagina + 1); });
        }

    private:
        int pagina = 0;

        // Pasar de la ultima cierra; antes de la primera no hay nada.
        void ir(int n)
        {
            if (n < 0) return;
            if (n >= PAGINAS) return this->cerrar();
            this->pagina = n;
            const bool ultima = n == PAGINAS - 1;
            // En la ultima, B sigue sirviendo pero ya no se anuncia: es lo mismo que A.
            this->registerAction("menus/lo_nuevo/saltar"_i18n, brls::Key::B, [this] {
                this->cerrar();
                return true;
            }, ultima);
            this->registerAction("", brls::Key::A, [this] {
                this->ir(this->pagina + 1);
                return true;
            });
            this->updateActionHint(brls::Key::A, ultima ? "menus/lo_nuevo/empezar"_i18n : "menus/lo_nuevo/siguiente"_i18n);
        }

        void cerrar()
        {
            nlohmann::ordered_json visto = nlohmann::ordered_json::object();
            visto["visto"] = NOVEDAD;
            fs::writeJsonToFile(visto, VISTO_PATH);
            brls::Application::popView();
        }

        // ---- Los dibujos: 320 x 200, desde 0, 0 ----
        static NVGcolor velo(const vista::Pincel& p, unsigned char n) { return vista::Pincel::suave(oqb::velo(n), p.alfa); }
        static NVGcolor celeste(const vista::Pincel& p) { return vista::Pincel::suave(oqb::oscuro() ? nvgRGB(143, 211, 240) : nvgRGB(20, 100, 140), p.alfa); }
        static NVGcolor coral(const vista::Pincel& p) { return vista::Pincel::suave(oqb::oscuro() ? nvgRGB(255, 158, 102) : nvgRGB(178, 78, 20), p.alfa); }

        void fila(const vista::Pincel& p, float y, float alto = 48.0f) const
        {
            p.rect(16.0f, y, 288.0f, alto, 10.0f, a2(oqb::tarjeta(), p));
            p.borde(16.0f, y, 288.0f, alto, 10.0f, velo(p, 40), 1.0f);
        }
        static NVGcolor a2(NVGcolor c, const vista::Pincel& p) { return vista::Pincel::suave(c, p.alfa); }

        void barra(const vista::Pincel& p, float x, float y, float w, float alto, float parte, NVGcolor c) const
        {
            p.rect(x, y, w, alto, alto / 2, velo(p, 60));
            p.rect(x, y, w * parte, alto, alto / 2, c);
        }

        // Una portada inventada.
        void portada(const vista::Pincel& p, float x, float y, float s, int cual) const
        {
            static const std::array<std::array<NVGcolor, 2>, 4> COLORES = {{{nvgRGB(40, 82, 140), nvgRGB(90, 160, 220)}, {nvgRGB(132, 52, 48), nvgRGB(230, 120, 90)},
                                                                            {nvgRGB(52, 98, 62), nvgRGB(130, 200, 120)}, {nvgRGB(98, 66, 140), nvgRGB(170, 130, 220)}}};
            p.rect(x, y, s, s, s * 0.13f, a2(COLORES[cual][0], p));
            nvgBeginPath(p.vg);
            nvgArc(p.vg, x + s * 0.5f, y + s * 0.62f, s * 0.32f, NVG_PI, NVG_PI * 2.0f, NVG_CW);
            nvgClosePath(p.vg);
            nvgFillColor(p.vg, a2(COLORES[cual][1], p));
            nvgFill(p.vg);
            p.rect(x + s * 0.2f, y + s * 0.72f, s * 0.6f, s * 0.1f, s * 0.05f, a2(nvgRGB(255, 255, 255), p));
        }

        void triangulo(const vista::Pincel& p, float cx, float cy, NVGcolor c) const
        {
            nvgBeginPath(p.vg);
            nvgMoveTo(p.vg, cx, cy - 13.0f);
            nvgLineTo(p.vg, cx - 14.3f, cy + 13.0f);
            nvgLineTo(p.vg, cx + 14.3f, cy + 13.0f);
            nvgClosePath(p.vg);
            nvgFillColor(p.vg, c);
            nvgFill(p.vg);
        }

        void dibujo(const vista::Pincel& p, int cual) const
        {
            switch (cual) {
                case 0: {  // la descarga
                    this->triangulo(p, 160.0f, 34.0f, velo(p, 60));
                    this->triangulo(p, 145.5f, 60.0f, p.fuerte);
                    this->triangulo(p, 174.5f, 60.0f, velo(p, 60));
                    nvgSave(p.vg);
                    const int letra = vista::letraGrande(p.vg);
                    if (letra >= 0) nvgFontFaceId(p.vg, letra);
                    p.centro(160.0f, 112.0f, "68%", 52.0f, p.texto, 200.0f);
                    nvgRestore(p.vg);
                    this->barra(p, 24.0f, 148.0f, 272.0f, 20.0f, 0.68f, p.fuerte);
                    break;
                }
                case 1: {  // que se queda y que se quita
                    const std::array<NVGcolor, 3> color = {p.verde, celeste(p), coral(p)};
                    for (int i = 0; i < 3; ++i) {
                        const float y = 18.0f + i * 58.0f;
                        this->fila(p, y);
                        p.punto(40.0f, y + 24.0f, 8.0f, color[i]);
                        p.izq(60.0f, y + 24.0f, tr("d_claro" + std::to_string(i + 1)), 17.0f, p.texto, 140.0f);
                        p.rect(212.0f, y + 20.0f, 60.0f + (i == 0 ? 14.0f : 0.0f), 8.0f, 4.0f, velo(p, 60));
                    }
                    break;
                }
                case 2:  // la ficha de un port
                    this->portada(p, 20.0f, 20.0f, 84.0f, 0);
                    p.rect(120.0f, 24.0f, 130.0f, 14.0f, 7.0f, p.texto);
                    p.borde(120.0f, 50.0f, 74.0f, 22.0f, 11.0f, velo(p, 70), 1.0f);
                    p.centro(157.0f, 61.0f, "8.4 GB", 12.5f, p.texto, 66.0f);
                    p.rect(120.0f, 80.0f, 150.0f, 28.0f, 14.0f, p.fuerte);
                    p.centro(195.0f, 94.0f, tr("d_instalar"), 14.5f, p.sobreAcento, 134.0f);
                    p.izq(20.0f, 136.0f, "menus/ports/cabe_sd"_i18n, 15.0f, p.verde, 280.0f);
                    this->barra(p, 20.0f, 152.0f, 280.0f, 9.0f, 0.54f, p.verde);
                    p.izq(20.0f, 180.0f, tr("d_firmware"), 13.5f, p.tenue, 280.0f);
                    break;
                case 3: {  // los tres pasos de OpenPak
                    const std::array<std::string, 3> paso = {"menus/openpak/p_ams"_i18n, "menus/openpak/p_red"_i18n, "menus/openpak/p_cuenta"_i18n};
                    for (int i = 0; i < 3; ++i) {
                        const float y = 18.0f + i * 58.0f;
                        this->fila(p, y);
                        if (i < 2) p.visto(42.0f, y + 24.0f, 12.0f);
                        else {
                            p.borde(16.0f, y, 288.0f, 48.0f, 10.0f, p.acento, 2.0f);
                            p.borde(30.0f, y + 12.0f, 24.0f, 24.0f, 12.0f, p.acento, 2.5f);
                            p.centro(42.0f, y + 24.0f, "3", 14.0f, p.acento, 20.0f);
                        }
                        p.izq(66.0f, y + 24.0f, paso[i], 17.0f, p.texto, 160.0f);
                        p.der(290.0f, y + 24.0f, i < 2 ? "menus/openpak/ready"_i18n : "menus/openpak/pending"_i18n, 15.0f, i < 2 ? p.verde : p.acento, 70.0f);
                    }
                    break;
                }
                case 4: {  // tus juegos en OpenPak
                    const std::array<std::string, 3> estado = {"menus/openpak_juegos/funciona"_i18n, "menus/openpak_juegos/beta"_i18n, "menus/openpak_juegos/sin_online"_i18n};
                    const std::array<NVGcolor, 3> color = {p.verde, celeste(p), p.tenue};
                    const std::array<float, 3> ancho = {96.0f, 74.0f, 108.0f};
                    for (int i = 0; i < 3; ++i) {
                        const float y = 18.0f + i * 58.0f;
                        this->portada(p, 18.0f, y, 46.0f, i + 1);
                        p.rect(78.0f, y + 18.0f, ancho[i], 10.0f, 5.0f, p.texto);
                        p.punto(208.0f, y + 23.0f, 5.0f, color[i]);
                        p.izq(222.0f, y + 23.0f, estado[i], 15.0f, color[i], 90.0f);
                    }
                    break;
                }
                case 5:  // quitar OpenPak
                    p.izq(20.0f, 34.0f, tr("d_vuelve"), 17.0f, p.texto, 284.0f);
                    this->fila(p, 62.0f, 52.0f);
                    p.izq(34.0f, 88.0f, "OpenPak", 17.0f, p.texto, 180.0f);
                    p.interruptor(290.0f, 88.0f, false);
                    this->fila(p, 126.0f, 52.0f);
                    p.borde(16.0f, 126.0f, 288.0f, 52.0f, 10.0f, p.verde, 2.0f);
                    p.izq(34.0f, 152.0f, tr("d_pack"), 17.0f, p.texto, 220.0f);
                    p.visto(276.0f, 152.0f, 12.0f);
                    break;
                case 6:  // la SD y el USB
                    p.izq(22.0f, 40.0f, "menus/nexus/caja_sd"_i18n, 17.0f, p.texto, 150.0f);
                    p.der(298.0f, 40.0f, tr("d_espacio"), 15.0f, p.verde, 120.0f);
                    this->barra(p, 22.0f, 58.0f, 276.0f, 14.0f, 0.34f, p.verde);
                    p.izq(22.0f, 124.0f, "menus/nexus/c_usb"_i18n, 17.0f, p.texto, 150.0f);
                    p.der(298.0f, 124.0f, tr("d_juegos"), 15.0f, p.acento, 120.0f);
                    this->barra(p, 22.0f, 142.0f, 276.0f, 14.0f, 0.72f, p.fuerte);
                    break;
                case 7:  // el USB conectado
                    p.punto(30.0f, 34.0f, 5.0f, p.verde);
                    p.izq(44.0f, 34.0f, tr("d_conectado"), 16.5f, p.verde, 256.0f);
                    for (int i = 0; i < 4; ++i) this->portada(p, 20.0f + i * 72.0f, 58.0f, 62.0f, i);
                    p.izq(20.0f, 150.0f, fmt::format("menus/nexus/c_listos"_i18n, 4), 16.5f, p.texto, 280.0f);
                    this->barra(p, 20.0f, 170.0f, 280.0f, 9.0f, 0.6f, p.fuerte);
                    break;
                default:  // lo que pasa al quitar Nexus
                    for (int i = 0; i < 3; ++i) {
                        const float y = 18.0f + i * 58.0f;
                        const std::string clave = "d_queda" + std::to_string(i + 1);
                        this->fila(p, y);
                        p.visto(42.0f, y + 24.0f, 11.0f);
                        p.izq(64.0f, y + 24.0f, tr(clave), 17.0f, p.texto, 120.0f);
                        p.der(290.0f, y + 24.0f, tr(clave + "b"), 15.0f, p.tenue, 104.0f);
                    }
            }
        }
    };

}  // namespace

namespace loNuevo {

    bool toca()
    {
        const nlohmann::ordered_json visto = fs::parseJsonFile(VISTO_PATH);
        return !(visto.is_object() && visto.contains("visto") && visto["visto"].is_string() && visto["visto"].get<std::string>() == NOVEDAD);
    }

    void abrir() { vista::abrir(tr("ventana"), new Pantallas()); }

}  // namespace loNuevo
