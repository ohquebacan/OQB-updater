#include "openpak_vivo.hpp"

#include <borealis.hpp>

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <thread>
#include <utility>

#include "download.hpp"
#include "openpak_catalogo.hpp"
#include "openpak_juegos.hpp"
#include "openpak_tab.hpp"
#include "utils.hpp"
#include "vista_oqb.hpp"

namespace i18n = brls::i18n;
using openpakCatalogo::EnVivo;
using vista::Pincel;

namespace {

    std::string t(const std::string& clave) { return i18n::getStr("menus/openpak_vivo/" + clave); }
    bool esJpg(const std::string& s) { return s.size() > 4 && s[0] == '\xFF' && s[1] == '\xD8'; }

    /* Baja el estado al abrir y luego una vez por minuto, y después las carátulas que
       falten. Con tres fallos seguidos deja de intentar hasta que se lo pidan. */
    class Seguidor
    {
    public:
        struct Foto {
            unsigned cambio = 0;  // sube cada vez que algo de esto cambia
            unsigned vuelta = 0;  // sube con cada lectura buena
            bool intento = false, fallo = false;
            EnVivo todos, vivo;  // todo lo abierto, y solo lo que se juega en línea
            std::set<unsigned long long> instalados;
        };

        Seguidor()
        {
            this->hilo = std::thread([this] {
                try {
                    this->trabajar();
                }
                catch (...) {
                    std::lock_guard<std::mutex> lock(this->m);
                    this->foto.intento = this->foto.fallo = true;
                    ++this->foto.cambio;
                }
            });
        }
        ~Seguidor()
        {
            {
                std::lock_guard<std::mutex> lock(this->m);
                this->cancelar = true;
            }
            this->aviso.notify_one();
            this->hilo.join();
        }

        void pedir()
        {
            {
                std::lock_guard<std::mutex> lock(this->m);
                this->pedido = true;
            }
            this->aviso.notify_one();
        }
        // Se llama en cada cuadro: solo copia si algo cambió.
        void mirar(Foto& f)
        {
            std::lock_guard<std::mutex> lock(this->m);
            if (f.cambio != this->foto.cambio) f = this->foto;
        }
        // Las carátulas que llegaron desde la última vez.
        std::map<std::uint64_t, std::string> tomar()
        {
            std::lock_guard<std::mutex> lock(this->m);
            return std::exchange(this->llegaron, {});
        }

    private:
        std::mutex m;
        std::condition_variable aviso;
        Foto foto;
        std::map<std::uint64_t, std::string> llegaron;
        bool pedido = false;
        std::atomic<bool> cancelar{false};
        std::thread hilo;  // al final: usa todo lo de arriba

        void trabajar()
        {
            std::set<std::uint64_t> vistas;
            std::vector<openpakCatalogo::Titulo> catalogo;
            int fallos = 0;
            while (!this->cancelar) {
                // Antes que nada, para que la lista salga ya sin lo que no es en línea.
                if (catalogo.empty()) {
                    auto mios = openpakJuegos::instalados(catalogo);
                    std::lock_guard<std::mutex> lock(this->m);
                    this->foto.instalados = std::move(mios);
                }
                std::string s;
                EnVivo vivo;
                const bool bien = util::hayInternet() && download::textoCancelable("https://openpak.org/status/live.json", s, 10, 256u << 10, this->cancelar) == 200 &&
                                  openpakCatalogo::leerEnVivo(s, vivo);
                if (this->cancelar) return;
                fallos = bien ? 0 : fallos + 1;
                openpakCatalogo::marcarSinOnline(vivo, catalogo);
                {
                    std::lock_guard<std::mutex> lock(this->m);
                    this->foto.intento = true;
                    this->foto.fallo = !bien;
                    ++this->foto.cambio;
                    if (bien) {
                        this->foto.todos = this->foto.vivo = vivo;
                        openpakCatalogo::quitarSinOnline(this->foto.vivo);
                        ++this->foto.vuelta;
                    }
                }
                // Primero las de la lista que se abre.
                std::stable_partition(vivo.juegos.begin(), vivo.juegos.end(), [](const auto& j) { return j.conOnline; });
                for (const auto& j : vivo.juegos) {
                    if (this->cancelar) return;
                    const std::uint64_t id = j.icono ? j.icono : j.id;
                    if (id && vistas.insert(id).second) this->caratula(id);
                }
                std::unique_lock<std::mutex> lock(this->m);
                const auto seguir = [this] { return this->cancelar || this->pedido; };
                if (fallos >= 3) this->aviso.wait(lock, seguir);
                else this->aviso.wait_for(lock, std::chrono::seconds(60), seguir);
                this->pedido = false;
            }
        }

        // De la SD o, la primera vez, de openpak.org.
        void caratula(std::uint64_t id)
        {
            const std::string nombre = fmt::format("{:016X}", id), ruta = openpakJuegos::carpetaCaratulas() + nombre + ".jpg";
            std::string jpg;
            {
                std::ifstream f(ruta, std::ios::binary);
                jpg.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
            }
            if (!esJpg(jpg)) {
                jpg.clear();
                if (download::textoCancelable("https://openpak.org/titles/icon/" + nombre, jpg, 8, 512u << 10, this->cancelar) != 200 || !esJpg(jpg)) return;
                std::error_code ec;
                std::filesystem::create_directories(openpakJuegos::carpetaCaratulas(), ec);
                const std::string tmp = ruta + ".vivo";
                std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
                f << jpg;
                f.close();
                if (f) {
                    std::filesystem::remove(ruta, ec);  // en la Switch, rename no pisa un archivo
                    std::filesystem::rename(tmp, ruta, ec);
                }
            }
            std::lock_guard<std::mutex> lock(this->m);
            this->llegaron[id] = std::move(jpg);
        }
    };

    class Pagina : public vista::VistaLista
    {
    public:
        Pagina()
        {
            this->conFoco = false;  // no hay nada que abrir: la cruceta solo desplaza
            this->accion(t("actualizar"), brls::Key::MINUS, [this] {
                // Un pedido cada diez segundos, aunque se insista.
                const auto ahora = std::chrono::steady_clock::now();
                if (ahora - this->ultimo < std::chrono::seconds(10)) return;
                this->ultimo = ahora;
                this->seguidor.pedir();
            });
            this->accion(t("ver_todo"), brls::Key::X, [this] {
                this->todos = !this->todos;
                this->alInicio();
                this->ayuda(brls::Key::X, t(this->todos ? "ver_online" : "ver_todo"));
            });
        }

    protected:
        int total() const override { return (int)this->viendo().juegos.size() + (this->resto() > 0); }

        void fila(const Pincel& p, int i, float y, bool) override
        {
            const float cy = y + ALTO / 2, lado = 52.0f;
            if (const int n = this->resto(); n > 0) {
                // Con todo a la vista, la primera es la gente sin nada abierto.
                if (i == 0) {
                    p.rect(X, cy - lado / 2, lado, lado, 9.0f, Pincel::suave(p.texto, 0.09f));
                    p.punto(X + lado / 2, cy - 8.0f, 7.0f, p.tenue);
                    p.rect(X + lado / 2 - 13.0f, cy + 3.0f, 26.0f, 13.0f, 6.5f, p.tenue);
                    p.izq(DER - 84.0f, cy + 1.0f, t("en_linea"), 17.0f, p.tenue, 84.0f);
                    p.der(DER - 96.0f, cy, std::to_string(n), 28.0f, p.texto, 90.0f);
                    p.izq(X + lado + 20.0f, cy, t("sin_nada"), 22.0f, p.texto, DER - 210.0f - (X + lado + 20.0f));
                    return;
                }
                --i;
            }
            const auto& j = this->viendo().juegos[i];
            const std::uint64_t id = j.icono ? j.icono : j.id;
            const auto img = this->imagenes.find(id);
            if (img == this->imagenes.end() || !img->second->dibujar(p, X, cy - lado / 2, lado, 9.0f)) {
                p.rect(X, cy - lado / 2, lado, lado, 9.0f, Pincel::suave(p.texto, 0.09f));
                p.punto(X + lado / 2, cy, 5.0f, Pincel::suave(p.texto, 0.25f));
            }
            // A la derecha, cuántos; el número en columna, para comparar de un vistazo.
            p.izq(DER - 84.0f, cy + 1.0f, t("jugando"), 17.0f, p.tenue, 84.0f);
            p.der(DER - 96.0f, cy, std::to_string(j.jugando), 28.0f, p.texto, 90.0f);
            const bool mio = this->foto.instalados.count(j.id) || (j.icono && this->foto.instalados.count(j.icono));
            float ancho = DER - 210.0f - (X + lado + 20.0f);
            if (mio) {
                const float w = p.pildora(0, cy, t("lo_tienes"), p.verde, false);
                p.pildora(DER - 210.0f - w, cy, t("lo_tienes"), p.verde);
                ancho -= w + 16.0f;
            }
            if (!j.conOnline) {
                const float w = p.pildora(0, cy, t("sin_online"), p.tenue, false);
                p.pildora(X + lado + 20.0f + ancho - w, cy, t("sin_online"), p.tenue);
                ancho -= w + 16.0f;
            }
            p.izq(X + lado + 20.0f, cy, j.nombre, 22.0f, p.texto, ancho);
        }

        void pintar(const Pincel& p) override
        {
            this->seguidor.mirar(this->foto);
            for (auto& [id, jpg] : this->seguidor.tomar()) {
                auto img = std::make_unique<vista::Imagen>();
                img->poner(std::vector<uint8_t>(jpg.begin(), jpg.end()));
                this->imagenes[id] = std::move(img);
            }
            const EnVivo& v = this->viendo();
            const auto centro = [&p](const std::string& s) { p.centro(640.0f, 360.0f, s, 21.0f, p.tenue); };
            if (!this->foto.vuelta) return centro(t(this->foto.intento ? "sin_datos" : "cargando"));
            if (v.enLinea < 0 && v.juegos.empty()) return centro(t("sin_cuenta"));

            // Arriba, la cifra en grande y qué significa.
            float tx = X;
            if (v.enLinea >= 0) {
                const std::string n = std::to_string(v.enLinea);
                const int grande = vista::letraGrande(p.vg);
                nvgSave(p.vg);
                if (grande >= 0) nvgFontFaceId(p.vg, grande);
                nvgFontSize(p.vg, 92.0f);
                nvgTextAlign(p.vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
                nvgFillColor(p.vg, OpenPakTab::colorTitulos());
                const float w = nvgTextBounds(p.vg, 0, 0, n.c_str(), nullptr, nullptr);
                nvgText(p.vg, X, 148.0f, n.c_str(), nullptr);
                nvgRestore(p.vg);
                tx += w + 22.0f;
            }
            const std::string titulo = v.enLinea < 0 ? t("titulo") : t(v.enLinea == 1 ? "persona" : "personas");
            p.izq(tx, 131.0f, titulo, 28.0f, p.texto);
            const int jugando = v.jugando(), juegos = (int)v.juegos.size();
            const std::string sub = this->todos && juegos > 1 ? i18n::getStr("menus/openpak_vivo/sub_todo", std::to_string(jugando), std::to_string(juegos))
                                    : juegos == 0 ? "" : juegos == 1 ? i18n::getStr("menus/openpak_vivo/sub_uno", std::to_string(jugando))
                                                                  : i18n::getStr("menus/openpak_vivo/sub", std::to_string(jugando), std::to_string(juegos));
            p.izq(tx, 164.0f, sub, 19.0f, p.tenue);
            if (this->foto.fallo) p.der(DER, 164.0f, t("fallo"), 17.0f, OpenPakTab::colorAviso(), 460.0f);
            else p.der(DER, 164.0f, t("cada_minuto"), 17.0f, p.tenue, 460.0f);

            p.raya(X, ARRIBA, DER - X);
            if (this->total() == 0) return centro(t(this->foto.todos.juegos.empty() ? "nadie" : "nadie_online"));
            this->lista(p, {X, ARRIBA, DER - X, ALTO, VISIBLES});
        }

    private:
        static constexpr float X = 130.0f, DER = 1150.0f, ARRIBA = 206.0f, ALTO = 72.0f;
        static constexpr int VISIBLES = 6;
        const EnVivo& viendo() const { return this->todos ? this->foto.todos : this->foto.vivo; }

        // Los conectados que no aparecen en ningún juego. Solo se muestran con «Ver todo».
        int resto() const { return this->todos ? std::max(0, this->foto.todos.enLinea - this->foto.todos.jugando()) : 0; }

        bool todos = false;
        Seguidor::Foto foto;
        std::map<std::uint64_t, std::unique_ptr<vista::Imagen>> imagenes;
        std::chrono::steady_clock::time_point ultimo{};
        Seguidor seguidor;
    };

}  // namespace

void openpakVivo::abrir() { vista::abrir(t("ventana"), new Pagina()); }
