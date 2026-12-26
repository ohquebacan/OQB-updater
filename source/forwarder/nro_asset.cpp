#include "download.hpp"
#include <cctype>
#include <algorithm>
#include <map>
#include <set>
#include <mutex>
// Lee el asset section de un NRO (icono JPEG + NACP) para armar el forwarder.
#include <switch.h>

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>
#include <utility>

#include "forwarder.hpp"
#include "forwarder/result.hpp"

namespace fwd {
namespace {

    // Icono de reserva para NROs sin assets propios. El menú HOME sólo acepta
    // JPEG de 256x256, así que no sirve reutilizar el png de la interfaz.
    constexpr const char FALLBACK_ICON[] = "romfs:/forwarder_icon.jpg";

    struct FileCloser
    {
        FILE* f;
        ~FileCloser()
        {
            if (f) std::fclose(f);
        }
    };

    bool readAt(FILE* f, s64 offset, void* out, size_t size)
    {
        if (std::fseek(f, offset, SEEK_SET) != 0) return false;
        return std::fread(out, 1, size, f) == size;
    }

    // "JKSV.nro" -> "JKSV"
    std::string nameFromPath(const std::string& path)
    {
        return std::filesystem::path(path).stem().string();
    }

    // El menú HOME sólo muestra bien un JPEG de 256x256, normal (no progresivo)
    // y de hasta 128 KB; con cualquier otra cosa dibuja un mosaico roto o se
    // queda con el ícono cargando para siempre (pasó con el genérico, que era
    // progresivo, en los ports de varias partes). Los NROs pueden traer el
    // icono que quieran, así que hay que mirarlo antes de meterlo en el NCA.
    bool isValidHomeMenuIcon(const std::vector<u8>& icon)
    {
        // SOI
        if (icon.size() < 4 || icon.size() > 0x20000 || icon[0] != 0xFF || icon[1] != 0xD8) {
            return false;
        }

        size_t i = 2;
        while (i + 9 < icon.size()) {
            if (icon[i] != 0xFF) return false;

            const u8 marker = icon[i + 1];
            const u16 len = (icon[i + 2] << 8) | icon[i + 3];
            if (len < 2) return false;

            // SOF2 es progresivo: el menú HOME no lo dibuja.
            if (marker == 0xC2) return false;
            // SOF0/1: acá vienen alto y ancho.
            if (marker == 0xC0 || marker == 0xC1) {
                const u16 h = (icon[i + 5] << 8) | icon[i + 6];
                const u16 w = (icon[i + 7] << 8) | icon[i + 8];
                return w == 256 && h == 256;
            }

            i += 2 + len;
        }

        return false;
    }

    // Deja el archivo posicionado y devuelve el asset header si el NRO trae uno.
    bool readNroHeaders(FILE* f, NroHeader& header, NroAssetHeader& asset)
    {
        NroStart start{};
        if (!readAt(f, 0, &start, sizeof(start)) || !readAt(f, sizeof(start), &header, sizeof(header))) {
            return false;
        }
        if (header.magic != NROHEADER_MAGIC) {
            return false;
        }

        // El asset header, si existe, va justo después del cuerpo del NRO.
        return readAt(f, header.size, &asset, sizeof(asset)) &&
               asset.magic == NROASSETHEADER_MAGIC &&
               asset.version <= NROASSETHEADER_VERSION;
    }

}  // namespace

std::string nameFromNro(const std::string& nro_path)
{
    FILE* raw = std::fopen(nro_path.c_str(), "rb");
    if (!raw) return nameFromPath(nro_path);
    FileCloser closer{raw};

    NroHeader header{};
    NroAssetHeader asset{};
    if (readNroHeaders(raw, header, asset) && asset.nacp.size >= sizeof(NacpStruct)) {
        NacpStruct nacp{};
        if (readAt(raw, header.size + asset.nacp.offset, &nacp, sizeof(nacp))) {
            NacpLanguageEntry* entry = nullptr;
            if (R_SUCCEEDED(nacpGetLanguageEntry(&nacp, &entry)) && entry && entry->name[0]) {
                return entry->name;
            }
        }
    }

    return nameFromPath(nro_path);
}

namespace {
    std::mutex iconosMutex;
    std::map<std::string, std::string> iconosPropios;  // .nro en minusculas, su ruta o solo su nombre -> URL
    std::set<std::string> accesos39;                    // nombres de .nro en minusculas
    std::map<std::string, std::vector<u8>> iconosBajados;  // ya bajados (precargarIcono), por URL

    std::string minusculas(std::string t)
    {
        std::transform(t.begin(), t.end(), t.begin(), [](unsigned char c) { return std::tolower(c); });
        return t;
    }

    // Por ruta primero: hay ports distintos cuyo .nro se llama igual. "" si no tiene. Con iconosMutex.
    std::string iconoDe(const std::string& ruta)
    {
        const std::string bajo = minusculas(ruta);
        auto it = iconosPropios.find(bajo);
        if (it == iconosPropios.end()) it = iconosPropios.find(bajo.substr(bajo.rfind('/') + 1));
        return it == iconosPropios.end() ? "" : it->second;
    }
}  // namespace

void recordarIconosPropios(const std::map<std::string, std::string>& porNro)
{
    std::lock_guard<std::mutex> lock(iconosMutex);
    iconosPropios.clear();
    for (const auto& [nro, url] : porNro) iconosPropios[minusculas(nro)] = url;
}

void recordarAccesos39(const std::set<std::string>& nros)
{
    std::lock_guard<std::mutex> lock(iconosMutex);
    accesos39.clear();
    for (const auto& n : nros) accesos39.insert(minusculas(n));
}

void agregarIconoPropio(const std::string& nro, const std::string& url)
{
    std::lock_guard<std::mutex> lock(iconosMutex);
    const std::string bajo = minusculas(nro);
    iconosPropios[bajo] = url;
    iconosPropios[bajo.substr(bajo.rfind('/') + 1)] = url;
}

void aplicarIconoPropio(Config& config)
{
    std::string url;
    {
        std::lock_guard<std::mutex> lock(iconosMutex);
        const std::string nro = minusculas(config.nro_path.substr(config.nro_path.rfind('/') + 1));
        if (accesos39.count(nro)) config.espacio39 = true;
        url = iconoDe(config.nro_path);
        if (url.empty()) return;
    }
    // Si la cola ya lo bajo (precargarIcono), sin red: crear el acceso mientras
    // otra descarga sigue no debe abrir otra conexion (5.0.0).
    {
        std::lock_guard<std::mutex> lock(iconosMutex);
        const auto it = iconosBajados.find(url);
        if (it != iconosBajados.end()) {
            config.icon = it->second;
            return;
        }
    }
    std::string jpeg;
    // Un JPEG de 256x256 pesa unas decenas de KB; el menu HOME no acepta mas de 128 KB.
    if (download::textoCorto(url, jpeg, 20, 0x20000) != 200) return;
    std::vector<u8> icono(jpeg.begin(), jpeg.end());
    if (!isValidHomeMenuIcon(icono)) return;
    config.icon = std::move(icono);
}

void precargarIcono(const std::string& nro_path)
{
    std::string url;
    {
        std::lock_guard<std::mutex> lock(iconosMutex);
        url = iconoDe(nro_path);
        if (url.empty() || iconosBajados.count(url)) return;
    }
    std::string jpeg;
    if (download::textoCorto(url, jpeg, 20, 0x20000) != 200) return;
    std::vector<u8> icono(jpeg.begin(), jpeg.end());
    if (!isValidHomeMenuIcon(icono)) return;
    std::lock_guard<std::mutex> lock(iconosMutex);
    iconosBajados[url] = std::move(icono);
}

Result configFromNro(const std::string& nro_path, Config& out)
{
    FILE* raw = std::fopen(nro_path.c_str(), "rb");
    if (!raw) return Result_NroInvalid;
    FileCloser closer{raw};

    NroHeader header{};
    NroAssetHeader asset{};
    const bool has_assets = readNroHeaders(raw, header, asset);
    if (header.magic != NROHEADER_MAGIC) {
        return Result_NroInvalid;
    }

    out.nro_path = nro_path;

    bool got_nacp = false;
    if (has_assets && asset.nacp.size >= sizeof(NacpStruct)) {
        if (readAt(raw, header.size + asset.nacp.offset, &out.nacp, sizeof(out.nacp))) {
            got_nacp = true;
        }
    }

    if (got_nacp) {
        NacpLanguageEntry* entry = nullptr;
        if (R_SUCCEEDED(nacpGetLanguageEntry(&out.nacp, &entry)) && entry) {
            out.name = entry->name;
            out.author = entry->author;
        }
    }
    else {
        out.nacp = {};
    }

    if (out.name.empty()) {
        out.name = nameFromPath(nro_path);
    }
    if (out.author.empty()) {
        out.author = "Homebrew";
    }

    if (has_assets && asset.icon.size > 0) {
        out.icon.resize(asset.icon.size);
        if (!readAt(raw, header.size + asset.icon.offset, out.icon.data(), out.icon.size()) ||
            !isValidHomeMenuIcon(out.icon)) {
            // Mejor el icono genérico que un mosaico roto en el menú HOME.
            out.icon.clear();
        }
    }

    if (out.icon.empty()) {
        FILE* fallback = std::fopen(FALLBACK_ICON, "rb");
        if (!fallback) return Result_NroNoAssets;
        FileCloser fallback_closer{fallback};

        std::fseek(fallback, 0, SEEK_END);
        const auto size = std::ftell(fallback);
        if (size <= 0) return Result_NroNoAssets;

        out.icon.resize(size);
        if (!readAt(fallback, 0, out.icon.data(), out.icon.size())) {
            return Result_NroNoAssets;
        }
    }

    return 0;
}

}  // namespace fwd
