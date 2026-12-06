#pragma once

#include <switch.h>

#include <string>
#include <vector>

namespace nspInstaller {
    bool isNspUrl(const std::string& url);
    // Rutas que tendran los NSP despues de extraer el ZIP en la raiz de la SD.
    std::vector<std::string> findInArchive(const std::string& archivePath, const std::string& stripPrefix = "");
    // Instala en la SD y, solo si todo termina bien, borra el NSP temporal.
    Result installAndDelete(const std::string& path);
    /* Baja un NSP en partes de menos de 4 GB (path.00, path.01...), para las SD
       en FAT32; installAndDelete las lee como un solo archivo. 200 si bajo bien. */
    long bajarEnPartes(const std::string& url, const std::string& path);
    void borrarPartes(const std::string& path);
    /* Baja e instala a la vez, sin guardar el NSP en la SD (ocupa una vez su
       tamano, no dos). Devuelve el codigo HTTP y deja en resultado lo de ncm. */
    long bajarEInstalar(const std::string& url, Result* resultado);
}
