#include "idioma_page.hpp"

#include <filesystem>
#include <fstream>
#include <json.hpp>
#include <vector>

#include "constants.hpp"
#include "fs.hpp"
#include "vista_oqb.hpp"

namespace i18n = brls::i18n;
using namespace i18n::literals;

namespace {
    struct Idioma {
        const char* nombre;
        const char* codigo;
    };
    const Idioma IDIOMAS[] = {{"Español", "es"}, {"English", "en-US"}, {"Português", "pt-BR"}, {"Français", "fr"}, {"Italiano", "it"},
                              {"Deutsch", "de"}, {"Polski", "pl"}, {"Română", "ro"}, {"Русский", "ru"}, {"日本語", "ja"},
                              {"한국어", "ko"}, {"简体中文", "zh-CN"}, {"繁體中文", "zh-TW"}};

    // El elegido en la app, o vacio si es el de la consola.
    std::string elegidoEnApp()
    {
        const nlohmann::ordered_json j = fs::parseJsonFile(LANGUAGE_JSON);
        return j.is_object() && j.contains("language") && j["language"].is_string() ? j["language"].get<std::string>() : "";
    }

    // «es-419» es el español de aqui: se compara primero entero y despues solo la base.
    std::string nombreDe(const std::string& codigo)
    {
        for (const Idioma& i : IDIOMAS)
            if (codigo == i.codigo) return i.nombre;
        if (codigo == "zh-Hans") return "简体中文";
        if (codigo == "zh-Hant") return "繁體中文";
        for (const Idioma& i : IDIOMAS)
            if (codigo.substr(0, 2) == std::string(i.codigo).substr(0, 2)) return i.nombre;
        return "English";
    }

    class Pagina : public vista::Vista
    {
    public:
        Pagina()
        {
            this->opciones.push_back({"menus/idioma/auto"_i18n, ""});
            for (const Idioma& i : IDIOMAS)
                if (std::filesystem::exists(fmt::format(LOCALISATION_FILE, i.codigo))) this->opciones.push_back({i.nombre, i.codigo});
            for (int i = 0; i < (int)this->opciones.size(); ++i)
                if (this->opciones[i].codigo == this->puesto) this->elegida = i;
            this->accion("menus/tools/elegir"_i18n, brls::Key::A, [this] { this->aceptar(this->elegida); });
            this->tecla(brls::Key::DUP, [this] { this->mover(-1); });
            this->tecla(brls::Key::DDOWN, [this] { this->mover(1); });
            this->tecla(brls::Key::DLEFT, [this] { if (this->elegida >= FILAS) this->elegida -= FILAS; });
            this->tecla(brls::Key::DRIGHT, [this] {
                if (this->elegida < FILAS && (int)this->opciones.size() > FILAS) this->elegida = std::min(this->elegida + FILAS, (int)this->opciones.size() - 1);
            });
        }

    protected:
        void pintar(const vista::Pincel& p) override
        {
            p.izq(130.0f, 122.0f, "menus/idioma/aviso"_i18n, 19.0f, p.claro);
            const int n = (int)this->opciones.size();
            for (int i = 0; i < n; ++i) {
                const float x = 130.0f + (i / FILAS) * 530.0f, y = 150.0f + (i % FILAS) * 62.0f;
                if (i == this->elegida) p.foco(x - 8.0f, y + 2.0f, 506.0f, 58.0f);
                else if (i % FILAS < FILAS - 1 && i + 1 != this->elegida && i + 1 < n) p.raya(x, y + 62.0f, 490.0f);
                float w = 0.0f;
                if (this->opciones[i].codigo == this->puesto) {
                    p.visto(x + 468.0f, y + 31.0f, 11.0f);
                    w = 40.0f;
                }
                if (i == 0) w += p.der(x + 482.0f - (w > 0.0f ? 42.0f : 0.0f), y + 31.0f, this->consola, 16.0f, p.tenue, 260.0f) + 14.0f;
                p.izq(x + 16.0f, y + 31.0f, this->opciones[i].nombre, 21.0f, p.texto, 460.0f - w);
                this->toque(x - 8.0f, y + 2.0f, 506.0f, 58.0f, [this, i] {
                    // Cierra la app: el primer toque elige y el segundo aplica.
                    if (this->elegida == i) this->aceptar(i);
                    else this->elegida = i;
                });
            }
            p.izq(130.0f, 614.0f, "menus/idioma/completos"_i18n, 17.0f, p.tenue);
        }

    private:
        static constexpr int FILAS = 7;
        struct Opcion {
            std::string nombre, codigo;
        };
        void mover(int d) { this->elegida = std::clamp(this->elegida + d, 0, (int)this->opciones.size() - 1); }
        void aceptar(int i)
        {
            const std::string codigo = this->opciones[i].codigo;
            if (codigo == this->puesto) {
                brls::Application::popView();
                return;
            }
            if (codigo.empty()) {
                std::error_code ec;
                std::filesystem::remove(LANGUAGE_JSON, ec);
            }
            else {
                nlohmann::ordered_json j = nlohmann::ordered_json::object();
                j["language"] = codigo;
                std::ofstream(LANGUAGE_JSON) << j.dump();
            }
            brls::Application::quit();
        }

        const std::string puesto = elegidoEnApp();
        const std::string consola = fmt::format("menus/idioma/consola"_i18n, nombreDe(i18n::getCurrentLocale()));
        std::vector<Opcion> opciones;
        int elegida = 0;
    };
}  // namespace

namespace idioma {
    void abrir() { vista::abrir("menus/idioma/titulo"_i18n, new Pagina()); }

    std::string actual()
    {
        // Se dibuja en cada cuadro: el archivo se lee una vez (al cambiarlo, la app se cierra).
        static const std::string nombre = [] {
            const std::string en = elegidoEnApp();
            return nombreDe(en.empty() ? i18n::getCurrentLocale() : en);
        }();
        return nombre;
    }
}  // namespace idioma
