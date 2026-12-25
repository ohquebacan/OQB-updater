// Retomar un port a medias (source/zip_vivo.cpp), en la computadora.
//   prueba zip carpetaBuena semilla vueltas
// Cada vuelta instala el zip con cortes de red, cancelaciones, apagones de
// golpe (el proceso muere y lo que no estaba asegurado se ensucia), archivos
// borrados y bytes mal bajados, y al final compara todo con la carpeta buena.
#include <sys/wait.h>
#include <unistd.h>
#include <atomic>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <random>
#include <vector>
#include "actividad.hpp"
#include "constants.hpp"
#include "download.hpp"
#include "fs.hpp"
#include "progress_event.hpp"
#include "zip_vivo.hpp"
namespace sf = std::filesystem;
static std::string ZIP; static std::uint64_t N; static std::mt19937_64 g;
static std::uint64_t azar(std::uint64_t n) { return n ? g() % n : 0; }
// Que hace la red en esta corrida.
static struct { int cortes = 0, sucios = 0; std::uint64_t cancelar = ~0ull, matar = ~0ull; long codigo = 0; int muerta = 0, lenta = 0; } red;
static std::uint64_t bajados = 0; static int pedidos = 0;
static std::string leer(const std::string& r) { std::ifstream f(r, std::ios::binary); return {std::istreambuf_iterator<char>(f), {}}; }
static std::string trozo(std::uint64_t a, std::uint64_t n) { std::ifstream f(ZIP, std::ios::binary); f.seekg(a); std::string s(n, 0); f.read(s.data(), n); s.resize(f.gcount()); return s; }
namespace actividad { void paso(const std::string&) {} void detalle(const std::string&) {} std::string texto(const char* c, const std::string&) { return c; } std::string nombre(const std::string& r) { return r; } }
namespace fs {
void createTree(std::string p) { const auto b = p.rfind('/'); if (b != std::string::npos) sf::create_directories(p.substr(0, b)); }
FILE* abrirParaEscribir(const std::string& p, std::uint64_t) { return std::fopen(p.c_str(), "wb"); }
Result getFreeStorageSD(s64& l) { l = 1ll << 40; return 0; }
}
namespace download {
long rango(const std::string&, std::uint64_t a, std::uint64_t b, std::string& o, std::uint64_t* t) { o = trozo(a, b - a + 1); if (t) *t = N; return 206; }
static long servir(std::uint64_t a, std::uint64_t fin, const Recibir& r, bool fallar) {
    std::uint64_t corte = ~0ull, sucio = ~0ull;
    if (fallar && red.cortes > 0) { --red.cortes; corte = a + azar(fin - a); }
    if (fallar && red.sucios > 0) { --red.sucios; sucio = a + azar(fin - a); }
    std::ifstream f(ZIP, std::ios::binary); f.seekg(a); std::vector<char> b(200000);
    while (a < fin) {
        std::uint64_t n = std::min<std::uint64_t>(1 + azar(b.size()), fin - a);
        if (corte - a < n) n = corte - a;
        if (n == 0) return 0;
        f.read(b.data(), n);
        if (red.lenta) usleep(red.lenta);
        if (sucio >= a && sucio < a + n) b[sucio - a] ^= 0x10;
        if (fallar) { if (bajados + n >= red.matar) raise(SIGKILL); if (bajados + n >= red.cancelar) { ProgressEvent::instance().setInterupt(true); return 0; } }
        if (!r(reinterpret_cast<std::uint8_t*>(b.data()), n)) return 0;
        a += n; bajados += n;
    }
    return 206;
}
long enVivo(const std::string&, const Recibir& r) { return servir(0, N, r, true); }
long enVivoRango(const std::string&, std::uint64_t a, std::uint64_t b, const Recibir& r) { return servir(a, b + 1, r, false); }
long enVivoDesde(const std::string&, std::uint64_t a, std::uint64_t t, const Recibir& r) {
    ++pedidos; if (t != N) return 601; if (red.codigo) return red.codigo; if (red.muerta) return 0;
    return servir(a, t, r, true);
}
}
static int mal = 0, bien = 0;
static void ver(bool c, const std::string& q) { if (c) ++bien; else { ++mal; std::printf("MAL %s\n", q.c_str()); } }
static bool iguales(const std::string& buena) {
    size_t a = 0, b = 0;
    for (const auto& e : sf::recursive_directory_iterator(buena)) if (e.is_regular_file()) { ++a; if (leer(e.path().string()) != leer("sd/" + sf::relative(e.path(), buena).string())) { std::printf("  distinto: %s\n", e.path().c_str()); return false; } }
    for (const auto& e : sf::recursive_directory_iterator("sd")) b += e.is_regular_file();
    return a == b;
}
static void limpiar() { sf::remove_all("sd"); sf::remove_all("cfg"); sf::create_directories("sd"); sf::create_directories("cfg"); }
static const std::string P = "cfg/punto";
static long correr() { ProgressEvent::instance().reset(); bajados = 0; pedidos = 0; const auto i = zipvivo::leerIndice("u"); if (!i.apto) return -1; return zipvivo::instalar("u", i, P); }
int main(int c, char** v) {
    if (c < 5) return 2;
    ZIP = v[1]; N = sf::file_size(ZIP); const std::string buena = v[2]; g.seed(atoi(v[3])); const int vueltas = atoi(v[4]);
    zipvivo::Avance av; std::uint64_t ahorro = 0, puntos = 0;
    { limpiar(); red = {}; ver(correr() == 200, "de corrido"); ver(iguales(buena), "de corrido: iguales"); ver(!sf::exists(P), "de corrido: sin punto"); ver(bajados <= N, "de corrido: una vez"); }
    { limpiar(); red = {}; red.muerta = 1; ver(correr() == 600, "sin red: falla"); ver(pedidos == 10, "sin red: reintenta y se rinde"); red.muerta = 0; ver(correr() == 200 && iguales(buena), "sin red: despues si"); }
    { limpiar(); red = {}; red.codigo = 404; ver(correr() == 404 && pedidos == 1, "404: no insiste"); red.codigo = 503; ver(correr() == 600 && pedidos == 10, "503: insiste"); red.codigo = 601; ver(correr() == 601 && pedidos == 1, "otro archivo: no lo mezcla"); }
    // Cortado al 30, 60 y 90 %: lo que falta y nada mas (un poco de margen: el ultimo punto).
    for (const int pct : {30, 60, 90}) for (const int modo : {0, 1}) {
        limpiar(); red = {}; const std::uint64_t donde = N * pct / 100; const std::string q = "al " + std::to_string(pct) + (modo ? " % apagada" : " % cancelada");
        if (modo) { std::fflush(stdout); const pid_t h = fork(); if (!h) { red.matar = donde; red.lenta = 4000; correr(); _exit(0); } int e; waitpid(h, &e, 0); ver(WIFSIGNALED(e), q); }
        else { red.cancelar = donde; ver(correr() == 600, q); }
        ver(zipvivo::leerAvance(P, av), q + ": hay punto"); red = {};
        ver(correr() == 200 && iguales(buena), q + ": iguales");
        const double de_mas = (double(bajados) - double(N - donde)) / N * 100; ver(de_mas < 12, q + ": rebajo " + std::to_string(de_mas) + " % de mas");
    }
    for (int k = 0; k < vueltas; ++k) {
        limpiar(); std::string q = "vuelta " + std::to_string(k); int pasos = 1 + azar(5);
        for (int j = 0; j < pasos; ++j) {
            red = {}; red.cortes = azar(4); red.sucios = azar(5) == 0; const int modo = azar(3); const std::uint64_t donde = azar(N);
            q += " " + std::to_string(modo) + "@" + std::to_string(donde);
            const bool habia = zipvivo::leerAvance(P, av); const std::uint64_t antes = habia ? av.bajado : 0;
            if (modo == 0) { red.cancelar = donde; const long r = correr(); if (r == 200) { ver(iguales(buena), q + ": termino"); limpiar(); continue; } ver(r == 600, q + ": cancelada " + std::to_string(r)); ver(zipvivo::leerAvance(P, av) || bajados == 0, q + ": deja el punto"); if (zipvivo::leerAvance(P, av)) ver(av.bajado >= antes || red.sucios == 0, q + ": no retrocede"); }
            else {
                // Apagon: el proceso muere de golpe.
                std::fflush(stdout);
                const pid_t h = fork(); if (h == 0) { red.matar = modo == 1 ? donde : donde / 2; const long r = correr(); _exit(r == 200 ? 0 : 7); }
                int e = 0; waitpid(h, &e, 0);
                if (WIFEXITED(e) && WEXITSTATUS(e) == 0) { ver(iguales(buena), q + ": termino"); limpiar(); continue; }
                ver(WIFSIGNALED(e), q + ": murio");
                // Lo escrito despues del ultimo punto puede quedar con basura.
                if (azar(2)) {
                    std::vector<sf::path> t; for (const auto& a : sf::recursive_directory_iterator("sd")) if (a.is_regular_file() && a.file_size()) t.push_back(a.path());
                    std::sort(t.begin(), t.end(), [](auto& a, auto& b) { return sf::last_write_time(a) > sf::last_write_time(b); });
                    if (!t.empty()) { const auto n = sf::file_size(t[0]); std::fstream f(t[0], std::ios::in | std::ios::out | std::ios::binary); f.seekp(n - 1 - azar(std::min<std::uint64_t>(n, 5000))); f.put(char(g())); }
                }
            }
            if (zipvivo::leerAvance(P, av)) { ++puntos; if (azar(4) == 0) { // alguien borro o corto un archivo ya instalado
                std::vector<sf::path> t; for (const auto& a : sf::recursive_directory_iterator("sd")) if (a.is_regular_file()) t.push_back(a.path());
                if (!t.empty()) { const auto& x = t[azar(t.size())]; if (azar(2)) sf::remove(x); else sf::resize_file(x, sf::file_size(x) / 2); } } }
            if (azar(12) == 0 && sf::exists(P)) { std::fstream f(P, std::ios::in | std::ios::out | std::ios::binary); f.seekp(azar(sf::file_size(P))); f.put(char(g())); } // punto roto
        }
        const bool hay = zipvivo::leerAvance(P, av); red = {}; red.cortes = azar(3); const long r = correr();
        ver(r == 200, q + ": final " + std::to_string(r)); ver(iguales(buena), q + ": iguales"); ver(!sf::exists(P) && !sf::exists(P + ".nuevo"), q + ": sin punto"); if (hay) ahorro += N > bajados ? N - bajados : 0;
    }
    std::printf("%s: %d bien, %d mal; %llu puntos, %.0f %% de lo pendiente no se rebajo\n", sf::path(ZIP).filename().c_str(), bien, mal, (unsigned long long)puntos, vueltas ? 100.0 * ahorro / (double(N) * vueltas) : 0.0);
    return mal != 0;
}
