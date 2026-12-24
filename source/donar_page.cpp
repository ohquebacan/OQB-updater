#include "donar_page.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>

#include "constants.hpp"
#include "fs.hpp"
#include "paginas_comunes.hpp"

namespace i18n = brls::i18n;
using namespace i18n::literals;

namespace {

    // Segundos antes de poder cerrarla, para que alcance a leerse.
    constexpr long ESPERA = 4;

    constexpr const char APERTURAS_PATH[] = "/config/aio-switch-updater/aperturas.json";

    class Cafe : public vista::Vista
    {
    public:
        Cafe(const std::string& url, bool espera) : qr(url), espera(espera ? ESPERA : 0)
        {
            this->accion("menus/donar/later"_i18n, brls::Key::A, [this] { this->cerrar(); });
            this->accion("brls/hints/back"_i18n, brls::Key::B, [this] { this->cerrar(); });
        }

    protected:
        void pintar(const vista::Pincel& p) override
        {
            constexpr float ALTO = 430.0f, Y = 152.0f, ARTE_X = 60.0f, ARTE_W = 320.0f;
            constexpr float TX = ARTE_X + ARTE_W + 44.0f, QR = 292.0f, QX = 1220.0f - QR, TW = QX - 44.0f - TX;

            p.rect(ARTE_X, Y, ARTE_W, ALTO, 24.0f, vista::Pincel::suave(p.fuerte, 0.13f));
            this->taza(p, ARTE_X + ARTE_W / 2 - 12.0f, Y + 214.0f);

            nvgSave(p.vg);
            const int letra = vista::letraTitulos(p.vg);
            if (letra >= 0) nvgFontFaceId(p.vg, letra);
            float y = p.parrafo(TX, Y + 30.0f, mayusculas("menus/donar/title"_i18n), 40.0f, p.texto, 300.0f, 44.0f);
            nvgRestore(p.vg);
            y = p.parrafo(TX, y + 16.0f, "menus/donar/corto"_i18n, 22.0f, p.claro, TW, 30.0f);
            p.visto(TX + 12.0f, y + 30.0f, 12.0f);
            p.izq(TX + 34.0f, y + 30.0f, "menus/donar/voluntario"_i18n, 18.0f, p.verde, TW - 34.0f);

            const long falta = this->falta();
            const float by = Y + ALTO - 36.0f;
            p.boton(TX + 160.0f, by, falta > 0 ? fmt::format("{} ({})", "menus/donar/later"_i18n, falta) : "menus/donar/later"_i18n, falta <= 0, 320.0f);
            this->toque(TX, by - 28.0f, 320.0f, 56.0f, [this] { this->cerrar(); });

            this->qr.dibujar(p, QX, Y + 46.0f, QR);
            p.centro(QX + QR / 2, Y + 46.0f + QR + 26.0f, "menus/donar/escanea"_i18n, 17.0f, p.tenue, QR);
        }

    private:
        static std::string mayusculas(std::string t)
        {
            for (size_t i = 0; i < t.size(); ++i) {
                unsigned char c = t[i];
                if (c >= 'a' && c <= 'z') t[i] = c - 0x20;
                // Las vocales con tilde y la enie (U+00E0 a U+00FE).
                else if (c == 0xC3 && i + 1 < t.size()) {
                    c = t[++i];
                    if (c >= 0xA0 && c <= 0xBE && c != 0xB7) t[i] = c - 0x20;
                }
            }
            return t;
        }

        /* La taza de las apps de OQB; en esta se llena como una descarga: caen
           flechas, sube el porcentaje, sale el visto y vuelve a empezar. */
        void taza(const vista::Pincel& p, float cx, float top) const
        {
            NVGcontext* vg = p.vg;
            auto tono = [&p](unsigned char r, unsigned char g, unsigned char b) { return nvgRGBAf(r / 255.0f, g / 255.0f, b / 255.0f, p.alfa); };
            const NVGcolor crema = tono(250, 244, 232), sombra = tono(222, 209, 188), marron = tono(92, 56, 34);
            constexpr float W = 148.0f, H = 120.0f, LLENAR = 4.6f, LLENA = 1.6f, VACIAR = 0.8f;
            const float izq = cx - W / 2, der = cx + W / 2;
            const float t = std::chrono::duration<float>(std::chrono::steady_clock::now() - this->desde).count();
            const float f = std::fmod(t, LLENAR + LLENA + VACIAR);
            const float nivel = f < LLENAR ? f / LLENAR : f < LLENAR + LLENA ? 1.0f : 1.0f - (f - LLENAR - LLENA) / VACIAR;

            nvgSave(vg);
            nvgLineCap(vg, NVG_ROUND);
            nvgLineJoin(vg, NVG_ROUND);
            nvgStrokeWidth(vg, 7.0f);
            if (f < LLENAR) {
                for (int i = 0; i < 3; ++i) {
                    const float k = std::fmod(t / 1.7f + i / 3.0f, 1.0f);
                    const float x = cx + (i - 1) * 36.0f, y = top - 150.0f + k * 150.0f;
                    nvgBeginPath(vg);
                    nvgMoveTo(vg, x, y - 20.0f);
                    nvgLineTo(vg, x, y + 14.0f);
                    nvgMoveTo(vg, x - 12.0f, y + 3.0f);
                    nvgLineTo(vg, x, y + 15.0f);
                    nvgLineTo(vg, x + 12.0f, y + 3.0f);
                    nvgStrokeColor(vg, vista::Pincel::suave(i == 1 ? p.fuerte : p.acento, std::clamp(std::min(k * 5.0f, (1.0f - k) * 5.0f), 0.0f, 1.0f)));
                    nvgStroke(vg);
                }
            }
            else {
                const float ve = std::clamp(std::min((f - LLENAR) * 4.0f, 1.0f - (f - LLENAR - LLENA) * 3.0f), 0.0f, 1.0f);
                const float y = top - 74.0f;
                p.punto(cx, y, 30.0f, vista::Pincel::suave(p.fuerte, ve));
                nvgBeginPath(vg);
                nvgMoveTo(vg, cx - 13.0f, y);
                nvgLineTo(vg, cx - 4.0f, y + 10.0f);
                nvgLineTo(vg, cx + 14.0f, y - 10.0f);
                nvgStrokeWidth(vg, 7.0f);
                nvgStrokeColor(vg, vista::Pincel::suave(p.sobreAcento, ve));
                nvgStroke(vg);
            }

            // Plato, asa y taza.
            p.rect(cx - 108.0f, top + H + 9.0f, 216.0f, 14.0f, 7.0f, sombra);
            nvgBeginPath(vg);
            nvgEllipse(vg, der + 4.0f, top + 48.0f, 27.0f, 29.0f);
            nvgStrokeWidth(vg, 14.0f);
            nvgStrokeColor(vg, sombra);
            nvgStroke(vg);
            nvgBeginPath(vg);
            nvgRoundedRectVarying(vg, izq, top, W, H, 10.0f, 10.0f, 50.0f, 50.0f);
            nvgFillPaint(vg, nvgLinearGradient(vg, izq + W * 0.45f, top, der, top, crema, sombra));
            nvgFill(vg);

            // El hueco y, recortado a su altura, el cafe con una ola suave.
            const float hx = izq + 13.0f, hy = top + 12.0f, hw = W - 26.0f, hh = H - 25.0f;
            auto hueco = [&](NVGcolor c) {
                nvgBeginPath(vg);
                nvgRoundedRectVarying(vg, hx, hy, hw, hh, 6.0f, 6.0f, 39.0f, 39.0f);
                nvgFillColor(vg, c);
                nvgFill(vg);
            };
            hueco(vista::Pincel::suave(marron, 0.16f));
            const float sup = hy + hh - (hh - 5.0f) * nivel;
            auto cafe = [&](auto dibujar) {
                // En franjas, para que la ola siga la forma del hueco.
                for (float x = 0.0f; x < hw; x += 4.0f) {
                    const float y = sup + std::sin(x * 0.07f + t * 4.0f) * 2.2f * std::min(1.0f, nivel * 4.0f);
                    nvgSave(vg);
                    nvgIntersectScissor(vg, hx + x, y, std::min(4.0f, hw - x), std::max(0.0f, hy + hh - y));
                    dibujar();
                    nvgRestore(vg);
                }
            };
            cafe([&] { hueco(marron); });

            // El porcentaje: marron fuera del cafe y crema dentro.
            const int letra = vista::letraTitulos(vg);
            if (letra >= 0) nvgFontFaceId(vg, letra);
            const std::string pct = fmt::format("{}%", static_cast<int>(std::lround(nivel * 100.0f)));
            p.centro(cx, top + 62.0f, pct, 30.0f, marron, hw);
            cafe([&] { p.centro(cx, top + 62.0f, pct, 30.0f, crema, hw); });
            nvgRestore(vg);
        }

        long falta() const { return this->espera - (long)std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now() - this->desde).count(); }
        void cerrar()
        {
            if (this->falta() <= 0) brls::Application::popView();
        }
        const vista::Qr qr;
        const long espera;
        const std::chrono::steady_clock::time_point desde = std::chrono::steady_clock::now();
    };

}  // namespace

namespace donar {

    void abrir(const std::string& url, bool espera) { vista::abrir("menus/donar/support_title"_i18n, new Cafe(url, espera)); }

    void showIfDue(const std::string& url)
    {
        nlohmann::ordered_json registro = fs::parseJsonFile(APERTURAS_PATH);
        if (!registro.is_object())
            registro = nlohmann::ordered_json::object();
        const long veces = (registro.contains("aperturas") && registro["aperturas"].is_number_integer() ? registro["aperturas"].get<long>() : 0) + 1;
        registro["aperturas"] = veces;
        fs::writeJsonToFile(registro, APERTURAS_PATH);

        /* Por tiempo, igual en todas las apps de OQB: la primera vez en la 3.a
           apertura y despues como mucho una vez cada 3 dias (la primera
           apertura pasado ese plazo). Por aperturas, quien la abria poco casi no
           la veia y quien la abria mucho la veia varias veces el mismo dia. */
        constexpr long PRIMERA = 3;
        constexpr long long CADA = 3LL * 24 * 60 * 60;
        const long long ahora = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
        const long long ultima = registro.contains("ultima_donar") && registro["ultima_donar"].is_number_integer() ? registro["ultima_donar"].get<long long>() : 0;
        if (url.empty() || veces < PRIMERA || (ultima > 0 && ahora - ultima < CADA))
            return;
        registro["ultima_donar"] = ahora;
        fs::writeJsonToFile(registro, APERTURAS_PATH);
        abrir(url);
    }

}  // namespace donar
