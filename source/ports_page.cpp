#include "ventana_aviso.hpp"
#include "ports_page.hpp"

#include "donar_page.hpp"

#include <algorithm>
#include <condition_variable>
#include <sys/stat.h>
#include <cstring>
#include <cmath>
#include <ctime>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <thread>

#include "actividad.hpp"
#include "app_updates.hpp"
#include "bloqueo.hpp"
#include "cola.hpp"
#include "cola_page.hpp"
#include "confirm_page.hpp"
#include "constants.hpp"
#include "extract.hpp"
#include "forwarder.hpp"
#include "fs.hpp"
#include "download.hpp"
#include "list_download_tab.hpp"
#include "nsp_installer.hpp"
#include "openpak_tab.hpp"
#include "oqb_theme.hpp"
#include "progress_event.hpp"
#include "textos.hpp"
#include "utils.hpp"
#include "vista_oqb.hpp"
#include "worker_page.hpp"
#include "zip_vivo.hpp"
#include "current_cfw.hpp"
#include "pack_version.hpp"
#include "soporte.hpp"
#include <dirent.h>
#include <nanovg/stb_image.h>

// Táctil: un toque que equivale a apretar ese botón.
static void pulsar(int boton)
{
    brls::Application::onGamepadButtonPressed((char)boton, false);
}

namespace i18n = brls::i18n;
using namespace i18n::literals;

namespace {

    /* Las partes que empezaron a instalarse y no terminaron: su zip pudo quedar
       a medio descomprimir, asi que no cuentan como instaladas aunque esten sus
       archivos. Se anotan al empezar a bajarlas y se borran al terminar. */
    constexpr const char PENDIENTES[] = "/config/aio-switch-updater/ports_pendientes.json";

    std::set<std::string> leerPendientes()
    {
        std::set<std::string> out;
        std::ifstream f(PENDIENTES);
        if (!f) return out;
        const nlohmann::json j = nlohmann::json::parse(f, nullptr, false);
        if (j.is_array())
            for (const auto& u : j)
                if (u.is_string()) out.insert(u.get<std::string>());
        return out;
    }

    void marcarPendiente(const std::string& url, bool pendiente)
    {
        std::set<std::string> s = leerPendientes();
        if (pendiente ? !s.insert(url).second : !s.erase(url)) return;
        nlohmann::json j = nlohmann::json::array();
        for (const auto& u : s) j.push_back(u);
        fs::createTree("/config/aio-switch-updater/");
        std::ofstream f(PENDIENTES, std::ios::trunc);
        f << j.dump();
    }

    /* ---- Seguir donde quedo (7.4.0) ----
       ports_a_medias/<parte>.punto: hasta donde bajo ese zip (zip_vivo).
       ports_a_medias/trabajos.json: que port se estaba instalando y que partes
       le faltaban, para preguntar al abrir la app. */
    constexpr const char A_MEDIAS[] = "/config/aio-switch-updater/ports_a_medias/";

    std::string rutaPunto(const std::string& url)
    {
        u8 h[32];
        sha256CalculateHash(h, url.data(), url.size());
        char hex[17];
        for (int i = 0; i < 8; ++i) snprintf(hex + i * 2, 3, "%02x", h[i]);
        return std::string(A_MEDIAS) + hex + ".punto";
    }

    std::mutex trabajosCandado;  // los toca el hilo de la cola y la interfaz

    nlohmann::ordered_json leerTrabajos()
    {
        // El .tmp queda solo si se apago justo entre borrar el viejo y renombrar.
        std::ifstream f(std::string(A_MEDIAS) + "trabajos.json");
        if (!f) f.open(std::string(A_MEDIAS) + "trabajos.json.tmp");
        nlohmann::ordered_json j = f ? nlohmann::ordered_json::parse(f, nullptr, false) : nlohmann::ordered_json::object();
        return j.is_object() ? j : nlohmann::ordered_json::object();
    }

    void cambiarTrabajos(const std::function<void(nlohmann::ordered_json&)>& cambio)
    {
        std::lock_guard<std::mutex> l(trabajosCandado);
        nlohmann::ordered_json j = leerTrabajos();
        const std::string antes = j.dump();
        cambio(j);
        if (j.dump() == antes) return;
        fs::createTree(A_MEDIAS);
        const std::string ruta = std::string(A_MEDIAS) + "trabajos.json";
        std::error_code ec;
        if (j.empty()) {
            std::filesystem::remove(ruta, ec);
            return;
        }
        std::ofstream f(ruta + ".tmp", std::ios::trunc);
        f << j.dump();
        f.close();
        if (!f) return;
        std::filesystem::remove(ruta, ec);  // en la Switch no se renombra encima de otro
        std::filesystem::rename(ruta + ".tmp", ruta, ec);
    }

    std::vector<std::string> urlsDe(const nlohmann::ordered_json& trabajo, const char* clave)
    {
        std::vector<std::string> out;
        if (trabajo.is_object())
            if (const auto it = trabajo.find(clave); it != trabajo.end() && it->is_array())
                for (const auto& u : *it)
                    if (u.is_string()) out.push_back(u.get<std::string>());
        return out;
    }

    /* Lo que quedo a medias era reinstalar o actualizar un port que ya estaba:
       descartar no puede borrar el juego. */
    bool habiaAntes(const std::string& nombre)
    {
        std::lock_guard<std::mutex> l(trabajosCandado);
        const nlohmann::ordered_json j = leerTrabajos();
        const auto t = j.find(nombre);
        return t == j.end() || !t->is_object() || t->value("habia", true);  // sin saberlo, como si estuviera
    }

    void olvidarTrabajo(const std::string& nombre)
    {
        cambiarTrabajos([&nombre](nlohmann::ordered_json& j) { j.erase(nombre); });
    }

    long long bytesDe(const nlohmann::ordered_json& nxlinks, const std::string& url)
    {
        const auto all = nxlinks.find(appUpdates::NXLINKS_KEY);
        if (all == nxlinks.end() || !all->is_object()) return 0;
        const auto e = all->find(url);
        if (e == all->end() || !e->is_object()) return 0;
        const auto b = e->find("bytes");
        return b != e->end() && b->is_number_integer() ? b->get<long long>() : 0;
    }

    // En la misma unidad que «GB Disponibles» de la barra de abajo (GiB).
    // La entrada de app-versions.json de un zip (o nullptr).
    const nlohmann::ordered_json* versionDe(const nlohmann::ordered_json& nxlinks, const std::string& url)
    {
        const auto all = nxlinks.find(appUpdates::NXLINKS_KEY);
        if (all == nxlinks.end() || !all->is_object()) return nullptr;
        const auto e = all->find(url);
        return e != all->end() && e->is_object() ? &*e : nullptr;
    }

    // El primer .nro que el catalogo conoce de esta parte (aunque no este en la SD).
    /* La lista de archivos de cada zip de port, guardada en la SD (5.0.0): al
       eliminar un port hay que saber que trajo el y que traen los demas, y
       leerla por internet zip por zip tardaba mucho. Se guarda al instalar y la
       primera vez que se lee; el nombre lleva la fecha de la subida, asi un zip
       nuevo con la misma direccion no usa la lista vieja. */
    std::string rutaLista(const std::string& url, const std::string& fecha)
    {
        u8 h[32];
        const std::string clave = url + "|" + fecha;
        sha256CalculateHash(h, clave.data(), clave.size());
        char hex[17];
        for (int i = 0; i < 8; ++i) snprintf(hex + i * 2, 3, "%02x", h[i]);
        return std::string(CONFIG_PATH) + "ports_listas/" + hex + ".txt";
    }

    void guardarLista(const std::string& url, const std::string& fecha, const std::vector<std::string>& archivos)
    {
        std::error_code ec;
        std::filesystem::create_directories(std::string(CONFIG_PATH) + "ports_listas", ec);
        const std::string ruta = rutaLista(url, fecha);
        std::ofstream f(ruta + ".tmp", std::ios::trunc);
        for (const auto& a : archivos) f << a << "\n";
        f.close();
        if (f) std::filesystem::rename(ruta + ".tmp", ruta, ec);
    }

    bool leerLista(const std::string& url, const std::string& fecha, std::vector<std::string>& out)
    {
        std::ifstream f(rutaLista(url, fecha));
        if (!f) return false;
        std::string linea;
        while (std::getline(f, linea))
            if (!linea.empty()) out.push_back(linea);
        return !out.empty();
    }

    /* Lo mismo con el tamano de cada archivo (6.1.0): «Revisar archivos»
       compara con esto en la consola, sin internet. */
    void guardarTamanos(const std::string& url, const std::string& fecha, const zipvivo::Indice& idx)
    {
        std::error_code ec;
        std::filesystem::create_directories(std::string(CONFIG_PATH) + "ports_listas", ec);
        const std::string ruta = rutaLista(url, fecha) + ".tam";
        std::ofstream f(ruta + ".tmp", std::ios::trunc);
        for (const auto& e : idx.entradas)
            if (!e.nombre.empty() && e.nombre.back() != '/') f << e.descomprimido << "\t" << e.nombre << "\n";
        f.close();
        if (f) std::filesystem::rename(ruta + ".tmp", ruta, ec);
    }

    bool leerTamanos(const std::string& url, const std::string& fecha, std::vector<std::pair<std::string, std::uint64_t>>& out)
    {
        std::ifstream f(rutaLista(url, fecha) + ".tam");
        if (!f) return false;
        std::string linea;
        while (std::getline(f, linea)) {
            const auto tab = linea.find('\t');
            if (tab == std::string::npos || tab + 1 >= linea.size()) continue;
            out.emplace_back(linea.substr(tab + 1), std::strtoull(linea.c_str(), nullptr, 10));
        }
        return !out.empty();
    }

    std::vector<std::string> archivosDelIndice(const zipvivo::Indice& idx)
    {
        std::vector<std::string> out;
        for (const auto& e : idx.entradas)
            if (!e.nombre.empty() && e.nombre.back() != '/') out.push_back(e.nombre);
        return out;
    }

    std::string nroDe(const nlohmann::ordered_json& nxlinks, const std::string& url)
    {
        const auto* e = versionDe(nxlinks, url);
        if (!e) return "";
        const auto m = e->find("marcas");
        if (m == e->end() || !m->is_array()) return "";
        // La que se llama como su carpeta (t6game.nro en /switch/t6game/); si ninguna, la primera.
        std::string primera;
        for (const auto& r : *m) {
            if (!r.is_string()) continue;
            const std::string ruta = r.get<std::string>();
            std::string bajo = ruta;
            for (auto& c : bajo) c = std::tolower(static_cast<unsigned char>(c));
            if (bajo.size() <= 4 || bajo.compare(bajo.size() - 4, 4, ".nro") != 0) continue;
            if (primera.empty()) primera = ruta;
            const size_t barra = bajo.rfind('/');
            const size_t antes = barra == std::string::npos || barra == 0 ? std::string::npos : bajo.rfind('/', barra - 1);
            if (antes != std::string::npos && bajo.substr(antes + 1, barra - antes - 1) == bajo.substr(barra + 1, bajo.size() - barra - 5)) return ruta;
        }
        return primera;
    }

    double gb(long long bytes) { return bytes / 1073741824.0; }

    // Menos de 1 GB en MB: si no, un port chico decia «0.0 GB».
    std::string tamano(long long bytes)
    {
        if (bytes <= 0) return "";
        if (bytes < 1073741824LL) return fmt::format("{} MB", std::max<long long>(1, (bytes + 524288) / 1048576));
        return fmt::format("{:.1f} GB", gb(bytes));
    }

    std::string minusculas(std::string s)
    {
        for (auto& c : s) c = std::tolower(static_cast<unsigned char>(c));
        return s;
    }

    /* Para buscar (5.10.0): minusculas y sin tildes, asi «pokemon» encuentra
       «Pokémon». */
    std::string sinTildes(const std::string& s)
    {
        std::string out;
        for (size_t i = 0; i < s.size(); ++i) {
            const unsigned char c = s[i];
            if (c == 0xC3 && i + 1 < s.size()) {
                const unsigned char d = static_cast<unsigned char>(s[i + 1]) | 0x20;  // mayuscula -> minuscula
                const char* base = "aaaaaaaceeeeiiiidnooooo/ouuuuyty";
                if (d >= 0xA0 && d <= 0xBF) {
                    out += base[d - 0xA0];
                    ++i;
                    continue;
                }
            }
            out += std::tolower(c);
        }
        return out;
    }

    std::string textoDe(const nlohmann::ordered_json& o, const char* clave)
    {
        const auto it = o.find(clave);
        return it != o.end() && it->is_string() ? it->get<std::string>() : std::string{};
    }

    std::string cortar(NVGcontext* vg, const std::string& texto, float ancho)
    {
        if (ancho <= 0) return "";
        if (nvgTextBounds(vg, 0, 0, texto.c_str(), nullptr, nullptr) <= ancho) return texto;
        std::string s = texto;
        while (!s.empty()) {
            do s.pop_back();
            while (!s.empty() && (static_cast<unsigned char>(s.back()) & 0xC0) == 0x80);
            const std::string prueba = s + "…";
            if (nvgTextBounds(vg, 0, 0, prueba.c_str(), nullptr, nullptr) <= ancho) return prueba;
        }
        return "…";
    }

    void check(NVGcontext* vg, float cx, float cy, float r, NVGcolor fondo, NVGcolor trazo)
    {
        nvgBeginPath(vg);
        nvgCircle(vg, cx, cy, r);
        nvgFillColor(vg, fondo);
        nvgFill(vg);
        nvgBeginPath(vg);
        nvgMoveTo(vg, cx - r * 0.45f, cy + r * 0.02f);
        nvgLineTo(vg, cx - r * 0.1f, cy + r * 0.36f);
        nvgLineTo(vg, cx + r * 0.48f, cy - r * 0.32f);
        nvgStrokeColor(vg, trazo);
        nvgStrokeWidth(vg, r * 0.28f);
        nvgLineCap(vg, NVG_ROUND);
        nvgLineJoin(vg, NVG_ROUND);
        nvgStroke(vg);
    }

    double ahora()
    {
        return (double)armGetSystemTick() / (double)armGetSystemTickFreq();
    }

    // Una pildora de texto; devuelve su ancho.
    float pildora(NVGcontext* vg, float x, float cy, const std::string& t, float tam, NVGcolor fondo, NVGcolor color, float alto = 0)
    {
        nvgFontSize(vg, tam);
        const float w = nvgTextBounds(vg, 0, 0, t.c_str(), nullptr, nullptr) + tam * 1.1f;
        const float h = alto > 0 ? alto : tam * 1.75f;
        nvgBeginPath(vg);
        nvgRoundedRect(vg, x, cy - h / 2, w, h, h / 2);
        nvgFillColor(vg, fondo);
        nvgFill(vg);
        nvgFillColor(vg, color);
        nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
        nvgBeginPath(vg);
        nvgText(vg, x + w / 2, cy + 1, t.c_str(), nullptr);
        nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
        return w;
    }

    int crearPortada(NVGcontext* vg, const nlohmann::ordered_json& nxlinks, const ports::Port& p)
    {
        int img = 0;
        for (const auto& parte : p.partes) {
            const std::string ruta = appUpdates::rutaIcono(nxlinks, parte.url);
            if (!ruta.empty()) {
                img = nvgCreateImage(vg, ruta.c_str(), 0);
                if (img > 0) break;
            }
        }
        return img > 0 ? img : 0;
    }

    /* La portada difuminada, para el fondo de la ficha: se reduce a una grilla
       chica, se suaviza y al estirarla quedan solo las manchas de color. */
    constexpr int LADO_FONDO = 24;

    // La portada (RGBA) de la primera parte que la tenga. Se libera con stbi_image_free.
    unsigned char* leerPortada(const nlohmann::ordered_json& nxlinks, const std::vector<std::string>& urls, int& w, int& h)
    {
        int n = 0;
        for (const auto& url : urls) {
            const std::string ruta = appUpdates::rutaIcono(nxlinks, url);
            if (ruta.empty()) continue;
            if (unsigned char* img = stbi_load(ruta.c_str(), &w, &h, &n, 4)) return img;
        }
        return nullptr;
    }

    std::vector<std::string> urlsDePartes(const ports::Port& p)
    {
        std::vector<std::string> urls;
        for (const auto& parte : p.partes) urls.push_back(parte.url);
        return urls;
    }

    // Vacio si no hay portada.
    std::vector<unsigned char> calcularFondo(const nlohmann::ordered_json& nxlinks, const std::vector<std::string>& urls)
    {
        int w = 0, h = 0;
        unsigned char* img = leerPortada(nxlinks, urls, w, h);
        if (!img) return {};
        constexpr int G = LADO_FONDO;
        std::vector<float> a(G * G * 3, 0.0f), b(G * G * 3, 0.0f);
        for (int y = 0; y < G; ++y)
            for (int x = 0; x < G; ++x) {
                const int x0 = x * w / G, x1 = std::max(x0 + 1, (x + 1) * w / G), y0 = y * h / G, y1 = std::max(y0 + 1, (y + 1) * h / G);
                for (int j = y0; j < y1; ++j)
                    for (int i = x0; i < x1; ++i)
                        for (int c = 0; c < 3; ++c) a[(y * G + x) * 3 + c] += img[(j * w + i) * 4 + c] / (float)((x1 - x0) * (y1 - y0));
            }
        stbi_image_free(img);
        // Tres pasadas de promedio 3x3.
        for (int k = 0; k < 3; ++k) {
            for (int y = 0; y < G; ++y)
                for (int x = 0; x < G; ++x)
                    for (int c = 0; c < 3; ++c) {
                        float suma = 0.0f;
                        for (int dy = -1; dy <= 1; ++dy)
                            for (int dx = -1; dx <= 1; ++dx) suma += a[(std::clamp(y + dy, 0, G - 1) * G + std::clamp(x + dx, 0, G - 1)) * 3 + c];
                        b[(y * G + x) * 3 + c] = suma / 9.0f;
                    }
            a.swap(b);
        }
        std::vector<unsigned char> rgba(G * G * 4, 255);
        for (int i = 0; i < G * G; ++i)
            for (int c = 0; c < 3; ++c) rgba[i * 4 + c] = (unsigned char)std::clamp(a[i * 3 + c], 0.0f, 255.0f);
        return rgba;
    }

    int crearFondo(NVGcontext* vg, const nlohmann::ordered_json& nxlinks, const ports::Port& p)
    {
        const std::vector<unsigned char> rgba = calcularFondo(nxlinks, urlsDePartes(p));
        const int id = rgba.empty() ? 0 : nvgCreateImageRGBA(vg, LADO_FONDO, LADO_FONDO, 0, rgba.data());
        return id > 0 ? id : 0;
    }

    std::vector<ports::Port> leerPorts(const nlohmann::ordered_json& nxlinks)
    {
        std::vector<ports::Port> out;
        const std::set<std::string> pendientes = leerPendientes();
        util::LecturaSwitch lectura;  // /switch se lee una vez para todas las marcas
        const nlohmann::ordered_json registro = appUpdates::installed();
        /* "ports_nsp" (5.2.1): ports que son un NSP; van aparte para que las
           versiones anteriores, que no los saben instalar, no los vean. */
        for (const char* clave : {"ports", "ports_nsp"}) {
        const auto sec = nxlinks.find(clave);
        if (sec == nxlinks.end() || !sec->is_object()) continue;
        for (const auto& [nombre, datos] : sec->items()) {
            if (!datos.is_object()) continue;
            ports::Port p;
            p.nombre = nombre;
            p.bloqueo = bloqueo::de(nxlinks, "ports", nombre);
            const auto act = datos.find("actualizacion");
            p.actualizacion = act != datos.end() && act->is_boolean() && act->get<bool>();
            const auto fijo = datos.find("fijo");
            if (fijo != datos.end() && fijo->is_number_integer() && fijo->get<int>() > 0) p.fijo = fijo->get<int>();
            const auto dest = datos.find("destacado");
            p.destacado = dest != datos.end() && dest->is_boolean() && dest->get<bool>();
            const auto cred = datos.find("creditos");
            if (cred != datos.end() && cred->is_string()) p.creditos = cred->get<std::string>();
            const auto ver = datos.find("version");
            if (ver != datos.end() && ver->is_string()) p.version = ver->get<std::string>();
            const auto nota = datos.find("nota");
            if (nota != datos.end() && nota->is_string()) p.nota = nota->get<std::string>();
            const auto actz = datos.find("actualizado");
            if (actz != datos.end() && actz->is_string()) p.actualizado = actz->get<std::string>();
            /* "requisitos" (6.1.0): firmware minimo y si necesita overclock (los
               de Switch 2). La ficha avisa antes de bajar algo que no va a abrir. */
            if (const auto rq = datos.find("requisitos"); rq != datos.end() && rq->is_object()) {
                p.reqFirmware = textoDe(*rq, "firmware");
                const auto oc = rq->find("overclock");
                p.reqOverclock = oc != rq->end() && oc->is_boolean() && oc->get<bool>();
            }
            // Genero y saga (5.10.0), aparte en "ports_etiquetas" para no tocar "ports".
            if (const auto et = nxlinks.find("ports_etiquetas"); et != nxlinks.end() && et->is_object())
                if (const auto ps = et->find("ports"); ps != et->end() && ps->is_object())
                    if (const auto e = ps->find(nombre); e != ps->end() && e->is_object()) {
                        p.genero = textoDe(*e, "genero");
                        p.saga = textoDe(*e, "saga");
                    }
            const auto partes = datos.find("partes");
            if (partes == datos.end() || !partes->is_array()) continue;
            /* Con "secciones" (4.8.0, ports propios): cada una con sus partes,
               y en la ficha se marca que instalar. Si no, "partes" de siempre. */
            std::vector<std::pair<std::string, int>> urls;
            const auto secs = datos.find("secciones");
            if (secs != datos.end() && secs->is_array()) {
                for (const auto& sj : *secs) {
                    if (!sj.is_object() || !sj.contains("partes") || !sj["partes"].is_array()) continue;
                    ports::Seccion sec;
                    sec.nombre = sj.value("nombre", "");
                    sec.grupo = sj.contains("grupo") && sj["grupo"].is_string() ? sj["grupo"].get<std::string>() : "";
                    sec.opcional = sec.grupo.empty() && sj.value("opcional", false);
                    sec.marcada = sj.value("marcada", true);
                    const int idx = p.secciones.size();
                    p.secciones.push_back(sec);
                    for (const auto& u : sj["partes"])
                        if (u.is_string()) urls.emplace_back(u.get<std::string>(), idx);
                }
            }
            /* Accesos directos propios (4.8.1): Black Ops II tiene multijugador y
               zombis, cada uno con su app y su icono. */
            const auto acc = datos.find("accesos");
            if (acc != datos.end() && acc->is_array()) {
                for (const auto& a : *acc) {
                    if (!a.is_object() || !a.contains("nro") || !a["nro"].is_string()) continue;
                    const std::string nro = a["nro"].get<std::string>();
                    p.accesos.push_back(nro);
                    if (a.contains("icono") && a["icono"].is_string()) fwd::agregarIconoPropio(nro, a["icono"].get<std::string>());
                }
            }
            // "parches" (5.4.0): por zip nuevo, de que subidas viene y que archivos cambiaron.
            const auto parches = datos.find("parches");
            if (urls.empty()) {
                p.secciones.clear();
                for (const auto& u : *partes)
                    if (u.is_string()) urls.emplace_back(u.get<std::string>(), 0);
            }
            for (const auto& [url, sec] : urls) {
                ports::Parte parte;
                parte.url = url;
                parte.seccion = sec;
                parte.bytes = bytesDe(nxlinks, parte.url);
                if (const auto* e = versionDe(nxlinks, parte.url)) {
                    const auto d = e->find("descomprimido");
                    if (d != e->end() && d->is_number_integer()) parte.descomprimido = d->get<long long>();
                }
                parte.instalada = !pendientes.count(parte.url) && appUpdates::isInstalled(nxlinks, parte.url);
                if (zipvivo::Avance av; pendientes.count(parte.url) && zipvivo::leerAvance(rutaPunto(parte.url), av)) {
                    parte.bajado = av.bajado;
                    parte.deZip = av.total;
                    parte.enSd = av.enSd;
                }
                if (parches != datos.end() && parches->is_object() && parches->contains(parte.url)) {
                    const auto& pj = (*parches)[parte.url];
                    if (pj.is_object() && pj.contains("de") && pj["de"].is_array() && pj.contains("archivos") && pj["archivos"].is_array()) {
                        for (const auto& d : pj["de"])
                            if (d.is_string()) parte.parcheDe.push_back(d.get<std::string>());
                        for (const auto& f : pj["archivos"])
                            if (f.is_string() && !f.get<std::string>().empty()) parte.parcheArchivos.push_back(f.get<std::string>());
                        if (pj.contains("bytes") && pj["bytes"].is_number_integer()) parte.parcheBytes = pj["bytes"].get<long long>();
                    }
                }
                /* Con secciones, las partes comparten archivos (la actualizacion
                   reemplaza el .nro del juego; el espanol y el ingles son los
                   mismos archivos): cuentan solo si esta app las instalo. */
                if (!p.secciones.empty() && !(registro.is_object() && registro.contains(parte.url))) {
                    /* Juego base puesto a mano o por otra via (5.4.6): sus archivos
                       estan y no comparte con otra seccion, asi que cuenta. Si la
                       parte vino de otra subida ("parches"), es una actualizacion
                       y se bajan solo los archivos que cambiaron. Los idiomas y
                       opcionales siguen contando solo si esta app los instalo. */
                    const ports::Seccion& sc = p.secciones[sec];
                    const bool base = sc.grupo.empty() && !sc.opcional;
                    if (!base) parte.instalada = false;
                    else if (parte.instalada && !parte.parcheArchivos.empty()) {
                        parte.instalada = false;
                        parte.nueva = true;
                        parte.soloParche = true;
                    }
                }
                // Un NSP no deja archivos en la SD: cuenta si esta app lo instalo.
                if (nspInstaller::isNspUrl(parte.url)) parte.instalada = !pendientes.count(parte.url) && registro.is_object() && registro.contains(parte.url);
                /* Subida de nuevo despues de instalarla (5.3.0): falta, pero se
                   muestra como version nueva y se instala solo esa parte. */
                if (parte.instalada && !nspInstaller::isNspUrl(parte.url) && registro.is_object() && registro.contains(parte.url) &&
                    appUpdates::hasUpdate(nxlinks, registro, parte.url)) {
                    parte.instalada = false;
                    parte.nueva = true;
                }
                /* La subida cambio de nombre (5.4.0): si esta app instalo la de
                   antes y la nueva todavia no, es una actualizacion y basta con
                   bajar los archivos que cambiaron. */
                /* Un NSP que reemplaza a otro (6.1.0): el catalogo dice de cual
                   viene ("parches" sin archivos). Se instala entero, es chico. */
                const bool nspNuevo = nspInstaller::isNspUrl(parte.url) && !parte.parcheDe.empty();
                if ((!parte.parcheArchivos.empty() || nspNuevo) && !pendientes.count(parte.url) && registro.is_object() && !registro.contains(parte.url)) {
                    for (const auto& d : parte.parcheDe)
                        if (registro.contains(d) && !pendientes.count(d)) {
                            parte.instalada = false;
                            parte.nueva = true;
                            parte.soloParche = !nspNuevo;
                            break;
                        }
                }
                // Bloqueado: no se ofrece la version nueva; lo que tiene cuenta como instalado.
                if (p.bloqueo && parte.nueva) {
                    parte.instalada = true;
                    parte.nueva = parte.soloParche = false;
                }
                if (const auto* e = versionDe(nxlinks, parte.url)) {
                    const auto f = e->find("fecha");
                    if (f != e->end() && f->is_string() && f->get<std::string>() > p.fecha) p.fecha = f->get<std::string>();
                }
                /* El .nro y, si el catalogo lo trae, el icono del acceso directo
                   (la portada del port en JPEG de 256, el que acepta el HOME). */
                const std::string nro = nroDe(nxlinks, parte.url);
                if (!nro.empty()) {
                    if (p.nro.empty() && util::existeEnSd(nro)) p.nro = nro;
                    if (const auto* e = versionDe(nxlinks, parte.url)) {
                        const auto ic = e->find("icono_acceso");
                        if (ic != e->end() && ic->is_string()) fwd::agregarIconoPropio(nro, ic->get<std::string>());
                    }
                }
                p.partes.push_back(parte);
            }
            if (!p.partes.empty()) out.push_back(p);
        }
        }
        return out;
    }

}  // namespace

/* Lo que Ports lee de la SD, en su propio hilo: las portadas y la lista cuando
   termina una instalacion. Se hacia al dibujar y, con la SD ocupada por una
   descarga, pasar por la seccion dejaba la app quieta unos segundos. */
class CargaPorts
{
public:
    struct Imagen {
        std::string nombre;
        bool fondo = false;
        int w = 0, h = 0;
        std::vector<unsigned char> rgba;  // vacio: no tiene
    };

    explicit CargaPorts(const nlohmann::ordered_json& nxlinks) : nxlinks(nxlinks), hilo([this] { this->correr(); }) {}
    ~CargaPorts()
    {
        {
            std::lock_guard<std::mutex> l(this->m);
            this->cerrar = true;
        }
        this->aviso.notify_all();
        this->hilo.join();
    }

    // Una vez por port; lo ultimo que se pide (lo que esta a la vista) va primero.
    void pedir(const ports::Port& p, bool fondo)
    {
        if (!this->pedidas[fondo].insert(p.nombre).second) return;
        {
            std::lock_guard<std::mutex> l(this->m);
            this->pedidos.push_back({p.nombre, fondo, urlsDePartes(p)});
        }
        this->aviso.notify_one();
    }

    void pedirLista()
    {
        {
            std::lock_guard<std::mutex> l(this->m);
            this->quiereLista = true;
            this->hayLista = false;  // la que venia ya es vieja
        }
        this->aviso.notify_one();
    }

    bool sacarImagen(Imagen& out)
    {
        std::lock_guard<std::mutex> l(this->m);
        if (this->listas.empty()) return false;
        out = std::move(this->listas.back());
        this->listas.pop_back();
        return true;
    }

    bool sacarLista(std::vector<ports::Port>& out)
    {
        std::lock_guard<std::mutex> l(this->m);
        if (!this->hayLista) return false;
        this->hayLista = false;
        out = std::move(this->lista);
        return true;
    }

private:
    struct Pedido {
        std::string nombre;
        bool fondo;
        std::vector<std::string> urls;
    };

    void correr()
    {
        std::unique_lock<std::mutex> l(this->m);
        while (true) {
            this->aviso.wait(l, [this] { return this->cerrar || this->quiereLista || !this->pedidos.empty(); });
            if (this->cerrar) return;
            if (this->quiereLista) {
                this->quiereLista = false;
                l.unlock();
                std::vector<ports::Port> nueva = leerPorts(this->nxlinks);
                l.lock();
                if (this->quiereLista) continue;  // cambio algo mientras se leia
                this->lista = std::move(nueva);
                this->hayLista = true;
                continue;
            }
            const Pedido p = std::move(this->pedidos.back());
            this->pedidos.pop_back();
            l.unlock();
            Imagen im;
            im.nombre = p.nombre;
            im.fondo = p.fondo;
            if (p.fondo) {
                im.w = im.h = LADO_FONDO;
                im.rgba = calcularFondo(this->nxlinks, p.urls);
            }
            else if (unsigned char* img = leerPortada(this->nxlinks, p.urls, im.w, im.h)) {
                im.rgba.assign(img, img + (size_t)im.w * im.h * 4);
                stbi_image_free(img);
            }
            l.lock();
            this->listas.push_back(std::move(im));
        }
    }

    const nlohmann::ordered_json& nxlinks;  // el de la pagina: vive mas que esto
    std::set<std::string> pedidas[2];       // solo la interfaz
    std::mutex m;
    std::condition_variable aviso;
    bool cerrar = false, quiereLista = false, hayLista = false;
    std::vector<Pedido> pedidos;
    std::vector<Imagen> listas;
    std::vector<ports::Port> lista;
    std::thread hilo;  // al final: usa todo lo de arriba
};

namespace {

    NVGcolor celesteVersion() { return oqb::oscuro() ? nvgRGB(143, 211, 240) : nvgRGB(20, 100, 140); }

    // Las partes de un port, una por una: cuales estan, cuales faltan y cuales tienen version nueva.
    class PaginaPartes : public vista::VistaLista
    {
    public:
        // `marcada`: lo elegido en la ficha, por seccion (vacio si el port no tiene).
        PaginaPartes(const ports::Port& port, const std::vector<bool>& marcada) : nombre(port.nombre)
        {
            this->conFoco = false;
            const bool sinNada = port.estado() == 0;
            const bool todoNsp = std::all_of(port.partes.begin(), port.partes.end(), [](const ports::Parte& x) { return nspInstaller::isNspUrl(x.url); });
            std::map<int, int> van;
            int si = 0, hay = 0;
            for (const auto& x : port.partes) {
                const int numero = ++van[x.seccion];
                std::string titulo = fmt::format("menus/ports/parte"_i18n, numero);
                bool entra = true;
                if (port.conSecciones()) {
                    const auto& sc = port.secciones[x.seccion];
                    const std::string de = sc.grupo.empty() ? sc.nombre : sc.grupo + ": " + sc.nombre;
                    titulo = port.partesDe(x.seccion) > 1 ? de + "  ·  " + titulo : de;
                    entra = marcada[x.seccion];
                }
                if (!todoNsp && nspInstaller::isNspUrl(x.url)) titulo = "menus/ports/parte_home"_i18n;
                const long long pesa = x.soloParche && x.parcheBytes > 0 ? x.parcheBytes : x.bytes;
                const Estado e = x.instalada ? Esta : x.nueva ? Nueva : !entra ? NoVa : sinNada ? Pendiente : Falta;
                if (entra || x.instalada) {
                    ++hay;
                    si += x.instalada;
                }
                this->filas.push_back({titulo, pesa > 0 ? tamano(pesa) : "", e});
            }
            this->resumen = fmt::format("menus/ports/sec_de"_i18n, si, hay);
        }

    protected:
        int total() const override { return this->filas.size(); }

        void fila(const vista::Pincel& p, int i, float y, bool) override
        {
            const Fila& f = this->filas[i];
            const float cy = y + 30.0f;
            const NVGcolor coral = vista::Pincel::suave(OpenPakTab::colorAviso(), p.alfa), celeste = vista::Pincel::suave(celesteVersion(), p.alfa);
            const NVGcolor c = f.estado == Esta ? p.verde : f.estado == Falta ? coral : f.estado == Nueva ? celeste : p.tenue;
            if (f.estado == Esta) p.visto(146.0f, cy, 12.0f);
            else {
                p.borde(134.0f, cy - 12.0f, 24.0f, 24.0f, 12.0f, c, 2.0f);
                if (f.estado == Falta || f.estado == Nueva) p.punto(146.0f, cy, 4.5f, c);
            }
            p.izq(176.0f, cy, f.titulo, 20.0f, f.estado == NoVa ? p.tenue : p.texto, 600.0f);
            const std::string estado = f.estado == Esta       ? "menus/ports/instalada"_i18n
                                       : f.estado == Nueva     ? "menus/ports/estado_nueva"_i18n
                                       : f.estado == Falta     ? "menus/ports/falta"_i18n
                                       : f.estado == Pendiente ? "menus/ports/pendiente"_i18n
                                                               : "menus/ports/no_elegida"_i18n;
            p.der(1146.0f, cy, estado, 18.0f, c, 200.0f);
            p.der(930.0f, cy, f.pesa, 17.0f, p.tenue, 120.0f);
        }

        void pintar(const vista::Pincel& p) override
        {
            p.izq(130.0f, 128.0f, this->nombre, 28.0f, p.texto, 1020.0f);
            p.izq(130.0f, 164.0f, this->resumen, 18.0f, p.tenue, 1020.0f);
            this->lista(p, {130.0f, 200.0f, 1020.0f, 60.0f, 7});
        }

    private:
        enum Estado { Esta, Nueva, Falta, Pendiente, NoVa };
        struct Fila {
            std::string titulo, pesa;
            Estado estado;
        };
        const std::string nombre;
        std::string resumen;
        std::vector<Fila> filas;
    };

    /* La ficha: una carta con la portada, sus datos y lo que toca hacer; debajo, lo que
       trae (y lo que se puede elegir) y, si esta instalado, sus opciones. Todo se
       recorre con la cruceta; X, Y y - siguen siendo atajos. */
    class PortDetalle : public vista::Vista
    {
    public:
        PortDetalle(const nlohmann::ordered_json& nxlinks, const ports::Port& port, std::vector<int> aInstalar, long long necesita, long long libre)
            : nxlinks(nxlinks), port(port), aInstalar(std::move(aInstalar)), necesita(necesita), libre(libre), bajando(cola::idDe(port.nombre) != 0)
        {
            const int est = this->port.estado();
            bool algo = false, zips = false, traeNsp = false, medias = false;
            for (const auto& pt : this->port.partes) {
                const bool nsp = nspInstaller::isNspUrl(pt.url);
                /* Una parte con actualizacion pendiente sigue en la SD: el port se
                   puede eliminar igual (Asura's Wrath, 27-dic-2026). */
                algo = algo || pt.instalada || (pt.nueva && !nsp);
                zips = zips || (pt.instalada && !nsp && !this->port.bloqueo);  // revisar vuelve a bajar archivos
                traeNsp = traeNsp || nsp;
                if ((pt.instalada || pt.nueva) && !nsp) this->ocupa += pt.descomprimido > 0 ? pt.descomprimido : pt.bytes;
                medias = medias || pt.deZip > 0;
                if (!pt.instalada) this->ocupa += pt.enSd;
            }
            this->descarta = medias && !algo && !habiaAntes(this->port.nombre);
            /* Con secciones se elige que instalar. Lo obligatorio va siempre; de cada
               grupo, la instalada o la primera. Lo opcional, como diga el catalogo; en
               un port ya instalado, solo si se puso (no es que falte). */
            const int n = this->port.secciones.size();
            this->marcada.assign(n, false);
            std::map<std::string, int> elegido;
            for (int sec = 0; sec < n; ++sec) {
                const auto& s = this->port.secciones[sec];
                const int si = this->port.instaladasDe(sec);
                if (s.grupo.empty()) {
                    bool tiene = si > 0;
                    for (const auto& pt : this->port.partes) tiene = tiene || (pt.seccion == sec && pt.nueva);
                    this->marcada[sec] = !s.opcional || tiene || (est != 1 && s.marcada);
                    continue;
                }
                const bool completa = this->port.partesDe(sec) > 0 && si == this->port.partesDe(sec);
                const auto it = elegido.find(s.grupo);
                const bool antes = it != elegido.end() && this->port.instaladasDe(it->second) == this->port.partesDe(it->second);
                if (it == elegido.end() || (completa && !antes)) elegido[s.grupo] = sec;
            }
            for (const auto& [grupo, sec] : elegido) this->marcada[sec] = true;

            this->agruparContenido();
            /* Mientras baja o espera en la cola, la ficha solo lleva a su descarga:
               eliminar o descartar esperarian a que termine y borrarian el port. */
            if (!this->bajando) {
                if (algo || medias) this->prepararEliminar();
                if (algo) this->prepararNoAbre(zips);
                if (est == 1 && !(traeNsp && this->port.bloqueo)) this->prepararAcceso(traeNsp);
            }

            this->tecla(brls::Key::DUP, [this] { this->mover(0, -1); });
            this->tecla(brls::Key::DDOWN, [this] { this->mover(0, 1); });
            this->tecla(brls::Key::DLEFT, [this] { this->mover(-1, 0); });
            this->tecla(brls::Key::DRIGHT, [this] { this->mover(1, 0); });
            this->accion("menus/ports/elegir_a"_i18n, brls::Key::A, [this] {
                if (const Zona* z = this->actual()) this->tocarZona(z->id);
            });
            if (this->eliminarPort) this->tecla(brls::Key::X, [this] { this->eliminarPort(); });
            if (this->acceso) this->tecla(brls::Key::Y, [this] { this->acceso(); });
            if (this->noAbre) this->tecla(brls::Key::MINUS, [this] { this->noAbre(); });
            this->armar();
        }

        ~PortDetalle() override
        {
            for (int id : {this->port.imagen, this->fondoCarta})
                if (id > 0) nvgDeleteImage(brls::Application::getNVGContext(), id);
        }

    protected:
        void pintar(const vista::Pincel& p) override
        {
            if (this->port.imagen < 0) {
                this->port.imagen = crearPortada(p.vg, this->nxlinks, this->port);
                this->fondoCarta = crearFondo(p.vg, this->nxlinks, this->port);
            }
            if (const Zona* z = this->actual()) this->ayuda(brls::Key::A, z->ayuda);
            this->pintarCarta(p);

            // Lo que trae.
            const Medidas m = this->medidas();
            p.izq(82.0f, 374.0f, "menus/ports/contenido"_i18n, 17.0f, p.acento);
            for (size_t i = 0; i < this->fichas.size(); ++i) {
                const int fila = (int)i / 2 - this->primera;
                if (fila < 0 || fila >= m.visibles) continue;
                const float w = this->fichas.size() == 1 ? 1124.0f : 555.0f;
                this->pintarFicha(p, i, 78.0f + (i % 2) * 569.0f, 392.0f + fila * (m.alto + m.hueco), w, m.alto);
            }
            if (const int filas = this->filasContenido(); filas > m.visibles) {
                const float alto = m.visibles * (m.alto + m.hueco) - m.hueco;
                p.rect(1212.0f, 392.0f, 4.0f, alto, 2.0f, vista::Pincel::suave(p.tenue, 0.25f));
                p.rect(1212.0f, 392.0f + alto * this->primera / filas, 4.0f, alto * m.visibles / filas, 2.0f, p.tenue);
            }

            if (this->opciones.empty()) {
                const float y = 392.0f + std::min(this->filasContenido(), m.visibles) * (m.alto + m.hueco) + 20.0f;
                if (y < 632.0f && !this->parado()) p.izq(82.0f, y, "menus/ports/cancelar_instala"_i18n, 16.0f, p.tenue, 1120.0f);
                return;
            }
            p.izq(82.0f, m.yOpciones - 18.0f, "menus/ports/opciones"_i18n, 17.0f, p.acento);
            const float w = this->anchoOpcion();
            for (size_t i = 0; i < this->opciones.size(); ++i) {
                const Opcion& o = this->opciones[i];
                const float x = 78.0f + i * (w + 14.0f), y = m.yOpciones;
                const bool con = this->con(o.id);
                p.caja(x, y, w, m.altoOpcion, con);
                p.izq(x + 18.0f, y + m.altoOpcion * 0.35f, o.titulo, 19.0f, o.peligro ? p.rojo : con ? p.acento : p.texto, w - 36.0f);
                p.izq(x + 18.0f, y + m.altoOpcion * 0.70f, o.detalle, 15.0f, o.aviso ? this->coral(p) : p.tenue, w - 36.0f);
                this->toque(x, y, w, m.altoOpcion, [this, id = o.id] { this->tocarZona(id); });
            }
        }

    private:
        // Algo que se puede elegir. `fila`: 0 el boton, 1.. el contenido, 1000 las opciones.
        struct Zona {
            std::string id;
            int fila;
            float centro;
            std::string ayuda;
            std::function<void()> hacer;
        };
        struct Opcion {
            std::string id, titulo, detalle;
            bool aviso, peligro;
        };
        struct Ficha {
            enum Tipo { Todo, Fija, Opcional, Grupo, Requisitos } tipo;
            std::vector<int> secciones;
        };
        struct Medidas {
            float alto, hueco;
            int visibles;
            float yOpciones, altoOpcion;
        };

        NVGcolor coral(const vista::Pincel& p) const { return vista::Pincel::suave(OpenPakTab::colorAviso(), p.alfa); }
        bool con(const std::string& id) const { return this->elegida == id; }
        int filasContenido() const { return ((int)this->fichas.size() + 1) / 2; }
        float anchoOpcion() const { return (1124.0f - 14.0f * (this->opciones.size() - 1)) / this->opciones.size(); }

        Medidas medidas() const
        {
            const int filas = this->filasContenido();
            if (this->opciones.empty()) return {72.0f, 10.0f, 3, 0.0f, 0.0f};
            if (filas < 2) return {72.0f, 14.0f, 1, 510.0f, 74.0f};
            return {62.0f, 8.0f, 2, 562.0f, 66.0f};
        }

        const Zona* actual() const
        {
            for (const Zona& z : this->zonas)
                if (z.id == this->elegida) return &z;
            return this->zonas.empty() ? nullptr : &this->zonas.front();
        }

        void elegir(const Zona& z)
        {
            this->elegida = z.id;
            // Si el contenido no entra entero, se desplaza hasta lo elegido.
            if (z.fila > 0 && z.fila < 1000) {
                const int fila = z.fila - 1, visibles = this->medidas().visibles;
                this->primera = std::clamp(this->primera, fila - visibles + 1, fila);
            }
        }

        void mover(int dx, int dy)
        {
            const Zona* de = this->actual();
            if (!de) return;
            const Zona* a = nullptr;
            for (const Zona& z : this->zonas) {
                if (&z == de) continue;
                if (dy) {
                    if ((z.fila - de->fila) * dy <= 0) continue;
                    const int lejos = std::abs(z.fila - de->fila), mejor = a ? std::abs(a->fila - de->fila) : 0;
                    if (!a || lejos < mejor || (lejos == mejor && std::abs(z.centro - de->centro) < std::abs(a->centro - de->centro))) a = &z;
                }
                else if (z.fila == de->fila && (z.centro - de->centro) * dx > 0 && (!a || std::abs(z.centro - de->centro) < std::abs(a->centro - de->centro)))
                    a = &z;
            }
            if (a) this->elegir(*a);
        }

        // La elige y hace lo suyo. Copia: al hacerlo se rearman las zonas o se cierra la ficha.
        void tocarZona(const std::string& id)
        {
            for (const Zona& z : this->zonas)
                if (z.id == id) {
                    const std::function<void()> hacer = z.hacer;
                    this->elegir(z);
                    if (hacer) hacer();
                    return;
                }
        }

        void agruparContenido()
        {
            if (!this->port.conSecciones()) this->fichas.push_back({Ficha::Todo, {0}});
            std::map<std::string, size_t> grupos;
            for (int sec = 0; sec < (int)this->port.secciones.size(); ++sec) {
                if (this->port.partesDe(sec) == 0) continue;
                const auto& s = this->port.secciones[sec];
                if (s.grupo.empty()) this->fichas.push_back({s.opcional ? Ficha::Opcional : Ficha::Fija, {sec}});
                else if (const auto it = grupos.find(s.grupo); it != grupos.end()) this->fichas[it->second].secciones.push_back(sec);
                else {
                    grupos[s.grupo] = this->fichas.size();
                    this->fichas.push_back({Ficha::Grupo, {sec}});
                }
            }
            if (!this->port.reqFirmware.empty() || this->port.reqOverclock) this->fichas.push_back({Ficha::Requisitos, {}});
        }

        // Lo que se puede elegir ahora. Se rehace al marcar algo: el boton aparece o se va.
        void armar()
        {
            const bool boton = this->conBoton();
            this->opciones.clear();
            if (this->noAbre) this->opciones.push_back({"no_abre", "menus/ports/no_abre"_i18n, this->port.bloqueo ? "menus/bloqueo/no_abre_sub"_i18n : "menus/ports/no_abre_sub"_i18n, false, false});
            if (this->acceso) this->opciones.push_back({"acceso", "menus/ports/acceso_directo"_i18n, "menus/ports/acceso_sub"_i18n, false, false});
            if (!boton && !this->port.bloqueo) {
                const long long nec = this->espacio(), baja = this->pesoBajar();
                const bool falta = nec > 0 && this->libre >= 0 && nec > this->libre;
                this->opciones.push_back({"reinstalar", "menus/ports/boton_reinstalar"_i18n,
                                          falta      ? fmt::format("menus/ports/faltan_sd"_i18n, tamano(nec - this->libre))
                                          : baja > 0 ? fmt::format("menus/ports/reinstalar_sub"_i18n, tamano(baja))
                                                     : "menus/ports/reinstalar_sub_sin"_i18n,
                                          falta, false});
            }
            if (this->eliminarPort)
                this->opciones.push_back({"eliminar", this->descarta ? "menus/ports/descartar"_i18n : "menus/ports/eliminar"_i18n,
                                          this->descarta  ? fmt::format("menus/ports/descartar_sub"_i18n, tamano(this->ocupa))
                                          : this->ocupa > 0 ? fmt::format("menus/ports/eliminar_sub"_i18n, tamano(this->ocupa)) : "menus/ports/eliminar_sub_sin"_i18n, false, true});

            this->zonas.clear();
            if (boton) this->zonas.push_back({"boton", 0, 482.0f, this->textoBoton(), [this] { this->instalar(); }});
            const bool todas = this->filasContenido() > this->medidas().visibles;  // para poder llegar a las de abajo
            for (size_t i = 0; i < this->fichas.size(); ++i) {
                const Ficha& f = this->fichas[i];
                const bool cambia = f.tipo == Ficha::Opcional || (f.tipo == Ficha::Grupo && f.secciones.size() > 1);
                const bool partes = this->conPartes(f);
                if (!cambia && !partes && !todas) continue;
                this->zonas.push_back({"ficha" + std::to_string(i), 1 + (int)i / 2, this->fichas.size() == 1 ? 640.0f : 355.0f + (i % 2) * 569.0f,
                                       cambia ? "menus/ports/cambiar"_i18n : partes ? "menus/ports/ver_partes"_i18n : "",
                                       cambia   ? std::function<void()>([this, i] { this->cambiar(i); })
                                       : partes ? std::function<void()>([this] { vista::abrir("menus/ports/partes_titulo"_i18n, new PaginaPartes(this->port, this->marcada)); })
                                                : nullptr});
            }
            for (size_t i = 0; i < this->opciones.size(); ++i) {
                const std::string id = this->opciones[i].id;
                this->zonas.push_back({id, 1000, 78.0f + i * (this->anchoOpcion() + 14.0f) + this->anchoOpcion() / 2, "menus/ports/elegir_a"_i18n,
                                       id == "no_abre"      ? this->noAbre
                                       : id == "acceso"     ? this->acceso
                                       : id == "eliminar"   ? this->eliminarPort
                                                            : std::function<void()>([this] { this->instalar(); })});
            }
            // Al abrir, en el boton; ya instalado, en la primera opcion.
            const bool sigue = std::any_of(this->zonas.begin(), this->zonas.end(), [this](const Zona& z) { return z.id == this->elegida; });
            if (!sigue) this->elegida = boton ? "boton" : this->opciones.front().id;
            this->primera = std::clamp(this->primera, 0, std::max(0, this->filasContenido() - this->medidas().visibles));
        }

        // El juego en varias partes: se abre para ver cuales estan.
        bool conPartes(const Ficha& f) const { return (f.tipo == Ficha::Todo || f.tipo == Ficha::Fija) && this->port.partesDe(f.secciones[0]) > 1; }

        void cambiar(size_t i)
        {
            const Ficha& f = this->fichas[i];
            if (f.tipo == Ficha::Opcional) {
                this->marcada[f.secciones[0]] = !this->marcada[f.secciones[0]];
                this->armar();
            }
            else
                this->poner(i, (this->elegidaDe(f) + 1) % f.secciones.size());
        }

        // De un grupo se elige una sola.
        void poner(size_t i, size_t cual)
        {
            const Ficha& f = this->fichas[i];
            for (size_t k = 0; k < f.secciones.size(); ++k) this->marcada[f.secciones[k]] = k == cual;
            this->armar();
        }

        size_t elegidaDe(const Ficha& f) const
        {
            for (size_t k = 0; k < f.secciones.size(); ++k)
                if (this->marcada[f.secciones[k]]) return k;
            return 0;
        }

        void pintarCarta(const vista::Pincel& p)
        {
            const float X = 78.0f, Y = 104.0f, W = 1124.0f, H = 246.0f;
            // La portada, muy difuminada, de fondo.
            if (this->fondoCarta > 0) {
                nvgBeginPath(p.vg);
                nvgRoundedRect(p.vg, X, Y, W, H, 20.0f);
                nvgFillPaint(p.vg, nvgImagePattern(p.vg, X, Y - W * 0.34f, W, W, 0, this->fondoCarta, p.alfa));
                nvgFill(p.vg);
                p.rect(X, Y, W, H, 20.0f, vista::Pincel::suave(oqb::oscuro() ? nvgRGBA(8, 8, 12, 173) : nvgRGBA(252, 252, 254, 190), p.alfa));
            }
            else
                p.rect(X, Y, W, H, 20.0f, vista::Pincel::suave(oqb::tarjeta(), p.alfa));
            p.borde(X, Y, W, H, 20.0f, vista::Pincel::suave(oqb::velo(75), p.alfa), 1.5f);

            const float lado = 206.0f;
            nvgBeginPath(p.vg);
            nvgRoundedRect(p.vg, X + 20.0f, Y + 20.0f, lado, lado, 16.0f);
            if (this->port.imagen > 0) nvgFillPaint(p.vg, nvgImagePattern(p.vg, X + 20.0f, Y + 20.0f, lado, lado, 0, this->port.imagen, p.alfa));
            else nvgFillColor(p.vg, vista::Pincel::suave(oqb::velo(30), p.alfa));
            nvgFill(p.vg);

            const float x = X + 254.0f, der = X + W - 22.0f;
            const int est = this->port.estado();
            const bool nueva = this->port.versionNueva();

            // Quien lo hizo, a la derecha, y el nombre en lo que queda.
            float ancho = der - x;
            if (!this->port.creditos.empty()) ancho -= p.der(der, Y + 48.0f, fmt::format("menus/ports/creditos"_i18n, this->port.creditos), 14.0f, p.claro, 260.0f) + 24.0f;
            if (const int grande = vista::letraGrande(p.vg); grande >= 0) {
                nvgSave(p.vg);
                nvgFontFaceId(p.vg, grande);
                nvgFontSize(p.vg, 58.0f);
                const float mide = nvgTextBounds(p.vg, 0, 0, this->port.nombre.c_str(), nullptr, nullptr);
                if (mide > ancho) nvgFontSize(p.vg, 58.0f * ancho / mide);
                nvgFillColor(p.vg, p.texto);
                nvgTextAlign(p.vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
                nvgBeginPath(p.vg);
                nvgText(p.vg, x, Y + 50.0f, this->port.nombre.c_str(), nullptr);
                nvgRestore(p.vg);
            }
            else
                p.izq(x, Y + 48.0f, this->port.nombre, 34.0f, p.texto, ancho);

            // Sus datos, en pildoras.
            const NVGcolor celeste = vista::Pincel::suave(celesteVersion(), p.alfa);
            float cx = x;
            const auto dato = [&](const std::string& t, NVGcolor c, bool visto = false) {
                const float antes = visto ? 34.0f : 13.0f, w = antes + p.mide(t, 15.0f) + 13.0f;
                if (cx + w > der) return;
                p.rect(cx, Y + 84.0f, w, 32.0f, 16.0f, vista::Pincel::suave(oqb::oscuro() ? nvgRGBA(20, 20, 24, 150) : nvgRGBA(255, 255, 255, 170), p.alfa));
                p.borde(cx, Y + 84.0f, w, 32.0f, 16.0f, vista::Pincel::suave(oqb::velo(55), p.alfa), 1.0f);
                if (visto) p.visto(cx + 20.0f, Y + 100.0f, 8.0f);
                p.izq(cx + antes, Y + 101.0f, t, 15.0f, c, w);
                cx += w + 9.0f;
            };
            if (this->bajando) dato("menus/ports/estado_en_cola"_i18n, celeste);
            else if (nueva) dato("menus/ports/estado_nueva"_i18n, celeste);
            else if (est == 1) dato("menus/ports/estado_si"_i18n, p.verde, true);
            else if (const std::string va = this->port.dondeQuedo(); !va.empty()) dato(fmt::format("menus/ports/estado_medias_va"_i18n, va), this->coral(p));
            else if (est == 2) dato("menus/ports/estado_medias"_i18n, this->coral(p));
            else dato("menus/ports/estado_no"_i18n, p.texto);
            if (this->port.actualizacion) dato("menus/ports/actualizacion"_i18n, celeste);
            if (const long long pesa = this->pesoTotal(); pesa > 0) dato(tamano(pesa), p.texto);
            if (!this->port.version.empty()) dato(fmt::format("menus/ports/version"_i18n, this->port.version), p.texto);
            if (this->port.recienActualizado()) dato("menus/ports/actualizado"_i18n, p.texto);

            // "nota" del catalogo: como abrirlo para que corra bien o en que estado esta.
            const std::string nota = this->port.bloqueo          ? this->port.bloqueo.motivo + " " + "menus/bloqueo/por_ahora"_i18n
                                     : !this->port.nota.empty()  ? this->port.nota
                                     : this->port.actualizacion ? "menus/ports/explica_actualizacion"_i18n
                                                                 : "";
            if (!nota.empty()) {
                const float paso = 20.0f;
                float tam = 15.0f;
                if (p.parrafo(0, 0, nota, tam, p.texto, der - x, paso, false) > 2.5f * paso) tam = 13.5f;
                p.parrafo(x, Y + 126.0f, nota, tam, this->port.bloqueo ? vista::Pincel::suave(oqb::doradoTexto(), p.alfa) : this->coral(p), der - x, paso);
            }

            if (!this->conBoton()) {
                const float y = nota.empty() ? Y + 154.0f : Y + 188.0f;
                if (this->acceso) {
                    p.izq(x, y, "menus/ports/abrir_home"_i18n, 20.0f, p.texto, der - x);
                    p.izq(x, y + 29.0f, "menus/ports/abrir_home_sub"_i18n, 16.0f, p.claro, der - x);
                }
                return;
            }

            // El boton, y si entra en la SD.
            const std::string t = this->textoBoton();
            const float bw = std::max(300.0f, p.mide(t, 21.0f) + 80.0f), by = Y + 174.0f, bh = 52.0f;
            const bool parado = this->parado();  // bloqueado: con borde, y al tocarlo dice por que
            if (parado) p.borde(x, by, bw, bh, bh / 2, vista::Pincel::suave(oqb::velo(110), p.alfa), 1.5f);
            else p.rect(x, by, bw, bh, bh / 2, p.fuerte);
            if (this->con("boton")) p.borde(x - 6.0f, by - 6.0f, bw + 12.0f, bh + 12.0f, bh / 2 + 6.0f, p.texto, 2.5f);
            p.centro(x + bw / 2, by + bh / 2 + 1.0f, t, 21.0f, parado ? p.texto : p.sobreAcento, bw - 30.0f);
            this->toque(x, by, bw, bh, [this] { this->tocarZona("boton"); });
            const long long nec = this->espacio();
            if (nec > 0 && this->libre >= 0 && !this->bajando && !parado) {
                const bool cabe = nec <= this->libre;
                const float ex = x + bw + 40.0f, ew = der - ex;
                const long long de = std::max(nec, this->libre), va = std::min(nec, this->libre);
                const NVGcolor c = cabe ? p.verde : this->coral(p);
                const float ocupado = p.der(der, by + 12.0f, fmt::format(cabe ? "menus/ports/usa_de"_i18n : "menus/ports/hay_de"_i18n, tamano(va), tamano(de)), 14.0f, p.claro, ew * 0.6f);
                p.izq(ex, by + 12.0f, cabe ? "menus/ports/cabe_sd"_i18n : fmt::format("menus/ports/faltan_sd"_i18n, tamano(nec - this->libre)), 16.0f, c, ew - ocupado - 14.0f);
                p.rect(ex, by + 30.0f, ew, 12.0f, 6.0f, vista::Pincel::suave(oqb::velo(40), p.alfa));
                if (de > 0) p.rect(ex, by + 30.0f, std::max(12.0f, ew * (float)((double)va / de)), 12.0f, 6.0f, c);
            }
        }

        void pintarFicha(const vista::Pincel& p, size_t i, float x, float y, float w, float h)
        {
            const Ficha& f = this->fichas[i];
            const std::string id = "ficha" + std::to_string(i);
            const bool con = this->con(id);
            const float arriba = y + h * 0.35f, abajo = y + h * 0.71f, medio = y + h / 2 + 1.0f;
            float der = x + w - 20.0f;
            p.caja(x, y, w, h, con);
            const NVGcolor titulo = con ? p.acento : p.texto;

            if (f.tipo == Ficha::Requisitos) {
                const bool corto = ports::firmwareCorto(this->port);
                std::string r;
                if (!this->port.reqFirmware.empty()) r = fmt::format("menus/ports/req_firmware"_i18n, this->port.reqFirmware);
                if (this->port.reqOverclock) r += (r.empty() ? "" : " · ") + "menus/ports/req_overclock"_i18n;
                p.izq(x + 20.0f, arriba, r, 19.0f, titulo, w - 40.0f);
                p.izq(x + 20.0f, abajo, corto ? "menus/ports/req_corto"_i18n : this->port.reqFirmware.empty() ? "" : "menus/ports/req_bien"_i18n, 15.0f, corto ? p.rojo : p.tenue, w - 40.0f);
                return;
            }

            const size_t cual = f.tipo == Ficha::Grupo ? this->elegidaDe(f) : 0;
            const int sec = f.secciones[cual], n = this->port.partesDe(sec), si = this->port.instaladasDe(sec);
            const long long pesa = this->port.totalDe(sec);
            std::string detalle = n > 1 ? fmt::format("menus/ports/n_partes"_i18n, n) : "";
            if (pesa > 0) detalle += (detalle.empty() ? "" : "  ·  ") + tamano(pesa);
            bool nueva = false;
            for (const auto& pt : this->port.partes) nueva = nueva || (pt.seccion == sec && pt.nueva);
            const std::string estado = nueva    ? "menus/ports/estado_nueva"_i18n
                                       : si == n ? "menus/ports/completo"_i18n
                                       : si > 0  ? fmt::format("menus/ports/sec_de"_i18n, si, n)
                                                 : "";
            const NVGcolor color = nueva ? vista::Pincel::suave(celesteVersion(), p.alfa) : si < n ? this->coral(p) : p.verde;

            if (f.tipo == Ficha::Grupo) {
                const auto& nombreGrupo = this->port.secciones[sec].grupo;
                // El selector, si los nombres entran; si no, el elegido y cuantos hay.
                std::vector<float> anchos;
                float suma = 6.0f;
                for (int s : f.secciones) {
                    anchos.push_back(p.mide(this->port.secciones[s].nombre, 16.0f) + 44.0f);
                    suma += anchos.back();
                }
                const bool entra = suma < w * 0.62f;
                const float queda = w - 40.0f - (entra ? suma + 14.0f : 90.0f);
                if (entra) {
                    if (!estado.empty()) detalle = estado + (detalle.empty() ? "" : "  ·  " + detalle);
                    p.izq(x + 20.0f, arriba, nombreGrupo, 19.0f, titulo, queda);
                    p.izq(x + 20.0f, abajo, detalle, 15.0f, p.tenue, queda);
                    float sx = der - suma;
                    p.rect(sx, medio - 21.0f, suma, 40.0f, 20.0f, vista::Pincel::suave(oqb::velo(26), p.alfa));
                    sx += 3.0f;
                    for (size_t k = 0; k < f.secciones.size(); ++k) {
                        if (k == cual) p.rect(sx, medio - 18.0f, anchos[k], 34.0f, 17.0f, p.fuerte);
                        p.centro(sx + anchos[k] / 2, medio, this->port.secciones[f.secciones[k]].nombre, 16.0f, k == cual ? p.sobreAcento : p.tenue, anchos[k]);
                        sx += anchos[k];
                    }
                    sx = der - suma + 3.0f;
                    this->toque(x, y, w, h, [this, id] { this->tocarZona(id); });
                    for (size_t k = 0; k < f.secciones.size(); ++k) {
                        this->toque(sx, medio - 21.0f, anchos[k], 40.0f, [this, i, k, id] {
                            this->elegida = id;
                            this->poner(i, k);
                        });
                        sx += anchos[k];
                    }
                }
                else {
                    p.izq(x + 20.0f, arriba, nombreGrupo + ": " + this->port.secciones[sec].nombre, 19.0f, titulo, queda);
                    p.izq(x + 20.0f, abajo, detalle, 15.0f, p.tenue, queda);
                    p.der(der, medio, fmt::format("{} / {}", cual + 1, f.secciones.size()), 16.0f, p.acento, 80.0f);
                    this->toque(x, y, w, h, [this, id] { this->tocarZona(id); });
                }
                return;
            }

            const std::string nombre = f.tipo == Ficha::Todo ? (this->port.actualizacion ? "menus/ports/actualizacion"_i18n : "menus/ports/juego_completo"_i18n)
                                                              : this->port.secciones[sec].nombre;
            p.izq(x + 20.0f, arriba, nombre, 19.0f, titulo, w * 0.55f);
            if (f.tipo == Ficha::Opcional) {
                if (!estado.empty()) detalle = estado + (detalle.empty() ? "" : "  ·  " + detalle);
                p.izq(x + 20.0f, abajo, detalle, 15.0f, p.tenue, w - 110.0f);
                p.interruptor(der, medio, this->marcada[sec]);
                this->toque(x, y, w, h, [this, id] { this->tocarZona(id); });
                return;
            }
            p.izq(x + 20.0f, abajo, detalle, 15.0f, p.tenue, w * 0.55f);
            if (this->conPartes(f)) {
                // La flecha: se abre la lista de partes.
                nvgBeginPath(p.vg);
                nvgMoveTo(p.vg, der - 6.0f, medio - 8.0f);
                nvgLineTo(p.vg, der + 2.0f, medio - 1.0f);
                nvgLineTo(p.vg, der - 6.0f, medio + 6.0f);
                nvgStrokeColor(p.vg, con ? p.acento : p.tenue);
                nvgStrokeWidth(p.vg, 2.2f);
                nvgLineCap(p.vg, NVG_ROUND);
                nvgLineJoin(p.vg, NVG_ROUND);
                nvgStroke(p.vg);
                der -= 24.0f;
                this->toque(x, y, w, h, [this, id] { this->tocarZona(id); });
            }
            const float ocupa = p.der(der, medio, estado.empty() ? "menus/ports/incluido"_i18n : estado, 16.0f, estado.empty() ? p.tenue : color, w * 0.4f);
            // En varias partes: un tramo por parte, los instalados llenos.
            if (n > 1) {
                const float bx = x + (w < 600.0f ? 250.0f : 340.0f), bw = der - ocupa - 26.0f - bx, tramo = (bw - 6.0f * (n - 1)) / n;
                int k = 0;
                for (const auto& pt : this->port.partes)
                    if (pt.seccion == sec && tramo > 2.0f) p.rect(bx + k++ * (tramo + 6.0f), medio - 5.0f, tramo, 8.0f, 4.0f, pt.instalada ? p.verde : pt.nueva ? color : vista::Pincel::suave(oqb::velo(40), p.alfa));
            }
        }

        // Instala lo elegido (o todo de nuevo), si entra.
        void instalar()
        {
            if (this->bajando) {
                // Si termino mientras se miraba la ficha, no se vuelve a bajar: se abre la cola.
                brls::Application::popView(brls::ViewAnimation::FADE, [nombre = this->port.nombre] {
                    const int id = cola::idDe(nombre);
                    if (!id) {
                        ColaPage::abrir();
                        return;
                    }
                    brls::StagedAppletFrame* frame = new MarcoEtapas();
                    frame->setTitle(nombre);
                    frame->addStage(WorkerPage::deCola(frame, [id] { return id; }, true));
                    frame->addStage((new ConfirmPage_Done(frame, "menus/common/all_done"_i18n))->returnToList());
                    brls::Application::pushView(frame);
                });
                return;
            }
            if (this->parado()) {
                bloqueo::avisar(this->port.nombre, this->port.bloqueo);
                return;
            }
            const std::vector<int> partes = this->seleccion();
            if (partes.empty() || this->avisarFirmware()) return;
            const long long nec = this->espacio();
            if (nec > 0 && this->libre >= 0 && nec > this->libre) {
                VentanaAviso* d = new VentanaAviso(fmt::format("menus/ports/sin_espacio"_i18n, tamano(nec), tamano(this->libre)));
                d->addButton("menus/common/ok"_i18n, [d](brls::View*) { d->close(); });
                d->open();
                return;
            }
            brls::Application::popView(brls::ViewAnimation::FADE, [nx = this->nxlinks, p = this->copia(), partes] { ports::instalar(nx, p, partes); });
        }

        /* Firmware mas viejo que el que pide el port: se avisa una vez antes de
           bajarlo (A otra vez instala igual). */
        bool avisarFirmware()
        {
            if (this->firmwareAvisado || !ports::firmwareCorto(this->port)) return false;
            this->firmwareAvisado = true;
            char ver[16];
            const u32 h = hosversionGet();
            std::snprintf(ver, sizeof(ver), "%u.%u.%u", HOSVER_MAJOR(h), HOSVER_MINOR(h), HOSVER_MICRO(h));
            VentanaAviso* d = new VentanaAviso(fmt::format("menus/ports/firmware_corto"_i18n, this->port.reqFirmware, ver));
            d->addButton("menus/common/ok"_i18n, [d](brls::View*) { d->close(); });
            d->open();
            return true;
        }

        // El port sin su textura, que es de esta ficha.
        ports::Port copia() const
        {
            ports::Port p = this->port;
            p.imagen = -1;
            return p;
        }

        // Instalado (aunque sea a medias): se elimina, con confirmacion.
        void prepararEliminar()
        {
            this->eliminarPort = [nx = this->nxlinks, p = this->copia(), descarta = this->descarta] {
                VentanaAviso* d = new VentanaAviso(descarta ? fmt::format("menus/ports/descartar_pregunta"_i18n, p.nombre)
                                                            : fmt::format("menus/ports/eliminar_pregunta"_i18n, p.nombre));
                d->addButton("menus/common/cancel"_i18n, [d](brls::View*) { d->close(); });
                d->addButton(descarta ? "menus/ports/descartar"_i18n : "menus/ports/eliminar"_i18n, [d, nx, p](brls::View*) {
                    d->close([nx, p] { brls::Application::popView(brls::ViewAnimation::FADE, [nx, p] { ports::eliminar(nx, p); }); });
                });
                d->peligro(1);
                d->open();
            };
        }

        /* ¿No abre? (6.1.0): revisar los archivos (los compara con sus zips y baja otra
           vez lo que falte o este cortado) o mandar un reporte con los registros.
           Dos botones (se cancela con B): el Dialog de borealis con tres dañaba la
           memoria y la app se cerraba al elegir (20-dic-2026). */
        void prepararNoAbre(bool zips)
        {
            this->noAbre = [nx = this->nxlinks, p = this->copia(), zips] {
                if (!zips) {
                    ports::reportar(nx, p);
                    return;
                }
                VentanaAviso* d = new VentanaAviso(fmt::format("menus/ports/no_abre_pregunta"_i18n, p.nombre));
                d->addButton("menus/ports/revisar"_i18n, [d, nx, p](brls::View*) {
                    d->close([nx, p] { brls::Application::popView(brls::ViewAnimation::FADE, [nx, p] { ports::revisar(nx, p); }); });
                });
                d->addButton("menus/ports/reportar"_i18n, [d, nx, p](brls::View*) {
                    d->close([nx, p] { ports::reportar(nx, p); });
                });
                d->setCancelable(true);
                d->open();
            };
        }

        /* Vuelve a poner su entrada en el menu HOME. Con su propio NSP (5.4.5) se
           instala solo ese; si no, se crea el acceso directo. El juego no se baja. */
        void prepararAcceso(bool traeNsp)
        {
            if (traeNsp) {
                std::vector<int> nsps;
                for (int i = 0; i < (int)this->port.partes.size(); ++i)
                    if (nspInstaller::isNspUrl(this->port.partes[i].url)) nsps.push_back(i);
                this->acceso = [nx = this->nxlinks, p = this->copia(), nsps] { ports::instalar(nx, p, nsps); };
                return;
            }
            const std::vector<std::string> nros = !this->port.accesos.empty() ? this->port.accesos
                                                  : !this->port.nro.empty()   ? std::vector<std::string>{this->port.nro}
                                                                              : std::vector<std::string>{};
            if (nros.empty()) return;
            this->acceso = [nros, nombre = this->port.nombre] {
                brls::StagedAppletFrame* frame = new MarcoEtapas();
                frame->setTitle(nombre);
                ListDownloadTab::addForwarderStages(frame, nros);
                brls::Application::pushView(frame);
            };
        }

        // Las partes a instalar: de lo marcado, lo que falta; si ya esta todo, todo de nuevo.
        std::vector<int> seleccion() const
        {
            if (!this->port.conSecciones()) return this->aInstalar;
            std::vector<int> faltan, todas;
            for (int i = 0; i < (int)this->port.partes.size(); ++i) {
                if (!this->marcada[this->port.partes[i].seccion]) continue;
                todas.push_back(i);
                if (!this->port.partes[i].instalada) faltan.push_back(i);
            }
            return faltan.empty() ? todas : faltan;
        }

        // Lo que ocupa en la SD lo que se va a instalar (0 si no se sabe).
        long long espacio() const
        {
            if (!this->port.conSecciones()) return this->necesita;
            long long n = 0;
            for (int i : this->seleccion()) {
                const auto& p = this->port.partes[i];
                if (p.soloParche) continue;  // unos pocos archivos: lo revisa la instalacion
                const long long b = p.descomprimido > 0 ? p.descomprimido : p.bytes;
                if (b <= 0) return 0;
                n += std::max(0LL, b - p.enSd);
            }
            return n;
        }

        // Lo que se baja (0 si no se sabe).
        long long pesoBajar() const
        {
            long long n = 0;
            for (int i : this->seleccion()) {
                const auto& p = this->port.partes[i];
                const long long b = p.soloParche ? p.parcheBytes : p.bytes;
                if (b <= 0) return 0;
                n += p.soloParche ? b : std::max(0LL, b - p.bajado);
            }
            return n;
        }

        // Todo lo marcado (0 si no se sabe).
        long long pesoTotal() const
        {
            if (!this->port.conSecciones()) return this->port.totalDe(0);
            long long n = 0;
            for (const auto& p : this->port.partes) {
                if (!this->marcada[p.seccion]) continue;
                if (p.bytes <= 0) return 0;
                n += p.bytes;
            }
            return n;
        }

        // Lo marcado: 0 nada instalado, 1 todo, 2 a medias.
        int estadoMarcado() const
        {
            if (!this->port.conSecciones()) return this->port.estado();
            int n = 0, si = 0;
            bool medias = false;
            for (const auto& p : this->port.partes)
                if (this->marcada[p.seccion]) {
                    ++n;
                    si += p.instalada;
                    medias = medias || p.deZip > 0;
                }
            return si == n && n > 0 ? 1 : si > 0 || medias ? 2 : 0;
        }

        // Falta algo de lo elegido: la carta lleva el boton.
        bool conBoton() const { return this->bajando || this->estadoMarcado() != 1; }

        // Bloqueado por el catalogo. Si ya estaba bajando, la ficha sigue llevando a su descarga.
        bool parado() const { return this->port.bloqueo && !this->bajando; }

        std::string textoBoton() const
        {
            if (this->bajando) return "menus/ports/boton_ver_descarga"_i18n;
            if (this->parado()) return this->port.bloqueo.etiqueta;
            const int e = this->estadoMarcado();
            const long long baja = this->pesoBajar();
            const std::vector<int> elegidas = this->seleccion();
            const bool sigue = std::any_of(elegidas.begin(), elegidas.end(), [this](int i) { return this->port.partes[i].deZip > 0; });
            const std::string t = sigue                               ? "menus/ports/boton_continuar"_i18n
                                  : e != 1 && this->port.versionNueva() ? "menus/ports/boton_actualizar"_i18n
                                  : e == 2                           ? "menus/ports/boton_faltan"_i18n
                                                                     : "menus/ports/boton_una"_i18n;
            return baja > 0 ? t + " · " + tamano(baja) : t;
        }

        const nlohmann::ordered_json nxlinks;
        ports::Port port;
        const std::vector<int> aInstalar;
        const long long necesita, libre;
        const bool bajando;  // al abrir la ficha ya estaba en la cola
        long long ocupa = 0;
        int fondoCarta = 0;
        bool firmwareAvisado = false;
        bool descarta = false;  // nunca termino de instalarse: se descarta, no se elimina
        std::vector<bool> marcada;
        std::vector<Ficha> fichas;
        std::vector<Opcion> opciones;
        std::vector<Zona> zonas;
        std::string elegida;
        int primera = 0;  // la primera fila del contenido que se ve
        std::function<void()> eliminarPort, acceso, noAbre;
    };

}  // namespace

namespace ports {

    long long Port::total() const
    {
        long long t = 0;
        for (const auto& p : this->partes) {
            if (p.bytes <= 0) return 0;  // sin medir: mejor no dar un total a medias
            t += p.bytes;
        }
        return t;
    }

    int Port::partesDe(int seccion) const
    {
        return std::count_if(this->partes.begin(), this->partes.end(), [seccion](const Parte& p) { return p.seccion == seccion; });
    }

    int Port::instaladasDe(int seccion) const
    {
        return std::count_if(this->partes.begin(), this->partes.end(), [seccion](const Parte& p) { return p.seccion == seccion && p.instalada; });
    }

    long long Port::totalDe(int seccion) const
    {
        long long t = 0;
        for (const auto& p : this->partes) {
            if (p.seccion != seccion) continue;
            if (p.bytes <= 0) return 0;
            t += p.bytes;
        }
        return t;
    }

    int Port::instaladas() const { return this->instaladasDe(0); }

    std::vector<int> Port::partesActualizacion() const
    {
        std::vector<int> out;
        for (int i = 0; i < (int)this->partes.size(); ++i)
            if (this->partes[i].nueva) out.push_back(i);
        return out;
    }

    long long Port::bytesActualizacion() const
    {
        long long t = 0;
        for (const auto& p : this->partes) {
            if (!p.nueva) continue;
            const long long b = p.soloParche ? p.parcheBytes : p.bytes;
            if (b <= 0) return 0;  // alguna sin medir: no se dice un total que no es
            t += b;
        }
        return t;
    }

    bool Port::versionNueva() const
    {
        for (const auto& p : this->partes)
            if (p.nueva) return true;
        return false;
    }

    bool Port::recienActualizado() const
    {
        int a = 0, m = 0, d = 0;
        if (this->actualizado.size() < 10 || std::sscanf(this->actualizado.c_str(), "%d-%d-%d", &a, &m, &d) != 3) return false;
        std::tm t{};
        t.tm_year = a - 1900;
        t.tm_mon = m - 1;
        t.tm_mday = d;
        t.tm_hour = 12;
        const std::time_t cuando = std::mktime(&t), ahora = std::time(nullptr);
        return cuando != (std::time_t)-1 && ahora >= cuando - 86400 && ahora - cuando <= 15 * 86400;
    }

    int Port::estado() const
    {
        if (this->conSecciones()) {
            /* Instalado: todo lo obligatorio y una de cada grupo. A medias: algo
               instalado. Lo opcional (DLC, actualizacion) no cuenta. */
            bool algo = this->porcentaje() >= 0, completo = true;
            std::set<std::string> gruposCon, grupos;
            for (int sec = 0; sec < (int)this->secciones.size(); ++sec) {
                const int n = this->partesDe(sec), si = this->instaladasDe(sec);
                algo |= si > 0;
                const auto& s = this->secciones[sec];
                if (!s.grupo.empty()) {
                    grupos.insert(s.grupo);
                    if (n > 0 && si == n) gruposCon.insert(s.grupo);
                }
                else if (!s.opcional && si < n)
                    completo = false;
            }
            if (gruposCon.size() < grupos.size()) completo = false;
            return completo && algo ? 1 : algo ? 2 : 0;
        }
        const int n = this->instaladas();
        return n == 0 ? (this->porcentaje() >= 0 ? 2 : 0) : (n == this->partesDe(0) ? 1 : 2);
    }

    int Port::porcentaje() const
    {
        double hay = 0, total = 0;
        bool medias = false;
        for (const auto& p : this->partes) {
            // Un DLC o el otro idioma cuentan solo si se pusieron.
            const bool aparte = this->conSecciones() && (this->secciones[p.seccion].opcional || !this->secciones[p.seccion].grupo.empty());
            if (aparte && !p.instalada && p.deZip <= 0) continue;
            medias = medias || (p.deZip > 0 && !p.instalada);
            const double pesa = p.bytes > 0 ? p.bytes : p.deZip;
            total += pesa;
            hay += p.instalada ? pesa : std::min<double>(p.bajado, pesa);
        }
        return !medias || total <= 0 ? -1 : std::clamp((int)(hay * 100 / total), 0, 99);
    }

    /* Por donde quedo, con el mismo porcentaje que la pantalla de descarga: el
       de la parte. En varias partes dice cual; el total va aparte, en GB. */
    std::string Port::dondeQuedo() const
    {
        for (int i = 0; i < (int)this->partes.size(); ++i) {
            const Parte& p = this->partes[i];
            if (p.instalada || p.deZip <= 0) continue;
            const int va = std::clamp((int)(p.bajado * 100.0 / p.deZip), 0, 99), de = this->partesDe(p.seccion);
            int n = 0;
            for (int j = 0; j <= i; ++j) n += this->partes[j].seccion == p.seccion;
            return de > 1 ? fmt::format("menus/ports/parte_va"_i18n, n, de, va) : fmt::format("{} %", va);
        }
        return "";
    }

    std::string Port::cuantoLleva() const
    {
        long long hay = 0, total = 0;
        for (const auto& p : this->partes) {
            const bool aparte = this->conSecciones() && (this->secciones[p.seccion].opcional || !this->secciones[p.seccion].grupo.empty());
            if (aparte && !p.instalada && p.deZip <= 0) continue;
            if (p.bytes <= 0) return "";  // sin medir: mejor no dar un total a medias
            total += p.bytes;
            hay += p.instalada ? p.bytes : std::min(p.bajado, p.bytes);
        }
        return hay > 0 && total > 0 ? fmt::format("menus/ports/lleva"_i18n, tamano(hay), tamano(total)) : "";
    }

    bool disponible(const nlohmann::ordered_json& nxlinks)
    {
        const auto sec = nxlinks.find("ports");
        return sec != nxlinks.end() && sec->is_object() && !sec->empty();
    }

    /* Las etapas que instalan esas partes, una detras de otra, y al final el
       acceso directo. Al terminar una parte de un grupo (Espanol / Ingles), las
       otras del grupo dejan de contar como instaladas: sus archivos se pisaron. */
    static std::vector<cola::Paso> pasosDe(const nlohmann::ordered_json& nxlinks, const Port& port, const std::vector<int>& aInstalar, std::shared_ptr<std::string> nroPath, std::shared_ptr<bool> nuevo)
    {
        std::vector<cola::Paso> pasos;
        const int total = aInstalar.size();
        (void)total;
        for (int k = 0; k < total; ++k) {
            const int i = aInstalar[k];
            const std::string url = port.partes[i].url;
            /* Sin fecha (el catalogo de fechas todavia no tiene esta subida:
               GitHub lo sirve con unos minutos de cache) la parte no quedaba
               registrada y seguia como faltante: vale la hora de ahora. */
            std::string fecha = appUpdates::published(nxlinks, url);
            if (fecha.empty()) {
                char b[32];
                const std::time_t t = std::time(nullptr);
                std::strftime(b, sizeof(b), "%Y-%m-%dT%H:%M:%SZ", std::gmtime(&t));
                fecha = b;
            }
            const bool varias = port.partes.size() > 1;
            std::string titulo = varias ? fmt::format("menus/ports/bajando"_i18n, i + 1, port.partes.size()) : "menus/ports/bajando_una"_i18n;
            if (port.conSecciones()) {
                const int sec = port.partes[i].seccion;
                int n = 0, de = port.partesDe(sec);
                for (int j = 0; j <= i; ++j) n += port.partes[j].seccion == sec;
                const ports::Seccion& sc = port.secciones[sec];
                const std::string nombreSec = sc.grupo.empty() ? sc.nombre : sc.grupo + ": " + sc.nombre;
                titulo = de > 1 ? fmt::format("menus/ports/bajando_seccion"_i18n, nombreSec, n, de) : fmt::format("menus/ports/bajando_seccion_una"_i18n, nombreSec);
            }
            /* Una sola etapa por parte: se baja y se escribe en su lugar a la
               vez, sin guardar el zip (zip_vivo). Si el zip no se deja leer
               asi, el camino de siempre: bajarlo entero y descomprimirlo. */
            // Las partes de las otras secciones del mismo grupo (se pisan).
            std::vector<std::string> pisadas;
            if (port.conSecciones() && !port.secciones[port.partes[i].seccion].grupo.empty()) {
                const std::string& g = port.secciones[port.partes[i].seccion].grupo;
                for (const auto& otra : port.partes)
                    if (otra.seccion != port.partes[i].seccion && port.secciones[otra.seccion].grupo == g) pisadas.push_back(otra.url);
            }
            const bool soloParche = port.partes[i].soloParche;
            const std::vector<std::string> parcheArchivos = port.partes[i].parcheArchivos, parcheDe = port.partes[i].parcheDe;
            const std::string nombre = port.nombre;
            std::vector<std::string> faltan;
            for (int j = k; j < total; ++j) faltan.push_back(port.partes[aInstalar[j]].url);
            const bool habia = std::any_of(port.partes.begin(), port.partes.end(), [](const Parte& x) { return x.instalada || x.nueva; });
            const std::function<void()> instalarla = [url, fecha, nroPath, titulo, pisadas, soloParche, parcheArchivos, parcheDe]() {
                actividad::paso(titulo);
                marcarPendiente(url, true);
                if (nspInstaller::isNspUrl(url)) {
                    // Un NSP: se instala mientras baja, sin guardarlo en la SD.
                    Result r = 0;
                    const long c = nspInstaller::bajarEInstalar(url, &r);
                    ProgressEvent::instance().setStatusCode(c == 200 ? 0 : (c ? c : STATUS_DOWNLOAD_FAILED));
                    if (c == 200 && R_FAILED(r)) ProgressEvent::instance().setStatusCode(STATUS_EXTRACT_FAILED);
                    if (ProgressEvent::instance().getStatusCode() <= 399 && !ProgressEvent::instance().getInterupt()) {
                        appUpdates::recordInstalled(url, fecha);
                        marcarPendiente(url, false);
                        for (const auto& u : parcheDe) appUpdates::forgetInstalled(u);
                    }
                    return;
                }
                zipvivo::Indice idx = zipvivo::leerIndice(url);
                /* Justo sin red: se insiste un rato, en vez de pasar a bajar el
                   zip entero (que no se puede retomar). */
                for (const int s : {1, 2, 4, 8, 15, 30, 30, 30}) {
                    if (idx.apto || !idx.sinRed) break;
                    actividad::paso(actividad::texto("reintentando"));
                    for (int i = 0; i < s * 10 && !ProgressEvent::instance().getInterupt(); ++i) svcSleepThread(100'000'000ull);
                    if (ProgressEvent::instance().getInterupt()) return;
                    idx = zipvivo::leerIndice(url);
                }
                if (!idx.apto && idx.sinRed) {
                    ProgressEvent::instance().setStatusCode(std::filesystem::exists(rutaPunto(url)) ? STATUS_PORT_A_MEDIAS : STATUS_DOWNLOAD_FAILED);
                    return;
                }
                if (!idx.entradas.empty()) {
                    guardarLista(url, fecha, archivosDelIndice(idx));
                    guardarTamanos(url, fecha, idx);
                }
                /* Actualizacion (5.4.0): solo los archivos que cambiaron. Si algo
                   no se puede, se instala la parte entera como siempre. */
                if (soloParche && idx.apto) {
                    brls::Logger::info("ports: {} solo {} archivos", url, parcheArchivos.size());
                    if (nroPath->empty() && !idx.nro.empty()) *nroPath = idx.nro;
                    const long c = zipvivo::instalarSolo(url, idx, parcheArchivos);
                    if (c == 200 && !ProgressEvent::instance().getInterupt()) {
                        ProgressEvent::instance().setStatusCode(0);
                        appUpdates::recordInstalled(url, fecha);
                        marcarPendiente(url, false);
                        for (const auto& u : parcheDe) appUpdates::forgetInstalled(u);
                        for (const auto& u : pisadas) appUpdates::forgetInstalled(u);
                        return;
                    }
                    brls::Logger::info("ports: {} sin parche ({}); se instala entera", url, c);
                    if (ProgressEvent::instance().getInterupt()) return;
                }
                if (idx.apto) {
                    if (nroPath->empty() && !idx.nro.empty()) *nroPath = idx.nro;
                    fs::createTree(A_MEDIAS);
                    const long c = zipvivo::instalar(url, idx, rutaPunto(url));
                    zipvivo::Avance av;
                    // Se corto, pero quedo guardado: se dice, para que no parezca perdido.
                    const bool medias = c == STATUS_DOWNLOAD_FAILED && zipvivo::leerAvance(rutaPunto(url), av) && av.bajado > 0;
                    ProgressEvent::instance().setStatusCode(c == 200 ? 0 : medias ? STATUS_PORT_A_MEDIAS : c);
                }
                else {
                    brls::Logger::info("ports: {} sin instalar en vivo ({}); se baja el zip", url, idx.motivo);
                    util::downloadArchive(url, contentType::apps);
                    if (ProgressEvent::instance().getStatusCode() <= 399) {
                        if (util::isArchive(CUSTOM_FILENAME)) {
                            const std::string wrapper = extract::detectWrapperDir(CUSTOM_FILENAME);
                            const std::string nro = extract::findNroInArchive(CUSTOM_FILENAME, ROOT_PATH, wrapper);
                            if (nroPath->empty() && !nro.empty()) *nroPath = nro;
                        }
                        util::extractArchive(contentType::apps);
                    }
                    // El zip ocupa lo mismo que el juego: no se deja en la SD.
                    std::error_code ec;
                    std::filesystem::remove(CUSTOM_FILENAME, ec);
                }
                if (ProgressEvent::instance().getStatusCode() <= 399 && !ProgressEvent::instance().getInterupt()) {
                    appUpdates::recordInstalled(url, fecha);
                    marcarPendiente(url, false);
                    for (const auto& u : pisadas) appUpdates::forgetInstalled(u);
                    for (const auto& u : parcheDe) appUpdates::forgetInstalled(u);
                }
            };
            pasos.push_back({titulo, [nombre, url, faltan, habia, nuevo, instalarla]() {
                cambiarTrabajos([&](nlohmann::ordered_json& j) {
                    // Al retomar vale lo que habia antes del primer intento.
                    const bool antes = j.contains(nombre) && j[nombre].is_object() ? j[nombre].value("habia", habia) : habia;
                    *nuevo = !antes;
                    j[nombre] = {{"faltan", faltan}, {"habia", antes}, {"avisado", false}};
                });
                instalarla();
                if (leerPendientes().count(url)) {
                    appUpdates::avisarInstalacion();  // que se vea hasta donde quedo
                    return;
                }
                zipvivo::olvidar(rutaPunto(url));
                cambiarTrabajos([&](nlohmann::ordered_json& j) {
                    std::vector<std::string> quedan(faltan.begin() + 1, faltan.end());
                    if (quedan.empty()) j.erase(nombre);
                    else j[nombre]["faltan"] = quedan;
                });
            }});
        }
        return pasos;
    }

    void abrir(const nlohmann::ordered_json& nxlinks, const Port& port)
    {
        // Completo: se reinstala todo. Si no, solo lo que falta, en orden.
        std::vector<int> aInstalar;
        for (int i = 0; i < (int)port.partes.size(); ++i)
            if (port.estado() == 1 || !port.partes[i].instalada) aInstalar.push_back(i);

        /* Espacio: lo que ocupa descomprimido lo que se va a instalar (se
           instala mientras baja, sin el zip). Si el catalogo aun no tiene el
           tamano descomprimido, el del zip; sin ninguno no se calcula (al
           instalar igual se revisa parte por parte). */
        long long necesita = 0;
        for (int i : aInstalar) {
            if (port.partes[i].soloParche) continue;  // unos pocos archivos: lo revisa la instalacion
            long long b = port.partes[i].descomprimido > 0 ? port.partes[i].descomprimido : port.partes[i].bytes;
            if (b <= 0) {
                necesita = 0;
                break;
            }
            necesita += std::max(0LL, b - port.partes[i].enSd);
        }
        s64 libre = -1;
        if (R_FAILED(fs::getFreeStorageSD(libre))) libre = -1;
        // Lo que ya esta en la cola va a ocupar su parte (5.0.0).
        if (libre >= 0) libre = std::max<s64>(0, libre - cola::reservado());

        brls::StagedAppletFrame* frame = new MarcoEtapas();
        frame->setTitle("menus/ports/ficha"_i18n);
        Port copia = port;
        copia.imagen = -1;  // la ficha crea su propia textura
        frame->addStage(new PortDetalle(nxlinks, copia, aInstalar, necesita, libre));
        brls::Application::pushView(frame);
    }

    namespace {
        std::string minusculas(std::string t)
        {
            std::transform(t.begin(), t.end(), t.begin(), [](unsigned char c) { return std::tolower(c); });
            return t;
        }

        /* Lo que un port nunca debe borrar aunque su zip lo traiga. retroarch/:
           los ports de PS1 traen el nucleo y las BIOS, que comparten RetroArch y
           los demas ports (re1.zip, 26-nov-2026). */
        bool intocable(const std::string& ruta)
        {
            const std::string r = minusculas(ruta);
            for (const char* p : {"retroarch/", "switch/retroarch/", "bootloader/", "emummc/", "nintendo/", "atmosphere/package3", "atmosphere/stratosphere", "atmosphere/config", "atmosphere/hosts", "atmosphere/kips", "hbmenu.nro", "payload.bin", "boot.dat", "boot.ini"})
                if (r.rfind(p, 0) == 0) return true;
            return r.find("..") != std::string::npos;
        }

        // Carpetas que se dejan aunque queden vacias.
        bool carpetaFija(const std::string& rel)
        {
            const std::string r = minusculas(rel);
            if (r.find('/') == std::string::npos) return true;  // las de la raiz: switch, atmosphere, config...
            return r == "atmosphere/contents" || r == "switch/.overlays" || r == "atmosphere/exefs_patches";
        }

        std::vector<std::string> archivosDe(const nlohmann::ordered_json& nxlinks, const std::string& url, bool& ok)
        {
            std::vector<std::string> out;
            const std::string fecha = appUpdates::published(nxlinks, url);
            if (leerLista(url, fecha, out)) return out;  // guardada: sin internet
            const zipvivo::Indice idx = zipvivo::leerIndice(url);
            if (idx.entradas.empty()) {
                ok = false;
                return out;
            }
            out = archivosDelIndice(idx);
            guardarLista(url, fecha, out);
            return out;
        }
    }  // namespace

    std::vector<std::string> archivosDeZip(const nlohmann::ordered_json& nxlinks, const std::string& url, bool& ok) { return archivosDe(nxlinks, url, ok); }
    bool rutaIntocable(const std::string& rel) { return intocable(rel); }
    bool carpetaQueSeQueda(const std::string& rel) { return carpetaFija(rel); }

    void eliminar(const nlohmann::ordered_json& nxlinks, const Port& port)
    {
        brls::StagedAppletFrame* frame = new MarcoEtapas();
        frame->setTitle(port.nombre);
        auto resultado = std::make_shared<std::string>();
        frame->addStage(new WorkerPage(frame, "menus/ports/eliminando"_i18n, [nxlinks, port, resultado]() {
            auto& progress = ProgressEvent::instance();
            actividad::paso(fmt::format("menus/ports/eliminando_de"_i18n, port.nombre));

            /* Cada paso se ve en la barra y en la cascada: leer las listas por
               internet tarda, y sin nada en pantalla parecia atascado. */
            const std::vector<ports::Port> todos = leerPorts(nxlinks);
            int lecturas = 0;
            for (const auto& otro : todos)
                if (otro.nombre != port.nombre)
                    for (const auto& pt : otro.partes) lecturas += pt.instalada;
            lecturas += port.partes.size();
            progress.setTotalSteps(lecturas + 1);
            progress.setStep(0);

            // Lo que traen los otros ports instalados se queda (archivos compartidos).
            std::set<std::string> deOtros;
            for (const auto& otro : todos) {
                if (otro.nombre == port.nombre) continue;
                for (const auto& pt : otro.partes) {
                    if (!(pt.instalada || pt.nueva) || nspInstaller::isNspUrl(pt.url)) continue;
                    actividad::paso(fmt::format("menus/ports/revisando_comparte"_i18n, otro.nombre));
                    bool ok = true;
                    for (const auto& f : archivosDe(nxlinks, pt.url, ok)) deOtros.insert(minusculas(f));
                    progress.incrementStep(1);
                }
            }

            std::set<std::string> archivos;
            int sinIndice = 0;
            bool hayNsp = false;
            for (const auto& pt : port.partes) {
                if (nspInstaller::isNspUrl(pt.url)) {
                    hayNsp = true;
                    progress.incrementStep(1);
                    continue;
                }
                actividad::paso(fmt::format("menus/ports/leyendo_lista"_i18n, port.nombre));
                bool ok = true;
                for (const auto& f : archivosDe(nxlinks, pt.url, ok)) archivos.insert(f);
                if (!ok) ++sinIndice;
                progress.incrementStep(1);
            }

            // Ahora el borrado, archivo por archivo.
            progress.setTotalSteps(archivos.size() + 1);
            progress.setStep(0);
            std::set<std::string> carpetas;
            int borrados = 0;
            for (const auto& rel : archivos) {
                progress.incrementStep(1);
                if (intocable(rel) || deOtros.count(minusculas(rel))) continue;
                std::error_code ec;
                if (std::filesystem::remove(std::string(ROOT_PATH) + rel, ec)) {
                    ++borrados;
                    actividad::paso(fmt::format("menus/ports/borrando"_i18n, "/" + rel));
                }
                for (size_t p = rel.rfind('/'); p != std::string::npos && p > 0; p = rel.rfind('/', p - 1)) carpetas.insert(rel.substr(0, p));
            }
            // Las carpetas que quedaron vacias, de la mas honda a la de arriba.
            std::vector<std::string> orden(carpetas.begin(), carpetas.end());
            std::sort(orden.begin(), orden.end(), [](const std::string& a, const std::string& b) { return std::count(a.begin(), a.end(), '/') > std::count(b.begin(), b.end(), '/'); });
            for (const auto& c : orden) {
                if (carpetaFija(c)) continue;
                std::error_code ec;
                if (std::filesystem::is_empty(std::string(ROOT_PATH) + c, ec) && !ec) std::filesystem::remove(std::string(ROOT_PATH) + c, ec);
            }

            // Sus accesos directos del menu HOME.
            std::vector<std::string> nros = port.accesos;
            if (!port.nro.empty()) nros.push_back(port.nro);
            for (const auto& pt : port.partes) {
                const std::string n = nroDe(nxlinks, pt.url);
                if (!n.empty()) nros.push_back(n);
            }
            for (const auto& n : nros) {
                const std::string archivo = n.substr(n.rfind('/') + 1);
                for (const auto& cand : util::nroCandidatePaths(archivo)) fwd::remove(cand);
                fwd::remove(n);
            }

            // Mientras no se pudo leer algun indice, se queda marcado como instalado
            // para poder intentarlo de nuevo.
            if (sinIndice == 0) {
                for (const auto& pt : port.partes) {
                    appUpdates::forgetInstalled(pt.url);
                    marcarPendiente(pt.url, false);
                    zipvivo::olvidar(rutaPunto(pt.url));
                }
                olvidarTrabajo(port.nombre);
                *resultado = hayNsp ? fmt::format("menus/ports/eliminado_nsp"_i18n, port.nombre) : fmt::format("menus/ports/eliminado"_i18n, port.nombre);
            }
            else
                *resultado = "menus/ports/eliminar_sin_red"_i18n;
            // Que la lista de Ports se vuelva a leer al volver (si no, seguía saliendo como instalado).
            appUpdates::avisarInstalacion();
            (void)borrados;
            progress.setStep(progress.getMax());
        }));
        frame->addStage((new ConfirmPage_Deferred(frame, resultado))->returnToList());
        brls::Application::pushView(frame);
    }

    bool firmwareCorto(const Port& port)
    {
        if (port.reqFirmware.empty()) return false;
        int a = 0, b = 0, c = 0;
        if (std::sscanf(port.reqFirmware.c_str(), "%d.%d.%d", &a, &b, &c) < 1) return false;
        const u32 hay = hosversionGet();
        return hay != 0 && hay < MAKEHOSVERSION(a, b, c);
    }

    namespace {
        // Lo que el juego o el usuario cambian a proposito: se repone solo si falta.
        bool editable(const std::string& ruta)
        {
            const std::string r = minusculas(ruta);
            for (const char* ext : {".ini", ".cfg", ".conf", ".json", ".xml", ".txt", ".toml", ".yaml", ".yml", ".sav", ".log"})
                if (r.size() > std::strlen(ext) && r.compare(r.size() - std::strlen(ext), std::string::npos, ext) == 0) return true;
            return false;
        }
    }  // namespace

    namespace {
        std::string leerFinal(const std::string& ruta, std::size_t maximo)
        {
            std::ifstream f(ruta, std::ios::binary);
            if (!f) return "(no existe)\n";
            f.seekg(0, std::ios::end);
            const std::streamoff tam = f.tellg();
            const std::streamoff desde = tam > (std::streamoff)maximo ? tam - (std::streamoff)maximo : 0;
            f.seekg(desde);
            std::string t((std::size_t)(tam - desde), '\0');
            f.read(t.data(), t.size());
            if (desde > 0) t = "[...]\n" + t;
            if (!t.empty() && t.back() != '\n') t += "\n";
            return t;
        }

        // Lo de arriba de un reporte de cierre: resultado, hilo que cayo y su traza.
        std::string cabeceraCierre(const std::string& ruta)
        {
            std::ifstream f(ruta);
            std::string linea, out;
            int lineas = 0;
            while (std::getline(f, linea) && lineas < 70) {
                if (linea.find("Stack Dump:") != std::string::npos) break;
                out += linea + "\n";
                ++lineas;
            }
            return out;
        }

        struct Log {
            std::string ruta;
            time_t cuando = 0;
        };

        void buscarLogs(const std::string& carpeta, std::vector<Log>& out)
        {
            DIR* d = opendir(carpeta.c_str());
            if (!d) return;
            while (const dirent* e = readdir(d)) {
                const std::string n = e->d_name;
                if (n == "." || n == "..") continue;
                const std::string ruta = carpeta + "/" + n;
                struct stat st{};
                if (stat(ruta.c_str(), &st) != 0 || !S_ISREG(st.st_mode)) continue;
                const std::string b = minusculas(n);
                const bool esLog = (b.size() > 4 && b.compare(b.size() - 4, 4, ".log") == 0) ||
                                   (b.find("log") != std::string::npos && b.size() > 4 && b.compare(b.size() - 4, 4, ".txt") == 0);
                if (esLog) out.push_back({ruta, st.st_mtime});
            }
            closedir(d);
        }

        std::string generarReporte(const nlohmann::ordered_json& nxlinks, const Port& port)
        {
            const std::string carpeta = "/oqb/soporte/";
            fs::createTree(carpeta);
            const std::time_t t = std::time(nullptr);
            std::tm local{};
            localtime_r(&t, &local);
            char nombre[64];
            std::strftime(nombre, sizeof(nombre), "port-%Y%m%d-%H%M.txt", &local);
            const std::string ruta = carpeta + nombre;
            std::ofstream f(ruta, std::ios::trunc);
            if (!f) return "";
            SetSysFirmwareVersion fw{};
            setsysGetFirmwareVersion(&fw);
            f << "== Port · reporte\n";
            f << "OQB Updater: " << APP_VERSION << "\n";
            f << "Firmware: " << fw.display_version << "\n";
            f << "Atmosphère: " << CurrentCfw::getAmsInfo() << "\n";
            f << "Consola: " << (util::isErista() ? "Erista" : "Mariko") << "\n";
            f << "Pack: " << packVersion::current() << "\n";
            f << "\n== " << port.nombre << "\n";
            f << "Version: " << port.version << " · actualizado " << port.actualizado << "\n";
            if (!port.reqFirmware.empty() || port.reqOverclock)
                f << "Requisitos: firmware " << port.reqFirmware << (port.reqOverclock ? " · overclock" : "") << (firmwareCorto(port) ? " · NO LLEGA" : "") << "\n";
            f << "Estado: " << port.estado() << (port.versionNueva() ? " · con actualizacion pendiente" : "") << "\n";
            for (const auto& pt : port.partes)
                f << "  " << actividad::nombre(pt.url) << "  " << (pt.instalada ? "instalada" : pt.nueva ? "nueva" : "falta")
                  << "  " << appUpdates::published(nxlinks, pt.url) << "\n";

            // Los archivos del port contra su lista guardada (sin internet).
            std::set<std::string> carpetas;
            int revisados = 0, faltan = 0, distintos = 0, sinLista = 0;
            std::vector<std::string> malos;
            for (const auto& pt : port.partes) {
                if (!pt.instalada || nspInstaller::isNspUrl(pt.url)) continue;
                const std::string fecha = appUpdates::published(nxlinks, pt.url);
                std::vector<std::pair<std::string, std::uint64_t>> lista;
                if (!leerTamanos(pt.url, fecha, lista)) {
                    std::vector<std::string> nombres;
                    if (leerLista(pt.url, fecha, nombres))
                        for (auto& n : nombres) lista.emplace_back(std::move(n), 0);
                    else
                        sinLista++;
                }
                for (const auto& [n, tam] : lista) {
                    const auto barra = n.rfind('/');
                    if (barra != std::string::npos) carpetas.insert(n.substr(0, barra));
                    if (revisados >= 6000 || intocable(n)) continue;
                    revisados++;
                    struct stat st{};
                    const std::string r = std::string(ROOT_PATH) + n;
                    if (stat(r.c_str(), &st) != 0) {
                        faltan++;
                        if (malos.size() < 25) malos.push_back("falta: " + n);
                    }
                    else if (tam > 0 && !editable(n) && (std::uint64_t)st.st_size != tam) {
                        distintos++;
                        if (malos.size() < 25) malos.push_back(fmt::format("tamano {} (esperado {}): {}", (long long)st.st_size, tam, n));
                    }
                }
            }
            f << "\n== Archivos: " << revisados << " revisados, " << faltan << " faltan, " << distintos << " con otro tamano"
              << (sinLista ? fmt::format(", {} partes sin lista guardada", sinLista) : "") << "\n";
            for (const auto& m : malos) f << "  " << m << "\n";

            f << "\n== nsp_install.log (final)\n" << leerFinal(std::string(CONFIG_PATH) + "nsp_install.log", 4096);

            // Los ultimos reportes de cierre de Atmosphère.
            {
                std::vector<std::string> cierres;
                if (DIR* d = opendir("/atmosphere/crash_reports")) {
                    while (const dirent* e = readdir(d)) {
                        const std::string n = e->d_name;
                        if (n.size() > 4 && n.compare(n.size() - 4, 4, ".log") == 0) cierres.push_back(n);
                    }
                    closedir(d);
                }
                std::sort(cierres.rbegin(), cierres.rend());  // el nombre empieza con la hora
                f << "\n== Reportes de cierre (" << cierres.size() << ")\n";
                for (std::size_t i = 0; i < cierres.size() && i < 6; ++i) f << "  " << cierres[i] << "\n";
                for (std::size_t i = 0; i < cierres.size() && i < 2; ++i)
                    f << "\n-- " << cierres[i] << "\n" << cabeceraCierre("/atmosphere/crash_reports/" + cierres[i]);
            }

            /* Los registros del juego: los .log de sus carpetas (y de su logs/),
               y de la carpeta de arriba si es propia del port (aw-nx/). */
            std::set<std::string> donde;
            for (const auto& c : carpetas) {
                donde.insert(c);
                donde.insert(c + "/logs");
                const auto barra = c.find('/');
                const std::string raiz = barra == std::string::npos ? c : c.substr(0, barra);
                const std::string r = minusculas(raiz);
                if (r != "switch" && r != "atmosphere" && r != "config" && r != "retroarch" && r != "emummc" && r != "nintendo") donde.insert(raiz);
            }
            std::vector<Log> logs;
            for (const auto& c : donde) buscarLogs(std::string(ROOT_PATH) + c, logs);
            std::sort(logs.begin(), logs.end(), [](const Log& a, const Log& b) { return a.cuando > b.cuando; });
            logs.erase(std::unique(logs.begin(), logs.end(), [](const Log& a, const Log& b) { return a.ruta == b.ruta; }), logs.end());
            f << "\n== Registros del juego (" << logs.size() << ")\n";
            for (std::size_t i = 0; i < logs.size() && i < 5; ++i) {
                char cuando[32];
                std::tm tm{};
                localtime_r(&logs[i].cuando, &tm);
                std::strftime(cuando, sizeof(cuando), "%Y-%m-%d %H:%M", &tm);
                f << "\n-- " << logs[i].ruta << " (" << cuando << ")\n" << leerFinal(logs[i].ruta, 16 * 1024);
            }
            f << "\n";
            return f ? ruta : "";
        }
    }  // namespace

    void reportar(const nlohmann::ordered_json& nxlinks, const Port& port)
    {
        abrirEnviarSoporte("OQB Updater", [nxlinks, port]() { return generarReporte(nxlinks, port); },
                           {"menus/ports/rep_inc_versiones"_i18n, "menus/ports/rep_inc_archivos"_i18n, "menus/ports/rep_inc_cierres"_i18n,
                            "menus/ports/rep_inc_registros"_i18n});
    }

    void revisar(const nlohmann::ordered_json& nxlinks, const Port& port)
    {
        /* Por la cola, como las instalaciones. Se compara en la consola con la
           lista que se guardo al instalar (nombre y tamano de cada archivo):
           internet hace falta solo para bajar de nuevo lo que este mal, o la
           primera vez si el port se instalo con una version que no la guardaba.
           Cada archivo se compara con el ultimo zip instalado que lo trae: una
           actualizacion (AY.zip) pisa al del juego base (AV-1.zip). */
        auto resultado = std::make_shared<std::string>();
        std::vector<std::pair<std::string, std::string>> partes;  // url, fecha
        for (const auto& pt : port.partes)
            if (pt.instalada && !nspInstaller::isNspUrl(pt.url)) partes.emplace_back(pt.url, appUpdates::published(nxlinks, pt.url));
        const std::string nombre = port.nombre;
        std::vector<cola::Paso> pasos;
        pasos.push_back({fmt::format("menus/ports/revisando_de"_i18n, nombre), [partes, nombre, resultado]() {
            auto& progress = ProgressEvent::instance();
            actividad::paso(fmt::format("menus/ports/revisando_de"_i18n, nombre));
            progress.setTotalSteps(partes.size() * 2 + 1);
            progress.setStep(0);
            // Por zip: sus archivos con el tamano (0 = no se sabe: solo se mira que este).
            std::vector<std::vector<std::pair<std::string, std::uint64_t>>> listas(partes.size());
            std::vector<zipvivo::Indice> indices(partes.size());
            std::map<std::string, std::size_t> dueno;
            int sinLista = 0;
            bool soloNombres = false;
            for (std::size_t k = 0; k < partes.size(); ++k) {
                if (progress.getInterupt()) return;
                const auto& [url, fecha] = partes[k];
                if (!leerTamanos(url, fecha, listas[k])) {
                    // Instalado antes de 6.1.0: se lee por internet una vez y se guarda.
                    indices[k] = zipvivo::leerIndice(url);
                    if (!indices[k].entradas.empty()) {
                        guardarTamanos(url, fecha, indices[k]);
                        for (const auto& e : indices[k].entradas)
                            if (!e.nombre.empty() && e.nombre.back() != '/') listas[k].emplace_back(e.nombre, e.descomprimido);
                    }
                    else {
                        // Sin internet: con la lista de nombres se ve al menos que esten.
                        std::vector<std::string> nombres;
                        if (leerLista(url, fecha, nombres)) {
                            soloNombres = true;
                            for (auto& n : nombres) listas[k].emplace_back(std::move(n), 0);
                        }
                        else
                            sinLista++;
                    }
                }
                for (const auto& [n, tam] : listas[k]) dueno[n] = k;
                progress.incrementStep(1);
            }
            int revisados = 0, repuestos = 0, fallas = 0, malosSinRed = 0;
            for (std::size_t k = 0; k < partes.size(); ++k) {
                if (progress.getInterupt()) return;
                std::vector<std::string> malos;
                for (const auto& [n, tam] : listas[k]) {
                    if (intocable(n)) continue;
                    const auto d = dueno.find(n);
                    if (d == dueno.end() || d->second != k) continue;
                    revisados++;
                    struct stat st{};
                    const std::string ruta = std::string(ROOT_PATH) + n;
                    if (stat(ruta.c_str(), &st) != 0 || (tam > 0 && !editable(n) && (std::uint64_t)st.st_size != tam)) malos.push_back(n);
                }
                if (!malos.empty()) {
                    brls::Logger::info("ports: revisar {} repone {} archivos", partes[k].first, malos.size());
                    // Para bajarlos si hace falta el indice (posiciones en el zip): internet.
                    if (indices[k].entradas.empty()) indices[k] = zipvivo::leerIndice(partes[k].first);
                    if (indices[k].entradas.empty() || !indices[k].apto)
                        malosSinRed += malos.size();
                    else {
                        actividad::paso(fmt::format("menus/ports/revisar_reponiendo"_i18n, malos.size()));
                        if (zipvivo::instalarSolo(partes[k].first, indices[k], malos) == 200)
                            repuestos += malos.size();
                        else
                            fallas += malos.size();
                    }
                }
                progress.incrementStep(1);
            }
            if (fallas > 0)
                *resultado = fmt::format("menus/ports/revisar_fallo"_i18n, fallas);
            else if (malosSinRed > 0)
                *resultado = fmt::format("menus/ports/revisar_malos_sin_red"_i18n, malosSinRed);
            else if (revisados == 0)
                *resultado = "menus/ports/revisar_sin_red"_i18n;
            else if (repuestos > 0)
                *resultado = fmt::format("menus/ports/revisar_repuestos"_i18n, repuestos, revisados);
            else
                *resultado = fmt::format(soloNombres || sinLista ? "menus/ports/revisar_bien_parcial"_i18n : "menus/ports/revisar_bien"_i18n, revisados);
            progress.setStep(progress.getMax());
        }});
        const std::string trabajo = fmt::format("menus/ports/revisar_cola"_i18n, nombre);
        brls::StagedAppletFrame* frame = new MarcoEtapas();
        frame->setTitle(nombre);
        frame->addStage(WorkerPage::deCola(frame, [trabajo, pasos]() {
            if (const int ya = cola::idDe(trabajo)) return ya;
            return cola::agregar(trabajo, pasos);
        }));
        frame->addStage((new ConfirmPage_Deferred(frame, resultado))->returnToList());
        brls::Application::pushView(frame);
    }

    namespace {
        // Lo que hace falta para agregar el port a la cola (lo comparten instalar y encolar).
        std::function<int()> trabajoDe(const nlohmann::ordered_json& nxlinks, const Port& port, const std::vector<int>& aInstalar)
        {
            auto nroPath = std::make_shared<std::string>();
            auto nuevo = std::make_shared<bool>(false);  // no estaba antes de empezar, aunque se retome a medias
            const std::vector<std::string> propios = port.accesos;
            const std::string nombre = port.nombre;
            /* Si el port trae su NSP, ese ya crea su entrada en el HOME: ofrecer
               ademas el acceso directo del .nro la duplicaba (Steven Universe). */
            bool traeNsp = false;
            for (const auto& pt : port.partes) traeNsp = traeNsp || nspInstaller::isNspUrl(pt.url);
            std::vector<cola::Paso> pasos = pasosDe(nxlinks, port, aInstalar, nroPath, nuevo);
            pasos.push_back({"", [nxlinks]() { appUpdates::precalentar(nxlinks); }});
            // Lo que va a ocupar, para que lo siguiente que se encole lo descuente del espacio libre.
            long long bytes = 0;
            for (int i : aInstalar) {
                const ports::Parte& pt = port.partes[i];
                bytes += pt.soloParche ? pt.parcheBytes : std::max(0LL, (pt.descomprimido > 0 ? pt.descomprimido : pt.bytes) - pt.enSd);
            }
            /* Al retomar, la parte que trae el .nro puede estar ya instalada: vale
               el que se encontro en la SD (Far Cry 4 terminaba sin su acceso). */
            const std::string nroPuesto = port.nro;
            return [nombre, pasos, nroPath, nuevo, nroPuesto, propios, bytes, traeNsp]() {
                // Ya en la cola (se toco Instalar dos veces): se muestra ese, no se baja otra vez.
                if (const int ya = cola::idDe(nombre)) return ya;
                return cola::agregar(nombre, pasos, [nroPath, nuevo, nroPuesto, propios, traeNsp]() {
                    if (traeNsp) return std::vector<std::string>{};
                    return ListDownloadTab::accesosPorCrear(!propios.empty() ? propios : std::vector<std::string>{!nroPuesto.empty() ? nroPuesto : *nroPath}, *nuevo);
                }, bytes);
            };
        }
    }  // namespace

    void instalar(const nlohmann::ordered_json& nxlinks, const Port& port, const std::vector<int>& aInstalar)
    {
        if (port.bloqueo) {
            bloqueo::avisar(port.nombre, port.bloqueo);
            return;
        }
        /* A la cola (5.0.0): su pantalla de siempre, y con B se sigue usando la
           app. El acceso directo se crea solo al terminar (cola.cpp). */
        brls::StagedAppletFrame* frame = new MarcoEtapas();
        frame->setTitle(port.nombre);
        frame->addStage(WorkerPage::deCola(frame, trabajoDe(nxlinks, port, aInstalar), true));
        frame->addStage((new ConfirmPage_Done(frame, "menus/common/all_done"_i18n))->returnToList());
        brls::Application::pushView(frame);
    }

    int encolar(const nlohmann::ordered_json& nxlinks, const Port& port, const std::vector<int>& aInstalar)
    {
        return port.bloqueo ? 0 : trabajoDe(nxlinks, port, aInstalar)();
    }

    bool ofrecerContinuar(const nlohmann::ordered_json& nxlinks)
    {
        nlohmann::ordered_json trabajos;
        {
            std::lock_guard<std::mutex> l(trabajosCandado);
            trabajos = leerTrabajos();
        }
        bool alguno = false;
        for (const auto& [n, t] : trabajos.items()) alguno = alguno || (t.is_object() && !t.value("avisado", false));
        if (!alguno || !nxlinks.is_object()) return false;

        for (const Port& port : leerPorts(nxlinks)) {
            const auto t = trabajos.find(port.nombre);
            if (t == trabajos.end() || !t->is_object() || t->value("avisado", false) || port.bloqueo) continue;
            std::vector<int> partes;
            for (const std::string& u : urlsDe(*t, "faltan"))
                for (int i = 0; i < (int)port.partes.size(); ++i)
                    if (port.partes[i].url == u) partes.push_back(i);
            // Sin nada bajado no hay de donde seguir: ya esta en su ficha.
            const int va = port.porcentaje();
            if (partes.empty() || (va < 0 && port.estado() != 2)) continue;

            const std::string nombre = port.nombre;
            const bool habia = t->value("habia", true);
            cambiarTrabajos([&nombre](nlohmann::ordered_json& j) {
                if (j.contains(nombre)) j[nombre]["avisado"] = true;  // se pregunta una vez
            });
            std::string detalle = port.dondeQuedo();
            if (const std::string lleva = port.cuantoLleva(); !lleva.empty()) detalle += (detalle.empty() ? "" : "  ·  ") + lleva;
            if (!detalle.empty()) detalle += "\n\n";
            VentanaAviso* d = new VentanaAviso(fmt::format("menus/ports/quedo_partes"_i18n, nombre), detalle + "menus/ports/quedo_en_sub"_i18n);
            d->addButton("menus/ports/boton_continuar"_i18n, [d, nxlinks, port, partes](brls::View*) {
                d->close([nxlinks, port, partes] { ports::instalar(nxlinks, port, partes); });
            });
            d->addButton("menus/ports/ahora_no"_i18n, [d](brls::View*) { d->close(); });
            d->addButton("menus/ports/descartar"_i18n, [d, nxlinks, port, partes, habia](brls::View*) {
                d->close([nxlinks, port, partes, habia] {
                    VentanaAviso* s = new VentanaAviso(fmt::format(habia ? "menus/ports/descartar_habia"_i18n : "menus/ports/descartar_pregunta"_i18n, port.nombre));
                    s->addButton("menus/common/cancel"_i18n, [s](brls::View*) { s->close(); });
                    s->addButton("menus/ports/descartar"_i18n, [s, nxlinks, port, partes, habia](brls::View*) {
                        s->close([nxlinks, port, partes, habia] {
                            if (!habia) {
                                ports::eliminar(nxlinks, port);
                                return;
                            }
                            // Ya estaba instalado: no se borra el juego, solo se olvida por donde iba.
                            for (int i : partes) zipvivo::olvidar(rutaPunto(port.partes[i].url));
                            olvidarTrabajo(port.nombre);
                            appUpdates::avisarInstalacion();
                        });
                    });
                    s->peligro(1);
                    s->open();
                });
            });
            d->setCancelable(true);
            d->open();
            return true;
        }
        return false;
    }


}  // namespace ports

PortsPage::PortsPage(const nlohmann::ordered_json& nxlinks, const std::string& donacion) : nxlinks(nxlinks), donacion(donacion), qrDonar(donacion)
{
#ifdef PRUEBA_ETIQUETAS
    // Solo en compilaciones de prueba: las etiquetas desde la SD si el catalogo no las trae.
    if (!this->nxlinks.contains("ports_etiquetas")) {
        std::ifstream f(std::string(CONFIG_PATH) + "ports_etiquetas.json");
        if (f) {
            auto j = nlohmann::ordered_json::parse(f, nullptr, false);
            if (j.is_object()) this->nxlinks["ports_etiquetas"] = j;
        }
    }
#endif
    this->releer();
    if (const auto et = this->nxlinks.find("ports_etiquetas"); et != this->nxlinks.end() && et->is_object())
        if (const auto a = et->find("sagas_alias"); a != et->end() && a->is_object())
            for (const auto& [saga, lista] : a->items())
                if (lista.is_array())
                    for (const auto& x : lista)
                        if (x.is_string()) this->apodos[saga].push_back(sinTildes(x.get<std::string>()));

    padInitializeDefault(&this->pad);
    this->carrCambio = this->ultimoFrame = ahora();

    /* La interfaz convierte el stick derecho en la cruceta: aqui lo maneja
       draw() (recorrido rapido), asi que esas pulsaciones se ignoran. */
    this->registerAction("", brls::Key::DUP, [this] {
        if (this->panelCat) {
            this->panelSel = std::max(0, this->panelSel - 1);
            this->panelSeguir = true;
            return true;
        }
        if (this->stickActivo() || this->enCarrusel) return true;
        if (this->elegido < this->columnas && this->hayCarrusel()) {
            this->enCarrusel = true;
            this->carrCambio = ahora();
            return true;
        }
        this->mover(-this->columnas);
        return true;
    }, true);
    this->registerAction("", brls::Key::DDOWN, [this] {
        if (this->panelCat) {
            this->panelSel = std::min((int)this->categorias.size() - 1, this->panelSel + 1);
            this->panelSeguir = true;
            return true;
        }
        if (this->stickActivo()) return true;
        if (this->enCarrusel) {
            this->enCarrusel = false;
            return true;
        }
        this->mover(this->columnas);
        return true;
    }, true);
    this->registerAction("", brls::Key::DRIGHT, [this] {
        if (this->panelCat) return true;
        if (this->stickActivo()) return true;
        if (this->enCarrusel) {
            const int n = this->tarjetas().size();
            if (n > 0) this->carr = (this->carr + 1) % n;
            this->carrCambio = ahora();
            return true;
        }
        if ((this->elegido + 1) % this->columnas != 0) this->mover(1);
        return true;
    }, true);
    // En la primera columna (o el primer destacado), izquierda vuelve al menu.
    this->registerAction("", brls::Key::DLEFT, [this] {
        if (this->panelCat) return true;
        if (this->stickActivo()) return true;
        if (this->enCarrusel) {
            if (this->carr == 0) return false;
            this->carr--;
            this->carrCambio = ahora();
            return true;
        }
        if (this->elegido % this->columnas == 0) return false;
        this->mover(-1);
        return true;
    }, true);
    this->registerAction("", brls::Key::L, [this] {
        if (this->panelCat) return true;
        const std::vector<int> ids = this->chipsVisibles();
        const int i = std::find(ids.begin(), ids.end(), this->chip) - ids.begin();
        this->chip = ids[(i + ids.size() - 1) % ids.size()];
        this->enCarrusel = false;
        this->elegido = 0;
        this->desliz.arriba();
        return true;
    }, true);
    this->registerAction("menus/ports/hint_filtro"_i18n, brls::Key::R, [this] {
        if (this->panelCat) return true;
        const std::vector<int> ids = this->chipsVisibles();
        const int i = std::find(ids.begin(), ids.end(), this->chip) - ids.begin();
        this->chip = ids[(i + 1) % ids.size()];
        this->enCarrusel = false;
        this->elegido = 0;
        this->desliz.arriba();
        return true;
    });
    this->registerAction("menus/ports/hint_buscar"_i18n, brls::Key::X, [this] {
        if (this->panelCat) return true;
        std::string q;
        if (brls::Swkbd::openForText([&q](std::string t) { q = t; }, "menus/ports/buscar_titulo"_i18n, "", 48, this->filtro, 0, "menus/nextendo/search_ok"_i18n, ""))
            this->filtro = q;
        this->elegido = 0;
        this->desliz.arriba();
        this->enCarrusel = false;
        this->hintVerTodo();
        return true;
    });
    /* Con una busqueda puesta, B vuelve a la lista completa: el teclado no
       deja confirmar un texto vacio (lo toma como cancelar) y no habia otra
       forma de salir de los resultados. */
    this->registerAction("", brls::Key::B, [this] {
        if (this->panelCat) {
            this->panelCat = false;
            return true;
        }
        if (this->filtro.empty()) return false;
        this->filtro.clear();
        this->elegido = 0;
        this->desliz.arriba();
        this->enCarrusel = false;
        this->hintVerTodo();
        return true;
    });
    this->registerAction("menus/ports/hint_orden"_i18n, brls::Key::Y, [this] {
        if (this->panelCat) return true;
        if (this->chip == 4) {
            this->actualizarTodos();
            return true;
        }
        this->orden = (this->orden + 1) % 4;
        this->enCarrusel = false;
        this->elegido = 0;
        this->desliz.arriba();
        return true;
    });
    this->registerAction("menus/ports/hint_ver"_i18n, brls::Key::A, [this] {
        if (this->panelCat) {
            this->elegirCategoria(this->panelSel);
            return true;
        }
        /* Termino algo y la lista nueva todavia no llego: se lee ahora, para no
           abrir una ficha que ofrezca bajar lo que ya esta. */
        const std::string antes = this->nombreElegido();
        if (this->releyendo || appUpdates::generacionInstalaciones() != this->genInstalaciones) {
            this->releer();
            if (this->nombreElegido() != antes) return true;  // la lista se movio: que se vea antes de abrir
        }
        if (this->enCarrusel) {
            const auto d = this->tarjetas();
            if (d.empty()) return true;
            const int cual = d[this->carr % d.size()];
            if (cual == DONAR) donar::abrir(this->donacion, false);
            else ports::abrir(this->nxlinks, this->todos[cual]);
            return true;
        }
        const auto v = this->visibles();
        if (this->elegido >= 0 && this->elegido < (int)v.size()) ports::abrir(this->nxlinks, this->todos[v[this->elegido]]);
        return true;
    });
    this->registerAction(this->nxlinks.contains("ports_etiquetas") ? "menus/ports/hint_categoria"_i18n : "", brls::Key::MINUS, [this] {
        if (this->panelCat) this->panelCat = false;
        else this->abrirPanel();
        return true;
    });
}

PortsPage::~PortsPage()
{
    this->carga.reset();  // primero el hilo
    NVGcontext* vg = brls::Application::getNVGContext();
    for (auto& p : this->todos)
        if (p.imagen > 0) nvgDeleteImage(vg, p.imagen);
    for (const auto& [nombre, id] : this->fondos)
        if (id > 0) nvgDeleteImage(vg, id);
}

std::string PortsPage::nombreElegido() const
{
    if (this->enCarrusel) {
        const auto d = this->tarjetas();
        const int cual = d.empty() ? DONAR : d[this->carr % d.size()];
        return cual == DONAR ? "" : this->todos[cual].nombre;
    }
    const auto v = this->visibles();
    return this->elegido >= 0 && this->elegido < (int)v.size() ? this->todos[v[this->elegido]].nombre : "";
}

void PortsPage::actualizarTodos()
{
    if (this->releyendo || appUpdates::generacionInstalaciones() != this->genInstalaciones) this->releer();
    std::vector<ports::Port> lista;
    long long pesa = 0;
    bool medido = true;
    for (const auto& p : this->todos)
        if (this->enCategoria(p) && p.versionNueva()) {
            lista.push_back(p);
            lista.back().imagen = -1;
            const long long b = p.bytesActualizacion();
            medido = medido && b > 0;
            pesa += b;
        }
    if (lista.empty()) return;
    const std::string texto = medido ? fmt::format("menus/ports/actualizar_todos_pregunta_pesa"_i18n, lista.size(), tamano(pesa))
                                     : fmt::format("menus/ports/actualizar_todos_pregunta"_i18n, lista.size());
    const nlohmann::ordered_json nx = this->nxlinks;
    VentanaAviso* d = new VentanaAviso(texto);
    d->addButton("menus/common/cancel"_i18n, [d](brls::View*) { d->close(); });
    d->addButton("menus/ports/actualizar_todos"_i18n, [d, nx, lista](brls::View*) {
        for (const auto& p : lista) ports::encolar(nx, p, p.partesActualizacion());
        d->close([n = lista.size()] { brls::Application::notify(fmt::format("menus/ports/actualizar_todos_listo"_i18n, n)); });
    });
    d->principal(1);
    d->open();
}

void PortsPage::hintVerTodo()
{
    this->updateActionHint(brls::Key::B, this->filtro.empty() ? "" : "menus/ports/hint_ver_todo"_i18n);
    brls::Application::getGlobalHintsUpdateEvent()->fire();
}

void PortsPage::releer()
{
    this->genInstalaciones = appUpdates::generacionInstalaciones();
    this->releyendo = false;
    this->ponerLista(leerPorts(this->nxlinks));
}

void PortsPage::ponerLista(std::vector<ports::Port> nuevos)
{
    // Las portadas ya creadas se conservan.
    for (auto& n : nuevos)
        for (auto& v : this->todos)
            if (v.nombre == n.nombre) {
                n.imagen = v.imagen;
                v.imagen = -1;
            }
    NVGcontext* vg = brls::Application::getNVGContext();
    for (auto& v : this->todos)
        if (v.imagen > 0) nvgDeleteImage(vg, v.imagen);
    this->todos = std::move(nuevos);
}

bool PortsPage::enCategoria(const ports::Port& p) const
{
    return this->cat.tipo != 1 || p.genero == this->cat.nombre;
}

void PortsPage::abrirPanel()
{
    // Todas y los generos en el orden del catalogo.
    std::map<std::string, int> porGenero;
    for (const auto& p : this->todos)
        if (!p.genero.empty()) porGenero[p.genero]++;
    this->categorias = {{0, "", (int)this->todos.size()}};
    if (const auto et = this->nxlinks.find("ports_etiquetas"); et != this->nxlinks.end() && et->is_object())
        if (const auto g = et->find("generos"); g != et->end() && g->is_array())
            for (const auto& n : *g)
                if (n.is_string() && porGenero.count(n.get<std::string>())) this->categorias.push_back({1, n.get<std::string>(), porGenero[n.get<std::string>()]});
    this->panelSel = 0;
    for (int i = 0; i < (int)this->categorias.size(); ++i)
        if (this->categorias[i].tipo == this->cat.tipo && this->categorias[i].nombre == this->cat.nombre) this->panelSel = i;
    this->panelCat = this->categorias.size() > 1;
    this->panelSeguir = true;
}

void PortsPage::elegirCategoria(int i)
{
    if (i >= 0 && i < (int)this->categorias.size()) this->cat = this->categorias[i];
    this->panelCat = false;
    this->elegido = 0;
    this->carr = 0;
    this->enCarrusel = false;
    this->desliz.arriba();
}

std::vector<int> PortsPage::destacados() const
{
    std::vector<int> out;
    for (int i = 0; i < (int)this->todos.size(); ++i)
        if (this->todos[i].destacado && this->enCategoria(this->todos[i])) out.push_back(i);
    /* Una categoria sin destacados muestra sus 3 actualizados mas recientes. */
    if (out.empty() && this->cat.tipo != 0) {
        for (int i = 0; i < (int)this->todos.size(); ++i)
            if (this->enCategoria(this->todos[i])) out.push_back(i);
        std::stable_sort(out.begin(), out.end(), [this](int a, int b) {
            const auto& x = this->todos[a];
            const auto& y = this->todos[b];
            const std::string fx = x.actualizado.empty() ? x.fecha : x.actualizado, fy = y.actualizado.empty() ? y.fecha : y.actualizado;
            return fx > fy;
        });
        if (out.size() > 3) out.resize(3);
        return out;
    }
    // Los fijos primero, en su orden; el resto como viene en el catalogo.
    std::stable_sort(out.begin(), out.end(), [this](int a, int b) {
        const int fa = this->todos[a].fijo, fb = this->todos[b].fijo;
        if ((fa > 0) != (fb > 0)) return fa > 0;
        return fa < fb;
    });
    return out;
}

std::vector<int> PortsPage::tarjetas() const
{
    std::vector<int> out = this->destacados();
    // Dentro de una categoria se ven solo sus juegos.
    if (this->donacion.empty() || out.empty() || this->cat.tipo != 0) return out;
    /* Casi siempre entre las tres que se ven al entrar: la mitad de las veces primera y
       35 % segunda o tercera. El resto, más adelante. */
    const size_t suerte = this->lugarDonar % 100, resto = this->lugarDonar / 100, n = out.size();
    const size_t lugar = suerte < 50 ? 0 : suerte < 85 || n < 3 ? std::min(n, 1 + resto % 2) : 3 + resto % (n - 2);
    out.insert(out.begin() + lugar, DONAR);
    return out;
}

void PortsPage::sortearDonar()
{
    u32 azar[2] = {};
    randomGet(azar, sizeof(azar));
    this->lugarDonar = azar[0];
    this->fraseDonar = azar[1] % 3;
}

void PortsPage::willAppear(bool resetState)
{
    brls::View::willAppear(resetState);
    // Al volver de una tarjeta del carrusel se queda como estaba: no cambia lo elegido.
    if (this->enCarrusel) return;
    this->sortearDonar();
    this->carr = 0;
    this->carrCambio = ahora();
}

/* La tarjeta para apoyar el proyecto: el QR donde va la portada. En las de al
   lado, mas chica, solo el codigo y el titulo; con A se ve entera. */
void PortsPage::dibujarDonar(NVGcontext* vg, brls::FrameContext* ctx, float x, float y, float w, float h, bool grande)
{
    using vista::Pincel;
    const Pincel p = Pincel::de(vg, ctx, this);
    p.rect(x, y, w, h, 18.0f, this->a(oqb::tarjetaFila()));
    p.rect(x, y, w, h, 18.0f, Pincel::suave(p.fuerte, 0.12f));
    p.borde(x, y, w, h, 18.0f, Pincel::suave(p.fuerte, 0.55f), 1.5f);
    const std::string titulo = "menus/donar/title"_i18n;
    if (!grande) {
        const float lado = 108.0f;
        this->qrDonar.dibujar(p, x + (w - lado) / 2, y + 10.0f, lado);
        p.centro(x + w / 2, y + 133.0f, titulo, 15.0f, p.texto, w - 20.0f);
        p.centro(x + w / 2, y + 152.0f, "menus/donar/support_title"_i18n, 13.0f, p.acento, w - 20.0f);
        return;
    }
    const float lado = 148.0f, margen = 10.0f, tx = x + margen + lado + 18.0f, tw = x + w - 16.0f - tx;
    this->qrDonar.dibujar(p, x + margen, y + margen, lado);
    p.izq(tx, y + 28.0f, "menus/donar/support_title"_i18n, 14.0f, p.acento, tw);
    if (const int letra = vista::letraGrande(vg); letra >= 0) nvgFontFaceId(vg, letra);
    p.izq(tx, y + 59.0f, titulo, 33.0f, p.texto, tw);
    nvgFontFaceId(vg, ctx->fontStash->regular);
    const std::string frase = i18n::getStr("menus/donar/card_" + std::to_string(this->fraseDonar + 1));
    // Hasta tres renglones: en otros idiomas, la letra baja un punto.
    const float tam = p.parrafo(tx, 0.0f, frase, 15.0f, p.claro, tw, 21.0f, false) > 63.0f ? 13.5f : 15.0f;
    p.parrafo(tx, y + 86.0f, frase, tam, p.claro, tw, tam * 1.4f);
}

bool PortsPage::hayCarrusel() const
{
    if (this->chip != 0 || !this->filtro.empty()) return false;
    return !this->destacados().empty();
}

std::string PortsPage::grupoDe(const ports::Port& p) const
{
    switch (this->orden) {
        case 1:
        case 2: {
            const long long t = p.total();
            const long long gb = 1024LL * 1024 * 1024;
            if (t <= 0) return "?";
            if (t >= 10 * gb) return "+10 GB";
            if (t >= 5 * gb) return "5–10 GB";
            if (t >= 2 * gb) return "2–5 GB";
            if (t >= gb) return "1–2 GB";
            return "< 1 GB";
        }
        case 3: {
            const unsigned char c = p.nombre.empty() ? '#' : (unsigned char)p.nombre[0];
            return std::isalpha(c) ? std::string(1, (char)std::toupper(c)) : "#";
        }
        default: {
            if (p.fijo > 0) return "menus/ports/grupo_fijos"_i18n;
            int a = 0, m = 0, d = 0;
            if (p.fecha.size() < 10 || std::sscanf(p.fecha.c_str(), "%d-%d-%d", &a, &m, &d) != 3 || m < 1 || m > 12) return "menus/ports/grupo_sin_fecha"_i18n;
            std::tm tm{};
            tm.tm_year = a - 1900;
            tm.tm_mon = m - 1;
            tm.tm_mday = d;
            tm.tm_hour = 12;
            const std::time_t subida = std::mktime(&tm);
            if (subida > 0 && std::difftime(std::time(nullptr), subida) < 7 * 86400.0) return "menus/ports/grupo_semana"_i18n;
            return fmt::format("{} {}", i18n::getStr("menus/ports/mes_" + std::to_string(m)), a);
        }
    }
}

void PortsPage::saltarGrupo(int dir)
{
    const auto v = this->visibles();
    const int n = v.size();
    if (n == 0) return;
    int i = std::clamp(this->elegido, 0, n - 1);
    std::vector<std::string> g(n);
    for (int k = 0; k < n; ++k) g[k] = this->grupoDe(this->todos[v[k]]);
    if (dir > 0) {
        while (i < n && g[i] == g[this->elegido]) ++i;
        if (i >= n) return;
    }
    else {
        // Al principio del grupo actual; si ya estaba ahi, al del anterior.
        while (i > 0 && g[i - 1] == g[this->elegido]) --i;
        if (i == this->elegido) {
            if (i == 0) return;
            --i;
            while (i > 0 && g[i - 1] == g[i]) --i;
        }
    }
    this->elegido = i;
}

std::vector<int> PortsPage::chipsVisibles() const
{
    // "Por actualizar" solo cuando hay alguno, junto a Instalados.
    if (this->porActualizar() > 0) return {0, 1, 4, 2, 3};
    return {0, 1, 2, 3};
}

int PortsPage::porActualizar() const
{
    int n = 0;
    for (const auto& p : this->todos)
        if (this->enCategoria(p) && p.versionNueva()) n++;
    return n;
}

std::vector<int> PortsPage::visibles() const
{
    std::vector<int> out;
    const std::string q = sinTildes(this->filtro);
    for (int i = 0; i < (int)this->todos.size(); ++i) {
        const ports::Port& p = this->todos[i];
        if (!this->enCategoria(p)) continue;
        if (!q.empty()) {
            // Por nombre, por saga o por un apodo de la saga («gta», «cod»).
            bool si = sinTildes(p.nombre).find(q) != std::string::npos || (!p.saga.empty() && sinTildes(p.saga).find(q) != std::string::npos);
            if (!si && !p.saga.empty())
                if (const auto a = this->apodos.find(p.saga); a != this->apodos.end())
                    for (const auto& x : a->second)
                        if (x == q || (q.size() >= 2 && x.rfind(q, 0) == 0)) si = true;
            if (!si) continue;
        }
        const int e = p.estado();
        const bool nueva = p.versionNueva();
        if (this->chip == 1 && e != 1 && !nueva) continue;
        if (this->chip == 2 && (e != 2 || nueva)) continue;
        if (this->chip == 3 && p.partesDe(0) < 2) continue;
        if (this->chip == 4 && !nueva) continue;
        out.push_back(i);
    }
    // Lo que quedo a medias primero: es lo que hay que terminar.
    /* El orden elegido con Y, en cualquier filtro. Sin tamano o fecha conocidos
       van al final, en el orden del catalogo. */
    std::stable_sort(out.begin(), out.end(), [this](int a, int b) {
        const ports::Port& x = this->todos[a];
        const ports::Port& y = this->todos[b];
        // En Instalados, los que tienen actualizacion pendiente van primero.
        if (this->chip == 1 && x.versionNueva() != y.versionNueva()) return x.versionNueva();
        switch (this->orden) {
            case 1:
            case 2: {
                const long long tx = x.total(), ty = y.total();
                if ((tx > 0) != (ty > 0)) return tx > 0;
                return this->orden == 1 ? tx > ty : tx < ty;
            }
            case 3: return minusculas(x.nombre) < minusculas(y.nombre);
            default:
                /* Los fijos arriba, en su orden (1 primero); despues lo mas nuevo. */
                if ((x.fijo > 0) != (y.fijo > 0)) return x.fijo > 0;
                if (x.fijo != y.fijo) return x.fijo < y.fijo;
                return x.fecha > y.fecha;
        }
    });
    return out;
}

void PortsPage::mover(int delta)
{
    const int n = this->visibles().size();
    if (n == 0) return;
    this->elegido = std::clamp(this->elegido + delta, 0, n - 1);
}

int PortsPage::portada(NVGcontext* vg, ports::Port& p)
{
    if (p.imagen < 0) this->cargador().pedir(p, false);
    return p.imagen;
}

int PortsPage::fondoDe(NVGcontext* vg, const ports::Port& p)
{
    const auto it = this->fondos.find(p.nombre);
    if (it != this->fondos.end()) return it->second;
    this->cargador().pedir(p, true);
    return 0;
}

CargaPorts& PortsPage::cargador()
{
    if (!this->carga) this->carga = std::make_unique<CargaPorts>(this->nxlinks);
    return *this->carga;
}

// Lo que ya se leyo de la SD: unas pocas texturas por cuadro.
void PortsPage::recibir(NVGcontext* vg)
{
    if (!this->carga) return;
    std::vector<ports::Port> nuevos;
    if (this->carga->sacarLista(nuevos)) {
        this->releyendo = false;
        this->ponerLista(std::move(nuevos));
    }
    CargaPorts::Imagen im;
    for (int i = 0; i < 4 && this->carga->sacarImagen(im); ++i) {
        const int id = im.rgba.empty() ? 0 : std::max(0, nvgCreateImageRGBA(vg, im.w, im.h, 0, im.rgba.data()));
        if (im.fondo) {
            this->fondos[im.nombre] = id;
            continue;
        }
        const auto p = std::find_if(this->todos.begin(), this->todos.end(), [&im](const ports::Port& x) { return x.nombre == im.nombre; });
        if (p != this->todos.end() && p->imagen < 0) p->imagen = id;
        else if (id > 0) nvgDeleteImage(vg, id);
    }
}

bool PortsPage::onTouchDrag(float dx, float dy, bool fin)
{
    // Con el panel abierto, el dedo mueve el panel y no la grilla de atras.
    if (this->panelCat) {
        if (!this->panelArrastre) {
            this->panelArrastre = true;
            this->panelDespIni = this->panelDesp;
        }
        this->panelDesp = this->panelDespIni - dy;
        this->panelSeguir = false;
        if (fin) this->panelArrastre = false;
        return true;
    }
    // El elegido se acomoda a lo que se ve en draw().
    this->desliz.arrastrar(dy, fin);
    return true;
}

void PortsPage::draw(NVGcontext* vg, int x, int y, unsigned width, unsigned height, brls::Style* style, brls::FrameContext* ctx)
{
    this->touchZones.clear();
    if (const int gen = appUpdates::generacionInstalaciones(); gen != this->genInstalaciones) {
        this->genInstalaciones = gen;
        this->releyendo = true;
        this->cargador().pedirLista();
    }
    this->recibir(vg);
    if (!this->fuenteIntentada) {
        this->fuenteIntentada = true;
        this->fuente = nvgFindFont(vg, "upheaval");
        if (this->fuente < 0) this->fuente = nvgCreateFont(vg, "upheaval", "romfs:/fonts/upheavtt.ttf");
    }
    const int regular = ctx->fontStash->regular;
    const NVGcolor texto = this->a(ctx->theme->textColor);
    const NVGcolor tenue = this->a(ctx->theme->descriptionColor);
    const NVGcolor fondo = this->a(oqb::tarjeta());
    const NVGcolor borde = this->a(ctx->theme->sidebarSeparatorColor);
    const NVGcolor foco = this->a(ctx->theme->highlightColor1);
    const bool conFoco = this->isFocused();

    // Control: stick derecho (recorrido rapido), ZL/ZR (grupos) y el carrusel.
    const double t = ahora();
    const double dt = std::min(0.1, t - this->ultimoFrame);
    this->ultimoFrame = t;
    padUpdate(&this->pad);
    {
        const HidAnalogStickState st = padGetStickPos(&this->pad, 1);
        this->stickX = st.x / 32767.0f;
        this->stickY = st.y / 32767.0f;
    }
    const auto dest = this->tarjetas();
    if (this->carr >= (int)dest.size()) this->carr = 0;
    if (!this->hayCarrusel()) this->enCarrusel = false;
    if (conFoco && !this->enCarrusel) {
        const float m = std::fabs(this->stickY);
        if (m > 0.2f && std::fabs(this->stickY) >= std::fabs(this->stickX)) {
            // De 3 a 30 filas por segundo segun cuanto se inclina.
            const float f = (m - 0.2f) / 0.8f;
            this->stickAcum += (3.0 + 27.0 * f * f) * dt;
            while (this->stickAcum >= 1.0) {
                this->stickAcum -= 1.0;
                this->mover(this->stickY > 0 ? -this->columnas : this->columnas);
            }
            this->barraHasta = t + 1.0;
        }
        else
            this->stickAcum = 0.7;  // el primer toque mueve casi enseguida
        const u64 down = padGetButtonsDown(&this->pad);
        if (down & HidNpadButton_ZR) {
            this->saltarGrupo(1);
            this->barraHasta = t + 1.3;
        }
        if (down & HidNpadButton_ZL) {
            this->saltarGrupo(-1);
            this->barraHasta = t + 1.3;
        }
    }
    if (!dest.empty() && !this->enCarrusel && t - this->carrCambio > 6.0) {
        this->carr = (this->carr + 1) % dest.size();
        this->carrCambio = t;
    }

    const float lx = x + 36.0f, lw = width - 72.0f;
    float ly = y + 30.0f;

    // Titulo y subtitulo.
    nvgFontFaceId(vg, this->fuente >= 0 ? this->fuente : regular);
    nvgFontSize(vg, 40.0f);
    nvgTextLetterSpacing(vg, 1.0f);
    nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
    nvgFillColor(vg, texto);
    nvgBeginPath(vg);
    nvgText(vg, lx, ly + 20.0f, "menus/ports/titulo"_i18n.c_str(), nullptr);
    nvgTextLetterSpacing(vg, 0.0f);
    nvgFontFaceId(vg, regular);
    nvgFontSize(vg, 16.0f);
    nvgFillColor(vg, tenue);
    nvgBeginPath(vg);
    // A la derecha del subtitulo, el orden en uso (Y lo cambia).
    {
        const char* claves[4] = {"menus/ports/orden_recientes", "menus/ports/orden_pesados", "menus/ports/orden_livianos", "menus/ports/orden_nombre"};
        const std::string orden = fmt::format("menus/ports/orden"_i18n, i18n::getStr(claves[this->orden]));
        // Y a su izquierda, la categoria (− la cambia).
        // Sin etiquetas en el catalogo no hay categorias que elegir.
        const bool hayCats = this->nxlinks.contains("ports_etiquetas");
        const std::string categoria = hayCats ? fmt::format("menus/ports/categoria"_i18n, this->cat.tipo == 0 ? "menus/ports/cat_todas"_i18n : textos::catalogo(this->cat.nombre)) : "";
        nvgFontSize(vg, 15.0f);
        const float cw = hayCats ? nvgTextBounds(vg, 0, 0, categoria.c_str(), nullptr, nullptr) : -32.0f;
        const float ow0 = nvgTextBounds(vg, 0, 0, orden.c_str(), nullptr, nullptr);
        nvgFillColor(vg, this->cat.tipo == 0 ? texto : foco);
        nvgTextAlign(vg, NVG_ALIGN_RIGHT | NVG_ALIGN_MIDDLE);
        nvgBeginPath(vg);
        nvgText(vg, lx + lw - ow0 - 32.0f, ly + 58.0f, categoria.c_str(), nullptr);
        nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
        if (hayCats) this->touchZone(lx + lw - ow0 - cw - 48.0f, ly + 38.0f, cw + 32.0f, 40.0f, [this] { this->abrirPanel(); });
        const float ow = ow0 + cw + 32.0f;
        nvgFontSize(vg, 16.0f);
        nvgFillColor(vg, tenue);
        nvgBeginPath(vg);
        nvgText(vg, lx, ly + 58.0f, cortar(vg, fmt::format("menus/ports/sub"_i18n, this->todos.size()), lw - ow - 40.0f).c_str(), nullptr);
        nvgFontSize(vg, 15.0f);
        nvgFillColor(vg, texto);
        nvgTextAlign(vg, NVG_ALIGN_RIGHT | NVG_ALIGN_MIDDLE);
        nvgBeginPath(vg);
        nvgText(vg, lx + lw, ly + 58.0f, orden.c_str(), nullptr);
        nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
        this->touchZone(lx + lw - ow0 - 16.0f, ly + 38.0f, ow0 + 32.0f, 40.0f, [] { pulsar(GLFW_GAMEPAD_BUTTON_Y); });
    }
    ly += 78.0f;

    /* Desplazamiento suave: el carrusel y la grilla se mueven juntos en pixeles (con inercia
       al soltar el dedo); el buscador y los chips se quedan pegados arriba al pasar el carrusel. */
    const float zonaTop = ly, zonaBot = y + height;
    const bool conCarrusel = this->hayCarrusel() && !dest.empty();
    const float altoCarr = conCarrusel ? 168.0f + 30.0f : 0.0f, altoChips = 52.0f;
    const float gapG = 18.0f;
    const float celdaG = (lw - (this->columnas - 1) * gapG) / this->columnas;
    const float filaHG = std::min(celdaG, 150.0f) + 58.0f;
    {
        const auto vis = this->visibles();
        const int filasG = ((int)vis.size() + this->columnas - 1) / this->columnas;
        const float vista = zonaBot - zonaTop;
        const float maximo = altoCarr + altoChips + filasG * filaHG - vista;
        const int fe = std::min(this->elegido, std::max(0, (int)vis.size() - 1)) / this->columnas;
        if (this->enCarrusel && conCarrusel) this->desliz.paso(maximo, 0.0f, altoCarr, vista);
        else this->desliz.paso(maximo, altoCarr + fe * filaHG, altoCarr + altoChips + (fe + 1) * filaHG, vista);
        if (!this->desliz.libre() && !vis.empty()) {
            // Lo elegido se queda en lo que se ve mientras manda el dedo.
            if (this->desliz.pos > altoCarr * 0.5f) this->enCarrusel = false;
            const float desde = std::max(this->desliz.limitada(), altoCarr) + altoChips - (altoCarr + altoChips);
            const float hasta = this->desliz.limitada() + vista - (altoCarr + altoChips);
            const int pri = std::max(0, (int)std::ceil(desde / filaHG - 0.01f));
            const int ult = std::min(filasG - 1, (int)std::floor(hasta / filaHG + 0.01f) - 1);
            const int f = std::clamp(fe, pri, std::max(pri, ult));
            this->elegido = std::min((int)vis.size() - 1, f * this->columnas + this->elegido % this->columnas);
        }
    }
    const NVGcolor celeste = this->a(oqb::oscuro() ? nvgRGB(143, 211, 240) : nvgRGB(20, 90, 125));
    const NVGcolor coral = this->a(OpenPakTab::colorAviso());
    // Lo que se sabe del port en la consola, con su color.
    const auto estadoDe = [&](const ports::Port& p, NVGcolor& c) {
        const int e = p.estado();
        const bool nueva = p.versionNueva();
        if (p.bloqueo && e == 0) {
            c = this->a(oqb::doradoTexto());
            return p.bloqueo.etiqueta;
        }
        c = nueva ? celeste : e == 1 ? this->a(oqb::verdeTexto()) : e == 2 ? coral : tenue;
        return i18n::getStr(nueva ? "menus/ports/estado_nueva" : e == 1 ? "menus/ports/estado_si" : e == 2 ? "menus/ports/estado_medias" : "menus/ports/estado_no");
    };
    const float chipsY = std::max(zonaTop, zonaTop + altoCarr - this->desliz.pos);

    // Carrusel de destacados: se va con la lista al bajar.
    if (conCarrusel && chipsY > zonaTop) {
        nvgSave(vg);
        nvgScissor(vg, x, zonaTop - 8.0f, width, chipsY - zonaTop + 8.0f);
        ly = zonaTop - this->desliz.pos;
        const float alto = 168.0f, gap = 14.0f;
        const float grandeW = lw * 0.52f;
        const float chicoW = (lw - grandeW - 2 * gap) / 2;
        const int n = dest.size();
        for (int k = 0; k < std::min(3, n); ++k) {
            const int cual = dest[(this->carr + k) % n];
            const float cx = k == 0 ? lx : lx + grandeW + gap + (k - 1) * (chicoW + gap);
            const float w = k == 0 ? grandeW : chicoW;
            Desliz::zona(this, cx, ly, w, alto, zonaTop, chipsY, [this, k, n] {
                this->enCarrusel = true;
                this->carr = (this->carr + k) % n;
                this->carrCambio = ahora();
                pulsar(GLFW_GAMEPAD_BUTTON_A);
            });
            if (k == 0 && this->enCarrusel && conFoco) {
                nvgBeginPath(vg);
                nvgRoundedRect(vg, cx - 5.0f, ly - 5.0f, w + 10.0f, alto + 10.0f, 22.0f);
                nvgStrokeColor(vg, foco);
                nvgStrokeWidth(vg, 3.0f);
                nvgStroke(vg);
            }
            if (cual == DONAR) {
                this->dibujarDonar(vg, ctx, cx, ly, w, alto, k == 0);
                continue;
            }
            ports::Port& p = this->todos[cual];
            // La portada difuminada de fondo, oscurecida para que se lea encima.
            const int img = this->portada(vg, p), detras = this->fondoDe(vg, p);
            nvgBeginPath(vg);
            nvgRoundedRect(vg, cx, ly, w, alto, 18.0f);
            if (detras > 0) {
                nvgFillPaint(vg, nvgImagePattern(vg, cx, ly - (w - alto) * 0.45f, w, w, 0, detras, this->getAlpha()));
                nvgFill(vg);
                nvgFillColor(vg, this->a(oqb::oscuro() ? nvgRGBA(8, 8, 12, 153) : nvgRGBA(252, 252, 254, 175)));
            }
            else
                nvgFillColor(vg, k == 0 ? this->a(oqb::tarjetaFila()) : fondo);
            nvgFill(vg);
            nvgStrokeColor(vg, this->a(oqb::velo(75)));
            nvgStrokeWidth(vg, 1.5f);
            nvgStroke(vg);
            const float lado = k == 0 ? 140.0f : 100.0f;
            const float ix = k == 0 ? cx + 14.0f : cx + (w - lado) / 2, iy = ly + (k == 0 ? 14.0f : 10.0f);
            nvgBeginPath(vg);
            nvgRoundedRect(vg, ix, iy, lado, lado, k == 0 ? 14.0f : 12.0f);
            if (img > 0)
                nvgFillPaint(vg, nvgImagePattern(vg, ix, iy, lado, lado, 0, img, this->getAlpha()));
            else
                nvgFillColor(vg, this->a(oqb::velo(30)));
            nvgFill(vg);
            NVGcolor color;
            const std::string estado = estadoDe(p, color);
            if (k > 0) {
                nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
                nvgFontSize(vg, 15.0f);
                nvgFillColor(vg, texto);
                nvgBeginPath(vg);
                nvgText(vg, cx + w / 2, ly + 128.0f, cortar(vg, p.nombre, w - 24.0f).c_str(), nullptr);
                nvgFontSize(vg, 13.0f);
                nvgFillColor(vg, color);
                nvgBeginPath(vg);
                nvgText(vg, cx + w / 2, ly + 149.0f, estado.c_str(), nullptr);
                nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
                continue;
            }
            const float tx = ix + lado + 18.0f, tw = cx + w - 18.0f - tx;
            nvgFontSize(vg, 14.0f);
            nvgFillColor(vg, this->a(oqb::acentoClaro()));
            nvgBeginPath(vg);
            nvgText(vg, tx, ly + 30.0f, "menus/ports/destacado"_i18n.c_str(), nullptr);
            // El nombre: se achica si no entra, y al final se corta.
            const int grande = vista::letraGrande(vg);
            nvgFontFaceId(vg, grande >= 0 ? grande : regular);
            const float tam = grande >= 0 ? 38.0f : 24.0f;
            nvgFontSize(vg, tam);
            if (const float mide = nvgTextBounds(vg, 0, 0, p.nombre.c_str(), nullptr, nullptr); mide > tw) nvgFontSize(vg, std::max(tam * 0.62f, tam * tw / mide));
            nvgFillColor(vg, texto);
            nvgBeginPath(vg);
            nvgText(vg, tx, ly + 63.0f, cortar(vg, p.nombre, tw + 1.0f).c_str(), nullptr);
            nvgFontFaceId(vg, regular);
            float dx = tx;
            const long long pesa = p.partesDe(0) > 1 ? p.totalDe(0) : p.total();
            for (const auto& [dato, c] : {std::pair<std::string, NVGcolor>{estado, p.estado() == 0 && !p.bloqueo ? texto : color}, {pesa > 0 ? tamano(pesa) : "", texto}}) {
                if (dato.empty()) continue;
                nvgFontSize(vg, 14.0f);
                const float dw = nvgTextBounds(vg, 0, 0, dato.c_str(), nullptr, nullptr) + 24.0f;
                nvgBeginPath(vg);
                nvgRoundedRect(vg, dx, ly + 90.0f, dw, 28.0f, 14.0f);
                nvgFillColor(vg, this->a(oqb::oscuro() ? nvgRGBA(20, 20, 24, 150) : nvgRGBA(255, 255, 255, 170)));
                nvgFill(vg);
                nvgStrokeColor(vg, this->a(oqb::velo(55)));
                nvgStrokeWidth(vg, 1.0f);
                nvgStroke(vg);
                nvgFillColor(vg, c);
                nvgBeginPath(vg);
                nvgText(vg, dx + 12.0f, ly + 105.0f, dato.c_str(), nullptr);
                dx += dw + 8.0f;
            }
            if (!p.nota.empty()) {
                nvgFontSize(vg, 14.0f);
                nvgFillColor(vg, coral);
                nvgBeginPath(vg);
                nvgText(vg, tx, ly + 138.0f, cortar(vg, p.nota, tw).c_str(), nullptr);
            }
        }
        // Puntos: cual se ve de cuantos.
        if (n > 1) {
            const float pw = 6.0f, larga = 18.0f, sep = 6.0f;
            float px = lx + lw / 2 - ((n - 1) * (pw + sep) + larga) / 2;
            for (int k = 0; k < n; ++k) {
                const bool sel = k == this->carr;
                nvgBeginPath(vg);
                nvgRoundedRect(vg, px, ly + alto + 12.0f, sel ? larga : pw, pw, pw / 2);
                nvgFillColor(vg, sel ? foco : borde);
                nvgFill(vg);
                px += (sel ? larga : pw) + sep;
            }
        }
        nvgRestore(vg);
    }
    ly = chipsY;

    // Buscador y chips en una fila.
    int instalados = 0, aMedias = 0, enPartes = 0, enCat = 0, nuevas = 0;
    for (const auto& p : this->todos) {
        if (!this->enCategoria(p)) continue;
        enCat++;
        const int e = p.estado();
        const bool nueva = p.versionNueva();
        instalados += e == 1 || nueva;
        nuevas += nueva;
        aMedias += e == 2 && !nueva;
        enPartes += p.partesDe(0) > 1;
    }
    // Ya no queda nada por actualizar (se acaba de actualizar): a Instalados.
    if (this->chip == 4 && nuevas == 0) this->chip = 1;
    // En «Por actualizar», Y actualiza todos (en los demas, cambia el orden).
    if (this->chipHint != (this->chip == 4)) {
        this->chipHint = this->chip == 4;
        this->updateActionHint(brls::Key::Y, this->chipHint ? "menus/ports/hint_actualizar_todos"_i18n : "menus/ports/hint_orden"_i18n);
        brls::Application::getGlobalHintsUpdateEvent()->fire();
    }
    {
        const float bw = 218.0f;
        this->touchZone(lx, ly, bw, 40.0f, [] { pulsar(GLFW_GAMEPAD_BUTTON_X); });
        nvgBeginPath(vg);
        nvgRoundedRect(vg, lx, ly, bw, 38.0f, 19.0f);
        nvgFillColor(vg, fondo);
        nvgFill(vg);
        nvgStrokeColor(vg, borde);
        nvgStrokeWidth(vg, 1.0f);
        nvgStroke(vg);
        nvgFontSize(vg, 15.0f);
        nvgFillColor(vg, this->filtro.empty() ? tenue : texto);
        nvgBeginPath(vg);
        const std::string b = this->filtro.empty() ? fmt::format("menus/ports/buscar"_i18n, enCat) : fmt::format("menus/ports/buscando"_i18n, this->filtro);
        nvgText(vg, lx + 20.0f, ly + 20.0f, cortar(vg, b, bw - 38.0f).c_str(), nullptr);

        const std::string chips[5] = {fmt::format("menus/ports/chip_todos"_i18n, enCat), fmt::format("menus/ports/chip_instalados"_i18n, instalados),
                                      fmt::format("menus/ports/chip_medias"_i18n, aMedias), fmt::format("menus/ports/chip_partes"_i18n, enPartes),
                                      fmt::format("menus/ports/chip_actualizar"_i18n, nuevas)};
        float cx = lx + bw + 12.0f;
        nvgFontSize(vg, 14.0f);
        for (const int i : this->chipsVisibles()) {
            const float w = nvgTextBounds(vg, 0, 0, chips[i].c_str(), nullptr, nullptr) + 26.0f;
            const bool sel = i == this->chip;
            const bool falta = i == 2 && aMedias > 0;
            const bool azul = i == 4;
            this->touchZone(cx, ly, w, 40.0f, [this, i] {
                this->chip = i;
                this->enCarrusel = false;
                this->elegido = 0;
        this->desliz.arriba();
            });
            nvgBeginPath(vg);
            nvgRoundedRect(vg, cx, ly + 2.0f, w, 34.0f, 17.0f);
            if (sel) {
                nvgFillColor(vg, texto);
                nvgFill(vg);
            }
            else {
                nvgFillColor(vg, fondo);
                nvgFill(vg);
                nvgStrokeColor(vg, borde);
                nvgStrokeWidth(vg, 1.0f);
                nvgStroke(vg);
            }
            nvgFillColor(vg, sel ? this->a(ctx->theme->backgroundColorRGB) : falta ? coral : azul ? celeste : texto);
            nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
            nvgBeginPath(vg);
            nvgText(vg, cx + w / 2, ly + 20.0f, chips[i].c_str(), nullptr);
            nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
            cx += w + 8.0f;
        }
        ly += altoChips;
    }

    // La grilla.
    const auto v = this->visibles();
    if (this->elegido >= (int)v.size()) this->elegido = std::max(0, (int)v.size() - 1);
    const float gap = gapG;
    const float celda = celdaG;
    const float lado = std::min(celda, 150.0f);
    const float filaH = filaHG;
    // La grilla, corrida en pixeles; se ve de los chips para abajo.
    const float gridTop = ly;
    const float base = zonaTop + altoCarr + altoChips - this->desliz.pos;

    nvgSave(vg);
    nvgScissor(vg, x, gridTop - 8.0f, width, y + height - gridTop + 8.0f);
    const int desde = std::max(0, (int)std::floor((gridTop - 8.0f - base) / filaH)) * this->columnas;
    for (int idx = desde; idx < (int)v.size(); ++idx) {
        ports::Port& p = this->todos[v[idx]];
        const int col = idx % this->columnas, fila = idx / this->columnas;
        const float cx = lx + col * (celda + gap), cy = base + fila * filaH;
        if (cy >= y + height) break;
        Desliz::zona(this, cx - gap / 2, cy, lado + gap, filaH, gridTop, y + height, [this, idx] {
                this->elegido = idx;
                this->enCarrusel = false;
                pulsar(GLFW_GAMEPAD_BUTTON_A);
            });
        const int img = this->portada(vg, p);
        nvgBeginPath(vg);
        nvgRoundedRect(vg, cx, cy, lado, lado, 14.0f);
        if (img > 0)
            nvgFillPaint(vg, nvgImagePattern(vg, cx, cy, lado, lado, 0, img, this->getAlpha()));
        else
            nvgFillColor(vg, this->a(oqb::velo(30)));
        nvgFill(vg);
        if (idx == this->elegido && conFoco && !this->enCarrusel) {
            nvgBeginPath(vg);
            nvgRoundedRect(vg, cx - 5.0f, cy - 5.0f, lado + 10.0f, lado + 10.0f, 18.0f);
            nvgStrokeColor(vg, foco);
            nvgStrokeWidth(vg, 3.0f);
            nvgStroke(vg);
        }
        /* Sobre la portada, solo lo que toca a esta consola: instalado, con una
           version nueva o sin terminar. */
        const bool nueva = p.versionNueva();
        const bool enCola = cola::idDe(p.nombre) != 0;
        const int e = p.estado();
        if (p.actualizacion)
            pildora(vg, cx + 7.0f, cy + 17.0f, "menus/ports/actualizacion"_i18n, 11.0f, this->a(nvgRGBA(10, 10, 8, 210)), this->a(nvgRGB(143, 211, 240)), 20.0f);
        if (e == 1 && !nueva && !enCola) check(vg, cx + lado - 20.0f, cy + lado - 20.0f, 13.0f, this->a(oqb::esmeralda()), this->a(oqb::sobreAcento()));
        const bool parado = p.bloqueo && e == 0 && !enCola;
        if (nueva || e == 2 || enCola || parado) {
            std::string banda;
            if (enCola)
                banda = "menus/ports/estado_en_cola"_i18n;
            else if (parado)
                banda = p.bloqueo.etiqueta;
            else if (nueva) {
                const long long pesa = p.bytesActualizacion();
                banda = pesa > 0 ? fmt::format("menus/ports/banda_actualizar_pesa"_i18n, tamano(pesa)) : "menus/ports/banda_actualizar"_i18n;
            }
            else {
                const int faltan = p.partesDe(0) - p.instaladas();
                const std::string va = p.dondeQuedo();
                banda = !va.empty() ? va : faltan < 1 ? "menus/ports/estado_medias"_i18n : faltan == 1 ? "menus/ports/falta_una"_i18n : fmt::format("menus/ports/faltan"_i18n, faltan);
            }
            nvgBeginPath(vg);
            nvgRoundedRectVarying(vg, cx, cy + lado - 28.0f, lado, 28.0f, 0, 0, 14.0f, 14.0f);
            nvgFillColor(vg, this->a(nvgRGBA(18, 20, 26, 238)));
            nvgFill(vg);
            // Sobre fondo oscuro en los dos temas: los colores claros.
            nvgFontSize(vg, 12.5f);
            nvgFillColor(vg, this->a(nueva || enCola ? nvgRGB(143, 211, 240) : parado ? nvgRGB(230, 185, 92) : nvgRGB(255, 158, 102)));
            nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
            nvgBeginPath(vg);
            nvgText(vg, cx + lado / 2, cy + lado - 13.0f, cortar(vg, banda, lado - 8.0f).c_str(), nullptr);
            nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
        }
        // Nombre y tamano, y si se actualizo hace poco en el catalogo.
        nvgFontSize(vg, 15.0f);
        nvgFillColor(vg, texto);
        nvgBeginPath(vg);
        nvgText(vg, cx, cy + lado + 17.0f, cortar(vg, p.nombre, lado).c_str(), nullptr);
        const long long total = p.partesDe(0) > 1 ? p.totalDe(0) : p.total();
        const std::string meta = total > 0 ? tamano(total) : p.partesDe(0) > 1 ? fmt::format("menus/ports/n_partes"_i18n, p.partesDe(0)) : "";
        nvgFontSize(vg, 13.0f);
        nvgFillColor(vg, tenue);
        nvgBeginPath(vg);
        float mx = nvgText(vg, cx, cy + lado + 38.0f, meta.c_str(), nullptr);
        if (p.recienActualizado()) {
            const NVGcolor verde = this->a(oqb::verdeTexto());
            if (!meta.empty()) mx += 8.0f;
            nvgBeginPath(vg);
            nvgCircle(vg, mx + 3.0f, cy + lado + 37.0f, 3.0f);
            nvgFillColor(vg, verde);
            nvgFill(vg);
            nvgBeginPath(vg);
            nvgText(vg, mx + 11.0f, cy + lado + 38.0f, cortar(vg, "menus/ports/nuevo"_i18n, cx + lado - mx - 11.0f).c_str(), nullptr);
        }
    }
    // La barra del recorrido rapido: donde va y en que grupo.
    if (t < this->barraHasta && v.size() > 1) {
        const float top = ly, bot = y + height - 16.0f;
        const float bx = lx + lw + 16.0f;
        nvgBeginPath(vg);
        nvgRoundedRect(vg, bx, top, 4.0f, bot - top, 2.0f);
        nvgFillColor(vg, borde);
        nvgFill(vg);
        const float fy = top + (bot - top - 40.0f) * this->elegido / (float)(v.size() - 1);
        nvgBeginPath(vg);
        nvgRoundedRect(vg, bx - 1.0f, fy, 6.0f, 40.0f, 3.0f);
        nvgFillColor(vg, foco);
        nvgFill(vg);
        const std::string et = fmt::format("menus/ports/barra"_i18n, this->grupoDe(this->todos[v[this->elegido]]), this->elegido + 1, v.size());
        nvgFontSize(vg, 18.0f);
        const float ew = nvgTextBounds(vg, 0, 0, et.c_str(), nullptr, nullptr) + 32.0f;
        nvgBeginPath(vg);
        nvgRoundedRect(vg, bx - 14.0f - ew, fy, ew, 40.0f, 20.0f);
        nvgFillColor(vg, this->a(nvgRGBA(10, 10, 8, 225)));
        nvgFill(vg);
        nvgFillColor(vg, this->a(nvgRGB(245, 243, 236)));
        nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
        nvgBeginPath(vg);
        nvgText(vg, bx - 14.0f - ew / 2, fy + 21.0f, et.c_str(), nullptr);
        nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
    }
    if (v.empty()) {
        nvgFontSize(vg, 17.0f);
        nvgFillColor(vg, tenue);
        nvgBeginPath(vg);
        nvgText(vg, lx + 4.0f, ly + 20.0f, "menus/ports/vacio"_i18n.c_str(), nullptr);
    }
    nvgRestore(vg);

    // El panel de categorias, encima de todo.
    if (this->panelCat && !this->categorias.empty()) {
        this->touchZones.clear();
        this->touchZone(x, y, width, height, [this] { this->panelCat = false; });
        nvgBeginPath(vg);
        nvgRect(vg, x, y, width, height);
        nvgFillColor(vg, this->a(nvgRGBA(0, 0, 0, 140)));
        nvgFill(vg);
        const float pw = 400.0f, px = lx + lw - pw, py = y + 24.0f, ph = height - 48.0f;
        nvgBeginPath(vg);
        nvgRoundedRect(vg, px, py, pw, ph, 18.0f);
        nvgFillColor(vg, this->a(ctx->theme->backgroundColorRGB));
        nvgFill(vg);
        nvgFillColor(vg, fondo);
        nvgFill(vg);
        nvgStrokeColor(vg, borde);
        nvgStrokeWidth(vg, 1.0f);
        nvgStroke(vg);
        this->touchZone(px, py, pw, ph, [] {});
        nvgFontFaceId(vg, this->fuente >= 0 ? this->fuente : regular);
        nvgFontSize(vg, 28.0f);
        nvgFillColor(vg, texto);
        nvgBeginPath(vg);
        nvgText(vg, px + 24.0f, py + 34.0f, "menus/ports/cat_titulo"_i18n.c_str(), nullptr);
        nvgFontFaceId(vg, regular);
        // Filas (44) y, antes del primer genero y la primera saga, su titulo (34).
        const float filaH = 40.0f, tituloH = 28.0f, top = py + 64.0f, bot = py + ph - 14.0f;
        std::vector<float> fy(this->categorias.size());
        std::vector<std::pair<float, std::string>> titulos;
        float acc = 0;
        for (size_t i = 0; i < this->categorias.size(); ++i) {
            const int tp = this->categorias[i].tipo;
            if (tp != 0 && (i == 0 || this->categorias[i - 1].tipo != tp)) {
                titulos.emplace_back(acc, "menus/ports/cat_generos"_i18n);
                acc += tituloH;
            }
            fy[i] = acc;
            acc += filaH;
        }
        const float vista = bot - top;
        if (this->panelSeguir) {
            const float sy = fy[this->panelSel];
            if (sy < this->panelDesp) this->panelDesp = sy - (this->panelSel > 0 && this->categorias[this->panelSel - 1].tipo != this->categorias[this->panelSel].tipo ? tituloH : 0);
            if (sy + filaH > this->panelDesp + vista) this->panelDesp = sy + filaH - vista;
            this->panelSeguir = false;
        }
        this->panelDesp = std::clamp(this->panelDesp, 0.0f, std::max(0.0f, acc - vista));
        nvgSave(vg);
        nvgIntersectScissor(vg, px, top, pw, vista);
        nvgFontSize(vg, 14.0f);
        nvgFillColor(vg, tenue);
        for (const auto& [ty, t] : titulos) {
            nvgBeginPath(vg);
            nvgText(vg, px + 24.0f, top + ty - this->panelDesp + tituloH / 2 + 4.0f, t.c_str(), nullptr);
        }
        for (size_t i = 0; i < this->categorias.size(); ++i) {
            const float ry = top + fy[i] - this->panelDesp;
            if (ry + filaH < top || ry > bot) continue;
            const Categoria& c = this->categorias[i];
            const bool sel = (int)i == this->panelSel;
            const bool actual = c.tipo == this->cat.tipo && c.nombre == this->cat.nombre;
            Desliz::zona(this, px + 12.0f, ry, pw - 24.0f, filaH, top, bot, [this, i] { this->elegirCategoria(i); });
            if (sel) {
                nvgBeginPath(vg);
                nvgRoundedRect(vg, px + 12.0f, ry + 2.0f, pw - 24.0f, filaH - 4.0f, 10.0f);
                nvgFillColor(vg, this->a(oqb::tarjetaFila()));
                nvgFill(vg);
                nvgStrokeColor(vg, foco);
                nvgStrokeWidth(vg, 2.0f);
                nvgStroke(vg);
            }
            nvgFontSize(vg, 17.0f);
            nvgFillColor(vg, actual ? foco : texto);
            nvgBeginPath(vg);
            const std::string n = c.tipo == 0 ? "menus/ports/cat_todas"_i18n : textos::catalogo(c.nombre);
            nvgText(vg, px + 28.0f, ry + filaH / 2, cortar(vg, n, pw - 130.0f).c_str(), nullptr);
            nvgFontSize(vg, 14.0f);
            nvgFillColor(vg, tenue);
            nvgTextAlign(vg, NVG_ALIGN_RIGHT | NVG_ALIGN_MIDDLE);
            nvgBeginPath(vg);
            nvgText(vg, px + pw - 28.0f, ry + filaH / 2, std::to_string(c.juegos).c_str(), nullptr);
            nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
        }
        nvgRestore(vg);
    }
}
