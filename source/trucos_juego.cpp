#include "trucos_juego.hpp"

#include <borealis.hpp>
#include <switch.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <json.hpp>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include "constants.hpp"
#include "desliz.hpp"
#include "download.hpp"
#include "download_cheats_page.hpp"
#include "fs.hpp"
#include "oqb_theme.hpp"
#include "trucos_archivo.hpp"
#include "trucos_page.hpp"
#include "utils.hpp"

namespace i18n = brls::i18n;
using namespace i18n::literals;

namespace {

    struct Truco {
        std::string titulo, codigo;  // titulo: "[Nombre]", como en el archivo
        bool cuenta = false;         // tiene codigo y se puede activar (no es cabecera ni codigo maestro)
    };

    enum class Estado { Hay, OtraVersion, VersionDesconocida, Ninguno, Falla };

    struct Resultado {
        Estado estado = Estado::Falla;
        std::string bid;
        std::vector<Truco> trucos;
        int cuantos = 0, faltan = 0;  // faltan: los que no estan en la SD
        std::vector<u32> versiones;   // las que si tienen, de la mas nueva a la mas vieja
    };

    std::string recortado(const std::string& s)
    {
        const auto a = s.find_first_not_of(" \t\r\n");
        return a == std::string::npos ? "" : s.substr(a, s.find_last_not_of(" \t\r\n") - a + 1);
    }

    std::string carpetaDe(u64 tid) { return util::getContentsPath() + util::formatApplicationId(tid) + "/cheats/"; }

    bool tieneArchivos(u64 tid)
    {
        std::error_code ec;
        for (const auto& f : std::filesystem::directory_iterator(carpetaDe(tid), ec))
            if (f.path().extension() == ".txt") return true;
        return false;
    }

    // Los nombres que ya hay en un archivo de trucos.
    std::set<std::string> nombresEn(const std::string& texto)
    {
        std::set<std::string> out;
        std::stringstream f(texto);
        std::string linea;
        while (std::getline(f, linea)) {
            linea = recortado(linea);
            if (!linea.empty() && (linea[0] == '[' || linea[0] == '{')) out.insert(linea);
        }
        return out;
    }

    void contarFaltan(u64 tid, Resultado& r)
    {
        if (r.estado != Estado::Hay) return;
        const auto ya = nombresEn(trucosArchivo::completo(carpetaDe(tid) + r.bid + ".txt"));
        r.faltan = std::count_if(r.trucos.begin(), r.trucos.end(), [&ya](const Truco& t) { return t.cuenta && !ya.count(t.titulo); });
    }

    // Alguna linea de codigo: ocho cifras hexadecimales al principio.
    bool conCodigo(const std::string& texto)
    {
        std::stringstream s(texto);
        std::string linea;
        while (std::getline(s, linea)) {
            linea = recortado(linea);
            if (linea.size() >= 8 && std::all_of(linea.begin(), linea.begin() + 8, [](unsigned char c) { return std::isxdigit(c); })) return true;
        }
        return false;
    }

    /* Agrega al archivo los que faltan, sin tocar lo que ya hay (puede tener
       trucos editados). Se arma aparte y se cambia al final. */
    bool guardar(u64 tid, const Resultado& r)
    {
        const std::string carpeta = carpetaDe(tid), ruta = carpeta + r.bid + ".txt", tmp = ruta + ".tmp";
        // Con todos: el archivo de la SD puede estar recortado a lo que admite Atmosphère.
        std::string todo = trucosArchivo::completo(ruta);
        const auto ya = nombresEn(todo);
        for (const auto& t : r.trucos) {
            if (ya.count(t.titulo)) continue;
            if (!todo.empty()) todo += todo.back() == '\n' ? "\n" : "\n\n";
            todo += recortado(t.codigo) + "\n";
        }
        fs::createTree(carpeta);
        {
            std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
            f << todo;
            f.close();
            if (!f) return false;
        }
        std::error_code ec;
        std::filesystem::remove(ruta, ec);  // en la SD un rename no pisa un archivo que ya existe
        std::filesystem::rename(tmp, ruta, ec);
        if (ec) return false;
        // La lista de Trucos guarda su revision: que la proxima vez mire de nuevo.
        trucosArchivo::ajustar(ruta, trucosArchivo::encendidos(carpeta));
        trucos::olvidar(tid);
        return true;
    }

    struct Fila {
        trucos::JuegoInstalado j;
        bool enSd = false;
    };

    // Los juegos instalados, en otro hilo.
    class Lista
    {
        std::atomic<bool> cancelar{false};
        std::thread hilo;

    public:
        std::atomic<bool> listo{false};
        std::vector<Fila> filas;  // se puede usar cuando listo == true

        Lista()
        {
            this->hilo = std::thread([this] {
                try {
                    std::vector<NsApplicationRecord> registros(64000);
                    s32 n = 0;
                    if (R_FAILED(nsListApplicationRecord(registros.data(), registros.size(), 0, &n))) n = 0;
                    for (s32 i = 0; i < n && !this->cancelar; ++i) {
                        const u64 tid = registros[i].application_id;
                        /* Los juegos de Nintendo empiezan en 0100: todos los de la base son
                           asi. Lo demas (HBmenu, ports, accesos directos) no tiene trucos ahi. */
                        const bool enSd = tieneArchivos(tid);
                        if ((tid >> 48) != 0x0100 && !enSd) continue;
                        Fila f;
                        f.j = trucos::leerJuego(tid);
                        f.enSd = enSd;
                        if (f.j.conControl) this->filas.push_back(std::move(f));
                    }
                    std::sort(this->filas.begin(), this->filas.end(), [](const Fila& a, const Fila& b) { return util::lowerCase(a.j.nombre) < util::lowerCase(b.j.nombre); });
                }
                catch (...) {
                }
                this->listo = true;
            });
        }

        ~Lista()
        {
            this->cancelar = true;
            if (this->hilo.joinable()) this->hilo.join();
        }
    };

    /* Lo que trae la base para el juego elegido. Un solo hilo: al cambiar de juego
       corta lo que estaba pidiendo, y espera un momento por si se sigue bajando. */
    class Consulta
    {
        const std::string carpeta;
        std::atomic<bool> cerrar{false}, cortar{false};
        std::mutex candado;
        u64 pedido = 0;
        u32 version = 0;
        std::chrono::steady_clock::time_point desde{};
        std::map<u64, Resultado> hechos;
        std::thread hilo;

        Resultado consultar(u64 tid, u32 version)
        {
            Resultado r;
            const std::string id = util::formatApplicationId(tid);
            std::string texto;
            const auto bajar = [&](const std::string& url) { return download::textoCancelable(url, texto, 12, 8u << 20, this->cortar); };
            long codigo = bajar(this->carpeta + id + ".json");
            if (codigo == 404) {
                r.estado = Estado::Ninguno;
                return r;
            }
            const auto trucos = nlohmann::ordered_json::parse(texto, nullptr, false);
            if (codigo != 200 || !trucos.is_object()) return r;
            codigo = bajar(VERSIONS_DIRECTORY + id + ".json");
            const auto versiones = nlohmann::ordered_json::parse(texto, nullptr, false);
            if (codigo != 404 && (codigo != 200 || !versiones.is_object())) return r;

            if (versiones.is_object())
                for (const auto& [k, v] : versiones.items()) {
                    if (!v.is_string() || k.empty() || !std::all_of(k.begin(), k.end(), [](unsigned char c) { return std::isdigit(c); })) continue;
                    const u32 numero = std::strtoul(k.c_str(), nullptr, 10);
                    const std::string bid = v.get<std::string>();
                    if (numero == version) r.bid = bid;
                    if (trucos.contains(bid)) r.versiones.push_back(numero);
                }
            std::sort(r.versiones.rbegin(), r.versiones.rend());
            if (!r.bid.empty() && trucos.contains(r.bid) && trucos[r.bid].is_object())
                for (const auto& [k, v] : trucos[r.bid].items()) {
                    if (!v.is_string()) continue;
                    Truco t{recortado(k), v.get<std::string>(), false};
                    t.cuenta = !t.titulo.empty() && t.titulo[0] == '[' && conCodigo(t.codigo);
                    r.cuantos += t.cuenta;
                    r.trucos.push_back(std::move(t));
                }
            const bool alguno = std::any_of(trucos.begin(), trucos.end(), [](const auto& v) { return v.is_object() && !v.empty(); });
            r.estado = r.cuantos ? Estado::Hay : !alguno ? Estado::Ninguno : r.bid.empty() ? Estado::VersionDesconocida : Estado::OtraVersion;
            r.bid = util::upperCase(r.bid);
            contarFaltan(tid, r);
            return r;
        }

        void correr()
        {
            while (!this->cerrar) {
                u64 tid = 0;
                u32 v = 0;
                {
                    std::lock_guard<std::mutex> l(this->candado);
                    if (this->pedido && !this->hechos.count(this->pedido) && std::chrono::steady_clock::now() - this->desde > std::chrono::milliseconds(250)) {
                        tid = this->pedido;
                        v = this->version;
                        this->cortar = false;
                    }
                }
                if (!tid) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(40));
                    continue;
                }
                Resultado r;
                try {
                    r = this->consultar(tid, v);
                }
                catch (...) {
                    r = {};
                }
                std::lock_guard<std::mutex> l(this->candado);
                if (!this->cortar) this->hechos[tid] = std::move(r);
            }
        }

    public:
        explicit Consulta(const std::string& carpeta) : carpeta(carpeta)
        {
            this->hilo = std::thread([this] { this->correr(); });
        }

        ~Consulta()
        {
            this->cerrar = true;
            {
                std::lock_guard<std::mutex> l(this->candado);
                this->pedido = 0;
                this->cortar = true;
            }
            if (this->hilo.joinable()) this->hilo.join();
        }

        void pedir(u64 tid, u32 version)
        {
            std::lock_guard<std::mutex> l(this->candado);
            if (this->pedido == tid) return;
            this->pedido = tid;
            this->version = version;
            this->desde = std::chrono::steady_clock::now();
            this->cortar = true;
        }

        void reintentar(u64 tid)
        {
            std::lock_guard<std::mutex> l(this->candado);
            this->hechos.erase(tid);
        }

        // nullptr si todavia no llego. Solo el hilo de la interfaz cambia lo ya hecho.
        Resultado* resultado(u64 tid)
        {
            std::lock_guard<std::mutex> l(this->candado);
            const auto it = this->hechos.find(tid);
            return it == this->hechos.end() ? nullptr : &it->second;
        }
    };

    std::string cortar(NVGcontext* vg, const std::string& texto, float ancho)
    {
        if (nvgTextBounds(vg, 0, 0, texto.c_str(), nullptr, nullptr) <= ancho) return texto;
        std::string s = texto;
        while (!s.empty()) {
            while (!s.empty() && (static_cast<unsigned char>(s.back()) & 0xC0) == 0x80) s.pop_back();
            if (!s.empty()) s.pop_back();
            const std::string prueba = s + "…";
            if (nvgTextBounds(vg, 0, 0, prueba.c_str(), nullptr, nullptr) <= ancho) return prueba;
        }
        return "…";
    }

    class Vista : public brls::View
    {
        static constexpr float FILA = 82.0f;
        const bool graficas;
        Lista lista;
        Consulta consulta;
        int elegido = 0;
        Desliz desliz;
        std::map<u64, int> iconos;

        Fila* actual()
        {
            if (!this->lista.listo || this->lista.filas.empty()) return nullptr;
            this->elegido = std::clamp(this->elegido, 0, (int)this->lista.filas.size() - 1);
            return &this->lista.filas[this->elegido];
        }

        void mover(int d)
        {
            this->desliz.cortar();
            this->elegido += d;
            this->actual();  // lo deja dentro de la lista
        }

        void verLosQueTengo()
        {
            Fila* f = this->actual();
            if (!f) return;
            const Resultado* r = this->consulta.resultado(f->j.tid);
            std::error_code ec;
            if (r && !r->bid.empty() && std::filesystem::exists(carpetaDe(f->j.tid) + r->bid + ".txt", ec))
                cheats_util::ShowCheatSheet(f->j.tid, r->bid, f->j.nombre);
            else
                cheats_util::ShowCheatFiles(f->j.tid, f->j.nombre);
        }

        void aceptar()
        {
            Fila* f = this->actual();
            Resultado* r = f ? this->consulta.resultado(f->j.tid) : nullptr;
            if (!r) return;
            if (r->estado == Estado::Falla) {
                this->consulta.reintentar(f->j.tid);
                return;
            }
            if (r->estado != Estado::Hay) return;
            if (!r->faltan) {
                this->verLosQueTengo();
                return;
            }
            if (!guardar(f->j.tid, *r)) util::showDialogBoxInfo("menus/trucos/j_error"_i18n);
            this->revisarSd();
        }

        // Tras descargar, o al volver de la ventana donde se pueden borrar.
        void revisarSd()
        {
            Fila* f = this->actual();
            if (!f) return;
            f->enSd = tieneArchivos(f->j.tid);
            if (Resultado* r = this->consulta.resultado(f->j.tid)) contarFaltan(f->j.tid, *r);
        }

        int iconoDe(NVGcontext* vg, const Fila& f)
        {
            auto it = this->iconos.find(f.j.tid);
            if (it == this->iconos.end())
                it = this->iconos.emplace(f.j.tid, f.j.icono.empty() ? 0 : nvgCreateImageMem(vg, 0, const_cast<unsigned char*>(f.j.icono.data()), f.j.icono.size())).first;
            return it->second;
        }

    public:
        explicit Vista(bool graficas) : graficas(graficas), consulta(graficas ? CHEATS_DIRECTORY_GFX : CHEATS_DIRECTORY)
        {
            this->registerAction("", brls::Key::DUP, [this] { this->mover(-1); return true; }, true);
            this->registerAction("", brls::Key::DDOWN, [this] { this->mover(1); return true; }, true);
            this->registerAction("", brls::Key::L, [this] { this->mover(-6); return true; }, true);
            this->registerAction("", brls::Key::R, [this] { this->mover(6); return true; }, true);
            this->registerAction("menus/trucos/j_ver"_i18n, brls::Key::X, [this] { this->verLosQueTengo(); return true; });
            this->registerAction("menus/trucos/dl_aceptar"_i18n, brls::Key::A, [this] { this->aceptar(); return true; });
        }

        ~Vista() override
        {
            for (const auto& [tid, img] : this->iconos)
                if (img > 0) nvgDeleteImage(brls::Application::getNVGContext(), img);
        }

        brls::View* getDefaultFocus() override { return this; }
        // Sin el recuadro de foco de borealis alrededor de toda la pantalla.
        void onFocusGained() override
        {
            this->focused = true;
            this->revisarSd();
        }
        void onFocusLost() override { this->focused = false; }
        void layout(NVGcontext*, brls::Style*, brls::FontStash*) override {}
        bool onTouchDrag(float, float dy, bool fin) override
        {
            this->desliz.arrastrar(dy, fin);
            return true;
        }

        void draw(NVGcontext* vg, int x, int y, unsigned width, unsigned height, brls::Style*, brls::FrameContext* ctx) override
        {
            this->touchZones.clear();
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
            const auto linea = [vg](float tx, float ty, const std::string& t, int fuente, float tam, NVGcolor c, float ancho, int alin = NVG_ALIGN_LEFT) {
                nvgFontFaceId(vg, fuente);
                nvgFontSize(vg, tam);
                nvgTextAlign(vg, alin | NVG_ALIGN_MIDDLE);
                nvgFillColor(vg, c);
                nvgBeginPath(vg);
                nvgText(vg, tx, ty, cortar(vg, t, ancho).c_str(), nullptr);
            };
            const auto icono = [this, vg](const Fila& f, float ix, float iy, float lado, float r) {
                const int img = this->iconoDe(vg, f);
                nvgBeginPath(vg);
                nvgRoundedRect(vg, ix, iy, lado, lado, r);
                if (img > 0) nvgFillPaint(vg, nvgImagePattern(vg, ix, iy, lado, lado, 0, img, this->getAlpha()));
                else nvgFillColor(vg, this->a(oqb::velo(25)));
                nvgFill(vg);
            };

            if (!this->lista.listo || this->lista.filas.empty()) {
                linea(x + width / 2.0f, y + height / 2.0f, this->lista.listo ? "menus/trucos/sin_juegos"_i18n : "menus/trucos/j_leyendo"_i18n, normal, 22.0f, tenue, width - 80.0f, NVG_ALIGN_CENTER);
                return;
            }

            // A la izquierda, los juegos.
            auto& filas = this->lista.filas;
            const float izq = x + 40.0f, anchoIzq = 524.0f;
            linea(izq + 4.0f, y + 34.0f, "menus/trucos/j_elige"_i18n, fuerte, 28.0f, acento, 340.0f);
            linea(izq + anchoIzq - 4.0f, y + 35.0f, fmt::format("menus/trucos/j_cuantos"_i18n, filas.size()), normal, 16.0f, tenue, 160.0f, NVG_ALIGN_RIGHT);

            const float top = y + 56.0f, alto = y + height - 12.0f - top, fondo = top + alto;
            this->desliz.paso(filas.size() * FILA - 6.0f - alto, this->elegido * FILA, (this->elegido + 1) * FILA - 6.0f, alto);
            if (!this->desliz.libre()) {
                const int pri = std::max(0, (int)std::ceil(this->desliz.limitada() / FILA - 0.01f));
                const int ult = std::min((int)filas.size() - 1, (int)std::floor((this->desliz.limitada() + alto + 6.0f) / FILA + 0.01f) - 1);
                this->elegido = std::clamp(this->elegido, pri, std::max(pri, ult));
            }
            Fila& elegida = *this->actual();
            this->consulta.pedir(elegida.j.tid, elegida.j.version);

            nvgSave(vg);
            nvgIntersectScissor(vg, izq - 4.0f, top - 2.0f, anchoIzq + 8.0f, alto + 4.0f);
            for (int i = std::max(0, (int)(this->desliz.pos / FILA)); i < (int)filas.size(); ++i) {
                const float fy = top + i * FILA - this->desliz.pos, fh = FILA - 6.0f;
                if (fy > fondo) break;
                const bool sel = i == this->elegido;
                caja(izq, fy, anchoIzq, fh, 14.0f, this->a(sel ? oqb::tarjetaElegida() : oqb::tarjeta()));
                if (sel) {
                    nvgBeginPath(vg);
                    nvgRoundedRect(vg, izq + 1.5f, fy + 1.5f, anchoIzq - 3.0f, fh - 3.0f, 13.0f);
                    nvgStrokeColor(vg, acento);
                    nvgStrokeWidth(vg, 3.0f);
                    nvgStroke(vg);
                }
                icono(filas[i], izq + 12.0f, fy + 10.0f, 56.0f, 10.0f);
                linea(izq + 84.0f, fy + (filas[i].enSd ? 27.0f : 39.0f), filas[i].j.nombre, normal, 20.0f, texto, anchoIzq - 104.0f);
                if (filas[i].enSd) linea(izq + 84.0f, fy + 53.0f, "menus/trucos/j_en_sd"_i18n, normal, 15.0f, this->a(oqb::verdeTexto()), anchoIzq - 104.0f);
                Desliz::zona(this, izq, fy, anchoIzq, fh, top, fondo, [this, i] {
                    this->desliz.cortar();
                    this->elegido = i;
                });
            }
            nvgRestore(vg);

            // A la derecha, el elegido.
            const float cx = izq + anchoIzq + 32.0f, cy = y + 20.0f, w = x + width - 40.0f - cx, h = height - 40.0f, mx = cx + 28.0f, mw = w - 56.0f;
            caja(cx, cy, w, h, 20.0f, this->a(oqb::tarjeta()));
            icono(elegida, mx, cy + 28.0f, 104.0f, 18.0f);
            linea(mx + 126.0f, cy + 62.0f, elegida.j.nombre, normal, 27.0f, texto, mw - 126.0f);
            linea(mx + 126.0f, cy + 98.0f, fmt::format("menus/trucos/tienes"_i18n, trucos::nombreVersion(elegida.j.visible, elegida.j.version)), normal, 18.0f, tenue, mw - 126.0f);

            const Resultado* r = this->consulta.resultado(elegida.j.tid);
            const float avisoY = cy + 154.0f, bh = 60.0f, by = cy + h - 28.0f - bh;
            const auto aviso = [&](const std::string& titulo, const std::string& sub, bool bien, bool gris) {
                const NVGcolor letra = gris ? texto : this->a(bien ? oqb::verdeTexto() : oqb::doradoTexto());
                NVGcolor fondoAviso = gris ? oqb::velo(18) : bien ? nvgRGBA(52, 213, 131, 46) : nvgRGBA(230, 185, 92, 46);
                float altoSub = 0.0f;
                nvgFontFaceId(vg, normal);
                nvgFontSize(vg, 17.0f);
                nvgTextLineHeight(vg, 1.35f);
                nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_TOP);
                if (!sub.empty()) {
                    float b[4];
                    nvgTextBoxBounds(vg, 0, 0, mw - 40.0f, sub.c_str(), nullptr, b);
                    altoSub = b[3] - b[1] + 8.0f;
                }
                caja(mx, avisoY, mw, 60.0f + altoSub, 14.0f, this->a(fondoAviso));
                linea(mx + 20.0f, avisoY + 31.0f, titulo, normal, 21.0f, letra, mw - 40.0f);
                if (!sub.empty()) {
                    nvgFontSize(vg, 17.0f);
                    nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_TOP);
                    nvgFillColor(vg, texto);
                    nvgBeginPath(vg);
                    nvgTextBox(vg, mx + 20.0f, avisoY + 52.0f, mw - 40.0f, sub.c_str(), nullptr);
                }
                return avisoY + 60.0f + altoSub;
            };

            std::string boton = "menus/trucos/j_nada"_i18n;
            bool activo = false;
            if (!r) {
                aviso("menus/trucos/j_buscando"_i18n, "", true, true);
                boton = "menus/trucos/dl_consultando"_i18n;
            }
            else if (r->estado == Estado::Falla) {
                aviso("menus/trucos/dl_falla"_i18n, "menus/trucos/dl_falla_sub"_i18n, false, false);
                boton = "menus/trucos/dl_reintentar"_i18n;
                activo = true;
            }
            else if (r->estado == Estado::Ninguno)
                aviso(this->graficas ? "menus/trucos/j_ninguno_gfx"_i18n : "menus/trucos/j_ninguno"_i18n, "menus/trucos/j_ninguno_sub"_i18n, false, true);
            else if (r->estado != Estado::Hay) {
                std::string otras;
                for (size_t i = 0; i < r->versiones.size() && i < 3; ++i) otras += (i ? ", " : "") + trucos::nombreVersion("", r->versiones[i]);
                if (r->versiones.size() > 3) otras += "…";
                aviso(r->estado == Estado::OtraVersion ? "menus/trucos/j_otra"_i18n : "menus/trucos/j_desconocida"_i18n,
                      (otras.empty() ? "menus/trucos/j_otra_sin_lista"_i18n : fmt::format("menus/trucos/j_otra_sub"_i18n, otras)) + "\n" + "menus/trucos/j_otra_nota"_i18n, false, false);
            }
            else {
                activo = true;
                const bool todos = r->faltan == 0;
                float py;
                if (todos) {
                    py = aviso("menus/trucos/j_listo"_i18n, "menus/trucos/j_listo_sub"_i18n, true, false);
                    boton = "menus/trucos/j_ver"_i18n;
                }
                else {
                    const std::string clave = std::string("menus/trucos/j_hay") + (this->graficas ? "_gfx" : "") + (r->cuantos == 1 ? "_uno" : "");
                    py = aviso(fmt::format(i18n::getStr(clave), r->cuantos), "", true, false);
                    boton = r->faltan < r->cuantos ? fmt::format("menus/trucos/j_faltan"_i18n, r->faltan) : this->graficas ? "menus/trucos/j_bajar_gfx"_i18n : "menus/trucos/j_bajar"_i18n;
                }
                // Que trae: los que quepan, en dos columnas.
                linea(mx, py + 28.0f, "menus/trucos/j_trae"_i18n, fuerte, 24.0f, acento, mw);
                const float ly = py + 48.0f, paso = 46.0f, media = (mw - 12.0f) / 2;
                const int caben = std::max(1, (int)((by - 34.0f - ly) / paso)) * 2;
                int n = 0;
                for (const auto& t : r->trucos) {
                    if (!t.cuenta || n >= caben) continue;
                    const float tx = mx + (n % 2) * (media + 12.0f), ty = ly + (n / 2) * paso;
                    caja(tx, ty, media, 40.0f, 10.0f, this->a(oqb::velo(14)));
                    const std::string nombre = t.titulo.size() > 2 && t.titulo.back() == ']' ? t.titulo.substr(1, t.titulo.size() - 2) : t.titulo;
                    linea(tx + 16.0f, ty + 21.0f, nombre, normal, 17.0f, texto, media - 32.0f);
                    ++n;
                }
                if (r->cuantos > n) linea(mx, by - 20.0f, fmt::format("menus/trucos/y_mas"_i18n, r->cuantos - n), normal, 16.0f, tenue, mw);
            }
            caja(mx, by, mw, bh, bh / 2, activo ? acento : this->a(oqb::velo(30)));
            linea(mx + mw / 2, by + bh / 2 + 1, boton, normal, 22.0f, activo ? sobre : tenue, mw - 40.0f, NVG_ALIGN_CENTER);
            if (activo) this->touchZone(mx, by, mw, bh, [this] { this->aceptar(); });

            nvgTextLineHeight(vg, 1.0f);
            nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_TOP);
            nvgFontFaceId(vg, normal);
        }
    };

}  // namespace

void trucosJuego::abrir(bool graficas)
{
    brls::AppletFrame* frame = new brls::AppletFrame(true, true);
    frame->setTitle(graficas ? "menus/trucos/dl_graf_juego"_i18n : "menus/trucos/dl_un_juego"_i18n);
    frame->setContentView(new Vista(graficas));
    brls::Application::pushView(frame);
}
