#include "bt_firmware.hpp"

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>

#include "arranque.hpp"

#ifdef __SWITCH__
#include <switch.h>
#endif

namespace btFirmware {

    namespace {
        constexpr const char CARPETA[] = "/bootloader/bluetooth";
        constexpr const char ARCHIVO[] = "/bootloader/bluetooth/BCM4356A3.hcd";
        constexpr uint64_t MODULO_BT = 0x010000000000000BULL;
        constexpr size_t MAX_NSO = 8u << 20;
        constexpr size_t MAX_RODATA = 16u << 20;

        uint32_t leer32(const uint8_t* p)
        {
            return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
        }

        std::vector<uint8_t> leerArchivo(const std::string& ruta)
        {
            std::ifstream f(ruta, std::ios::binary);
            return std::vector<uint8_t>((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        }

        bool escribir(const std::vector<uint8_t>& datos)
        {
            std::error_code ec;
            std::filesystem::create_directories(CARPETA, ec);
            const std::string tmp = std::string(ARCHIVO) + ".tmp";
            {
                std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
                if (!f) return false;
                f.write(reinterpret_cast<const char*>(datos.data()), datos.size());
                if (!f.good()) return false;
            }
            std::filesystem::remove(ARCHIVO, ec);
            ec.clear();
            std::filesystem::rename(tmp, ARCHIVO, ec);
            if (ec) std::filesystem::remove(tmp, ec);
            return !ec;
        }

#ifdef __SWITCH__
        // El ejecutable (main) del módulo bluetooth del sistema que está corriendo.
        std::vector<uint8_t> leerModulo(std::string& error)
        {
            std::vector<uint8_t> nso;
            char ruta[FS_MAX_PATH] = {};
            Result rc = lrInitialize();
            if (R_FAILED(rc)) { error = "lr " + std::to_string(rc); return nso; }
            LrLocationResolver lr;
            rc = lrOpenLocationResolver(NcmStorageId_BuiltInSystem, &lr);
            if (R_SUCCEEDED(rc)) {
                rc = lrLrResolveProgramPath(&lr, MODULO_BT, ruta);
                serviceClose(&lr.s);
            }
            lrExit();
            if (R_FAILED(rc)) { error = "ruta " + std::to_string(rc); return nso; }

            /* El exefs de un programa solo lo entrega fsp-ldr, el servicio del
               cargador (fsOpenFileSystemWithId lo rechaza con 2002-6001). La
               sesión se cierra apenas se lee, para no estorbar al cargador. */
            FsFileSystem fs;
            bool abierto = false;
            // El sistema de archivos vive dentro de la sesión de fsp-ldr: se
            // cierra recién después de leer (si no, la lectura da 0xE401).
            bool conLdr = false;
            rc = fsldrInitialize();
            if (R_SUCCEEDED(rc)) {
                conLdr = true;
                FsCodeInfo info;
                rc = fsldrOpenCodeFileSystem(&info, MODULO_BT, NcmStorageId_BuiltInSystem, ruta, FsContentAttributes_All, &fs);
                abierto = R_SUCCEEDED(rc);
                if (!abierto) { fsldrExit(); conLdr = false; }
            }
            if (!abierto) {
                error = "fsp-ldr " + std::to_string(rc);
                // Respaldo: el tipo Code (0) por la vía normal, por si algún firmware lo acepta.
                rc = fsOpenFileSystemWithId(&fs, MODULO_BT, static_cast<FsFileSystemType>(0), ruta, FsContentAttributes_All);
                if (R_FAILED(rc)) { error += ", code " + std::to_string(rc); return nso; }
                error.clear();
            }
            FsFile f;
            char nombre[FS_MAX_PATH] = "/main";
            rc = fsFsOpenFile(&fs, nombre, FsOpenMode_Read, &f);
            if (R_SUCCEEDED(rc)) {
                s64 tam = 0;
                rc = fsFileGetSize(&f, &tam);
                if (R_SUCCEEDED(rc) && tam > 0x100 && static_cast<size_t>(tam) <= MAX_NSO) {
                    nso.resize(static_cast<size_t>(tam));
                    u64 leidos = 0;
                    rc = fsFileRead(&f, 0, nso.data(), nso.size(), FsReadOption_None, &leidos);
                    if (R_FAILED(rc) || leidos != nso.size()) nso.clear();
                }
                fsFileClose(&f);
            }
            fsFsClose(&fs);
            if (conLdr) fsldrExit();
            if (nso.empty()) error = "main " + std::to_string(rc);
            return nso;
        }
#endif
    }  // namespace

    bool lz4Bloque(const uint8_t* src, size_t srcLen, uint8_t* dst, size_t dstLen)
    {
        size_t s = 0, d = 0;
        while (s < srcLen) {
            const uint8_t token = src[s++];
            size_t lit = token >> 4;
            if (lit == 15) {
                uint8_t b;
                do {
                    if (s >= srcLen) return false;
                    b = src[s++];
                    lit += b;
                } while (b == 255);
            }
            if (lit > srcLen - s || lit > dstLen - d) return false;
            std::memcpy(dst + d, src + s, lit);
            s += lit;
            d += lit;
            if (s >= srcLen) break;  // el último bloque son solo literales
            if (srcLen - s < 2) return false;
            const size_t off = src[s] | (size_t(src[s + 1]) << 8);
            s += 2;
            if (off == 0 || off > d) return false;
            size_t len = token & 0xF;
            if (len == 15) {
                uint8_t b;
                do {
                    if (s >= srcLen) return false;
                    b = src[s++];
                    len += b;
                } while (b == 255);
            }
            len += 4;
            if (len > dstLen - d) return false;
            for (size_t i = 0; i < len; i++, d++) dst[d] = dst[d - off];  // puede solaparse
        }
        return d == dstLen;
    }

    std::vector<uint8_t> buscarPatchram(const uint8_t* datos, size_t largo)
    {
        for (size_t i = 0; i + 3 <= largo; i++) {
            if (datos[i] != 0x4C || datos[i + 1] != 0xFC) continue;
            size_t at = i;
            unsigned registros = 0;
            bool lanzado = false;
            while (at + 3 <= largo && datos[at + 1] == 0xFC && (datos[at] == 0x4C || datos[at] == 0x4E)) {
                const size_t len = 3u + datos[at + 2];
                if (len > largo - at) break;
                const bool launch = datos[at] == 0x4E;
                at += len;
                registros++;
                if (launch) { lanzado = true; break; }
            }
            if (registros > 20 && lanzado)
                return std::vector<uint8_t>(datos + i, datos + at);
            if (registros > 1) i = at - 1;
        }
        return {};
    }

    std::vector<uint8_t> desdeNso(const std::vector<uint8_t>& nso)
    {
        if (nso.size() < 0x100 || std::memcmp(nso.data(), "NSO0", 4) != 0) return {};
        const uint8_t* h = nso.data();
        const uint32_t flags = leer32(h + 0x0C);
        const uint32_t off = leer32(h + 0x20);     // rodata: desplazamiento en el archivo
        const uint32_t tam = leer32(h + 0x28);     // rodata: tamaño descomprimido
        const uint32_t comp = leer32(h + 0x64);    // rodata: tamaño en el archivo
        const bool comprimido = flags & 2;
        const uint32_t enArchivo = comprimido ? comp : tam;
        if (tam == 0 || tam > MAX_RODATA || off > nso.size() || enArchivo > nso.size() - off) return {};
        std::vector<uint8_t> ro(tam);
        if (comprimido) {
            if (!lz4Bloque(h + off, enArchivo, ro.data(), ro.size())) return {};
        } else {
            std::memcpy(ro.data(), h + off, tam);
        }
        return buscarPatchram(ro.data(), ro.size());
    }

    bool valido(const std::vector<uint8_t>& hcd)
    {
        if (hcd.size() < 3) return false;
        unsigned registros = 0;
        for (size_t at = 0; at < hcd.size(); registros++) {
            if (hcd.size() - at < 3 || hcd[at + 1] != 0xFC) return false;
            const size_t len = 3u + hcd[at + 2];
            if (len > hcd.size() - at) return false;
            at += len;
        }
        return registros > 1;
    }

    void alAbrir()
    {
#ifdef __SWITCH__
        if (valido(leerArchivo(ARCHIVO))) return;
        std::string error;
        const std::vector<uint8_t> nso = leerModulo(error);
        if (nso.empty()) {
            arranque::marca("firmware bluetooth: no se pudo leer el modulo (" + error + ")");
            return;
        }
        const std::vector<uint8_t> hcd = desdeNso(nso);
        if (!valido(hcd)) {
            arranque::marca("firmware bluetooth: no encontrado en el modulo");
            return;
        }
        arranque::marca(escribir(hcd) ? "firmware bluetooth: preparado (" + std::to_string(hcd.size()) + " bytes)"
                                      : "firmware bluetooth: no se pudo escribir en la SD");
#endif
    }

}  // namespace btFirmware
