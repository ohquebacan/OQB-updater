#pragma once
/* Un «zip» de mentira: el archivo es una lista de rutas, una por línea, y el
   contenido de cada una (si hace falta) está en /zip/<ruta>. */
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>
#define UNZ_OK 0
struct unz_file_info { unsigned long uncompressed_size; };
struct ZipFalso { std::vector<std::string> rutas; size_t i = 0; std::string datos; };
typedef ZipFalso* unzFile;
inline std::string datosZip(unzFile z)
{
    std::ifstream f("/zip/" + z->rutas[z->i], std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}
inline unzFile unzOpen(const char* ruta)
{
    std::ifstream f(ruta);
    if (!f) return nullptr;
    auto* z = new ZipFalso;
    for (std::string l; std::getline(f, l);) if (!l.empty()) z->rutas.push_back(l);
    return z;
}
inline int unzGoToFirstFile(unzFile z) { z->i = 0; return z->rutas.empty() ? -1 : UNZ_OK; }
inline int unzGoToNextFile(unzFile z) { return ++z->i < z->rutas.size() ? UNZ_OK : -100; }
inline int unzGetCurrentFileInfo(unzFile z, unz_file_info* info, char* nombre, size_t n, void*, int, void*, int)
{
    std::snprintf(nombre, n, "%s", z->rutas[z->i].c_str());
    info->uncompressed_size = datosZip(z).size();
    return UNZ_OK;
}
inline int unzOpenCurrentFile(unzFile z) { z->datos = datosZip(z); return UNZ_OK; }
inline int unzReadCurrentFile(unzFile z, void* d, size_t n) { std::memcpy(d, z->datos.data(), std::min(n, z->datos.size())); return (int)std::min(n, z->datos.size()); }
inline int unzCloseCurrentFile(unzFile) { return UNZ_OK; }
inline int unzClose(unzFile z) { delete z; return UNZ_OK; }
