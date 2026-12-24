#include <algorithm>
#include <atomic>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <iterator>
#include <json.hpp>
#include <map>
#include <memory>
#include <sstream>
#include <vector>
using u64 = uint64_t; using Result = int;
#define R_FAILED(x) ((x) != 0)
constexpr int STATUS_INCOMPLETE_DOWNLOAD = 501, STATUS_NO_SPACE = 502, STATUS_EXTRACT_FAILED = 503;
constexpr const char CUSTOM_FILENAME[] = "/config/aio-switch-updater/custom.zip", ROOT_PATH[] = "/", HEKATE_IPL_PATH[] = "/bootloader/hekate_ipl.ini";
namespace sf = std::filesystem;
bool existe(const std::string& p) { std::error_code e; return sf::exists(p, e); }
std::string leer(const std::string& p) { std::ifstream f(p, std::ios::binary); return {std::istreambuf_iterator<char>(f), {}}; }
void poner(const std::string& p, const std::string& t) { sf::create_directories(sf::path(p).parent_path()); std::ofstream(p, std::ios::binary) << t; }
struct ProgressEvent {
    static ProgressEvent& instance() { static ProgressEvent e; return e; }
    long st = 0; bool in = false; int s = 0;
    void setStatusCode(long x) { st = x; } double getStatusCode() { return st; } void setInterupt(bool x) { in = x; } bool getInterupt() { return in; }
    void setStep(int x) { s = x; } int getMax() { return 60; }
};
namespace fs {
    bool copyFile(const std::string& a, const std::string& b) { std::ifstream s(a, std::ios::binary); if (!s.good()) return false; std::ofstream d(b, std::ios::binary); if (!d.good()) return false; d << s.rdbuf(); return true; }
    bool removeDir(const std::string& p) { std::error_code e; return sf::remove_all(p, e) > 0; }
    void createTree(const std::string& p) { std::error_code e; sf::create_directories(p, e); }
    void writeJsonToFile(const nlohmann::ordered_json& j, const std::string& p) { poner(p, j.dump()); }
    nlohmann::ordered_json parseJsonFile(const std::string& p) { return nlohmann::ordered_json::parse(leer(p), nullptr, false); }
}
// Un hoc.kip: de quien es y, en su tabla, los ajustes del usuario.
std::string hoc(const std::string& de, const std::string& aj) { std::string t = "KIP " + de + ";CUST01234567" + aj; t.resize(("KIP " + de + ";").size() + 0x68C8 + 64, '.'); return t; }
std::map<std::string, std::map<std::string, std::string>> zips;  // url -> archivos
std::string fallaBajar, fallaExtraer, cancelaBajar;              // url que falla
enum class contentType { custom };
namespace util {
    bool isArchive(const std::string& p) { return zips.count(leer(p)); }
    std::string getErrorMessage(long s) { return "error " + std::to_string(s); }
    void downloadArchive(const std::string& u, contentType, long& s) {
        auto& e = ProgressEvent::instance(); sf::remove(CUSTOM_FILENAME);
        if (u == fallaBajar) { e.setStatusCode(500); s = 500; return; }
        if (u == cancelaBajar) { e.setInterupt(true); return; }
        poner(CUSTOM_FILENAME, u); s = 200;
    }
    void downloadArchive(const std::string& u, contentType c) { long s; downloadArchive(u, c, s); }
}
namespace extract {
    bool hayEspacioPara(const std::string&) { return true; }
    bool zipIntegro(const std::string&, bool) { return true; }
    void extract(const std::string& z, const std::string&, bool) {
        const std::string u = leer(z); int n = 0;
        for (auto& [p, t] : zips[u]) {
            const bool pend = p == "/atmosphere/package3" || p == "/atmosphere/stratosphere.romfs";
            // Falla en el tercero: package3.aio se borra, como con un CRC malo, y lo demás queda copiado.
            if (u == fallaExtraer && pend && p == "/atmosphere/package3") { sf::remove(p + ".aio"); ProgressEvent::instance().setStatusCode(STATUS_EXTRACT_FAILED); continue; }
            poner(pend ? p + ".aio" : p, t); ++n;
        }
    }
}
std::string packActual;
namespace packVersion { std::string keyFromUrl(const std::string& u) { return u; } std::string current() { return packActual; } }
namespace estadoPack { void anotarInstalado() {} }
namespace fwd { bool exists(const std::string&) { return false; } std::string resultToString(int) { return ""; } }
int crearAcceso() { return 0; }
namespace brls { namespace i18n { std::string getStr(const std::string& k) { return k; } } }
std::string t(const std::string& k) { return k; }
std::string textoSim(const std::string& k, const std::string& a = "") { return k.substr(k.rfind('/') + 1) + ":" + a; }
struct NexusTab { struct Reponer { std::string url, fecha; }; static bool instalado(), conOverclock(), pasarAjustesHoc(const std::string&, const std::string&); static std::string reponer(const Reponer&); };
