#include "trucos_descarga.hpp"

#include <algorithm>
#include <atomic>
#include <borealis.hpp>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <json.hpp>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include "trucos_page.hpp"
#include "confirm_page.hpp"
#include "constants.hpp"
#include "current_cfw.hpp"
#include "download.hpp"
#include "extract.hpp"
#include "fs.hpp"
#include "list_download_tab.hpp"
#include "oqb_theme.hpp"
#include "progress_event.hpp"
#include "trucos_juego.hpp"
#include "utils.hpp"
#include "worker_page.hpp"

namespace i18n = brls::i18n;
using namespace i18n::literals;

namespace {

    constexpr const char GRAFICAS_ZIP[] = "/config/aio-switch-updater/cheats_gfx.zip";

    std::string urlBase() { return CurrentCfw::running_cfw == CFW::sxos ? CHEATS_URL_TITLES : CHEATS_URL_CONTENTS; }
    std::string urlGraficas() { return CurrentCfw::running_cfw == CFW::sxos ? GFX_CHEATS_URL_TITLES : GFX_CHEATS_URL_CONTENTS; }

    std::string sinEspacios(std::string s)
    {
        s.erase(s.find_last_not_of(" \t\r\n") + 1);
        return s;
    }

    // "2026-12-07" -> "7 de diciembre de 2026"; lo que no es una fecha, tal cual.
    std::string fecha(const std::string& version)
    {
        int a = 0, m = 0, d = 0, leidos = 0;
        if (std::sscanf(version.c_str(), "%4d-%2d-%2d%n", &a, &m, &d, &leidos) != 3 || leidos != (int)version.size() || m < 1 || m > 12) return version;
        std::stringstream meses("menus/trucos/meses"_i18n);
        std::string mes;
        for (int i = 0; i < m; ++i) std::getline(meses, mes, ',');
        return fmt::format("menus/trucos/fecha"_i18n, d, mes, a);
    }

    std::string tamano(long long bytes)
    {
        return fmt::format("{:.1f} MB", bytes / 1048576.0);
    }

    // La version y los tamaños publicados, en otro hilo.
    class Consulta
    {
        std::thread hilo;
        std::mutex candado;
        std::atomic<bool> cancelar{false}, listo{false};
        std::string version;
        long long base = 0, graficas = 0;

    public:
        struct Datos {
            bool listo = false;
            std::string version;  // vacia si no se pudo consultar
            long long base = 0, graficas = 0;
        };

        Consulta() { this->empezar(); }
        ~Consulta() { this->parar(); }

        void parar()
        {
            this->cancelar = true;
            if (this->hilo.joinable()) this->hilo.join();
        }

        void empezar()
        {
            this->parar();
            this->cancelar = false;
            this->listo = false;
            this->hilo = std::thread([this] {
                std::string v = sinEspacios(util::getCheatsVersion());
                long long b = 0, g = 0;
                if (!this->cancelar && util::hayInternet()) {
                    std::string texto;
                    if (download::textoCancelable(CHEATS_URL_RELEASE, texto, 8, 1u << 20, this->cancelar) == 200) {
                        const auto j = nlohmann::ordered_json::parse(texto, nullptr, false);
                        if (j.is_object()) {
                            if (v.empty() && j.contains("tag_name") && j["tag_name"].is_string()) v = util::versionTrucosLimpia(j["tag_name"].get<std::string>());
                            const auto nombre = [](const std::string& url) { return url.substr(url.rfind('/') + 1); };
                            if (j.contains("assets") && j["assets"].is_array())
                                for (const auto& a : j["assets"]) {
                                    if (!a.is_object() || !a.contains("name") || !a["name"].is_string() || !a.contains("size") || !a["size"].is_number()) continue;
                                    if (a["name"] == nombre(urlBase())) b = a["size"].get<long long>();
                                    if (a["name"] == nombre(urlGraficas())) g = a["size"].get<long long>();
                                }
                        }
                    }
                    texto.clear();
                    if (v.empty() && !this->cancelar && download::textoCancelable(CHEATS_URL_VERSION, texto, 8, 1u << 10, this->cancelar) == 200)
                        v = util::versionTrucosLimpia(texto);
                }
                if (this->cancelar) return;
                // Para el resto de la app: ya no hace falta cerrarla si fallo al arrancar.
                if (!v.empty()) util::ponerCheatsVersion(v);
                {
                    std::lock_guard<std::mutex> l(this->candado);
                    this->version = v;
                    if (b) this->base = b;
                    if (g) this->graficas = g;
                }
                this->listo = true;
            });
        }

        Datos datos()
        {
            Datos d;
            d.listo = this->listo;
            if (!d.listo) return d;
            std::lock_guard<std::mutex> l(this->candado);
            d.version = this->version;
            d.base = this->base;
            d.graficas = this->graficas;
            return d;
        }
    };

    // Los juegos que ya tienen algun archivo de trucos en la SD.
    bool tieneTrucos(const std::string& tid)
    {
        std::error_code ec;
        for (const auto& f : std::filesystem::directory_iterator(util::getContentsPath() + tid + "/cheats", ec))
            if (f.path().extension() == ".txt") return true;
        return false;
    }

    enum class Volver { Normal, Trucos, Lista };  // Lista: la ventana de abajo ya es la de Trucos

    void terminar(brls::StagedAppletFrame* frame, Volver volver)
    {
        ConfirmPage* fin = new ConfirmPage_Done(frame, "menus/common/all_done"_i18n);
        if (volver == Volver::Trucos) fin->volverDosAtras("menus/trucos/volver"_i18n);
        if (volver == Volver::Lista) fin->returnToList();
        frame->addStage(fin);
        brls::Application::pushView(frame);
    }

    void bajarBase(const std::string& version, bool alDia, Volver volver)
    {
        brls::StagedAppletFrame* frame = new MarcoEtapas();
        frame->setTitle("menus/main/download_cheats"_i18n);
        // Tambien si la que quedo en la SD no trae trucos.
        if (!alDia || !util::baseTrucosValida(CHEATS_FILENAME)) {
            const std::string url = urlBase();
            frame->addStage(new WorkerPage(frame, "menus/common/downloading"_i18n, [url]() { util::downloadArchive(url, contentType::cheats); }));
        }
        frame->addStage(new WorkerPage(frame, "menus/common/extracting"_i18n, [version]() { util::extractArchive(contentType::cheats, version); }));
        terminar(frame, volver);
    }

    class Vista : public brls::View
    {
        static constexpr int FILAS = 4;
        const bool enTrucos;  // dentro de la ventana de Trucos, porque falta la base
        Consulta consulta;
        Consulta::Datos datos;
        std::string enSd;
        std::chrono::steady_clock::time_point ultimaRevision{};
        int elegido = 0;  // 0 el boton; 1 a FILAS, las opciones de la derecha
        int icono = 0;

        void mover(int d)
        {
            if (this->elegido > 0) this->elegido = std::clamp(this->elegido + d, 1, FILAS);
        }

        bool alDia() const { return !this->datos.version.empty() && this->enSd == this->datos.version; }

        std::string boton() const
        {
            if (!this->datos.listo) return "menus/trucos/dl_consultando"_i18n;
            if (this->datos.version.empty()) return "menus/trucos/dl_reintentar"_i18n;
            if (this->alDia()) return "menus/trucos/dl_aplicar"_i18n;
            return this->enSd.empty() ? "menus/trucos/dl_bajar"_i18n : "menus/trucos/dl_actualizar"_i18n;
        }

        void aceptar(int i)
        {
            switch (i) {
                case 0:
                    if (!this->datos.listo) return;
                    if (this->datos.version.empty()) {
                        this->consulta.empezar();
                        this->datos = {};
                        return;
                    }
                    bajarBase(this->datos.version, this->alDia(), this->enTrucos ? Volver::Lista : Volver::Trucos);
                    return;
                case 1: trucosDescarga::bajarGraficas(!this->enTrucos); return;
                case 2: trucosJuego::abrir(false); return;
                case 3: trucosJuego::abrir(true); return;
                case 4: ListDownloadTab::abrirCheatSlips(); return;
            }
        }

        static std::string cortar(NVGcontext* vg, const std::string& texto, float ancho)
        {
            if (nvgTextBounds(vg, 0, 0, texto.c_str(), nullptr, nullptr) <= ancho) return texto;
            std::string s = texto;
            while (!s.empty()) {
                do s.pop_back();
                while (!s.empty() && (static_cast<unsigned char>(s.back()) & 0xC0) == 0x80);
                if (!s.empty() && (static_cast<unsigned char>(s.back()) & 0xC0) == 0xC0) s.pop_back();  // no dejar medio caracter
                const std::string prueba = s + "…";
                if (nvgTextBounds(vg, 0, 0, prueba.c_str(), nullptr, nullptr) <= ancho) return prueba;
            }
            return "…";
        }

    public:
        explicit Vista(bool enTrucos) : enTrucos(enTrucos)
        {
            util::revisarBaseTrucos();
            this->registerAction("", brls::Key::DUP, [this] { this->mover(-1); return true; }, true);
            this->registerAction("", brls::Key::DDOWN, [this] { this->mover(1); return true; }, true);
            this->registerAction("", brls::Key::DLEFT, [this] { this->elegido = 0; return true; }, true);
            this->registerAction("", brls::Key::DRIGHT, [this] { if (this->elegido == 0) this->elegido = 1; return true; }, true);
            this->registerAction("menus/trucos/como"_i18n, brls::Key::Y, [] {
                util::showDialogBoxInfo("menus/trucos/como_texto"_i18n);
                return true;
            });
            this->registerAction("menus/trucos/dl_aceptar"_i18n, brls::Key::A, [this] { this->aceptar(this->elegido); return true; });
        }

        ~Vista() override
        {
            if (this->icono > 0) nvgDeleteImage(brls::Application::getNVGContext(), this->icono);
        }

        brls::View* getDefaultFocus() override { return this; }
        // Sin el recuadro de foco de borealis alrededor de toda la pantalla.
        void onFocusGained() override { this->focused = true; }
        void onFocusLost() override { this->focused = false; }
        void layout(NVGcontext*, brls::Style*, brls::FontStash*) override {}

        void draw(NVGcontext* vg, int x, int y, unsigned width, unsigned height, brls::Style*, brls::FrameContext* ctx) override
        {
            this->touchZones.clear();
            this->datos = this->consulta.datos();
            const auto ahora = std::chrono::steady_clock::now();
            if (ahora - this->ultimaRevision > std::chrono::seconds(1)) {
                this->ultimaRevision = ahora;
                this->enSd = sinEspacios(util::readFile(CHEATS_VERSION));
            }

            const NVGcolor texto = this->a(ctx->theme->textColor), tenue = this->a(ctx->theme->descriptionColor);
            const NVGcolor acento = this->a(oqb::acentoFuerte());
            const NVGcolor sobre = this->a(oqb::oscuro() ? oqb::sobreAcento() : nvgRGB(255, 255, 255));
            const int normal = ctx->fontStash->regular;
            int fuerte = nvgFindFont(vg, "bebas");
            if (fuerte < 0) fuerte = nvgCreateFont(vg, "bebas", "romfs:/fonts/BebasNeue-Regular.ttf");
            if (fuerte < 0) fuerte = normal;

            const auto caja = [vg](float cx, float cy, float w, float h, float r, NVGcolor c) {
                nvgBeginPath(vg);
                nvgRoundedRect(vg, cx, cy, w, h, r);
                nvgFillColor(vg, c);
                nvgFill(vg);
            };
            const auto borde = [vg](float cx, float cy, float w, float h, float r, NVGcolor c, float g) {
                nvgBeginPath(vg);
                nvgRoundedRect(vg, cx, cy, w, h, r);
                nvgStrokeColor(vg, c);
                nvgStrokeWidth(vg, g);
                nvgStroke(vg);
            };
            const auto linea = [vg](float tx, float ty, const std::string& t, int fuente, float tam, NVGcolor c, float ancho, int alin = NVG_ALIGN_LEFT) {
                nvgFontFaceId(vg, fuente);
                nvgFontSize(vg, tam);
                nvgTextAlign(vg, alin | NVG_ALIGN_MIDDLE);
                nvgFillColor(vg, c);
                nvgBeginPath(vg);
                nvgText(vg, tx, ty, cortar(vg, t, ancho).c_str(), nullptr);
            };
            const auto parrafo = [vg, normal](float tx, float ty, const std::string& t, float tam, NVGcolor c, float ancho) {
                nvgFontFaceId(vg, normal);
                nvgFontSize(vg, tam);
                nvgTextLineHeight(vg, 1.3f);
                nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_TOP);
                nvgFillColor(vg, c);
                nvgBeginPath(vg);
                nvgTextBox(vg, tx, ty, ancho, t.c_str(), nullptr);
            };

            // A la izquierda, la base completa.
            const float cx = x + 40.0f, cy = y + 20.0f, w = 560.0f, h = height - 40.0f, mx = cx + 32.0f, mw = w - 64.0f;
            caja(cx, cy, w, h, 20.0f, this->a(oqb::tarjeta()));
            if (this->icono == 0) {
                this->icono = nvgCreateImage(vg, "romfs:/bacan/trucos.png", 0);
                if (this->icono == 0) this->icono = -1;
            }
            if (this->icono > 0) {
                nvgBeginPath(vg);
                nvgRoundedRect(vg, mx, cy + 32.0f, 112.0f, 112.0f, 20.0f);
                nvgFillPaint(vg, nvgImagePattern(vg, mx, cy + 32.0f, 112.0f, 112.0f, 0, this->icono, this->getAlpha()));
                nvgFill(vg);
            }
            {
                const std::string t = "menus/trucos/dl_recomendado"_i18n;
                nvgFontFaceId(vg, normal);
                nvgFontSize(vg, 15.0f);
                const float pw = nvgTextBounds(vg, 0, 0, t.c_str(), nullptr, nullptr) + 24.0f;
                caja(cx + 168.0f, cy + 32.0f, pw, 27.0f, 13.5f, acento);
                linea(cx + 168.0f + pw / 2, cy + 46.5f, t, normal, 15.0f, sobre, pw, NVG_ALIGN_CENTER);
            }
            linea(cx + 168.0f, cy + 89.0f, "menus/trucos/dl_todos"_i18n, fuerte, 46.0f, texto, w - 200.0f);
            linea(cx + 168.0f, cy + 127.0f, "menus/trucos/dl_todos_sub"_i18n, normal, 19.0f, tenue, w - 200.0f);
            parrafo(mx, cy + 172.0f, "menus/trucos/dl_todos_texto"_i18n, 20.0f, texto, mw);

            const bool falla = this->datos.listo && this->datos.version.empty();
            const float estadoY = cy + 316.0f;
            if (falla) {
                NVGcolor dorado = oqb::doradoTexto();
                dorado.a = 0.16f;
                caja(mx, estadoY - 60.0f, mw, 134.0f, 14.0f, this->a(dorado));
                linea(mx + 20.0f, estadoY - 34.0f, "menus/trucos/dl_falla"_i18n, normal, 19.0f, this->a(oqb::doradoTexto()), mw - 40.0f);
                parrafo(mx + 20.0f, estadoY - 12.0f, "menus/trucos/dl_falla_sub"_i18n, 17.0f, texto, mw - 40.0f);
            }
            else if (this->datos.listo) {
                float px = mx;
                std::vector<std::string> datos = {fecha(this->datos.version)};
                if (this->datos.base > 0) datos.push_back(tamano(this->datos.base));
                for (const auto& d : datos) {
                    nvgFontFaceId(vg, normal);
                    nvgFontSize(vg, 17.0f);
                    const float pw = nvgTextBounds(vg, 0, 0, d.c_str(), nullptr, nullptr) + 30.0f;
                    caja(px, cy + 250.0f, pw, 36.0f, 18.0f, this->a(oqb::velo(26)));
                    linea(px + pw / 2, cy + 269.0f, d, normal, 17.0f, texto, pw, NVG_ALIGN_CENTER);
                    px += pw + 10.0f;
                }
                const bool nueva = !this->enSd.empty() && !this->alDia();
                const std::string titulo = this->enSd.empty() ? "menus/trucos/dl_no_tienes"_i18n : nueva ? "menus/trucos/dl_nueva"_i18n : "menus/trucos/dl_al_dia"_i18n;
                const std::string sub = this->enSd.empty() ? "menus/trucos/dl_no_tienes_sub"_i18n
                                        : nueva            ? fmt::format("menus/trucos/dl_nueva_sub"_i18n, fecha(this->enSd))
                                                           : "menus/trucos/dl_al_dia_sub"_i18n;
                caja(mx, estadoY, mw, 74.0f, 14.0f, this->a(oqb::velo(14)));
                linea(mx + 20.0f, estadoY + 25.0f, titulo, normal, 18.0f, nueva ? this->a(oqb::doradoTexto()) : this->enSd.empty() ? texto : this->a(oqb::verdeTexto()), mw - 40.0f);
                linea(mx + 20.0f, estadoY + 51.0f, sub, normal, 16.0f, tenue, mw - 40.0f);
            }

            const float bh = 60.0f, by = cy + h - 32.0f - bh;
            caja(mx, by, mw, bh, bh / 2, this->datos.listo ? acento : this->a(oqb::velo(30)));
            linea(mx + mw / 2, by + bh / 2 + 1, this->boton(), normal, 22.0f, this->datos.listo ? sobre : tenue, mw - 40.0f, NVG_ALIGN_CENTER);
            if (this->elegido == 0) borde(mx - 6.0f, by - 6.0f, mw + 12.0f, bh + 12.0f, bh / 2 + 6.0f, texto, 2.5f);
            this->touchZone(mx, by, mw, bh, [this] { this->elegido = 0; this->aceptar(0); });

            // A la derecha, lo demas.
            const float rx = cx + w + 32.0f, rw = x + width - 40.0f - rx;
            linea(rx, cy + 18.0f, "menus/trucos/dl_elige"_i18n, fuerte, 28.0f, acento, rw);
            std::string graficas = this->enSd.empty() ? "menus/trucos/dl_graf_todos_sub"_i18n : "menus/trucos/dl_graf_todos_ya"_i18n;
            if (this->enSd.empty() && this->datos.graficas > 0) graficas += " · " + tamano(this->datos.graficas);
            const std::string filas[FILAS][3] = {
                {"60", "menus/trucos/dl_graf_todos"_i18n, graficas},
                {"1", "menus/trucos/dl_un_juego"_i18n, "menus/trucos/dl_un_juego_sub"_i18n},
                {"1+", "menus/trucos/dl_graf_juego"_i18n, "menus/trucos/dl_graf_juego_sub"_i18n},
                {"CS", "Cheat Slips", "menus/trucos/dl_cheatslips_sub"_i18n},
            };
            const float gap = 12.0f, fy0 = cy + 44.0f, fh = (cy + h - fy0 - gap * (FILAS - 1)) / FILAS;
            for (int i = 0; i < FILAS; ++i) {
                const float fy = fy0 + i * (fh + gap), medio = fy + fh / 2;
                const bool sel = this->elegido == i + 1;
                caja(rx, fy, rw, fh, 16.0f, this->a(sel ? oqb::tarjetaElegida() : oqb::tarjeta()));
                if (sel) borde(rx, fy, rw, fh, 16.0f, acento, 3.0f);
                NVGcolor suave = oqb::acentoFuerte();
                suave.a = 0.14f;
                caja(rx + 20.0f, medio - 30.0f, 60.0f, 60.0f, 16.0f, this->a(suave));
                linea(rx + 50.0f, medio + 2.0f, filas[i][0], fuerte, 32.0f, acento, 60.0f, NVG_ALIGN_CENTER);
                linea(rx + 100.0f, medio - 16.0f, filas[i][1], normal, 22.0f, texto, rw - 150.0f);
                linea(rx + 100.0f, medio + 16.0f, filas[i][2], normal, 17.0f, tenue, rw - 150.0f);
                nvgBeginPath(vg);
                nvgMoveTo(vg, rx + rw - 30.0f, medio - 7.0f);
                nvgLineTo(vg, rx + rw - 23.0f, medio);
                nvgLineTo(vg, rx + rw - 30.0f, medio + 7.0f);
                nvgStrokeColor(vg, tenue);
                nvgStrokeWidth(vg, 2.5f);
                nvgStroke(vg);
                this->touchZone(rx, fy, rw, fh, [this, i] { this->elegido = i + 1; this->aceptar(i + 1); });
            }
            nvgTextLineHeight(vg, 1.0f);
            nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_TOP);
            nvgFontFaceId(vg, normal);
        }
    };

}  // namespace

void trucosDescarga::bajarGraficas(bool volverATrucos)
{
    const std::string url = urlGraficas();
    brls::StagedAppletFrame* frame = new MarcoEtapas();
    frame->setTitle("menus/trucos/dl_graf_todos"_i18n);
    frame->addStage(new ConfirmPage(frame, "menus/trucos/dl_graf_explica"_i18n));
    frame->addStage(new WorkerPage(frame, "menus/common/downloading"_i18n, [url]() {
        fs::createTree(DOWNLOAD_PATH);
        long estado = download::downloadFile(url, GRAFICAS_ZIP, OFF);
        if (estado == 0) estado = STATUS_DOWNLOAD_FAILED;
        ProgressEvent::instance().setStatusCode(estado);
    }));
    frame->addStage(new WorkerPage(frame, "menus/common/extracting"_i18n, []() {
        std::error_code ec;
        if (!util::isArchive(GRAFICAS_ZIP))
            ProgressEvent::instance().setStatusCode(STATUS_INCOMPLETE_DOWNLOAD);
        else {
            std::vector<std::string> titulos = extract::excludeTitles(CHEATS_EXCLUDE, extract::getInstalledTitlesNs());
            /* Un juego que ya tiene trucos se deja como esta: el archivo de las
               mejoras se llama igual y borraria los demas. La base ya las trae. */
            titulos.erase(std::remove_if(titulos.begin(), titulos.end(), tieneTrucos), titulos.end());
            // Sin version: esto no es la base completa.
            extract::extractCheats(GRAFICAS_ZIP, titulos, CurrentCfw::running_cfw, "", false, false, trucos::avisoAlCopiar());
        }
        std::filesystem::remove(GRAFICAS_ZIP, ec);
        ProgressEvent::instance().setStep(ProgressEvent::instance().getMax());
    }));
    terminar(frame, volverATrucos ? Volver::Trucos : Volver::Normal);
}

brls::View* trucosDescarga::vistaParaTrucos()
{
    return new Vista(true);
}

void trucosDescarga::abrir()
{
    brls::AppletFrame* frame = new brls::AppletFrame(true, true);
    frame->setTitle("menus/main/download_cheats"_i18n);
    frame->setContentView(new Vista(false));
    brls::Application::pushView(frame);
}
