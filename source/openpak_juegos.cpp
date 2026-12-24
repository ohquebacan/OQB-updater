#include "openpak_juegos.hpp"

#include <borealis.hpp>
#include <strings.h>
#include <switch.h>

#include <algorithm>
#include <cmath>
#include <condition_variable>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <set>

#include "constants.hpp"
#include "desliz.hpp"
#include "download.hpp"
#include "openpak_catalogo.hpp"
#include "oqb_theme.hpp"
#include "utils.hpp"

namespace i18n = brls::i18n;
using namespace i18n::literals;
using namespace openpakCatalogo;

namespace {

    constexpr const char URL_CATALOGO[] = "https://openpak.org/api/v1/titles";
    constexpr const char URL_ESTADO[] = "https://openpak.org/status/live.json";
    constexpr std::int64_t UN_DIA = 24 * 60 * 60;

    std::atomic<int> g_visitas{0};
    // La sección y la página pueden leer a la vez: el catálogo se baja y se guarda de a uno.
    std::mutex g_archivos;

    std::string rutaCatalogo() { return std::string(CONFIG_PATH) + "openpak_juegos.json"; }
    std::string rutaMarcas() { return std::string(CONFIG_PATH) + "openpak_juegos_vistos.json"; }
    std::string t(const std::string& clave) { return i18n::getStr("menus/openpak_juegos/" + clave); }

    // Entero: util::readFile solo devuelve hasta el primer espacio.
    std::string leerArchivo(const std::string& ruta)
    {
        std::ifstream f(ruta, std::ios::binary);
        return {std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    }

    void escribir(const std::string& ruta, const std::string& datos)
    {
        const std::string tmp = ruta + ".tmp";
        {
            std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
            f << datos;
            f.close();
            if (!f) return;
        }
        std::error_code ec;
        std::filesystem::remove(ruta, ec);  // en la Switch, rename no pisa un archivo
        std::filesystem::rename(tmp, ruta, ec);
    }

    struct Datos {
        std::vector<Titulo> titulos;
        Marcas marcas;
        std::int64_t fecha = 0;
        std::set<u64> instalados;
        bool fallo = false;  // tocaba actualizar y no se pudo
    };

    std::set<u64> leerInstalados(const std::atomic<bool>& cancelar)
    {
        std::set<u64> out;
        std::vector<NsApplicationRecord> pagina(128);
        for (s32 desde = 0; desde < 65536 && !cancelar;) {
            s32 leidos = 0;
            if (R_FAILED(nsListApplicationRecord(pagina.data(), static_cast<s32>(pagina.size()), desde, &leidos)) || leidos <= 0) break;
            for (s32 i = 0; i < leidos; ++i) out.insert(pagina[i].application_id);
            desde += leidos;
            if (leidos < static_cast<s32>(pagina.size())) break;
        }
        return out;
    }

    Datos cargar(bool forzar, const std::atomic<bool>& cancelar)
    {
        Datos d;
        std::lock_guard<std::mutex> lock(g_archivos);
        const bool guardado = leerGuardado(leerArchivo(rutaCatalogo()), d.titulos, d.fecha);
        const std::int64_t ahora = std::time(nullptr);
        const bool alDia = guardado && ahora >= d.fecha && ahora - d.fecha < UN_DIA;
        if ((forzar || !alDia) && !cancelar) {
            std::string s;
            std::vector<Titulo> nuevos;
            if (util::hayInternet() && download::textoCancelable(URL_CATALOGO, s, 15, 4u << 20, cancelar) == 200 && leerRespuesta(s, nuevos)) {
                d.titulos = std::move(nuevos);
                d.fecha = ahora;
                escribir(rutaCatalogo(), guardar(d.titulos, ahora));
            }
            else
                d.fallo = true;
        }
        // La primera vez se anota cómo está todo: desde ahí se cuentan los cambios.
        if (!leerMarcas(leerArchivo(rutaMarcas()), d.marcas) && !d.titulos.empty()) escribir(rutaMarcas(), guardarMarcas(d.titulos));

        d.instalados = leerInstalados(cancelar);
        return d;
    }

    std::string carpetaIconos() { return std::string(CONFIG_PATH) + "openpak_iconos/"; }
    bool esJpg(const std::string& s) { return s.size() > 4 && s[0] == '\xFF' && s[1] == '\xD8'; }

    // El id con el que está instalado (un juego tiene uno por región), o 0.
    u64 instaladoComo(const Titulo& t, const std::set<u64>& instalados)
    {
        for (const auto id : t.ids)
            if (instalados.count(id)) return id;
        return 0;
    }

}  // namespace

namespace openpakJuegos {

    int visitas() { return g_visitas; }

    std::string carpetaCaratulas() { return carpetaIconos(); }

    std::set<unsigned long long> instalados(bool& completo)
    {
        const std::atomic<bool> no{false};
        const std::set<u64> puestos = leerInstalados(no);
        std::set<unsigned long long> out(puestos.begin(), puestos.end());
        std::vector<Titulo> titulos;
        std::int64_t fecha = 0;
        // Si la sección está bajando el catálogo, no se la espera.
        std::unique_lock<std::mutex> lock(g_archivos, std::try_to_lock);
        completo = lock.owns_lock() && leerGuardado(leerArchivo(rutaCatalogo()), titulos, fecha);
        for (const auto& x : titulos)
            if (instaladoComo(x, puestos)) out.insert(x.ids.begin(), x.ids.end());
        return out;
    }

    Consulta::Consulta()
    {
        // Nada se escapa del hilo: una excepción suelta cierra la app de golpe.
        this->hilo = std::thread([this] {
            try {
                std::string s;
                if (util::hayInternet() && download::textoCancelable(URL_ESTADO, s, 6, 256u << 10, this->cancelar) == 200) {
                    this->servicio = estadoSwitch(s);
                    EnVivo vivo;
                    if (leerEnVivo(s, vivo)) this->enLinea = vivo.enLinea;
                }
                const Datos d = cargar(false, this->cancelar);
                this->resumen.hay = !d.titulos.empty();
                std::vector<u64> funcionan, beta;
                for (const auto& x : d.titulos) {
                    if (!instaladoComo(x, d.instalados)) continue;
                    if (x.nivel == Nivel::Funciona) {
                        ++this->resumen.funcionan;
                        if (x.icono) funcionan.push_back(x.icono);
                    }
                    else if (x.nivel == Nivel::Beta || x.nivel == Nivel::Alfa) {
                        ++this->resumen.beta;
                        if (x.icono) beta.push_back(x.icono);
                    }
                    if (cambioDe(x, d.marcas) != Cambio::Ninguno) ++this->resumen.cambios;
                }
                /* Sus carátulas: las de la SD o, la primera vez, de openpak.org. Si una
                   no baja, no se insiste: la sección no espera por ellas. */
                funcionan.insert(funcionan.end(), beta.begin(), beta.end());
                if (funcionan.size() > 4) funcionan.resize(4);
                bool bajar = util::hayInternet();
                for (const u64 id : funcionan) {
                    if (this->cancelar) break;
                    const std::string nombre = fmt::format("{:016X}", id), ruta = carpetaIconos() + nombre + ".jpg";
                    std::string jpg = leerArchivo(ruta);
                    if (!esJpg(jpg) && bajar) {
                        jpg.clear();
                        std::error_code ec;
                        std::filesystem::create_directories(carpetaIconos(), ec);
                        bajar = download::textoCancelable("https://openpak.org/titles/icon/" + nombre, jpg, 6, 512u << 10, this->cancelar) == 200 && esJpg(jpg);
                        if (bajar) escribir(ruta, jpg);
                    }
                    if (esJpg(jpg)) this->resumen.caratulas.push_back(std::move(jpg));
                }
            }
            catch (...) {
            }
            this->listo = true;
        });
    }

    Consulta::~Consulta()
    {
        this->cancelar = true;
        if (this->hilo.joinable()) this->hilo.join();
    }

}  // namespace openpakJuegos

namespace {

    class Lectura
    {
    public:
        std::atomic<bool> listo{false};
        Datos datos;  // se puede leer cuando listo == true

        explicit Lectura(bool forzar)
        {
            this->hilo = std::thread([this, forzar] {
                try {
                    this->datos = cargar(forzar, this->cancelar);
                }
                catch (...) {
                    this->datos.fallo = true;
                }
                this->listo = true;
            });
        }
        ~Lectura()
        {
            this->cancelar = true;
            if (this->hilo.joinable()) this->hilo.join();
        }

    private:
        std::atomic<bool> cancelar{false};
        std::thread hilo;
    };

    /* Los iconos de los juegos que no están instalados: de la SD o, la primera vez,
       de openpak.org. De a uno y solo los que se ven en pantalla. */
    class Iconos
    {
    public:
        Iconos()
        {
            this->hilo = std::thread([this] {
                try {
                    this->trabajar();
                }
                catch (...) {
                }
            });
        }
        ~Iconos()
        {
            {
                std::lock_guard<std::mutex> lock(this->m);
                this->cancelar = true;
            }
            this->aviso.notify_one();
            this->hilo.join();
        }

        // Los que faltan en pantalla ahora; reemplaza a los pedidos de antes.
        void pedir(std::vector<u64> ids)
        {
            {
                std::lock_guard<std::mutex> lock(this->m);
                this->pedidos = std::move(ids);
                if (this->pedidos.empty()) return;
            }
            this->aviso.notify_one();
        }

        // true si ya se intentó; `jpg` queda vacío si no se pudo.
        bool tomar(u64 id, std::string& jpg)
        {
            std::lock_guard<std::mutex> lock(this->m);
            const auto it = this->listos.find(id);
            if (it == this->listos.end()) return false;
            jpg = std::move(it->second);
            this->listos.erase(it);
            return true;
        }

    private:
        std::mutex m;
        std::condition_variable aviso;
        std::vector<u64> pedidos;
        std::map<u64, std::string> listos;
        std::atomic<bool> cancelar{false};
        std::thread hilo;  // al final: usa todo lo de arriba

        void trabajar()
        {
            const std::string carpeta = carpetaIconos();
            std::error_code ec;
            std::filesystem::create_directories(carpeta, ec);
            const bool internet = util::hayInternet();
            int fallos = 0;  // tres seguidos y no se insiste hasta volver a entrar
            while (!this->cancelar) {
                u64 id = 0;
                {
                    std::unique_lock<std::mutex> lock(this->m);
                    this->aviso.wait(lock, [this] { return this->cancelar || !this->pedidos.empty(); });
                    if (this->cancelar) return;
                    id = this->pedidos.front();
                    this->pedidos.erase(this->pedidos.begin());
                    if (this->listos.count(id)) continue;
                }
                const std::string nombre = fmt::format("{:016X}", id), ruta = carpeta + nombre + ".jpg";
                std::string jpg = leerArchivo(ruta);
                if (!esJpg(jpg)) {
                    jpg.clear();
                    if (internet && fallos < 3) {
                        if (download::textoCancelable("https://openpak.org/titles/icon/" + nombre, jpg, 8, 512u << 10, this->cancelar) == 200 && esJpg(jpg)) {
                            fallos = 0;
                            escribir(ruta, jpg);
                        }
                        else {
                            ++fallos;
                            jpg.clear();
                        }
                    }
                }
                std::lock_guard<std::mutex> lock(this->m);
                this->listos[id] = std::move(jpg);
            }
        }
    };

    struct Colores {
        NVGcolor fondo, texto;
    };
    Colores verde() { return {nvgRGBA(52, 213, 131, 46), oqb::verdeTexto()}; }
    Colores dorado() { return {nvgRGBA(230, 185, 92, 46), oqb::doradoTexto()}; }
    Colores rojo() { return {nvgRGBA(240, 100, 100, 46), oqb::rojoTexto()}; }
    Colores gris() { return {oqb::velo(20), oqb::grisTexto()}; }

    Colores coloresDe(Nivel n)
    {
        switch (n) {
            case Nivel::Funciona: return verde();
            case Nivel::Beta:
            case Nivel::Alfa: return dorado();
            default: return gris();
        }
    }
    const char* claveDe(Nivel n)
    {
        switch (n) {
            case Nivel::Funciona: return "funciona";
            case Nivel::Beta: return "beta";
            case Nivel::Alfa: return "alfa";
            case Nivel::SinOnline: return "sin_online";
            default: return "pedido";
        }
    }

    std::string cortar(NVGcontext* vg, const std::string& texto, float ancho)
    {
        if (nvgTextBounds(vg, 0, 0, texto.c_str(), nullptr, nullptr) <= ancho) return texto;
        std::string s = texto;
        while (!s.empty()) {
            do s.pop_back();
            while (!s.empty() && (static_cast<unsigned char>(s.back()) & 0xC0) == 0x80);  // caracter entero
            if (!s.empty()) s.pop_back();
            const std::string prueba = s + "…";
            if (nvgTextBounds(vg, 0, 0, prueba.c_str(), nullptr, nullptr) <= ancho) return prueba;
        }
        return "…";
    }

    // Una fila de la lista, ya resuelta.
    struct Juego {
        const Titulo* t = nullptr;
        u64 instalado = 0;
        bool reaplicar = false;
        std::string nota;  // la nuestra, si hay
        Cambio cambio = Cambio::Ninguno;
        Marca antes;
    };

    class Vista : public brls::View
    {
        std::unique_ptr<Lectura> lectura;
        bool armado = false;
        std::vector<Juego> juegos;
        std::map<u64, std::string> notas;
        std::set<u64> pendientes;
        int filtro = 0;  // 0 mis juegos, 1 todos, 2 cambios
        int elegido = 0;
        Desliz desliz;
        // Texturas por id (0: no hay imagen) y en qué cuadro se usaron por última vez.
        struct Textura {
            int img = 0;
            unsigned uso = 0;
        };
        std::map<u64, Textura> iconos;
        unsigned cuadro = 0;
        Iconos remotos;
        std::vector<u64> faltan;  // los que se ven y todavía no están

        bool enFiltro(const Juego& j, int f) const { return f == 1 || (f == 0 && j.instalado) || (f == 2 && j.cambio != Cambio::Ninguno); }

        std::vector<int> visibles() const
        {
            std::vector<int> out;
            for (int i = 0; i < (int)this->juegos.size(); ++i)
                if (this->enFiltro(this->juegos[i], this->filtro)) out.push_back(i);
            return out;
        }

        void leer(bool forzar)
        {
            this->juegos.clear();  // apuntan a los datos de la lectura
            this->armado = false;
            this->lectura.reset();
            this->elegido = 0;
            this->desliz.arriba();
            this->lectura = std::make_unique<Lectura>(forzar);
        }

        void armar()
        {
            this->armado = true;
            const Datos& d = this->lectura->datos;
            for (const auto& x : d.titulos) {
                Juego j;
                j.t = &x;
                j.instalado = instaladoComo(x, d.instalados);
                j.cambio = cambioDe(x, d.marcas, &j.antes);
                for (const auto id : x.ids) {
                    if (this->pendientes.count(id)) j.reaplicar = true;
                    if (const auto n = this->notas.find(id); n != this->notas.end()) j.nota = n->second;
                }
                this->juegos.push_back(std::move(j));
            }
            // Los instalados primero; después por estado y por nombre.
            std::stable_sort(this->juegos.begin(), this->juegos.end(), [](const Juego& a, const Juego& b) {
                if (!a.instalado != !b.instalado) return a.instalado != 0;
                if (a.t->nivel != b.t->nivel) return a.t->nivel < b.t->nivel;
                return strcasecmp(a.t->nombre.c_str(), b.t->nombre.c_str()) < 0;
            });
            // Sin ninguno instalado, la lista completa dice más que una vacía.
            if (this->filtro == 0 && this->visibles().empty()) this->filtro = 1;
        }

        void cambiarFiltro(int f)
        {
            this->filtro = f;
            this->elegido = 0;
            this->desliz.arriba();
        }
        void mover(int d)
        {
            const int n = this->visibles().size();
            if (n) this->elegido = std::clamp(this->elegido + d, 0, n - 1);
        }

        // El del juego instalado, que da ns.
        int iconoInstalado(NVGcontext* vg, u64 id)
        {
            auto control = std::make_unique<NsApplicationControlData>();
            u64 tam = 0;
            if (R_FAILED(nsGetApplicationControlData(NsApplicationControlSource_Storage, id, control.get(), sizeof(NsApplicationControlData), &tam)) || tam <= sizeof(control->nacp)) return 0;
            return nvgCreateImageMem(vg, 0, control->icon, tam - sizeof(control->nacp));
        }

        // La textura del juego: la suya si está instalado; si no, la de OpenPak cuando llegue.
        int icono(NVGcontext* vg, const Juego& j)
        {
            for (const u64 id : {j.instalado, static_cast<u64>(j.t->icono)}) {
                if (!id) continue;
                auto it = this->iconos.find(id);
                if (it == this->iconos.end()) {
                    int img = 0;
                    if (id == j.instalado) img = this->iconoInstalado(vg, id);
                    // Instalado pero sin icono en ns: se prueba con el de OpenPak.
                    if (img <= 0 && id == j.t->icono) {
                        std::string jpg;
                        if (!this->remotos.tomar(id, jpg)) {
                            if (std::find(this->faltan.begin(), this->faltan.end(), id) == this->faltan.end()) this->faltan.push_back(id);
                            continue;
                        }
                        if (!jpg.empty()) img = nvgCreateImageMem(vg, 0, reinterpret_cast<unsigned char*>(&jpg[0]), jpg.size());
                    }
                    it = this->iconos.emplace(id, Textura{std::max(0, img), 0}).first;
                }
                it->second.uso = this->cuadro;
                if (it->second.img > 0) return it->second.img;
            }
            return 0;
        }

        // Con la lista entera serían unos 50 MB: se sueltan las que hace rato no se ven.
        void soltarTexturas(NVGcontext* vg)
        {
            if (this->iconos.size() <= 48) return;
            for (auto it = this->iconos.begin(); it != this->iconos.end();) {
                if (it->second.img > 0 && this->cuadro - it->second.uso > 120) {
                    nvgDeleteImage(vg, it->second.img);
                    it = this->iconos.erase(it);
                }
                else
                    ++it;
            }
        }

        void dibujarIcono(NVGcontext* vg, const Juego& j, float x, float y, float lado, float radio)
        {
            const int img = this->icono(vg, j);
            nvgBeginPath(vg);
            nvgRoundedRect(vg, x, y, lado, lado, radio);
            if (img > 0) nvgFillPaint(vg, nvgImagePattern(vg, x, y, lado, lado, 0, img, this->getAlpha()));
            else nvgFillColor(vg, this->a(oqb::velo(25)));
            nvgFill(vg);
            if (img > 0) return;
            // Mientras llega, o si no hay: la inicial.
            const unsigned char c = j.t->nombre[0];
            const std::string inicial = j.t->nombre.substr(0, c < 0x80 ? 1 : (c >> 5) == 0x6 ? 2 : (c >> 4) == 0xE ? 3 : 4);
            nvgFontSize(vg, lado * 0.46f);
            nvgFillColor(vg, this->a(oqb::grisTexto()));
            nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
            nvgBeginPath(vg);
            nvgText(vg, x + lado / 2, y + lado / 2, inicial.c_str(), nullptr);
        }

        float pildora(NVGcontext* vg, float x, float cy, const std::string& texto, const Colores& c)
        {
            nvgFontSize(vg, 15.0f);
            const float w = nvgTextBounds(vg, 0, 0, texto.c_str(), nullptr, nullptr) + 22.0f, h = 26.0f;
            nvgBeginPath(vg);
            nvgRoundedRect(vg, x, cy - h / 2, w, h, h / 2);
            nvgFillColor(vg, this->a(c.fondo));
            nvgFill(vg);
            nvgFillColor(vg, this->a(c.texto));
            nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
            nvgBeginPath(vg);
            nvgText(vg, x + w / 2, cy + 1, texto.c_str(), nullptr);
            return w;
        }

        // Una caja de color con título y texto; devuelve su alto.
        float caja(NVGcontext* vg, float x, float y, float w, const std::string& titulo, const std::string& cuerpo, const Colores& c)
        {
            nvgFontSize(vg, 16.0f);
            nvgTextLineHeight(vg, 1.3f);
            nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_TOP);
            float b[4];
            nvgTextBoxBounds(vg, 0, 0, w - 36.0f, cuerpo.c_str(), nullptr, b);
            const float alto = 54.0f + (b[3] - b[1]);
            nvgBeginPath(vg);
            nvgRoundedRect(vg, x, y, w, alto, 12.0f);
            nvgFillColor(vg, this->a(c.fondo));
            nvgFill(vg);
            nvgFillColor(vg, this->a(c.texto));
            nvgFontSize(vg, 19.0f);
            nvgBeginPath(vg);
            nvgText(vg, x + 18.0f, y + 13.0f, titulo.c_str(), nullptr);
            nvgFontSize(vg, 16.0f);
            nvgBeginPath(vg);
            nvgTextBox(vg, x + 18.0f, y + 40.0f, w - 36.0f, cuerpo.c_str(), nullptr);
            return alto;
        }

        std::string funcionesDe(const Juego& j) const
        {
            if (j.t->funciones.empty()) return t(std::string("d_") + claveDe(j.t->nivel));
            return fmt::format("menus/openpak_juegos/funciones_n"_i18n, j.t->hechas(), j.t->funciones.size());
        }

        std::string cambioTexto(const Juego& j) const
        {
            if (j.cambio == Cambio::Nuevo) return t("c_nuevo");
            const Nivel antes = static_cast<Nivel>(std::clamp(j.antes.nivel, 0, static_cast<int>(Nivel::Pedido)));
            if (antes != j.t->nivel) return fmt::format("menus/openpak_juegos/c_estado"_i18n, t(claveDe(antes)), t(claveDe(j.t->nivel)));
            return fmt::format("menus/openpak_juegos/c_funciones"_i18n, j.antes.hechas, j.t->hechas());
        }
        Colores cambioColor(const Juego& j) const { return j.cambio == Cambio::Empeoro ? rojo() : verde(); }

    public:
        Vista(std::map<u64, std::string> notas, std::set<u64> pendientes) : notas(std::move(notas)), pendientes(std::move(pendientes))
        {
            this->leer(false);
            this->registerAction("", brls::Key::DUP, [this] { this->mover(-1); return true; }, true);
            this->registerAction("", brls::Key::DDOWN, [this] { this->mover(1); return true; }, true);
            this->registerAction("", brls::Key::L, [this] { this->cambiarFiltro((this->filtro + 2) % 3); return true; });
            this->registerAction("menus/trucos/filtro"_i18n, brls::Key::R, [this] { this->cambiarFiltro((this->filtro + 1) % 3); return true; });
            this->registerAction(t("actualizar"), brls::Key::MINUS, [this] {
                if (this->lectura && this->lectura->listo) this->leer(true);
                return true;
            });
        }

        ~Vista() override
        {
            // Lo que se mostró ya se vio: la próxima vez se compara contra esto.
            if (this->armado && !this->lectura->datos.titulos.empty()) {
                std::lock_guard<std::mutex> lock(g_archivos);
                escribir(rutaMarcas(), guardarMarcas(this->lectura->datos.titulos));
                ++g_visitas;
            }
            this->juegos.clear();
            this->lectura.reset();  // corta la descarga y espera al hilo
            NVGcontext* vg = brls::Application::getNVGContext();
            for (const auto& [id, x] : this->iconos)
                if (x.img > 0) nvgDeleteImage(vg, x.img);
        }

        brls::View* getDefaultFocus() override { return this; }
        // Sin el recuadro de foco de borealis alrededor de toda la pantalla.
        void onFocusGained() override { this->focused = true; }
        void onFocusLost() override { this->focused = false; }
        bool onTouchDrag(float dx, float dy, bool fin) override
        {
            this->desliz.arrastrar(dy, fin);
            return true;
        }
        void layout(NVGcontext*, brls::Style*, brls::FontStash*) override {}

        void draw(NVGcontext* vg, int x, int y, unsigned width, unsigned height, brls::Style*, brls::FrameContext* ctx) override
        {
            this->touchZones.clear();
            ++this->cuadro;
            this->soltarTexturas(vg);
            this->remotos.pedir(std::move(this->faltan));  // los del cuadro anterior
            this->faltan.clear();
            const NVGcolor texto = this->a(ctx->theme->textColor), tenue = this->a(ctx->theme->descriptionColor);
            nvgFontFaceId(vg, ctx->fontStash->regular);

            const bool listo = this->lectura && this->lectura->listo;
            if (listo && !this->armado) this->armar();
            if (!listo || this->juegos.empty()) {
                nvgFontSize(vg, 22.0f);
                nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
                nvgFillColor(vg, tenue);
                nvgBeginPath(vg);
                nvgText(vg, x + width / 2.0f, y + height / 2.0f, t(listo ? "sin_datos" : "cargando").c_str(), nullptr);
                return;
            }

            const auto vis = this->visibles();
            const float izq = x + 30.0f, anchoIzq = width * 0.54f, der = izq + anchoIzq + 30.0f, anchoDer = x + width - 30.0f - der;

            // Filtros, con cuántos hay en cada uno.
            {
                const char* claves[] = {"f_mios", "f_todos", "f_cambios"};
                float cx = izq;
                for (int f = 0; f < 3; ++f) {
                    const int n = std::count_if(this->juegos.begin(), this->juegos.end(), [this, f](const Juego& j) { return this->enFiltro(j, f); });
                    const Colores c = f == this->filtro ? Colores{ctx->theme->textColor, ctx->theme->backgroundColorRGB} : Colores{oqb::velo(18), ctx->theme->descriptionColor};
                    const float w = this->pildora(vg, cx, y + 34.0f, fmt::format("{} · {}", t(claves[f]), n), c);
                    this->touchZone(cx, y + 14.0f, w, 40.0f, [this, f] { this->cambiarFiltro(f); });
                    cx += w + 10.0f;
                }
                // De cuándo es la información.
                const Datos& d = this->lectura->datos;
                const std::time_t cuando = d.fecha;
                std::tm local{};
                localtime_r(&cuando, &local);
                char fecha[16];
                std::strftime(fecha, sizeof(fecha), "%d/%m/%Y", &local);
                nvgFontSize(vg, 14.0f);
                nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_TOP);
                nvgFillColor(vg, d.fallo ? this->a(oqb::doradoTexto()) : tenue);
                nvgBeginPath(vg);
                nvgText(vg, izq, y + 58.0f, cortar(vg, i18n::getStr(d.fallo ? "menus/openpak_juegos/fuente_vieja" : "menus/openpak_juegos/fuente", std::string(fecha)), anchoIzq).c_str(), nullptr);
            }

            // La lista.
            const float listaY = y + 84.0f, fila = 72.0f, fondoLista = y + height, alto = fondoLista - 12.0f - listaY;
            this->desliz.paso(vis.size() * fila - alto, this->elegido * fila, (this->elegido + 1) * fila, alto);
            if (!this->desliz.libre() && !vis.empty()) {
                const int pri = std::max(0, (int)std::ceil(this->desliz.limitada() / fila - 0.01f));
                const int ult = std::min((int)vis.size() - 1, (int)std::floor((this->desliz.limitada() + alto) / fila + 0.01f) - 1);
                this->elegido = std::clamp(this->elegido, pri, std::max(pri, ult));
            }
            if (vis.empty()) {
                nvgFontSize(vg, 18.0f);
                nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_TOP);
                nvgFillColor(vg, tenue);
                nvgBeginPath(vg);
                nvgText(vg, izq + 10.0f, listaY + 12.0f, t(this->filtro == 2 ? "sin_cambios" : "sin_instalados").c_str(), nullptr);
                return;
            }
            nvgSave(vg);
            nvgScissor(vg, izq - 4.0f, listaY, anchoIzq + 8.0f, fondoLista - listaY);
            for (int idx = std::max(0, (int)std::floor(this->desliz.pos / fila)); idx < (int)vis.size(); ++idx) {
                const Juego& j = this->juegos[vis[idx]];
                const float fy = listaY + idx * fila - this->desliz.pos;
                if (fy >= fondoLista) break;
                Desliz::zona(this, izq, fy, anchoIzq, fila, listaY, fondoLista, [this, idx] { this->elegido = idx; });
                if (idx == this->elegido) {
                    nvgBeginPath(vg);
                    nvgRoundedRect(vg, izq, fy + 2, anchoIzq, fila - 4, 10.0f);
                    nvgFillColor(vg, this->a(ctx->theme->highlightBackgroundColor));
                    nvgFill(vg);
                    nvgStrokeColor(vg, this->a(ctx->theme->highlightColor1));
                    nvgStrokeWidth(vg, 2.0f);
                    nvgStroke(vg);
                }
                const float lado = 50.0f, ix = izq + 12.0f;
                this->dibujarIcono(vg, j, ix, fy + (fila - lado) / 2, lado, 9.0f);

                const std::string pill = t(claveDe(j.t->nivel));
                nvgFontSize(vg, 15.0f);
                const float wp = nvgTextBounds(vg, 0, 0, pill.c_str(), nullptr, nullptr) + 22.0f;
                this->pildora(vg, izq + anchoIzq - 14.0f - wp, fy + fila / 2, pill, coloresDe(j.t->nivel));

                // Debajo del nombre, lo más útil: qué hacer, qué cambió, nuestra nota o cuánto anda.
                std::string sub = this->funcionesDe(j);
                NVGcolor colorSub = ctx->theme->descriptionColor;
                if (j.reaplicar) { sub = t("falta_reaplicar"); colorSub = oqb::doradoTexto(); }
                else if (j.cambio != Cambio::Ninguno) { sub = this->cambioTexto(j); colorSub = this->cambioColor(j).texto; }
                else if (!j.nota.empty()) { sub = j.nota; colorSub = oqb::doradoTexto(); }
                const float tx = ix + lado + 14.0f, tw = izq + anchoIzq - 28.0f - wp - tx;
                nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_TOP);
                nvgFontSize(vg, 19.0f);
                nvgFillColor(vg, texto);
                nvgBeginPath(vg);
                nvgText(vg, tx, fy + 13.0f, cortar(vg, j.t->nombre, tw).c_str(), nullptr);
                nvgFontSize(vg, 15.0f);
                nvgFillColor(vg, this->a(colorSub));
                nvgBeginPath(vg);
                nvgText(vg, tx, fy + 40.0f, cortar(vg, sub, tw).c_str(), nullptr);
            }
            nvgRestore(vg);

            // El detalle del elegido.
            nvgBeginPath(vg);
            nvgRect(vg, der - 15.0f, y + 18.0f, 1.0f, height - 36.0f);
            nvgFillColor(vg, this->a(ctx->theme->sidebarSeparatorColor));
            nvgFill(vg);
            const Juego& j = this->juegos[vis[std::clamp(this->elegido, 0, (int)vis.size() - 1)]];
            float dy = y + 18.0f;
            this->dibujarIcono(vg, j, der, dy, 64.0f, 12.0f);
            nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_TOP);
            nvgFontSize(vg, 21.0f);
            nvgFillColor(vg, texto);
            nvgBeginPath(vg);
            nvgText(vg, der + 80.0f, dy + 8.0f, cortar(vg, j.t->nombre, anchoDer - 80.0f).c_str(), nullptr);
            nvgFontSize(vg, 15.0f);
            nvgFillColor(vg, tenue);
            nvgBeginPath(vg);
            nvgText(vg, der + 80.0f, dy + 38.0f, t(j.instalado ? "instalado" : "no_instalado").c_str(), nullptr);
            dy += 80.0f;

            dy += this->caja(vg, der, dy, anchoDer, t(claveDe(j.t->nivel)), t(std::string("d_") + claveDe(j.t->nivel)), coloresDe(j.t->nivel)) + 10.0f;
            if (j.reaplicar) dy += this->caja(vg, der, dy, anchoDer, t("falta_reaplicar"), t("falta_reaplicar_sub"), dorado()) + 10.0f;
            if (!j.nota.empty()) dy += this->caja(vg, der, dy, anchoDer, t("nota"), j.nota, dorado()) + 10.0f;
            if (j.cambio != Cambio::Ninguno) dy += this->caja(vg, der, dy, anchoDer, t(j.cambio == Cambio::Empeoro ? "empeoro" : j.cambio == Cambio::Nuevo ? "nuevo" : "mejoro"), this->cambioTexto(j), this->cambioColor(j)) + 10.0f;

            // Función por función, con los nombres de OpenPak. En dos columnas si no caben.
            const auto& fs = j.t->funciones;
            const float altoF = 26.0f;
            if (!fs.empty() && dy + 30.0f + altoF < y + height) {
                nvgFontSize(vg, 15.0f);
                nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_TOP);
                nvgFillColor(vg, tenue);
                nvgBeginPath(vg);
                nvgText(vg, der, dy + 4.0f, this->funcionesDe(j).c_str(), nullptr);
                dy += 30.0f;
                const int filas = std::max(1, (int)((y + height - 10.0f - dy) / altoF));
                const int cols = (int)fs.size() > filas ? 2 : 1, caben = filas * cols;
                const float cw = anchoDer / cols;
                for (int k = 0; k < (int)fs.size() && k < caben; ++k) {
                    const float fx = der + (k / filas) * cw, cy = dy + (k % filas) * altoF + altoF / 2;
                    nvgFontSize(vg, 15.0f);
                    nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
                    if (k == caben - 1 && (int)fs.size() > caben) {
                        nvgFillColor(vg, tenue);
                        nvgBeginPath(vg);
                        nvgText(vg, fx, cy, fmt::format("menus/trucos/y_mas"_i18n, fs.size() - k).c_str(), nullptr);
                        break;
                    }
                    // Un visto si anda, una raya si todavía no.
                    nvgBeginPath(vg);
                    if (fs[k].second) {
                        nvgMoveTo(vg, fx + 2, cy);
                        nvgLineTo(vg, fx + 6, cy + 5);
                        nvgLineTo(vg, fx + 14, cy - 5);
                    }
                    else {
                        nvgMoveTo(vg, fx + 3, cy);
                        nvgLineTo(vg, fx + 13, cy);
                    }
                    nvgStrokeColor(vg, this->a(fs[k].second ? oqb::verdeTexto() : oqb::grisTexto()));
                    nvgStrokeWidth(vg, 2.5f);
                    nvgStroke(vg);
                    nvgFillColor(vg, fs[k].second ? texto : tenue);
                    nvgBeginPath(vg);
                    nvgText(vg, fx + 24.0f, cy, cortar(vg, fs[k].first, cw - 34.0f).c_str(), nullptr);
                }
            }
            nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_TOP);
        }
    };

    /* Nuestras notas por juego: "openpak": {"notas": {"<id>": {"es": "...", "en": "..."}}}
       en nx-links.json, para ponerlas y quitarlas sin sacar versión. */
    std::map<u64, std::string> leerNotas(const nlohmann::ordered_json& nxlinks)
    {
        std::map<u64, std::string> out;
        if (nxlinks.is_object() && nxlinks.contains("openpak") && nxlinks["openpak"].is_object() && nxlinks["openpak"].contains("notas") && nxlinks["openpak"]["notas"].is_object()) {
            const std::string idioma = t("idioma");
            for (const auto& [id, n] : nxlinks["openpak"]["notas"].items()) {
                if (!n.is_object()) continue;
                const std::string clave = n.contains(idioma) ? idioma : "en";
                if (n.contains(clave) && n[clave].is_string()) out[std::strtoull(id.c_str(), nullptr, 16)] = n[clave].get<std::string>();
            }
        }
        return out;
    }

}  // namespace

void openpakJuegos::abrir(const nlohmann::ordered_json& nxlinks, const std::vector<unsigned long long>& pendientes)
{
    brls::AppletFrame* frame = new brls::AppletFrame(true, true);
    frame->setTitle(t("titulo"));
    frame->setContentView(new Vista(leerNotas(nxlinks), std::set<u64>(pendientes.begin(), pendientes.end())));
    brls::Application::pushView(frame);
}
