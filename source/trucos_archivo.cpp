#include "trucos_archivo.hpp"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>

#ifndef TRUCOS_COMPLETOS
#define TRUCOS_COMPLETOS "/config/aio-switch-updater/trucos-completos/"
#endif

namespace {
    constexpr size_t BYTES = 64 * 1024 - 1, PALABRAS = 256;

    std::string leerArchivo(const std::string& ruta)
    {
        std::ifstream f(ruta, std::ios::binary);
        return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    }

    // Aparte y despues el cambio: en la SD un rename no pisa un archivo que ya existe.
    bool escribir(const std::string& ruta, const std::string& texto)
    {
        const std::string tmp = ruta + ".tmp";
        std::error_code ec;
        {
            std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
            f << texto;
            f.close();
            if (!f) {
                std::filesystem::remove(tmp, ec);
                return false;
            }
        }
        std::filesystem::remove(ruta, ec);
        std::filesystem::rename(tmp, ruta, ec);
        return !ec;
    }

    // Donde se guarda el original: <Title ID>-<Build ID>.txt
    std::string respaldoDe(const std::string& ruta)
    {
        const std::filesystem::path p(ruta);
        std::string n = p.parent_path().parent_path().filename().string() + "-" + p.stem().string();
        std::transform(n.begin(), n.end(), n.begin(), [](unsigned char c) { return std::toupper(c); });
        return std::string(TRUCOS_COMPLETOS) + n;
    }

    std::string huella(const std::string& t) { return std::to_string(t.size()) + " " + std::to_string(std::hash<std::string>{}(t)); }

    bool esGrafico(const std::string& nombre)
    {
        std::string n = nombre;
        std::transform(n.begin(), n.end(), n.begin(), [](unsigned char c) { return std::tolower(c); });
        if (n.rfind("default ", 0) == 0) n = n.substr(8);
        for (const char* inicio : {"aa ", "shadow ", "dof ", "docked ", "handheld "})
            if (n.rfind(inicio, 0) == 0) return true;
        for (const char* clave : {"fps", "rrs", "resolution", "drs ", "sharpening", "vignette", "motion blur", "film grain", "chrom ab", "chromatic", "lens flare", "sky light", "exposure",
                                  "view distance", "shadow distance", "shadow quality", "depth of field", "anisotropic", "filtering", "msaa", "fxaa", "taa", "anti-alias", "antialias", "ssao", "ssa0",
                                  "bloom", "gfx", "graphics", "foggy", "tone mapper", "detail mode", "foliage", "load textures", "max quality", "distortion effects"})
            if (n.find(clave) != std::string::npos) return true;
        return false;
    }

    enum class Linea { Vacia, Codigo, Texto, Rota };

    // Codigo: solo grupos de ocho cifras hexadecimales. Texto: un comentario, sin ninguno.
    Linea revisar(const std::string& l, size_t& palabras)
    {
        size_t n = 0;
        bool otro = false;
        for (size_t i = 0; i < l.size();) {
            if (std::isspace(static_cast<unsigned char>(l[i]))) {
                ++i;
                continue;
            }
            size_t k = i;
            while (k < l.size() && !std::isspace(static_cast<unsigned char>(l[k]))) ++k;
            const bool hex = std::all_of(l.begin() + i, l.begin() + k, [](unsigned char c) { return std::isxdigit(c); });
            if (hex && (k - i) % 8 == 0) n += (k - i) / 8;
            else otro = true;
            i = k;
        }
        if (!n) return otro ? Linea::Texto : Linea::Vacia;
        if (otro) return Linea::Rota;
        palabras += n;
        return Linea::Codigo;
    }
}  // namespace

namespace {
std::vector<trucosArchivo::Truco> partir(const std::string& texto, bool& limpio)
{
    using trucosArchivo::Truco;
    limpio = true;
    // Cada truco empieza en una linea con [ o {.
    std::vector<size_t> inicios;
    bool principio = true;
    for (size_t i = 0; i < texto.size(); ++i) {
        const char c = texto[i];
        if (principio && (c == '[' || c == '{')) inicios.push_back(i);
        if (c == '\n') principio = true;
        else if (!std::isspace(static_cast<unsigned char>(c)) && !(i < 3 && static_cast<unsigned char>(c) >= 0x80)) principio = false;
    }
    // Algo escrito antes del primer truco (o la marca de UTF-8) tambien lo hace fallar.
    const size_t antes = inicios.empty() ? texto.size() : inicios[0];
    if (std::any_of(texto.begin(), texto.begin() + antes, [](unsigned char c) { return !std::isspace(c); })) limpio = false;
    std::vector<Truco> out;
    for (size_t k = 0; k < inicios.size(); ++k) {
        Truco t;
        const std::string crudo = texto.substr(inicios[k], (k + 1 < inicios.size() ? inicios[k + 1] : texto.size()) - inicios[k]);
        t.maestro = crudo[0] == '{';
        const size_t fin = crudo.find(t.maestro ? '}' : ']');
        if (fin == std::string::npos) {
            limpio = false;
            continue;
        }
        t.nombre = crudo.substr(1, std::min<size_t>(fin - 1, 63));
        t.bloque = crudo.substr(0, fin + 1);
        for (size_t i = fin + 1; i < crudo.size();) {
            const size_t sig = std::min(crudo.find('\n', i), crudo.size() - 1) + 1;
            const std::string linea = crudo.substr(i, sig - i);
            const Linea que = revisar(linea, t.palabras);
            if (que == Linea::Rota) t.roto = true;
            if (que == Linea::Codigo || que == Linea::Vacia) t.bloque += linea;
            else limpio = false;
            i = sig;
        }
        t.grafico = esGrafico(t.nombre);
        out.push_back(std::move(t));
    }
    return out;
}
}  // namespace

std::vector<trucosArchivo::Truco> trucosArchivo::leer(const std::string& texto)
{
    bool limpio;
    return partir(texto, limpio);
}

size_t trucosArchivo::cuantos(const std::string& texto)
{
    const auto v = leer(texto);
    return std::count_if(v.begin(), v.end(), [](const Truco& t) { return !t.maestro && !t.roto && t.palabras; });
}

std::vector<trucosArchivo::Truco> trucosArchivo::elegibles(const std::string& texto)
{
    std::vector<Truco> out;
    std::set<std::string> vistos;
    for (auto& t : leer(texto))
        if (!t.maestro && !t.roto && t.palabras && t.palabras <= PALABRAS && vistos.insert(t.nombre).second) out.push_back(std::move(t));
    return out;
}

bool trucosArchivo::excede(const std::string& texto)
{
    if (texto.size() > BYTES) return true;
    bool limpio;
    size_t n = 0, maestros = 0;
    for (const auto& t : partir(texto, limpio)) {
        if (t.roto || t.palabras > PALABRAS) return true;
        n += !t.maestro && t.palabras;
        maestros += t.maestro && t.palabras;
    }
    return !limpio || n > MAXIMO || maestros > 1;
}

std::string trucosArchivo::completo(const std::string& ruta)
{
    const std::string actual = leerArchivo(ruta), respaldo = respaldoDe(ruta);
    // Si el archivo ya no es el que se recorto (otra base, uno puesto a mano), manda el.
    if (!actual.empty() && leerArchivo(respaldo + ".ok") == huella(actual)) {
        std::string t = leerArchivo(respaldo + ".txt");
        if (!t.empty()) return t;
    }
    return actual;
}

bool trucosArchivo::ajustar(const std::string& ruta, const std::set<std::string>& encendidos)
{
    const std::string todo = completo(ruta);
    if (!excede(todo)) return true;
    const auto trucos = leer(todo);
    std::vector<bool> queda(trucos.size(), false);
    size_t n = 0, bytes = 0;
    bool maestro = false;  // solo puede haber uno
    std::set<std::string> nombres;
    const auto poner = [&](size_t i) {
        const Truco& t = trucos[i];
        const bool cuenta = !t.maestro && t.palabras;
        // Un nombre repetido no se puede encender por separado: con uno basta.
        if (queda[i] || t.roto || t.palabras > PALABRAS || (t.maestro && maestro) || bytes + t.bloque.size() + 1 > BYTES || (cuenta && (n >= MAXIMO || !nombres.insert(t.nombre).second))) return;
        queda[i] = true;
        bytes += t.bloque.size() + 1;
        n += cuenta;
        maestro |= t.maestro && t.palabras;
    };
    for (size_t i = 0; i < trucos.size(); ++i)
        if (trucos[i].maestro) poner(i);
    for (size_t i = 0; i < trucos.size(); ++i)
        if (trucos[i].palabras && encendidos.count(trucos[i].nombre)) poner(i);
    for (size_t i = 0; i < trucos.size(); ++i)
        if (trucos[i].palabras && !trucos[i].grafico) poner(i);
    for (size_t i = 0; i < trucos.size(); ++i)
        if (trucos[i].palabras) poner(i);
    std::string texto;
    for (size_t i = 0; i < trucos.size(); ++i) {
        if (!queda[i]) continue;
        texto += trucos[i].bloque;
        if (texto.back() != '\n') texto += '\n';
    }
    if (!n) return true;  // ninguno sirve: se deja como esta
    const std::string respaldo = respaldoDe(ruta);
    std::error_code ec;
    std::filesystem::create_directories(TRUCOS_COMPLETOS, ec);
    // El original primero: si algo se corta, no se pierde ningun truco.
    if (leerArchivo(respaldo + ".txt") != todo && !escribir(respaldo + ".txt", todo)) return false;
    if (leerArchivo(ruta) == texto) return true;
    return escribir(respaldo + ".ok", huella(texto)) && escribir(ruta, texto);
}

trucosArchivo::Interruptores trucosArchivo::interruptores(const std::string& carpeta)
{
    Interruptores out;
    const std::string t = leerArchivo(carpeta + "toggles.txt");
    for (size_t i = t.find('['); i != std::string::npos; i = t.find('[', i)) {
        const size_t fin = t.find(']', i);
        if (fin == std::string::npos) break;
        size_t a = fin + 1;
        while (a < t.size() && std::isspace(static_cast<unsigned char>(t[a]))) ++a;
        size_t b = a;
        while (b < t.size() && !std::isspace(static_cast<unsigned char>(t[b]))) ++b;
        std::string v = t.substr(a, b - a);
        std::transform(v.begin(), v.end(), v.begin(), [](unsigned char c) { return std::tolower(c); });
        out.emplace_back(t.substr(i + 1, std::min<size_t>(fin - i - 1, 63)), v == "true" || v == "1" || v == "on");
        i = b;
    }
    return out;
}

bool trucosArchivo::guardarInterruptores(const std::string& carpeta, const Interruptores& v)
{
    std::string t;
    for (const auto& [nombre, si] : v) t += "[" + nombre + "]\n" + (si ? "true\n" : "false\n");
    return escribir(carpeta + "toggles.txt", t);
}

std::set<std::string> trucosArchivo::encendidos(const std::string& carpeta)
{
    std::set<std::string> out;
    for (const auto& [nombre, si] : interruptores(carpeta))
        if (si) out.insert(nombre);
    return out;
}
