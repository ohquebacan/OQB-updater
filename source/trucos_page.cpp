#include "trucos_page.hpp"
#include "trucos_archivo.hpp"
#include "actividad.hpp"
#include "cascada.hpp"
#include "pantalla_avance.hpp"
#include "desliz.hpp"

#include <borealis.hpp>
#include <switch.h>

#include <algorithm>
#include <atomic>
#include <dirent.h>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <cctype>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include "constants.hpp"
#include "download.hpp"
#include "build_id.hpp"
#include "texto_marcado.hpp"
#include "ventana_aviso.hpp"
#include "download_cheats_page.hpp"
#include "extract.hpp"
#include "oqb_theme.hpp"
#include "trucos_descarga.hpp"
#include "trucos_elegir.hpp"
#include "utils.hpp"

namespace i18n = brls::i18n;
using namespace i18n::literals;
using namespace marcado;

namespace {

    enum Estado { CON_TRUCOS = 0, OTRA_VERSION, VERSION_DESCONOCIDA, SIN_TRUCOS };

    struct Version {
        u32 numero = 0;
        std::string bid;
        bool conTrucos = false;
        int trucos = 0;       // cuantos se pueden encender
        std::string visible;  // "1.1.0" si la cabecera del archivo de trucos lo dice
    };

    struct Juego {
        u64 tid = 0;
        bool conControl = false;      // el sistema dio sus datos: esta instalado (no se guarda en la cache)
        std::string nombre, visible;  // visible: la version que muestra el menu HOME
        u32 version = 0;
        std::string bid;              // build de la version instalada: la del propio juego o, si no se pudo leer, la de la base
        bool leido = false;           // bid salio del juego
        int sueltos = 0;              // archivos de trucos de builds que la base no ubica en ninguna version
        int prueba = -1;              // trucos de otra version puestos a prueba: su numero (-1: no)
        bool confirmado = false;      // el usuario dijo que los de prueba le funcionan
        int trucos = 0;               // trucos en el archivo de esa build
        std::string copiaDe;          // build de otra version con el mismo codigo: trucos copiados sin adaptar
        std::vector<Version> versiones;  // de la base, de la mas nueva a la mas vieja
        u32 ultima = 0;
        bool hayUltima = false;
        std::vector<uint8_t> icono;
        bool iconoPedido = false;  // desde la cache: se pide a ns la primera vez que se ve
        Estado estado = SIN_TRUCOS;
    };

    // Lo que no es UTF-8 valido se cambia por '?': nombres de juegos (sobre todo
    // de conversiones caseras) traen a veces bytes sueltos.
    std::string utf8Valido(const std::string& s)
    {
        std::string out;
        out.reserve(s.size());
        for (size_t i = 0; i < s.size();) {
            const unsigned char c = s[i];
            size_t n = c < 0x80 ? 1 : (c >> 5) == 0x6 ? 2 : (c >> 4) == 0xE ? 3 : (c >> 3) == 0x1E ? 4 : 0;
            bool ok = n > 0 && i + n <= s.size();
            for (size_t k = 1; ok && k < n; ++k) ok = (static_cast<unsigned char>(s[i + k]) & 0xC0) == 0x80;
            if (ok) {
                out.append(s, i, n);
                i += n;
            }
            else {
                out += '?';
                ++i;
            }
        }
        return out;
    }

    std::string sinEspacios(std::string s)
    {
        while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.pop_back();
        while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) s.erase(s.begin());
        return s;
    }

    /* Que base hay en la SD: su version y el tamano del zip. Con la version sola
       no alcanza: la 2026-09-08 vacia y la buena se llaman igual. */
    std::string marcaBase()
    {
        std::error_code ec;
        const auto tam = std::filesystem::file_size(CHEATS_FILENAME, ec);
        return sinEspacios(util::readFile(CHEATS_VERSION)) + "|" + std::to_string(ec ? 0 : tam);
    }

    // La version instalada de un juego (la de cheats_util::GetVersion pierde memoria en cada llamada).
    u32 versionDe(u64 tid)
    {
        std::vector<NsApplicationContentMetaStatus> estados(100);
        s32 n = 0;
        u32 v = 0;
        if (R_SUCCEEDED(nsListApplicationContentMetaStatus(tid, 0, estados.data(), estados.size(), &n)))
            for (s32 i = 0; i < n; ++i) v = std::max(v, estados[i].version);
        return v;
    }

    // En la SD un rename no pisa un archivo que ya existe: se borra antes.
    void reemplazar(const std::string& tmp, const std::string& destino)
    {
        std::error_code ec;
        std::filesystem::remove(destino, ec);
        std::filesystem::rename(tmp, destino, ec);
    }

    // Hay una base de trucos en la SD y trae trucos (la 2026-09-08 vacia no cuenta).
    bool baseLista()
    {
        if (sinEspacios(util::readFile(CHEATS_VERSION)).empty()) return false;
        std::error_code ec;
        return !std::filesystem::exists(CHEATS_FILENAME, ec) || util::baseTrucosValida(CHEATS_FILENAME);
    }

    const std::string CACHE = std::string(CONFIG_PATH) + "trucos_versiones.json";
    const std::string MARCA = std::string(CONFIG_PATH) + "trucos_versiones.ver";

    /* versions.json de la base: de la SD si es de la base publicada, si no se
       baja (una vez) y se guarda. Sin conexion vale lo guardado aunque sea viejo. */
    std::string versionesDeLaBase()
    {
        const std::string publicada = sinEspacios(util::getCheatsVersion());
        std::error_code ec;
        const bool hayCache = std::filesystem::exists(CACHE, ec);
        auto leer = []() {
            std::ifstream f(CACHE, std::ios::binary);
            return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        };
        if (hayCache && (publicada.empty() || publicada == sinEspacios(util::readFile(MARCA))))
            return leer();
        std::string texto;
        if (download::textoCorto(LOOKUP_TABLE_URL, texto, 40, 16u << 20) == 200 && texto.size() > 1000 && texto[0] == '{') {
            const std::string tmp = CACHE + ".tmp";
            {
                std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
                f << texto;
            }
            reemplazar(tmp, CACHE);
            std::ofstream(MARCA, std::ios::trunc) << publicada;
            return texto;
        }
        return hayCache ? leer() : std::string();
    }

    /* El objeto de un juego dentro de versions.json, sin armar el json entero
       (son 3,6 MB: armarlo completo pesa decenas de MB en memoria). */
    nlohmann::json objetoDe(const std::string& todo, const std::string& tid)
    {
        const auto clave = todo.find("\"" + tid + "\"");
        if (clave == std::string::npos) return {};
        const auto abre = todo.find('{', clave);
        if (abre == std::string::npos) return {};
        const auto cierra = todo.find('}', abre);
        if (cierra == std::string::npos) return {};
        return nlohmann::json::parse(todo.begin() + abre, todo.begin() + cierra + 1, nullptr, false);
    }

    int contarTrucos(const std::string& ruta)
    {
        return trucosArchivo::elegibles(trucosArchivo::completo(ruta)).size();
    }

    // Las lineas de codigo de un archivo de trucos (sin nombres), normalizadas.
    std::set<std::string> lineasDeCodigo(const std::string& ruta)
    {
        std::set<std::string> out;
        std::istringstream f(trucosArchivo::completo(ruta));
        std::string linea;
        while (std::getline(f, linea)) {
            std::string n;
            bool espacio = false;
            for (const char c : linea) {
                if (std::isspace(static_cast<unsigned char>(c))) {
                    espacio = !n.empty();
                    continue;
                }
                if (!std::isxdigit(static_cast<unsigned char>(c))) {
                    n.clear();
                    break;
                }
                if (espacio) n += ' ';
                espacio = false;
                n += static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
            }
            if (n.size() >= 8) out.insert(n);
        }
        return out;
    }

    /* Trucos de una version que son, casi linea por linea, los de otra build del
       mismo juego: alguien los subio con el Build ID equivocado (paso con Mario
       Wonder 1.2.1, que trae los de la 1.0.0). Si la actualizacion no movio esa
       parte del juego funcionan; si la movio, no hacen nada o cierran el juego. */
    std::string buildCopiada(const std::string& carpeta, const std::string& bid, const std::set<std::string>& conTrucos)
    {
        if (conTrucos.size() < 2) return "";
        const auto propias = lineasDeCodigo(carpeta + bid + ".txt");
        if (propias.size() < 3) return "";
        for (const auto& otra : conTrucos) {
            if (otra == bid || otra == "0000000000000000") continue;  // la base trae algun archivo con build en ceros
            const auto ajenas = lineasDeCodigo(carpeta + otra + ".txt");
            size_t iguales = 0;
            for (const auto& l : propias) iguales += ajenas.count(l);
            if (iguales * 10 >= propias.size() * 9) return otra;
        }
        return "";
    }

    const std::string CACHE_JUEGOS = std::string(CONFIG_PATH) + "trucos_juegos.json";

    // Lo que ya se reviso, para no repetirlo cada vez que se entra (sin iconos).
    // base: con que base se reviso; ocultos: los juegos que esa base no conoce.
    void guardarCache(const std::string& firma, const std::string& base, const std::vector<Juego>& juegos, const std::set<u64>& ocultos)
    {
        nlohmann::json j = nlohmann::json::object();
        j["firma"] = firma;
        j["base"] = base;
        j["ocultos"] = ocultos;
        auto& lista = j["juegos"] = nlohmann::json::array();
        for (const auto& g : juegos) {
            nlohmann::json v = nlohmann::json::array();
            for (const auto& ver : g.versiones) v.push_back({ver.numero, ver.bid, ver.conTrucos, ver.visible, ver.trucos});
            lista.push_back({{"tid", g.tid}, {"nombre", g.nombre}, {"visible", g.visible}, {"version", g.version}, {"bid", g.bid}, {"trucos", g.trucos}, {"copiaDe", g.copiaDe},
                             {"leido", g.leido}, {"sueltos", g.sueltos}, {"prueba", g.prueba}, {"confirmado", g.confirmado},
                             {"ultima", g.ultima}, {"hayUltima", g.hayUltima}, {"estado", (int)g.estado}, {"versiones", v}});
        }
        const std::string tmp = CACHE_JUEGOS + ".tmp";
        {
            std::ofstream f(tmp, std::ios::trunc);
            // replace: un nombre con bytes que no son UTF-8 valido lanzaba una excepcion aca.
            f << j.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
        }
        reemplazar(tmp, CACHE_JUEGOS);
    }

    /* Entera si la firma coincide. Con `ocultos`, basta con que sea de la misma base:
       sirve para reutilizar los juegos que no cambiaron. */
    bool leerCache(const std::string& firma, std::vector<Juego>& juegos, std::set<u64>* ocultos = nullptr)
    {
        std::ifstream f(CACHE_JUEGOS);
        if (!f) return false;
        const nlohmann::json j = nlohmann::json::parse(f, nullptr, false);
        if (!j.is_object() || !j.contains(ocultos ? "base" : "firma") || j[ocultos ? "base" : "firma"] != firma || !j.contains("juegos") || !j["juegos"].is_array()) return false;
        if (ocultos && j.contains("ocultos") && j["ocultos"].is_array())
            for (const auto& t : j["ocultos"])
                if (t.is_number()) ocultos->insert(t.get<u64>());
        for (const auto& g : j["juegos"]) {
            Juego x;
            x.tid = g.value("tid", (u64)0);
            x.nombre = g.value("nombre", "");
            x.visible = g.value("visible", "");
            x.version = g.value("version", (u32)0);
            x.bid = g.value("bid", "");
            x.trucos = g.value("trucos", 0);
            x.copiaDe = g.value("copiaDe", "");
            x.leido = g.value("leido", false);
            x.sueltos = g.value("sueltos", 0);
            x.prueba = g.value("prueba", -1);
            x.confirmado = g.value("confirmado", false);
            x.ultima = g.value("ultima", (u32)0);
            x.hayUltima = g.value("hayUltima", false);
            x.estado = static_cast<Estado>(g.value("estado", (int)SIN_TRUCOS));
            if (g.contains("versiones") && g["versiones"].is_array())
                for (const auto& v : g["versiones"])
                    if (v.is_array() && v.size() >= 3)
                        x.versiones.push_back({v[0].get<u32>(), v[1].get<std::string>(), v[2].get<bool>(), v.size() > 4 && v[4].is_number() ? v[4].get<int>() : 0,
                                               v.size() > 3 && v[3].is_string() ? v[3].get<std::string>() : ""});
            juegos.push_back(std::move(x));
        }
        return true;
    }

    /* La version visible ("1.1.0") que dice la cabecera de un archivo de trucos,
       como "[Pokemon Brilliant Diamond (US) v1.1.0(v65536) TID=... BID=...]".
       Solo se cree si esa linea nombra esta misma build: los trucos copiados de
       otra version traen la cabecera de aquella. La mayoria no trae cabecera. */
    std::string versionDeCabecera(const std::string& ruta, const std::string& bid)
    {
        std::ifstream f(ruta);
        std::string linea;
        for (int n = 0; n < 4 && std::getline(f, linea); ++n) {
            if (util::upperCase(linea).find(bid) == std::string::npos) continue;
            for (size_t i = 0; i + 3 < linea.size(); ++i) {
                if ((linea[i] != 'v' && linea[i] != 'V') || (i > 0 && std::isalnum(static_cast<unsigned char>(linea[i - 1])))) continue;
                size_t k = i + 1, puntos = 0;
                while (k < linea.size() && (std::isdigit(static_cast<unsigned char>(linea[k])) || (linea[k] == '.' && k + 1 < linea.size() && std::isdigit(static_cast<unsigned char>(linea[k + 1]))))) {
                    if (linea[k] == '.') ++puntos;
                    ++k;
                }
                if (puntos >= 1 && std::isdigit(static_cast<unsigned char>(linea[i + 1]))) return linea.substr(i + 1, k - i - 1);
            }
            return "";
        }
        return "";
    }

    // Los archivos de trucos de un juego (opendir: lo mismo que usa la limpieza del pack).
    std::set<std::string> buildsConTrucos(const std::string& carpeta)
    {
        std::set<std::string> out;
        DIR* dir = opendir(carpeta.c_str());
        if (!dir) return out;
        while (dirent* e = readdir(dir)) {
            std::string n = e->d_name;
            const auto punto = n.rfind('.');
            if (punto == std::string::npos) continue;
            const std::string ext = util::lowerCase(n.substr(punto));
            n = util::upperCase(n.substr(0, punto));
            if (ext == ".txt" && n.size() == 16 && extract::isBID(n)) out.insert(n);
        }
        closedir(dir);
        return out;
    }

    /* Los trucos de otra version que el usuario puso a prueba en la suya: por Title ID,
       en que build se pusieron, de que version son y que archivo quedo (si ya es otro,
       la base trajo los de verdad y la prueba termino). */
    const std::string PRUEBAS = std::string(CONFIG_PATH) + "trucos-prueba.json";

    nlohmann::json leerPruebas()
    {
        std::ifstream f(PRUEBAS);
        const nlohmann::json j = f ? nlohmann::json::parse(f, nullptr, false) : nlohmann::json();
        return j.is_object() ? j : nlohmann::json::object();
    }

    bool guardarPruebas(const nlohmann::json& j)
    {
        const std::string tmp = PRUEBAS + ".tmp";
        {
            std::ofstream f(tmp, std::ios::trunc);
            f << j.dump();
            f.close();
            if (!f) return false;
        }
        reemplazar(tmp, PRUEBAS);
        return true;
    }

    std::string huellaDe(const std::string& texto) { return std::to_string(texto.size()) + " " + std::to_string(std::hash<std::string>{}(texto)); }

    // Que trucos hay para la build instalada, con lo que hay ahora en la SD.
    void evaluar(Juego& j)
    {
        const std::string tid = util::formatApplicationId(j.tid), carpeta = util::getContentsPath() + tid + "/cheats/";
        const std::set<std::string> conTrucos = buildsConTrucos(carpeta);
        j.trucos = 0;
        j.copiaDe.clear();
        j.prueba = -1;
        j.confirmado = false;
        std::set<std::string> ubicados;
        for (auto& v : j.versiones) {
            v.conTrucos = conTrucos.count(v.bid) > 0;
            if (v.conTrucos) ubicados.insert(v.bid);
        }
        if (!j.bid.empty()) ubicados.insert(j.bid);
        j.sueltos = std::count_if(conTrucos.begin(), conTrucos.end(), [&ubicados](const std::string& b) { return !ubicados.count(b); });

        if (!j.bid.empty() && conTrucos.count(j.bid)) {
            const std::string ruta = carpeta + j.bid + ".txt";
            j.estado = CON_TRUCOS;
            // Los que ya estaban en la SD: que Atmosphère los pueda cargar.
            trucosArchivo::ajustar(ruta, trucosArchivo::encendidos(carpeta));
            j.trucos = contarTrucos(ruta);
            const nlohmann::json pruebas = leerPruebas();
            if (pruebas.contains(tid) && pruebas[tid].is_object() && pruebas[tid].value("bid", "") == j.bid &&
                pruebas[tid].value("huella", "") == huellaDe(trucosArchivo::completo(ruta))) {
                j.prueba = pruebas[tid].value("de", 0);
                j.confirmado = pruebas[tid].value("confirmado", false);
            }
            else j.copiaDe = buildCopiada(carpeta, j.bid, conTrucos);
        }
        else if (conTrucos.empty())
            j.estado = SIN_TRUCOS;
        else
            j.estado = j.bid.empty() ? VERSION_DESCONOCIDA : OTRA_VERSION;
    }

    // Una actualizacion mas nueva que la instalada que si tiene trucos (la mas nueva), o nullptr.
    const Version* conviene(const Juego& j)
    {
        if (j.estado != OTRA_VERSION) return nullptr;
        for (const auto& v : j.versiones)
            if (v.conTrucos && v.trucos > 0 && v.numero > j.version) return &v;
        return nullptr;
    }

    // La version mas cercana, de las anteriores, con trucos para probar en la instalada.
    const Version* paraProbar(const Juego& j)
    {
        if (j.estado != OTRA_VERSION || conviene(j)) return nullptr;
        for (const auto& v : j.versiones)
            if (v.conTrucos && v.trucos > 0 && v.numero < j.version) return &v;
        return nullptr;
    }

    enum class Modo {
        Normal,   // lo guardado, si nada cambio
        Cambios,  // solo lo que cambio
        Todo,     // de nuevo, entero
    };

    // Lee los juegos instalados en un hilo. Solo llena datos.
    class Lectura
    {
    public:
        std::atomic<bool> listo{false}, cancelar{false};
        std::atomic<bool> cambio{false};  // la cache sirvio pero algun juego cambio de version
        std::atomic<int> hechos{0}, total{0};
        std::vector<Juego> juegos;  // se puede leer cuando listo == true
        bool baseBajada = false;

        // El ultimo juego leido, para la cascada (false si es el mismo de antes).
        bool siguienteNombre(std::string& out)
        {
            std::lock_guard<std::mutex> l(this->candado);
            if (!this->hayNombre) return false;
            this->hayNombre = false;
            out = this->nombre;
            return true;
        }

        void empezar(Modo modo)
        {
            /* Una excepcion que escapa de un hilo cierra la app de golpe, y si el
               hilo de la interfaz esta leyendo el control en ese momento,
               Atmosphere muestra un panic (paso con la cache, 8-nov-2026). Aqui
               nada se escapa: si algo falla, se muestra lo que se alcanzo a leer. */
            this->hilo = std::thread([this, modo] {
                try {
                    this->correr(modo);
                }
                catch (...) {
                    this->listo = true;
                }
            });
        }

        ~Lectura()
        {
            this->cancelar = true;
            if (this->hilo.joinable()) this->hilo.join();
        }

    private:
        std::thread hilo;
        std::mutex candado;
        std::string nombre;
        bool hayNombre = false;

        /* Nombre, icono y version de cada juego: lo lento (una consulta por
           juego). Avanza el contador. */
        std::vector<Juego> leerJuegos(const std::vector<u64>& ids)
        {
            std::vector<Juego> out;
            this->hechos = 0;
            this->total = ids.size();
            for (size_t i = 0; i < ids.size() && !this->cancelar; ++i) {
                trucos::JuegoInstalado leido = trucos::leerJuego(ids[i]);
                Juego j;
                j.tid = leido.tid;
                j.conControl = leido.conControl;
                j.nombre = std::move(leido.nombre);
                j.visible = std::move(leido.visible);
                j.version = leido.version;
                j.icono = std::move(leido.icono);
                {
                    std::lock_guard<std::mutex> l(this->candado);
                    this->nombre = j.nombre;
                    this->hayNombre = true;
                }
                out.push_back(std::move(j));
                this->hechos = i + 1;
            }
            return out;
        }

        void correr(Modo modo)
        {
            std::vector<Juego> out;
            util::trazaTrucos("lectura: empieza");
            util::revisarBaseTrucos();
            const std::string baseSd = sinEspacios(util::readFile(CHEATS_VERSION));
            this->baseBajada = !baseSd.empty();

            constexpr s32 MAXIMO = 64000;
            std::vector<NsApplicationRecord> registros(MAXIMO);
            s32 cuantos = 0;
            if (R_FAILED(nsListApplicationRecord(registros.data(), MAXIMO, 0, &cuantos))) cuantos = 0;
            util::trazaTrucos(fmt::format("lectura: {} juegos", cuantos));
            /* Los de Nintendo empiezan en 0100; lo demas (ports, apps, accesos directos)
               no esta en la base y solo cuenta si alguien le puso trucos. */
            const auto interesa = [](u64 id) { return (id >> 48) == 0x0100 || !buildsConTrucos(util::getContentsPath() + util::formatApplicationId(id) + "/cheats/").empty(); };
            /* Lo de cada juego (nombre, icono, version) se lee una sola vez. Si la
               lista de juegos instalados ya se conoce (guardada en la SD con la
               firma de los registros), no hace falta leer nada para mostrar la
               revision guardada. Si no, se lee aqui, con el contador avanzando, y
               de esa misma lectura salen la lista de instalados y la revision.
               Antes (desde la 4.0) los trucos de OQB y completar hacian su propia
               pasada primero, sin mover el contador. */
            std::vector<Juego> leidos;
            if (!extract::installedTitlesKnown()) {
                util::trazaTrucos("lectura: leer cada juego (una pasada)");
                // Solo lo que no estaba en la lista anterior.
                const std::set<std::string> anteriores = extract::lastInstalledTitles();
                std::vector<std::string> instalados;
                std::vector<u64> nuevos;
                for (s32 i = 0; i < cuantos; ++i) {
                    const std::string tid = util::formatApplicationId(registros[i].application_id);
                    if (anteriores.count(tid)) instalados.push_back(tid);
                    else nuevos.push_back(registros[i].application_id);
                }
                leidos = leerJuegos(nuevos);
                if (this->cancelar) return;
                this->hechos = 0;
                for (const auto& j : leidos)
                    if (j.conControl) instalados.push_back(util::formatApplicationId(j.tid));
                extract::rememberInstalledTitles(instalados);
            }

            /* La firma: la base que hay en la SD y que juegos hay. Con eso se muestra
               la revision guardada al instante; las versiones (una consulta por
               juego, lo lento) se comprueban despues, por detras, y si alguna
               cambio se avisa para volver a revisar. */
            // "n2": nombres ya descomprimidos (libnx#714); la cache vieja tenia "?".
            /* Los trucos propios de OQB: se piden una vez al dia y se ponen en los
               juegos que los tienen (sin pisar lo que el usuario haya editado). */
            util::trazaTrucos("lectura: trucos OQB");
            util::aplicarTrucosOqb(true, false);
            util::trazaTrucos("lectura: firma");
            // "n3": ademas marca los trucos copiados de otra version. "n4": version visible de la cabecera. "n5": sin el nombre como version 0. "n6": cuenta solo los que se pueden encender. "n7": Build ID leido del juego.
            const std::string firmaBase = "n7 base " + marcaBase() + " oqb " + util::versionTrucosOqb();
            std::string firma = firmaBase;
            std::vector<u64> juegosAqui;
            {
                // Ordenados: el sistema los da por ultimo uso y eso no es un cambio de juegos.
                std::vector<u64>& ids = juegosAqui;
                for (s32 i = 0; i < cuantos; ++i)
                    if (interesa(registros[i].application_id)) ids.push_back(registros[i].application_id);
                std::sort(ids.begin(), ids.end());
                for (const u64 id : ids) firma += fmt::format(";{:016X}", id);
            }
            if (modo == Modo::Normal && leerCache(firma, out)) {
                this->juegos = std::move(out);
                this->listo = true;
                for (const auto& g : this->juegos) {
                    if (this->cancelar) return;
                    if (versionDe(g.tid) != g.version) {
                        this->cambio = true;
                        return;
                    }
                }
                return;
            }
            /* Cambio la lista de juegos (o la base): los recien instalados reciben
               sus trucos de la base que ya esta en la SD, sin descargar. */
            util::trazaTrucos("lectura: completar trucos");
            util::completarTrucos();
            util::trazaTrucos("lectura: versiones de la base");
            const std::string base = versionesDeLaBase();
            /* Con la misma base, un juego que sigue en la misma version no cambio: se
               usa lo guardado. Solo se leen los nuevos y los actualizados. */
            std::vector<Juego> guardados;
            std::set<u64> ocultos;
            std::map<u64, Juego> sirven;
            if (modo != Modo::Todo) leerCache(firmaBase, guardados, &ocultos);
            out.clear();
            for (auto& g : guardados)
                if (versionDe(g.tid) == g.version) sirven.emplace(g.tid, std::move(g));
            // Los que completar acaba de buscar pueden tener trucos nuevos: esos se miran.
            std::erase_if(ocultos, [](u64 id) { return !buildsConTrucos(util::getContentsPath() + util::formatApplicationId(id) + "/cheats/").empty(); });
            {
                std::set<u64> yaLeidos;
                std::vector<u64> porLeer;
                for (const auto& j : leidos) yaLeidos.insert(j.tid);
                for (const u64 id : juegosAqui) {
                    if (yaLeidos.count(id) || ocultos.count(id)) continue;
                    if (const auto it = sirven.find(id); it != sirven.end()) out.push_back(std::move(it->second));
                    else porLeer.push_back(id);
                }
                util::trazaTrucos(fmt::format("lectura: leer {} juegos, {} guardados", porLeer.size(), out.size()));
                for (auto& j : leerJuegos(porLeer)) leidos.push_back(std::move(j));
            }
            LectorBuildId lector;
            for (auto& j : leidos) {
                if (this->cancelar) break;
                const std::string tid = util::formatApplicationId(j.tid);
                // Builds con trucos: los archivos de la base en la SD.
                const std::string carpeta = util::getContentsPath() + tid + "/cheats/";
                const std::set<std::string> conTrucos = buildsConTrucos(carpeta);

                // Lo que no es un juego de Nintendo ni tiene trucos no se lista (ver abajo): sin buscarlo.
                if (conTrucos.empty() && tid.rfind("0100", 0) != 0) continue;

                const nlohmann::json obj = base.empty() ? nlohmann::json() : objetoDe(base, tid);
                if (obj.is_object()) {
                    for (const auto& [k, v] : obj.items()) {
                        if (k == "latest") {
                            if (v.is_number_unsigned()) {
                                j.ultima = v.get<u32>();
                                j.hayUltima = true;
                            }
                            continue;
                        }
                        // Las versiones son las claves numericas; "title" es el nombre del juego y pasaba por la version 0.
                        if (!v.is_string() || k.empty() || k.find_first_not_of("0123456789") != std::string::npos) continue;
                        Version ver;
                        ver.numero = static_cast<u32>(std::strtoul(k.c_str(), nullptr, 10));
                        ver.bid = util::upperCase(v.get<std::string>());
                        ver.conTrucos = conTrucos.count(ver.bid) > 0;
                        if (ver.conTrucos) {
                            ver.visible = versionDeCabecera(carpeta + ver.bid + ".txt", ver.bid);
                            ver.trucos = contarTrucos(carpeta + ver.bid + ".txt");
                        }
                        if (ver.numero == j.version) j.bid = ver.bid;
                        j.versiones.push_back(ver);
                    }
                    std::sort(j.versiones.begin(), j.versiones.end(), [](const Version& a, const Version& b) { return a.numero > b.numero; });
                }

                /* Los ports, las apps y los accesos directos no estan en la base: no se
                   listan, salvo que alguien les haya puesto trucos a mano. Sin la lista
                   de versiones (sin internet la primera vez) decide el Title ID. */
                if (conTrucos.empty() && !base.empty() && !obj.is_object()) {
                    ocultos.insert(j.tid);
                    continue;
                }

                // El del propio juego manda: la base puede no conocer esta version, o tenerla mal.
                const std::string real = lector.leer(j.tid);
                util::trazaTrucos(fmt::format("build {} v{}: {}, base {}", tid, j.version / 0x10000, real.empty() ? "no leido (" + lector.error() + ")" : real, j.bid.empty() ? "-" : j.bid));
                if (!real.empty()) {
                    j.bid = real;
                    j.leido = true;
                }
                evaluar(j);

                out.push_back(std::move(j));
            }
            std::sort(out.begin(), out.end(), [](const Juego& a, const Juego& b) {
                const int pa = a.estado == CON_TRUCOS ? 0 : (a.estado == SIN_TRUCOS ? 2 : 1);
                const int pb = b.estado == CON_TRUCOS ? 0 : (b.estado == SIN_TRUCOS ? 2 : 1);
                return pa != pb ? pa < pb : a.nombre < b.nombre;
            });
            if (!this->cancelar) guardarCache(firma, firmaBase, out, ocultos);
            this->juegos = std::move(out);
            this->listo = true;
        }
    };

    /* El numero de actualizacion es lo unico que la base sabe de todas las
       versiones, asi que va siempre, en la instalada tambien: con "v1.3.0" en
       una y "Actualizacion 8" en otra no habia forma de compararlas. */
    std::string numeroVersion(u32 numero)
    {
        if (numero == 0) return "menus/trucos/juego_base"_i18n;
        return fmt::format("menus/trucos/actualizacion"_i18n, numero / 0x10000);
    }

    // La version del menu HOME: la de la instalada, o la de la cabecera de sus trucos.
    std::string visibleDe(const Juego& j, u32 numero)
    {
        std::string vis = numero == j.version ? j.visible : "";
        if (vis.empty())
            for (const auto& v : j.versiones)
                if (v.numero == numero && !v.visible.empty()) {
                    vis = v.visible;
                    break;
                }
        if (vis.empty()) return "";
        return (std::isdigit(static_cast<unsigned char>(vis[0])) ? "v" : "") + vis;
    }

    // "Actualización 9 · v1.3.0", o solo "Actualización 8" si no se sabe la visible.
    std::string nombreVersion(const Juego& j, u32 numero)
    {
        const std::string vis = visibleDe(j, numero);
        return vis.empty() ? numeroVersion(numero) : numeroVersion(numero) + " · " + vis;
    }

    // Los trucos son de otra version y se pueden probar (o se estan probando).
    bool discrepa(const Juego& j) { return (j.leido && paraProbar(j)) || (j.estado == CON_TRUCOS && j.prueba >= 0 && !j.confirmado); }

    // La version instalada, con el numero marcado si no es la de los trucos.
    std::string instaladaMarcada(const Juego& j)
    {
        const std::string numero = numeroVersion(j.version), todo = nombreVersion(j, j.version);
        return discrepa(j) ? "<" + numero + ">" + todo.substr(numero.size()) : todo;
    }

    // "de la <actualización 40>", dentro de una frase.
    std::string deVersion(u32 numero)
    {
        return numero < 0x10000 ? "menus/trucos/q_de_base"_i18n : fmt::format("menus/trucos/q_de"_i18n, numero / 0x10000);
    }

    // "7 dic 2026" a partir de "2026-12-07"; otra cosa se deja como viene.
    std::string fechaBase(const std::string& v)
    {
        int a = 0, m = 0, d = 0;
        if (v.size() != 10 || std::sscanf(v.c_str(), "%4d-%2d-%2d", &a, &m, &d) != 3 || m < 1 || m > 12) return v;
        const std::string meses = "menus/trucos/meses_corto"_i18n;  // los 12, de a tres letras y separados por un espacio
        return meses.size() == 47 ? fmt::format("{} {} {}", d, meses.substr((m - 1) * 4, 3), a) : v;
    }

    struct Colores {
        NVGcolor fondo, texto;
    };

    Colores coloresDe(Estado e)
    {
        switch (e) {
            case CON_TRUCOS: return {nvgRGBA(52, 213, 131, 46), oqb::verdeTexto()};
            case OTRA_VERSION:
            case VERSION_DESCONOCIDA: return {nvgRGBA(230, 185, 92, 46), oqb::doradoTexto()};
            default: return {oqb::velo(20), oqb::grisTexto()};
        }
    }

    std::string etiquetaDe(Estado e)
    {
        switch (e) {
            case CON_TRUCOS: return "menus/trucos/pill_ok"_i18n;
            case OTRA_VERSION: return "menus/trucos/pill_otra"_i18n;
            case VERSION_DESCONOCIDA: return "menus/trucos/pill_desconocida"_i18n;
            default: return "menus/trucos/pill_sin"_i18n;
        }
    }

    float pildora(NVGcontext* vg, float x, float cy, const std::string& texto, const Colores& c, float alpha, float tam = 15.0f)
    {
        nvgFontSize(vg, tam);
        const float w = nvgTextBounds(vg, 0, 0, texto.c_str(), nullptr, nullptr) + 22.0f, h = tam + 11.0f;
        nvgBeginPath(vg);
        nvgRoundedRect(vg, x, cy - h / 2, w, h, h / 2);
        nvgFillColor(vg, nvgRGBAf(c.fondo.r, c.fondo.g, c.fondo.b, c.fondo.a * alpha));
        nvgFill(vg);
        nvgFillColor(vg, nvgRGBAf(c.texto.r, c.texto.g, c.texto.b, alpha));
        nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
        nvgBeginPath(vg);
        nvgText(vg, x + w / 2, cy + 1, texto.c_str(), nullptr);
        return w;
    }

    class Vista : public brls::View
    {
        std::unique_ptr<Lectura> lectura;
        std::string baseLeida;  // CHEATS_VERSION cuando se empezo a leer
        std::string marcaLeida;  // marcaBase() cuando se empezo a leer
        int filtro = 0;         // 0 todos, 1 listos, 2 otra version, 3 sin trucos
        int elegido = 0;
        Desliz desliz;
        std::map<u64, int> iconos;
        std::chrono::steady_clock::time_point ultimaRevision{};
        std::chrono::steady_clock::time_point inicioLectura{};
        Cascada cascada;
        std::string botones;     // lo que dicen ahora A, X e Y (cambia con el juego elegido)
        bool esperando = false;  // se ve la pantalla de espera (y los botones de la lista no)

        // Mientras se revisan los juegos, abajo solo quedan Salir y Atras.
        void ponerEspera(bool si)
        {
            if (this->esperando == si) return;
            this->esperando = si;
            const std::pair<brls::Key, std::string> botones[] = {
                {brls::Key::R, "menus/trucos/filtro"_i18n}, {brls::Key::MINUS, "menus/trucos/recargar"_i18n}, {brls::Key::Y, "menus/trucos/como"_i18n},
                {brls::Key::X, "menus/trucos/base"_i18n}, {brls::Key::A, "menus/trucos/ver"_i18n}};
            this->botones.clear();
            for (const auto& [tecla, texto] : botones) {
                this->setActionAvailable(tecla, !si);
                this->updateActionHint(tecla, si ? "" : texto);
            }
            brls::Application::getGlobalHintsUpdateEvent()->fire();
        }

        enum class Accion { Nada, Ver, Probar, Actualizar };

        Accion accion(const Juego* j) const
        {
            if (!j || !this->lectura->baseBajada || j->estado == SIN_TRUCOS) return Accion::Nada;
            if (j->estado == CON_TRUCOS) return Accion::Ver;
            if (conviene(*j)) return Accion::Actualizar;
            return j->leido && paraProbar(*j) ? Accion::Probar : Accion::Nada;
        }

        static bool enPrueba(const Juego* j) { return j && j->estado == CON_TRUCOS && j->prueba >= 0 && !j->confirmado; }

        void ponerBotones(const Juego* j)
        {
            const Accion a = this->accion(j);
            const bool prueba = enPrueba(j);
            const std::string ta = a == Accion::Ver ? "menus/trucos/ver"_i18n : a == Accion::Probar ? "menus/trucos/q_probar"_i18n : a == Accion::Actualizar ? "menus/trucos/q_actualizar"_i18n : "";
            const std::string tx = prueba ? "menus/trucos/q_quitar"_i18n : "menus/trucos/base"_i18n, ty = prueba ? "menus/trucos/q_dejar"_i18n : "menus/trucos/como"_i18n;
            const std::string todo = ta + "|" + tx + "|" + ty;
            if (todo == this->botones) return;
            this->botones = todo;
            this->updateActionHint(brls::Key::A, ta);
            this->updateActionHint(brls::Key::X, tx);
            this->updateActionHint(brls::Key::Y, ty);
            brls::Application::getGlobalHintsUpdateEvent()->fire();
        }

        Juego* actualEditable() { return const_cast<Juego*>(this->actual()); }

        /* Pone en la version instalada los trucos de `v`, todos apagados. Se anota antes
           de copiar: si algo se corta, la lista igual sabe que son de prueba. */
        void probar(Juego& j, const Version& v)
        {
            const std::string tid = util::formatApplicationId(j.tid), carpeta = util::getContentsPath() + tid + "/cheats/", destino = carpeta + j.bid + ".txt";
            const std::string texto = trucosArchivo::completo(carpeta + v.bid + ".txt");
            nlohmann::json pruebas = leerPruebas();
            pruebas[tid] = {{"bid", j.bid}, {"de", v.numero}, {"huella", huellaDe(texto)}, {"confirmado", false}};
            auto interruptores = trucosArchivo::interruptores(carpeta);
            for (const auto& t : trucosArchivo::elegibles(texto)) {
                bool esta = false;
                for (auto& [n, si] : interruptores)
                    if (n == t.nombre) {
                        si = false;
                        esta = true;
                    }
                if (!esta) interruptores.emplace_back(t.nombre, false);
            }
            bool ok = !texto.empty() && guardarPruebas(pruebas) && trucosArchivo::guardarInterruptores(carpeta, interruptores);
            if (ok) {
                const std::string tmp = destino + ".tmp";
                {
                    std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
                    f << texto;
                    f.close();
                    ok = (bool)f;
                }
                if (ok) reemplazar(tmp, destino);
                else std::remove(tmp.c_str());
            }
            trucos::olvidar(j.tid);
            evaluar(j);
            if (!ok || j.estado != CON_TRUCOS) util::showDialogBoxInfo("menus/trucos/e_error"_i18n);
        }

        void preguntarProbar()
        {
            const Juego* j = this->actual();
            const Version* v = j ? paraProbar(*j) : nullptr;
            if (!v) return;
            if (trucosElegir::abierto(j->tid)) {
                util::showDialogBoxInfo("menus/trucos/q_abierto"_i18n);
                return;
            }
            VentanaAviso* d = new VentanaAviso(fmt::format("menus/trucos/q_titulo"_i18n, deVersion(v->numero), j->version / 0x10000), "menus/trucos/q_pregunta"_i18n);
            d->conMarcas();
            // Con JKSV en la SD, un boton para hacer antes la copia; B sigue cerrando el aviso.
            const std::string jksv = util::resolveNroDestination("JKSV.nro");
            if (util::existeEnSd(jksv))
                d->addButton("menus/trucos/q_abrir_jksv"_i18n, [d, jksv](brls::View*) { d->close([jksv] { util::abrirAppInstalada(jksv, "JKSV BACAN"); }); });
            else
                d->addButton("menus/common/back"_i18n, [d](brls::View*) { d->close(); });
            d->addButton("menus/trucos/q_probar"_i18n, [this, d](brls::View*) {
                // Ya cerrado el dialogo: si algo falla se abre otro.
                d->close([this] {
                    Juego* j = this->actualEditable();
                    if (const Version* v = j ? paraProbar(*j) : nullptr) this->probar(*j, *v);
                });
            });
            d->setCancelable(true);
            d->principal(1);
            d->open();
        }

        void terminarPrueba(bool sirven)
        {
            Juego* j = this->actualEditable();
            if (!enPrueba(j)) return;
            const std::string tid = util::formatApplicationId(j->tid);
            nlohmann::json pruebas = leerPruebas();
            if (sirven) pruebas[tid]["confirmado"] = true;
            else {
                cheats_util::DeleteCheats(j->tid, j->bid);
                pruebas.erase(tid);
            }
            guardarPruebas(pruebas);
            trucos::olvidar(j->tid);
            evaluar(*j);
        }

        void actualizar()
        {
            const Juego* j = this->actual();
            if (!j) return;
            const std::string ruta = util::resolveNroDestination("Bacan-Shop.nro");
            if (util::existeEnSd(ruta)) util::abrirAppInstalada(ruta, "Bacán Shop", "--actualizar " + util::formatApplicationId(j->tid));
            else util::showDialogBoxInfo("menus/trucos/q_sin_tienda"_i18n);
        }

        static void abrirBase()
        {
            trucosDescarga::abrir();
        }

        std::vector<int> visibles() const
        {
            std::vector<int> out;
            if (!this->lectura || !this->lectura->listo) return out;
            const auto& js = this->lectura->juegos;
            for (int i = 0; i < (int)js.size(); ++i) {
                const Estado e = js[i].estado;
                if (this->filtro == 0 || (this->filtro == 1 && e == CON_TRUCOS) || (this->filtro == 2 && (e == OTRA_VERSION || e == VERSION_DESCONOCIDA)) ||
                    (this->filtro == 3 && e == SIN_TRUCOS))
                    out.push_back(i);
            }
            return out;
        }

        const Juego* actual() const
        {
            const auto v = this->visibles();
            return this->elegido >= 0 && this->elegido < (int)v.size() ? &this->lectura->juegos[v[this->elegido]] : nullptr;
        }

        void leer(Modo modo = Modo::Normal)
        {
            this->lectura.reset();  // si habia una lectura en curso, espera a que pare
            this->borrarIconos();
            util::revisarBaseTrucos();
            this->baseLeida = sinEspacios(util::readFile(CHEATS_VERSION));
            this->marcaLeida = marcaBase();
            this->elegido = 0;
            this->desliz.arriba();
            this->cascada.limpiar();
            this->inicioLectura = std::chrono::steady_clock::now();
            this->lectura = std::make_unique<Lectura>();
            this->lectura->empezar(modo);
        }

        void borrarIconos()
        {
            NVGcontext* vg = brls::Application::getNVGContext();
            for (const auto& [tid, img] : this->iconos)
                if (img > 0) nvgDeleteImage(vg, img);
            this->iconos.clear();
        }

        void mover(int d)
        {
            const int n = this->visibles().size();
            if (!n) return;
            this->elegido = std::clamp(this->elegido + d, 0, n - 1);
        }

    public:
        Vista()
        {
            this->leer();
            this->registerAction("", brls::Key::DUP, [this] { this->mover(-1); return true; }, true);
            this->registerAction("", brls::Key::DDOWN, [this] { this->mover(1); return true; }, true);
            this->registerAction("", brls::Key::L, [this] {
                this->filtro = (this->filtro + 3) % 4;
                this->elegido = 0;
            this->desliz.arriba();
                return true;
            }, true);
            this->registerAction("menus/trucos/filtro"_i18n, brls::Key::R, [this] {
                this->filtro = (this->filtro + 1) % 4;
                this->elegido = 0;
            this->desliz.arriba();
                return true;
            });
            this->registerAction("menus/trucos/recargar"_i18n, brls::Key::MINUS, [this] {
                if (this->lectura && this->lectura->listo) this->leer(Modo::Todo);
                return true;
            });
            this->registerAction("menus/trucos/como"_i18n, brls::Key::Y, [this] {
                if (enPrueba(this->actual())) {
                    this->terminarPrueba(true);
                    return true;
                }
                util::showDialogBoxInfo("menus/trucos/como_texto"_i18n);
                return true;
            });
            this->registerAction("menus/trucos/base"_i18n, brls::Key::X, [this] {
                if (enPrueba(this->actual())) {
                    this->terminarPrueba(false);
                    return true;
                }
                abrirBase();
                return true;
            });
            this->registerAction("menus/trucos/ver"_i18n, brls::Key::A, [this] {
                const Juego* j = this->actual();
                switch (this->accion(j)) {
                    case Accion::Ver: cheats_util::ShowCheatSheet(j->tid, j->bid, j->nombre); break;
                    case Accion::Probar: this->preguntarProbar(); break;
                    case Accion::Actualizar: this->actualizar(); break;
                    default: break;
                }
                return true;
            });
        }

        ~Vista() override
        {
            this->lectura.reset();  // espera al hilo
            this->borrarIconos();
        }

        // Al volver de bajar la base, se vuelve a leer con los trucos nuevos.
        void willAppear(bool resetState) override
        {
            if (this->lectura && this->lectura->listo && marcaBase() != this->marcaLeida)
                this->leer();
            else if (this->lectura && this->lectura->listo)
                if (Juego* j = this->actualEditable(); j && j->estado == CON_TRUCOS) evaluar(*j);  // al volver de sus trucos: pudo borrarlos
            brls::View::willAppear(resetState);
        }

        brls::View* getDefaultFocus() override { return this; }
        // Sin el recuadro de foco de borealis alrededor de toda la pantalla.
        void onFocusGained() override { this->focused = true; }
        void onFocusLost() override { this->focused = false; }

        // Táctil: arrastrar mueve la lista.
        bool onTouchDrag(float dx, float dy, bool fin) override
        {
            this->desliz.arrastrar(dy, fin);
            return true;
        }

        void draw(NVGcontext* vg, int x, int y, unsigned width, unsigned height, brls::Style* style, brls::FrameContext* ctx) override
        {
            this->touchZones.clear();
            const NVGcolor texto = this->a(ctx->theme->textColor);
            const NVGcolor tenue = this->a(ctx->theme->descriptionColor);
            nvgFontFaceId(vg, ctx->fontStash->regular);

            /* Al volver de bajar la base (o de borrarla), se revisan los juegos de
               nuevo con los trucos que hay ahora. Se mira el archivo de version una
               vez por segundo, no en cada cuadro. */
            const auto ahora = std::chrono::steady_clock::now();
            if (ahora - this->ultimaRevision > std::chrono::seconds(1)) {
                this->ultimaRevision = ahora;
                if (this->lectura && this->lectura->listo && (marcaBase() != this->marcaLeida || this->lectura->cambio))
                    this->leer(this->lectura->cambio ? Modo::Cambios : Modo::Normal);
            }

            if (!this->lectura || !this->lectura->listo) {
                // Con la revision guardada tarda un instante: que no parpadee.
                const float t = std::chrono::duration<float>(ahora - this->inicioLectura).count();
                if (t < 0.4f) return;
                this->ponerEspera(true);
                const int hechos = this->lectura ? this->lectura->hechos.load() : 0, total = this->lectura ? this->lectura->total.load() : 0;
                const std::string linea = !hechos ? "menus/trucos/esp_preparando"_i18n : hechos >= total ? "menus/trucos/esp_final"_i18n : fmt::format("menus/trucos/leyendo"_i18n, hechos, total);
                const float cx = x + width / 2.0f;
                pantallaAvance::brillo(vg, 0, y, brls::Application::contentWidth, y + height, y + 162.0f, this->getAlpha());
                pantallaAvance::trifuerza(vg, cx, y, t, this->getAlpha());
                pantallaAvance::barra(vg, ctx, cx, y, this->getAlpha(), total > 0 ? (float)hechos / total : 0.0f, linea, "", true);
                this->cascada.dibujar(vg, cx, y + pantallaAvance::CASCADA, width * 0.8f, ctx, this->getAlpha(),
                                      [this](std::string& out) { return this->lectura && this->lectura->siguienteNombre(out); });
                return;
            }

            this->ponerEspera(false);
            const auto& js = this->lectura->juegos;
            const auto vis = this->visibles();
            const float izq = x + 30.0f, anchoIzq = width * 0.54f, der = x + 30.0f + anchoIzq + 30.0f, anchoDer = x + width - 30.0f - der;

            // La base de trucos.
            {
                const std::string publicada = sinEspacios(util::getCheatsVersion());
                const std::string tengo = this->baseLeida;
                Estado e = CON_TRUCOS;
                std::string titulo;
                if (tengo.empty()) {
                    e = OTRA_VERSION;
                    titulo = "menus/trucos/base_falta"_i18n;
                }
                else if (!publicada.empty() && publicada != tengo) {
                    e = OTRA_VERSION;
                    titulo = fmt::format("menus/trucos/base_nueva"_i18n, fechaBase(publicada));
                }
                else {
                    titulo = "menus/trucos/base_al_dia"_i18n + "  ·  " + fechaBase(tengo);
                }
                // Arriba a la derecha, junto al titulo: un circulo con el visto (o el aviso) y el texto.
                const Colores c = coloresDe(e);
                nvgFontFaceId(vg, ctx->fontStash->regular);
                nvgFontSize(vg, 18.0f);
                const float bh = 40.0f, bw = nvgTextBounds(vg, 0, 0, titulo.c_str(), nullptr, nullptr) + 58.0f, bx = x + width - 30.0f - bw, by = y - 61.0f;
                nvgBeginPath(vg);
                nvgRoundedRect(vg, bx, by, bw, bh, bh / 2);
                nvgFillColor(vg, this->a(c.fondo));
                nvgFill(vg);
                NVGcolor borde = c.texto;
                borde.a *= 0.6f;
                nvgStrokeColor(vg, this->a(borde));
                nvgStrokeWidth(vg, 1.5f);
                nvgStroke(vg);
                const float ox = bx + 21.0f, oy = by + bh / 2;
                nvgBeginPath(vg);
                nvgCircle(vg, ox, oy, 11.0f);
                nvgFillColor(vg, this->a(c.texto));
                nvgFill(vg);
                nvgBeginPath(vg);
                if (e == CON_TRUCOS) {
                    nvgMoveTo(vg, ox - 4.8f, oy + 0.3f);
                    nvgLineTo(vg, ox - 1.2f, oy + 3.9f);
                    nvgLineTo(vg, ox + 5.2f, oy - 3.4f);
                }
                else {
                    nvgMoveTo(vg, ox, oy - 5.5f);
                    nvgLineTo(vg, ox, oy + 1.0f);
                    nvgMoveTo(vg, ox, oy + 5.0f);
                    nvgLineTo(vg, ox, oy + 5.2f);
                }
                nvgStrokeColor(vg, this->a(ctx->theme->backgroundColorRGB));
                nvgStrokeWidth(vg, 2.6f);
                nvgLineCap(vg, NVG_ROUND);
                nvgLineJoin(vg, NVG_ROUND);
                nvgStroke(vg);
                nvgLineCap(vg, NVG_BUTT);
                nvgLineJoin(vg, NVG_MITER);
                nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
                nvgFillColor(vg, this->a(c.texto));
                nvgBeginPath(vg);
                nvgText(vg, bx + 42.0f, oy + 1.0f, titulo.c_str(), nullptr);
            }

            // Filtros.
            {
                int cuenta[4] = {(int)js.size(), 0, 0, 0};
                for (const auto& j : js) cuenta[j.estado == CON_TRUCOS ? 1 : (j.estado == SIN_TRUCOS ? 3 : 2)]++;
                const char* claves[] = {"menus/trucos/f_todos", "menus/trucos/f_listos", "menus/trucos/f_otra", "menus/trucos/f_sin"};
                float cx = izq;
                for (int f = 0; f < 4; ++f) {
                    const std::string t = fmt::format("{} · {}", i18n::getStr(claves[f]), cuenta[f]);
                    const Colores c = f == this->filtro ? Colores{ctx->theme->textColor, ctx->theme->backgroundColorRGB} : Colores{oqb::velo(18), ctx->theme->descriptionColor};
                    const float pw = pildora(vg, cx, y + 32.0f, t, c, this->getAlpha());
                    this->touchZone(cx, y + 12.0f, pw, 40.0f, [this, f] {
                        this->filtro = f;
                        this->elegido = 0;
            this->desliz.arriba();
                    });
                    cx += pw + 10.0f;
                }
            }

            // La lista de juegos.
            const float listaY = y + 62.0f, fila = 82.0f, tarjeta = 74.0f;
            // Desplazamiento suave: en pixeles, con inercia al soltar.
            const float alto = y + height - 4.0f - listaY, fondoLista = y + height;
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
                nvgText(vg, izq + 10.0f, listaY + 10.0f, (js.empty() ? "menus/trucos/sin_juegos"_i18n : "menus/trucos/filtro_vacio"_i18n).c_str(), nullptr);
            }
            nvgSave(vg);
            nvgScissor(vg, izq - 4.0f, listaY, anchoIzq + 8.0f, fondoLista - listaY);
            for (int idx = std::max(0, (int)std::floor(this->desliz.pos / fila)); idx < (int)vis.size(); ++idx) {
                const Juego& j = js[vis[idx]];
                const float fy = listaY + idx * fila - this->desliz.pos;
                if (fy >= fondoLista) break;
                Desliz::zona(this, izq, fy, anchoIzq, fila, listaY, fondoLista, [this, idx] {
                    if (this->elegido == idx) brls::Application::onGamepadButtonPressed(GLFW_GAMEPAD_BUTTON_A, false);
                    else this->elegido = idx;
                });
                nvgBeginPath(vg);
                nvgRoundedRect(vg, izq, fy, anchoIzq, tarjeta, 14.0f);
                nvgFillColor(vg, this->a(idx == this->elegido ? oqb::tarjetaElegida() : oqb::tarjeta()));
                nvgFill(vg);
                if (idx == this->elegido) {
                    nvgBeginPath(vg);
                    nvgRoundedRect(vg, izq + 1.5f, fy + 1.5f, anchoIzq - 3.0f, tarjeta - 3.0f, 13.0f);
                    nvgStrokeColor(vg, this->a(oqb::acentoFuerte()));
                    nvgStrokeWidth(vg, 3.0f);
                    nvgStroke(vg);
                }
                // Icono, creado la primera vez que se ve.
                auto it = this->iconos.find(j.tid);
                if (it == this->iconos.end()) {
                    // Desde la cache no hay icono guardado: se le pide a ns ahora, una vez.
                    Juego& g = const_cast<Juego&>(j);
                    if (g.icono.empty() && !g.iconoPedido) {
                        g.iconoPedido = true;
                        auto control = std::make_unique<NsApplicationControlData>();
                        u64 tam = 0;
                        if (R_SUCCEEDED(nsGetApplicationControlData(NsApplicationControlSource_Storage, g.tid, control.get(), sizeof(NsApplicationControlData), &tam)) &&
                            tam > sizeof(control->nacp))
                            g.icono.assign(control->icon, control->icon + (tam - sizeof(control->nacp)));
                    }
                    it = this->iconos.emplace(j.tid, j.icono.empty() ? 0 : nvgCreateImageMem(vg, 0, const_cast<unsigned char*>(j.icono.data()), j.icono.size())).first;
                }
                const float lado = 52.0f, ix = izq + 12.0f, iy = fy + (tarjeta - lado) / 2;
                nvgBeginPath(vg);
                nvgRoundedRect(vg, ix, iy, lado, lado, 9.0f);
                if (it->second > 0)
                    nvgFillPaint(vg, nvgImagePattern(vg, ix, iy, lado, lado, 0, it->second, this->getAlpha()));
                else
                    nvgFillColor(vg, this->a(oqb::velo(25)));
                nvgFill(vg);

                const bool copia = j.estado == CON_TRUCOS && !j.copiaDe.empty();
                const bool aviso = copia || enPrueba(&j);
                const bool espera = j.estado == OTRA_VERSION && !conviene(j);  // aqui no hay nada que hacer: solo esperar
                const std::string pill = enPrueba(&j) ? "menus/trucos/q_pill_prueba"_i18n
                                         : copia ? "menus/trucos/pill_copia"_i18n
                                         : espera ? "menus/trucos/q_pill_aun"_i18n
                                         : j.estado == OTRA_VERSION ? "menus/trucos/q_actualizar"_i18n
                                         : j.estado == CON_TRUCOS && j.trucos > 0 ? (j.trucos == 1 ? "menus/trucos/un_truco"_i18n : fmt::format("menus/trucos/n_trucos"_i18n, j.trucos))
                                                                                  : etiquetaDe(j.estado);
                nvgFontSize(vg, 15.0f);
                const float wp = nvgTextBounds(vg, 0, 0, pill.c_str(), nullptr, nullptr) + 22.0f;
                pildora(vg, izq + anchoIzq - 14.0f - wp, fy + tarjeta / 2, pill, coloresDe(aviso ? OTRA_VERSION : espera ? SIN_TRUCOS : j.estado), this->getAlpha());

                const float tx = ix + lado + 14.0f, tw = izq + anchoIzq - 28.0f - wp - tx;
                nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_TOP);
                nvgFontSize(vg, 20.0f);
                nvgFillColor(vg, texto);
                nvgBeginPath(vg);
                nvgText(vg, tx, fy + 14.0f, cortar(vg, j.nombre, tw).c_str(), nullptr);
                nvgFontSize(vg, 15.0f);
                nvgFillColor(vg, tenue);
                lineaMarcada(vg, tx, fy + 51.0f, instaladaMarcada(j), tw, tenue, this->a(oqb::rojoTexto()));
            }
            nvgRestore(vg);

            // Separador y detalle del juego elegido.
            nvgBeginPath(vg);
            nvgRect(vg, der - 15.0f, y + 18.0f, 1.0f, height - 36.0f);
            nvgFillColor(vg, this->a(ctx->theme->sidebarSeparatorColor));
            nvgFill(vg);

            const Juego* j = this->actual();
            this->ponerBotones(j);
            if (!j) return;
            float dy = y + 18.0f;
            {
                auto it = this->iconos.find(j->tid);
                const float lado = 88.0f, tx = der + lado + 18.0f, tw = anchoDer - lado - 18.0f;
                nvgBeginPath(vg);
                nvgRoundedRect(vg, der, dy, lado, lado, 16.0f);
                if (it != this->iconos.end() && it->second > 0)
                    nvgFillPaint(vg, nvgImagePattern(vg, der, dy, lado, lado, 0, it->second, this->getAlpha()));
                else
                    nvgFillColor(vg, this->a(oqb::velo(25)));
                nvgFill(vg);
                // El nombre, hasta en dos lineas.
                nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
                nvgFontSize(vg, 23.0f);
                nvgFillColor(vg, texto);
                NVGtextRow filas[2];
                const int n = nvgTextBreakLines(vg, j->nombre.c_str(), nullptr, tw, filas, 2);
                const bool dos = n > 1;
                for (int k = 0; k < n; ++k) {
                    // La segunda, con lo que quede del nombre y "…" si no cabe.
                    const std::string linea = k ? cortar(vg, filas[k].start, tw) : std::string(filas[k].start, filas[k].end);
                    nvgBeginPath(vg);
                    nvgText(vg, tx, dy + (dos ? 12.0f + k * 26.0f : 22.0f), linea.c_str(), nullptr);
                }
                nvgFontSize(vg, 15.0f);
                nvgFillColor(vg, tenue);
                lineaMarcada(vg, tx, dy + (dos ? 61.0f : 51.0f), fmt::format("menus/trucos/q_tuya"_i18n, instaladaMarcada(*j)), tw, tenue, this->a(oqb::rojoTexto()));
                nvgFillColor(vg, tenue);
                if (!j->bid.empty()) {
                    nvgBeginPath(vg);
                    nvgText(vg, tx, dy + (dos ? 81.0f : 73.0f), cortar(vg, fmt::format("menus/trucos/build_id"_i18n, j->bid), tw).c_str(), nullptr);
                }
                dy += lado + 18.0f;
            }

            // El mensaje: lo que importa, en una caja del color del estado.
            {
                std::string titulo, cuerpo, boton, otro;
                bool fuerteBoton = false;  // con el color de acento
                std::function<void()> tocar;
                Estado e = j->estado;
                if (!this->lectura->baseBajada) {
                    e = SIN_TRUCOS;
                    titulo = "menus/trucos/d_sin_base"_i18n;
                    cuerpo = "menus/trucos/d_sin_base_sub"_i18n;
                }
                else if (enPrueba(j)) {
                    e = OTRA_VERSION;
                    titulo = fmt::format("menus/trucos/q_probando"_i18n, deVersion(j->prueba));
                    cuerpo = "menus/trucos/q_probando_sub"_i18n;
                    boton = "menus/trucos/q_boton_si"_i18n;
                    otro = "menus/trucos/q_boton_no"_i18n;
                    fuerteBoton = true;
                    tocar = [this] { this->terminarPrueba(true); };
                }
                else if (e == CON_TRUCOS && !j->copiaDe.empty()) {
                    e = OTRA_VERSION;  // el color de aviso
                    std::string de = j->copiaDe;
                    for (const auto& v : j->versiones)
                        if (v.bid == j->copiaDe) de = nombreVersion(*j, v.numero);
                    titulo = "menus/trucos/d_copia"_i18n;
                    cuerpo = fmt::format("menus/trucos/d_copia_sub"_i18n, j->trucos, de);
                }
                else if (e == CON_TRUCOS) {
                    titulo = "menus/trucos/d_ok"_i18n;
                    cuerpo = fmt::format("menus/trucos/d_ok_sub"_i18n, j->trucos);
                }
                else if (const Version* v = conviene(*j)) {
                    titulo = "menus/trucos/q_actualiza"_i18n;
                    cuerpo = sinMarcas(fmt::format("menus/trucos/q_actualiza_sub"_i18n, deVersion(v->numero), v->trucos));
                    boton = "menus/trucos/q_boton_tienda"_i18n;
                    fuerteBoton = true;
                    tocar = [this] { this->actualizar(); };
                }
                else if (e == OTRA_VERSION) {
                    e = SIN_TRUCOS;  // sin alarma: solo hay que esperar
                    titulo = j->version < 0x10000 ? "menus/trucos/q_aun_base"_i18n : fmt::format("menus/trucos/q_aun"_i18n, j->version / 0x10000);
                    if (!discrepa(*j)) titulo = sinMarcas(titulo);
                    if (const Version* v = paraProbar(*j); v && j->leido) {
                        cuerpo = fmt::format("menus/trucos/q_aun_sub"_i18n, deVersion(v->numero));
                        boton = fmt::format("menus/trucos/q_boton_probar"_i18n, deVersion(v->numero));
                        tocar = [this] { this->preguntarProbar(); };
                    }
                    else cuerpo = "menus/trucos/q_aun_sin"_i18n;
                }
                else if (e == VERSION_DESCONOCIDA) {
                    titulo = "menus/trucos/q_no_leido"_i18n;
                    cuerpo = "menus/trucos/q_no_leido_sub"_i18n;
                }
                else {
                    titulo = "menus/trucos/d_sin"_i18n;
                    cuerpo = "menus/trucos/d_sin_sub"_i18n;
                }
                const Colores c = coloresDe(e);
                if (e == CON_TRUCOS && j->trucos > 0) {
                    // Lo mejor que puede pasar: cuantos hay, en grande, y el boton para verlos.
                    const float alto = 136.0f, mitad = dy + 50.0f;
                    nvgBeginPath(vg);
                    nvgRoundedRect(vg, der, dy, anchoDer, alto, 18.0f);
                    nvgFillColor(vg, this->a(c.fondo));
                    nvgFill(vg);
                    int fuerte = nvgFindFont(vg, "bebas");
                    if (fuerte < 0) fuerte = nvgCreateFont(vg, "bebas", "romfs:/fonts/BebasNeue-Regular.ttf");
                    const std::string cifra = std::to_string(j->trucos);
                    nvgFontFaceId(vg, fuerte >= 0 ? fuerte : ctx->fontStash->regular);
                    nvgFontSize(vg, 76.0f);
                    nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
                    nvgFillColor(vg, this->a(c.texto));
                    nvgBeginPath(vg);
                    nvgText(vg, der + 24.0f, mitad + 2.0f, cifra.c_str(), nullptr);
                    const float tx = der + 40.0f + nvgTextBounds(vg, 0, 0, cifra.c_str(), nullptr, nullptr);

                    nvgFontFaceId(vg, ctx->fontStash->regular);
                    nvgFontSize(vg, 19.0f);
                    const std::string ver = "menus/trucos/ver"_i18n;
                    const float bw = std::max(156.0f, nvgTextBounds(vg, 0, 0, ver.c_str(), nullptr, nullptr) + 48.0f), bh = 48.0f, bx = der + anchoDer - 20.0f - bw, by = mitad - bh / 2;
                    nvgBeginPath(vg);
                    nvgRoundedRect(vg, bx, by, bw, bh, bh / 2);
                    nvgFillColor(vg, this->a(oqb::acentoFuerte()));
                    nvgFill(vg);
                    nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
                    nvgFillColor(vg, this->a(oqb::oscuro() ? oqb::sobreAcento() : nvgRGB(255, 255, 255)));
                    nvgBeginPath(vg);
                    nvgText(vg, bx + bw / 2, by + bh / 2 + 1.0f, ver.c_str(), nullptr);
                    this->touchZone(bx, by, bw, bh, [] { brls::Application::onGamepadButtonPressed(GLFW_GAMEPAD_BUTTON_A, false); });

                    nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
                    nvgFontSize(vg, 20.0f);
                    nvgFillColor(vg, texto);
                    nvgBeginPath(vg);
                    nvgText(vg, tx, mitad - 12.0f, cortar(vg, j->trucos == 1 ? "menus/trucos/d_num_uno"_i18n : "menus/trucos/d_num"_i18n, bx - tx - 12.0f).c_str(), nullptr);
                    nvgFontSize(vg, 16.0f);
                    nvgFillColor(vg, tenue);
                    nvgBeginPath(vg);
                    nvgText(vg, tx, mitad + 14.0f, cortar(vg, "menus/trucos/d_num_sub"_i18n, bx - tx - 12.0f).c_str(), nullptr);
                    nvgBeginPath(vg);
                    nvgText(vg, der + 24.0f, dy + 111.0f, cortar(vg, j->prueba >= 0 ? sinMarcas(fmt::format("menus/trucos/q_confirmados"_i18n, deVersion(j->prueba))) : "menus/trucos/d_como"_i18n, anchoDer - 48.0f).c_str(), nullptr);
                    dy += alto + 14.0f;
                }
                else {
                nvgFontSize(vg, 16.0f);
                const NVGcolor rojo = this->a(oqb::rojoTexto());
                const float altoCuerpo = parrafoMarcado(vg, 0, 0, anchoDer - 36.0f, 21.0f, cuerpo, texto, rojo, false);
                const float bh = 46.0f, altoTexto = 54.0f + altoCuerpo;
                const float alto = altoTexto + (boton.empty() ? 0.0f : bh + 12.0f) + (otro.empty() ? 0.0f : bh + 10.0f);
                nvgBeginPath(vg);
                nvgRoundedRect(vg, der, dy, anchoDer, alto, 12.0f);
                nvgFillColor(vg, this->a(c.fondo));
                nvgFill(vg);
                nvgFontSize(vg, 19.0f);
                lineaMarcada(vg, der + 18.0f, dy + 24.0f, titulo, anchoDer - 36.0f, this->a(c.texto), rojo);
                nvgFontSize(vg, 16.0f);
                parrafoMarcado(vg, der + 18.0f, dy + 40.0f, anchoDer - 36.0f, 21.0f, cuerpo, this->a(c.texto), rojo, true);
                float by = dy + altoTexto - 2.0f;
                const auto ponerBoton = [&](const std::string& t, bool acento, std::function<void()> alTocar) {
                    nvgBeginPath(vg);
                    nvgRoundedRect(vg, der + 18.0f, by, anchoDer - 36.0f, bh, bh / 2);
                    nvgFillColor(vg, this->a(acento ? oqb::acentoFuerte() : oqb::velo(38)));
                    nvgFill(vg);
                    nvgFontSize(vg, 18.0f);
                    lineaMarcada(vg, der + anchoDer / 2, by + bh / 2 + 1.0f, t, anchoDer - 60.0f, acento ? this->a(oqb::oscuro() ? oqb::sobreAcento() : nvgRGB(255, 255, 255)) : texto, rojo, true);
                    this->touchZone(der + 18.0f, by, anchoDer - 36.0f, bh, std::move(alTocar));
                    by += bh + 10.0f;
                };
                if (!boton.empty()) ponerBoton(boton, fuerteBoton, tocar);
                if (!otro.empty()) ponerBoton(otro, false, [this] { this->terminarPrueba(false); });
                dy += alto + 14.0f;
                }
            }

            // Las versiones con trucos.
            std::vector<const Version*> con;
            for (const auto& v : j->versiones)
                if (v.conTrucos && v.trucos > 0 && !(j->prueba >= 0 && v.bid == j->bid)) con.push_back(&v);
            if (!con.empty()) {
                nvgFontSize(vg, 15.0f);
                nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_TOP);
                nvgFillColor(vg, tenue);
                nvgBeginPath(vg);
                nvgText(vg, der, dy, "menus/trucos/q_versiones"_i18n.c_str(), nullptr);
                dy += 22.0f;
                const float alto = 56.0f;
                const int todas = con.size() + j->sueltos, caben = (y + height - 2.0f - dy) / alto;
                for (int k = 0; k < (int)con.size() && k < caben; ++k) {
                    const Version& v = *con[k];
                    const float vy = dy + k * alto;
                    // La ultima fila que cabe es para decir cuantas mas hay (tambien las que la base no ubica).
                    if (k == caben - 1 && todas > caben) {
                        nvgFontSize(vg, 15.0f);
                        nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_TOP);
                        nvgFillColor(vg, tenue);
                        nvgBeginPath(vg);
                        nvgText(vg, der, vy + 8.0f, fmt::format("menus/trucos/y_mas"_i18n, todas - k).c_str(), nullptr);
                        break;
                    }
                    std::string nota;
                    if (v.numero == j->version) nota = "menus/trucos/la_tuya"_i18n;
                    else if (j->hayUltima && v.numero == j->ultima) nota = "menus/trucos/la_ultima"_i18n;
                    nvgFontSize(vg, 14.0f);
                    const float wNota = nota.empty() ? 0.0f : nvgTextBounds(vg, 0, 0, nota.c_str(), nullptr, nullptr) + 34.0f;
                    nvgFontSize(vg, 18.0f);
                    nvgFillColor(vg, texto);
                    nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
                    const std::string nombre = cortar(vg, nombreVersion(*j, v.numero), anchoDer - 120.0f - wNota);
                    const float finNombre = der + nvgTextBounds(vg, 0, 0, nombre.c_str(), nullptr, nullptr) + 12.0f;
                    nvgBeginPath(vg);
                    nvgText(vg, der, vy + 17.0f, nombre.c_str(), nullptr);
                    // El build ID: lo que de verdad ata el truco a la version.
                    nvgFontSize(vg, 14.0f);
                    nvgFillColor(vg, tenue);
                    nvgBeginPath(vg);
                    nvgText(vg, der, vy + 39.0f, fmt::format("menus/trucos/build_id"_i18n, v.bid).c_str(), nullptr);
                    if (!nota.empty()) {
                        NVGcolor f = oqb::acentoFuerte();
                        f.a = 0.17f;
                        pildora(vg, finNombre, vy + 16.0f, nota, v.numero == j->version ? Colores{f, oqb::acentoFuerte()} : coloresDe(SIN_TRUCOS), this->getAlpha(), 14.0f);
                    }
                    const std::string p = v.trucos == 1 ? "menus/trucos/un_truco"_i18n : fmt::format("menus/trucos/n_trucos"_i18n, v.trucos);
                    nvgFontSize(vg, 14.0f);
                    const float wp = nvgTextBounds(vg, 0, 0, p.c_str(), nullptr, nullptr) + 22.0f;
                    pildora(vg, der + anchoDer - wp, vy + alto / 2, p, coloresDe(CON_TRUCOS), this->getAlpha(), 14.0f);
                    nvgBeginPath(vg);
                    nvgRect(vg, der, vy + alto - 1, anchoDer, 1);
                    nvgFillColor(vg, this->a(ctx->theme->listItemSeparatorColor));
                    nvgFill(vg);
                }
            }
        }

        void layout(NVGcontext* vg, brls::Style* style, brls::FontStash* stash) override {}
    };

    /* La ventana de Trucos. Sin la base no hay nada que listar: muestra directo
       «Descargar trucos» y, cuando la base ya esta, pasa sola a la lista. */
    class Ventana : public brls::AppletFrame
    {
        brls::View* descarga = nullptr;
        bool revisar = false;

        void ponerLista()
        {
            this->setTitle("menus/trucos/titulo"_i18n);
            this->setContentView(new Vista());
        }

    public:
        Ventana() : brls::AppletFrame(true, true)
        {
            if (baseLista()) {
                this->ponerLista();
                return;
            }
            this->descarga = trucosDescarga::vistaParaTrucos();
            this->setTitle("menus/main/download_cheats"_i18n);
            this->setContentView(this->descarga);
        }

        void willAppear(bool resetState) override
        {
            this->revisar = true;
            brls::AppletFrame::willAppear(resetState);
        }

        void draw(NVGcontext* vg, int x, int y, unsigned width, unsigned height, brls::Style* style, brls::FrameContext* ctx) override
        {
            /* El cambio se hace aqui y no en willAppear: ahi la pila de focos aun
               puede apuntar a la vista que se borra. */
            if (this->descarga && this->revisar && brls::Application::getCurrentFocus() == this->descarga) {
                this->revisar = false;
                if (baseLista()) {
                    brls::View* vieja = this->descarga;
                    this->descarga = nullptr;
                    this->ponerLista();
                    this->invalidate(true);
                    brls::Application::giveFocus(this->getDefaultFocus());
                    vieja->willDisappear(true);
                    delete vieja;
                }
            }
            brls::AppletFrame::draw(vg, x, y, width, height, style, ctx);
        }
    };

}  // namespace

trucos::JuegoInstalado trucos::leerJuego(uint64_t id)
{
    JuegoInstalado j;
    j.tid = id;
    auto control = std::make_unique<NsApplicationControlData>();
    u64 tam = 0;
    if (R_SUCCEEDED(nsGetApplicationControlData(NsApplicationControlSource_Storage, id, control.get(), sizeof(NsApplicationControlData), &tam)) &&
        tam >= sizeof(control->nacp)) {
        j.conControl = true;
        util::descomprimirNombres(&control->nacp);
        NacpLanguageEntry* idioma = nullptr;
        if (R_SUCCEEDED(nacpGetLanguageEntry(&control->nacp, &idioma)) && idioma)
            j.nombre = utf8Valido(std::string(idioma->name, strnlen(idioma->name, sizeof(idioma->name))));
        /* Si el nombre del idioma de la consola sale roto (bytes que no son
           texto: conversiones caseras), se prueba con los otros idiomas
           del juego y se queda el primero que se lea entero. */
        if (j.nombre.empty() || j.nombre.find('?') != std::string::npos) {
            for (const auto& otro : control->nacp.lang) {
                const std::string crudo(otro.name, strnlen(otro.name, sizeof(otro.name)));
                if (!crudo.empty() && utf8Valido(crudo) == crudo && crudo.find('?') == std::string::npos) {
                    j.nombre = crudo;
                    break;
                }
            }
        }
        j.visible = utf8Valido(std::string(control->nacp.display_version, strnlen(control->nacp.display_version, sizeof(control->nacp.display_version))));
        if (tam > sizeof(control->nacp)) j.icono.assign(control->icon, control->icon + (tam - sizeof(control->nacp)));
    }
    if (j.nombre.empty()) j.nombre = util::formatApplicationId(id);
    j.version = versionDe(id);
    return j;
}

/* Los nombres salen de la ultima revision guardada en la SD y, si no, de la cache
   del sistema: leerlos del juego tarda casi medio segundo cada uno y frenaria la
   extraccion. Sin nombre se muestra el Title ID. */
std::function<void(const std::string&)> trucos::avisoAlCopiar()
{
    auto nombres = std::make_shared<std::map<std::string, std::string>>();
    std::ifstream f(CACHE_JUEGOS);
    const nlohmann::json j = f ? nlohmann::json::parse(f, nullptr, false) : nlohmann::json();
    if (j.is_object() && j.contains("juegos") && j["juegos"].is_array())
        for (const auto& g : j["juegos"])
            if (g.is_object() && g.contains("tid") && g["tid"].is_number() && g.contains("nombre") && g["nombre"].is_string())
                (*nombres)[util::upperCase(util::formatApplicationId(g["tid"].get<u64>()))] = g["nombre"].get<std::string>();

    return [nombres](const std::string& tid) {
        std::string& nombre = (*nombres)[tid];
        if (nombre.empty()) {
            auto control = std::make_unique<NsApplicationControlData>();
            u64 tam = 0;
            NacpLanguageEntry* idioma = nullptr;
            if (R_SUCCEEDED(nsGetApplicationControlData(NsApplicationControlSource_CacheOnly, std::strtoull(tid.c_str(), nullptr, 16), control.get(), sizeof(NsApplicationControlData), &tam)) &&
                tam >= sizeof(control->nacp)) {
                util::descomprimirNombres(&control->nacp);
                if (R_SUCCEEDED(nacpGetLanguageEntry(&control->nacp, &idioma)) && idioma)
                    nombre = utf8Valido(std::string(idioma->name, strnlen(idioma->name, sizeof(idioma->name))));
            }
            if (nombre.empty()) nombre = tid;
        }
        actividad::detalle(actividad::texto("trucos_de", nombre));
    };
}

// Los trucos de ese juego cambiaron: la proxima vez se revisa solo ese.
void trucos::olvidar(uint64_t tid)
{
    nlohmann::json j;
    {
        std::ifstream f(CACHE_JUEGOS);
        if (!f) return;
        j = nlohmann::json::parse(f, nullptr, false);
    }
    if (!j.is_object() || !j.contains("juegos") || !j["juegos"].is_array()) return;
    nlohmann::json quedan = nlohmann::json::array();
    for (const auto& g : j["juegos"])
        if (!g.is_object() || !g.contains("tid") || g["tid"] != tid) quedan.push_back(g);
    j["juegos"] = quedan;
    j["firma"] = "";
    const std::string tmp = CACHE_JUEGOS + ".tmp";
    {
        std::ofstream f(tmp, std::ios::trunc);
        f << j.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
    }
    reemplazar(tmp, CACHE_JUEGOS);
}

std::string trucos::nombreVersion(const std::string& visible, uint32_t numero)
{
    if (visible.empty()) return numeroVersion(numero);
    return numeroVersion(numero) + " · " + (std::isdigit(static_cast<unsigned char>(visible[0])) ? "v" : "") + visible;
}

void trucos::abrir()
{
    brls::Application::pushView(new Ventana());
}
