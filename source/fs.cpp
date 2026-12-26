#include "fs.hpp"

#include <unistd.h>
#include <fcntl.h>
#include <borealis.hpp>
#include <filesystem>
#include <fstream>
#include <algorithm>
#include <cctype>
#include <cstdio>

#include "constants.hpp"

namespace i18n = brls::i18n;
using namespace i18n::literals;

namespace fs {
    std::vector<std::string> splitString(const std::string& s, char delimiter)
    {
        std::vector<std::string> tokens;
        std::string token;
        std::istringstream tokenStream(s);
        while (std::getline(tokenStream, token, delimiter)) {
            tokens.push_back(token);
        }
        return tokens;
    }

    bool removeDir(const std::string& path)
    {
        Result ret = 0;
        FsFileSystem* fs = fsdevGetDeviceFileSystem("sdmc");
        if (R_FAILED(ret = fsFsDeleteDirectoryRecursively(fs, path.c_str())))
            return false;
        return true;
    }

    bool removeDirContentsExcept(const std::string& path, const std::set<std::string>& keep)
    {
        if (keep.empty()) {
            return removeDir(path);
        }

        std::error_code ec;
        if (!std::filesystem::exists(path, ec)) {
            return true;
        }

        // Acá se borra a lo bruto, así que la comparación tiene que ser exacta:
        // un falso negativo se lleva puesta la carpeta que el usuario quería
        // salvar, y puede ser un juego de decenas de GB.
        const auto normalize = [](const std::string& p) {
            std::string out;
            out.reserve(p.size());
            for (char c : p) {
                if (c == '\\') c = '/';
                if (c == '/' && !out.empty() && out.back() == '/') continue;
                out.push_back(c);
            }
            while (out.size() > 1 && out.back() == '/') {
                out.pop_back();
            }
            return out;
        };

        // Prefijo de ruta, no de texto: sin exigir que corte en un separador,
        // preservar ".../0100B0" salvaría también ".../0100B0FF...", y al revés
        // un id listado de más podría tapar carpetas ajenas.
        // La SD es FAT/exFAT y no distingue mayúsculas, así que el id puede
        // venir escrito de cualquier forma tanto en disco como en preserve.txt.
        const auto isPathPrefix = [](const std::string& prefix, const std::string& p) {
            if (prefix.empty() || prefix.size() > p.size()) return false;
            if (!std::equal(prefix.begin(), prefix.end(), p.begin(), [](char a, char b) {
                    return std::tolower((unsigned char)a) == std::tolower((unsigned char)b);
                })) {
                return false;
            }
            return prefix.size() == p.size() || p[prefix.size()] == '/';
        };

        // Se conserva una entrada tanto si está listada como si contiene algo
        // listado: preservar /atmosphere/contents/ABC/flags/boot2.flag tiene
        // que mantener en pie los directorios intermedios.
        std::set<std::string> keepNormalized;
        for (const auto& k : keep) {
            if (!k.empty()) keepNormalized.insert(normalize(k));
        }

        const auto preserved = [&keepNormalized, &isPathPrefix, &normalize](const std::string& entry) {
            const std::string e = normalize(entry);
            for (const auto& k : keepNormalized) {
                if (isPathPrefix(k, e) || isPathPrefix(e, k)) {
                    return true;
                }
            }
            return false;
        };

        bool ok = true;
        for (const auto& entry : std::filesystem::directory_iterator(path, ec)) {
            if (ec) break;

            const std::string entryPath = entry.path().string();
            if (preserved(entryPath)) continue;

            std::error_code removeEc;
            if (entry.is_directory(removeEc)) {
                if (!removeDir(entryPath)) ok = false;
            }
            else {
                std::filesystem::remove(entryPath, removeEc);
                if (removeEc) ok = false;
            }
        }

        return ok;
    }

    nlohmann::ordered_json parseJsonFile(const std::string& path)
    {
        std::ifstream file(path);

        std::string fileContent((std::istreambuf_iterator<char>(file)),
                                (std::istreambuf_iterator<char>()));

        if (nlohmann::ordered_json::accept(fileContent))
            return nlohmann::ordered_json::parse(fileContent);
        else
            return nlohmann::ordered_json::object();
    }

    void writeJsonToFile(nlohmann::ordered_json& data, const std::string& path)
    {
        std::ofstream out(path);
        out << data.dump(4);
    }

    bool copyFile(const std::string& from, const std::string& to)
    {
        // Sin origen no se toca el destino: abrirlo lo vaciaria, y en el caso
        // de payload.bin eso deja la consola sin arrancar.
        const int src = ::open(from.c_str(), O_RDONLY);
        if (src < 0) return false;
        const int dst = ::open(to.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0666);
        if (dst < 0) {
            ::close(src);
            return false;
        }
        /* De a 512 KB. Con streams iba de a 1 KB, y en la SD cada escritura
           cuesta: respaldar un package3 de 8 MB dejaba la pantalla quieta. */
        std::vector<char> buf(0x80000);
        bool ok = true;
        ssize_t n;
        while (ok && (n = ::read(src, buf.data(), buf.size())) != 0) {
            ok = n > 0;
            for (ssize_t va = 0; ok && va < n;) {
                const ssize_t w = ::write(dst, buf.data() + va, n - va);
                if (w <= 0) ok = false;
                else va += w;
            }
        }
        ::close(src);
        if (::close(dst) != 0) ok = false;
        return ok;
    }

    FILE* abrirParaEscribir(const std::string& path, std::uint64_t tamano)
    {
        if (tamano < 0xFFFFFFFFull) return std::fopen(path.c_str(), "wb");
        FsFileSystem* sd = fsdevGetDeviceFileSystem("sdmc");
        std::string r = path;
        if (r.rfind("sdmc:", 0) == 0) r = r.substr(5);
        if (!sd || r.empty() || r[0] != '/') return std::fopen(path.c_str(), "wb");
        char p[FS_MAX_PATH] = {};
        std::snprintf(p, sizeof(p), "%s", r.c_str());
        // Lo que hubiera: archivo (grande o no) o una carpeta 00/01 sin el bit.
        if (R_FAILED(fsFsDeleteFile(sd, p))) fsFsDeleteDirectoryRecursively(sd, p);
        if (R_FAILED(fsFsCreateFile(sd, p, (s64)tamano, FsCreateOption_BigFile))) return nullptr;
        return std::fopen(path.c_str(), "r+b");
    }

    void createTree(std::string path)
    {
        std::string delimiter = "/";
        size_t pos = 0;
        std::string token;
        std::string directories("");
        while ((pos = path.find(delimiter)) != std::string::npos) {
            token = path.substr(0, pos);
            directories += token + "/";
            std::filesystem::create_directory(directories);
            path.erase(0, pos + delimiter.length());
        }
    }

    std::string copyFiles(const std::string& path)
    {
        std::string error = "";
        if (std::filesystem::exists(path)) {
            std::string str;
            std::ifstream in(path);
            if (in) {
                while (std::getline(in, str)) {
                    if (str.size() > 0) {
                        auto toMove = splitString(str, '|');
                        if (std::filesystem::exists(toMove[0]) && toMove.size() > 1) {
                            copyFile(toMove[0], toMove[1]);
                        }
                        else {
                            error += toMove[0] + "\n";
                        }
                    }
                }
            }
        }
        if (error == "") {
            error = "menus/common/all_done"_i18n;
        }
        else {
            error = "menus/tools/batch_copy_not_found"_i18n + error;
        }
        return error;
    }

    std::set<std::string> readLineByLine(const std::string& path)
    {
        std::set<std::string> res;
        std::ifstream lines(path);
        std::string line;
        if (lines) {
            while (std::getline(lines, line)) {
                if (line.size() > 0) {
                    if (line.back() == '\r')
                        line.pop_back();
                    res.insert(line);
                }
            }
        }
        return res;
    }

    Result getFreeStorageSD(s64& free)
    {
        return nsGetFreeSpaceSize(NcmStorageId_SdCard, &free);
    }

}  // namespace fs