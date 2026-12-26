#include "extract.hpp"
#include "actividad.hpp"

#include <dirent.h>
#include <sys/stat.h>
#include <minizip/unzip.h>

#include <algorithm>
#include <memory>
#include <mutex>
#include <filesystem>
#include <functional>
#include <fstream>
#include <iomanip>
#include <iterator>
#include <map>
#include <ranges>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include "current_cfw.hpp"
#include "download.hpp"
#include "fs.hpp"
#include "main_frame.hpp"
#include "progress_event.hpp"
#include "trucos_archivo.hpp"
#include "utils.hpp"

namespace i18n = brls::i18n;
using namespace i18n::literals;

constexpr size_t WRITE_BUFFER_SIZE = 0x10000;

namespace {
    /* En FAT32 da igual la caja, asi que las comparaciones de nombre tambien. */
    std::string enMinusculas(std::string v)
    {
        std::transform(v.begin(), v.end(), v.begin(), [](unsigned char c) { return std::tolower(c); });
        return v;
    }

    std::string nombreDeArchivo(const std::string& ruta)
    {
        const size_t barra = ruta.rfind('/');
        return barra == std::string::npos ? ruta : ruta.substr(barra + 1);
    }

    /* Indice de los .nro que ya estan en /switch, de nombre a ruta. Sirve para
       no dejar una segunda copia de una app que el usuario ya tiene en otro
       sitio: el pack reparte unos sueltos y otros en carpeta propia, y la app,
       al descargar homebrew, usa siempre carpeta propia. Sin esto, quien baje
       una app por la app y luego instale el pack termina con dos entradas en el
       menu homebrew.

       Se recorre con dirent y no con std::filesystem, que con rutas de la SD ya
       nos ha fallado en silencio. Tres niveles alcanzan: /switch/x.nro,
       /switch/app/x.nro y /switch/app/sub/x.nro. */
    void indexarNros(const std::string& carpeta, int profundidad, std::map<std::string, std::string>& indice)
    {
        if (profundidad <= 0) return;

        DIR* dir = opendir(carpeta.c_str());
        if (!dir) return;

        while (struct dirent* entrada = readdir(dir)) {
            const std::string nombre = entrada->d_name;
            if (nombre == "." || nombre == "..") continue;

            const std::string hijo = carpeta + (carpeta.back() == '/' ? "" : "/") + nombre;

            struct stat st;
            if (stat(hijo.c_str(), &st) != 0) continue;

            if (S_ISDIR(st.st_mode)) {
                indexarNros(hijo, profundidad - 1, indice);
            }
            else if (nombre.size() > 4 && enMinusculas(nombre.substr(nombre.size() - 4)) == ".nro") {
                // El primero que aparezca manda; da igual cual, lo que importa
                // es no crear uno nuevo al lado.
                indice.emplace(enMinusculas(nombre), hijo);
            }
        }
        closedir(dir);
    }
}  // namespace

namespace extract {

    bool hayEspacioPara(const std::string& archivePath);


    namespace {
        bool caselessCompare(const std::string& a, const std::string& b)
        {
            return strcasecmp(a.c_str(), b.c_str()) == 0;
        }

        s64 getUncompressedSize(const std::string& archivePath)
        {
            s64 size = 0;
            unzFile zfile = unzOpen(archivePath.c_str());
            unz_global_info gi;
            unzGetGlobalInfo(zfile, &gi);
            for (uLong i = 0; i < gi.number_entry; ++i) {
                unz_file_info fi;
                unzOpenCurrentFile(zfile);
                unzGetCurrentFileInfo(zfile, &fi, NULL, 0, NULL, 0, NULL, 0);
                size += fi.uncompressed_size;
                unzCloseCurrentFile(zfile);
                unzGoToNextFile(zfile);
            }
            unzClose(zfile);
            return size;  // in B
        }

        /* Antes cerraba la app desde el hilo de trabajo (crash + quit) y, mientras
           tanto, la extraccion seguia. Ahora deja el error anotado y quien llama
           no extrae: la pagina de trabajo lo muestra y vuelve atras. */
        bool ensureAvailableStorage(const std::string& archivePath)
        {
            if (!hayEspacioPara(archivePath)) {
                ProgressEvent::instance().setStatusCode(STATUS_NO_SPACE);
                return false;
            }
            return true;
        }

        /* Devuelve false si el archivo no quedo igual al del zip: datos dañados
           (CRC), lectura cortada o escritura incompleta en la SD. Antes no se
           miraba nada de eso y un package3 a medias pasaba por bueno. */
        bool extractEntry(std::string filename, unzFile& zfile, bool forceCreateTree = false)
        {
            if (filename.back() == '/') {
                fs::createTree(filename);
                return true;
            }
            // Always create parent directories — some zips omit directory entries
            fs::createTree(filename);
            unz_file_info info{};
            unzGetCurrentFileInfo(zfile, &info, NULL, 0, NULL, 0, NULL, 0);
            void* buf = malloc(WRITE_BUFFER_SIZE);
            FILE* outfile = fs::abrirParaEscribir(filename, info.uncompressed_size);
            if (!outfile) {
                free(buf);
                return false;
            }
            bool ok = true;
            uLong crc = crc32(0L, Z_NULL, 0);
            uLong total = 0;
            int j;
            while ((j = unzReadCurrentFile(zfile, buf, WRITE_BUFFER_SIZE)) > 0) {
                if (fwrite(buf, 1, j, outfile) != (size_t)j) ok = false;
                crc = crc32(crc, static_cast<const Bytef*>(buf), j);
                total += j;
            }
            if (j < 0) ok = false;
            if (fclose(outfile) != 0) ok = false;
            free(buf);
            if (total != info.uncompressed_size || crc != info.crc) ok = false;
            if (!ok)
                brls::Logger::error("extract: {} no quedo bien ({} de {} bytes)", filename, total, info.uncompressed_size);
            return ok;
        }

        // Relee de la SD lo que se acaba de escribir y lo compara con el CRC del zip.
        bool coincideConZip(const std::string& filename, uLong esperado, uLong tam)
        {
            FILE* f = fopen(filename.c_str(), "rb");
            if (!f) return false;
            void* buf = malloc(WRITE_BUFFER_SIZE);
            uLong crc = crc32(0L, Z_NULL, 0), total = 0;
            size_t n;
            while ((n = fread(buf, 1, WRITE_BUFFER_SIZE, f)) > 0) {
                crc = crc32(crc, static_cast<const Bytef*>(buf), n);
                total += n;
            }
            fclose(f);
            free(buf);
            return total == tam && crc == esperado;
        }
    }  // namespace

    std::string detectWrapperDir(const std::string& archivePath)
    {
        // Carpetas que de verdad viven en la raiz de la SD: si el zip trae solo
        // una de estas arriba, NO es un envoltorio y hay que dejarla.
        static const std::set<std::string> sdRoot = {
            "atmosphere", "bootloader", "switch", "config", "Nintendo", "emuMMC",
            "sept", "warmboot_mariko", "payloads", "themes", "games", "ReiNX", "sxos",
        };

        unzFile zfile = unzOpen(archivePath.c_str());
        if (!zfile) return "";

        unz_global_info gi;
        if (unzGetGlobalInfo(zfile, &gi) != UNZ_OK) {
            unzClose(zfile);
            return "";
        }

        std::string candidate;
        bool ok = (gi.number_entry > 0);
        // Solo es envoltorio si adentro trae carpetas de la raiz de la SD
        // (sd_out/switch/...). Un port con su carpeta de juego sola arriba
        // (SvR2011/pac/...) va tal cual: si no, se volcaba en la raiz.
        bool traeRaizSd = false;

        for (uLong i = 0; ok && i < gi.number_entry; ++i) {
            char szFilename[0x301] = "";
            unzGetCurrentFileInfo(zfile, NULL, szFilename, sizeof(szFilename), NULL, 0, NULL, 0);

            const std::string entry = szFilename;
            const auto slash = entry.find('/');
            if (slash == std::string::npos || slash == 0) {
                // Hay algo suelto en la raiz del zip: no es un envoltorio.
                ok = false;
                break;
            }

            const std::string top = entry.substr(0, slash);
            if (candidate.empty()) {
                candidate = top;
            }
            else if (candidate != top) {
                ok = false;
                break;
            }
            const auto slash2 = entry.find('/', slash + 1);
            if (slash2 != std::string::npos && sdRoot.count(entry.substr(slash + 1, slash2 - slash - 1)))
                traeRaizSd = true;

            unzGoToNextFile(zfile);
        }

        unzClose(zfile);

        if (!ok || candidate.empty() || sdRoot.count(candidate) || !traeRaizSd) {
            return "";
        }
        return candidate + "/";
    }

    bool zipIntegro(const std::string& archivePath, bool debeTraerPackage3)
    {
        unzFile zfile = unzOpen(archivePath.c_str());
        if (!zfile) return false;
        unz_global_info gi;
        if (unzGetGlobalInfo(zfile, &gi) != UNZ_OK || gi.number_entry == 0) {
            unzClose(zfile);
            return false;
        }
        actividad::paso(actividad::texto("comprobando", actividad::nombre(archivePath)));
        bool ok = true, hayPackage3 = false;
        void* buf = malloc(WRITE_BUFFER_SIZE);
        for (uLong i = 0; ok && i < gi.number_entry; ++i) {
            char nombre[0x301] = "";
            unz_file_info info{};
            if (unzGetCurrentFileInfo(zfile, &info, nombre, sizeof(nombre), NULL, 0, NULL, 0) != UNZ_OK) { ok = false; break; }
            const std::string ruta = nombre;
            if (ruta == "atmosphere/package3" && info.uncompressed_size > 0) hayPackage3 = true;
            if (!ruta.empty() && ruta.back() != '/') actividad::detalle(actividad::texto("comprobando", ruta));
            if (unzOpenCurrentFile(zfile) != UNZ_OK) { ok = false; break; }
            int j;
            uLong total = 0;
            while ((j = unzReadCurrentFile(zfile, buf, WRITE_BUFFER_SIZE)) > 0) total += j;
            // Con todo leído, cerrar compara el CRC: UNZ_CRCERROR si no coincide.
            if (j < 0 || unzCloseCurrentFile(zfile) != UNZ_OK || total != info.uncompressed_size) {
                brls::Logger::error("zipIntegro: entrada dañada {}", ruta);
                ok = false;
                break;
            }
            const int sig = unzGoToNextFile(zfile);
            if (sig != UNZ_OK && sig != UNZ_END_OF_LIST_OF_FILE) ok = false;
        }
        free(buf);
        unzClose(zfile);
        if (ok && debeTraerPackage3 && !hayPackage3) {
            brls::Logger::error("zipIntegro: el pack no trae atmosphere/package3");
            ok = false;
        }
        return ok;
    }

    bool hayEspacioPara(const std::string& archivePath)
    {
        const s64 uncompressedSize = getUncompressedSize(archivePath);
        s64 freeStorage;
        if (R_SUCCEEDED(fs::getFreeStorageSD(freeStorage))) {
            brls::Logger::info("Uncompressed size of archive {}: {}. Available: {}", archivePath, uncompressedSize, freeStorage);
            return uncompressedSize * 1.1 <= freeStorage;
        }
        return true;  // sin saber cuanto queda, no se frena
    }

    void extract(const std::string& archivePath, const std::string& workingPath, bool preserveInis, std::function<void()> func, const std::string& stripPrefix)
    {
        if (!ensureAvailableStorage(archivePath)) return;

        unzFile zfile = unzOpen(archivePath.c_str());
        unz_global_info gi;
        unzGetGlobalInfo(zfile, &gi);

        ProgressEvent::instance().setTotalSteps(gi.number_entry);
        ProgressEvent::instance().setStep(0);
        actividad::paso(actividad::texto("abriendo", actividad::nombre(archivePath)));
        size_t copiados = 0;
        size_t fallos = 0;          // archivos que no quedaron igual al zip
        bool fallaCritica = false;  // el package3 o el stratosphere.romfs

        std::set<std::string> ignoreList = fs::readLineByLine(FILES_IGNORE);
        std::string appPath = util::getAppPath();

        /* Para no duplicar homebrew: si una app que trae el zip ya existe en
           otro sitio de /switch, se escribe encima de la que el usuario tiene en
           vez de dejar una segunda copia. Asi se respeta donde la tenga, con sus
           datos al lado, que es lo que hace la app al descargar homebrew.

           Antes hay que saber que rutas trae el propio zip: si el zip ya incluye
           la ruta donde esta la copia del usuario, no se redirige nada, o un zip
           con dos .nro del mismo nombre acabaria escribiendo los dos encima del
           mismo archivo. */
        std::map<std::string, std::string> nrosEnLaSD;
        std::set<std::string> rutasDelZip;
        {
            unzFile previo = unzOpen(archivePath.c_str());
            if (previo != NULL) {
                unz_global_info giPrevio;
                unzGetGlobalInfo(previo, &giPrevio);
                for (uLong j = 0; j < giPrevio.number_entry; ++j) {
                    char nombre[0x301] = "";
                    unzGetCurrentFileInfo(previo, NULL, nombre, sizeof(nombre), NULL, 0, NULL, 0);
                    std::string ruta = nombre;
                    if (!stripPrefix.empty() && ruta.rfind(stripPrefix, 0) == 0)
                        ruta = ruta.substr(stripPrefix.length());
                    if (!ruta.empty())
                        rutasDelZip.insert(workingPath + ruta);
                    unzGoToNextFile(previo);
                }
                unzClose(previo);
            }

            const bool tocaSwitch = std::any_of(rutasDelZip.begin(), rutasDelZip.end(), [](const std::string& r) {
                return r.rfind(APP_PATH, 0) == 0 && r.size() > 4 && enMinusculas(r.substr(r.size() - 4)) == ".nro";
            });
            if (tocaSwitch)
                indexarNros(APP_PATH, 3, nrosEnLaSD);
        }

        for (uLong i = 0; i < gi.number_entry; ++i) {
            char szFilename[0x301] = "";
            unzOpenCurrentFile(zfile);
            unzGetCurrentFileInfo(zfile, NULL, szFilename, sizeof(szFilename), NULL, 0, NULL, 0);
            std::string entryName = szFilename;
            if (!stripPrefix.empty() && entryName.rfind(stripPrefix, 0) == 0) {
                entryName = entryName.substr(stripPrefix.length());
            }
            if (entryName.empty()) {
                // Era la propia carpeta envoltorio.
                unzCloseCurrentFile(zfile);
                unzGoToNextFile(zfile);
                ProgressEvent::instance().incrementStep(1);
                continue;
            }
            std::string filename = workingPath + entryName;

            // Redirigir a donde el usuario ya tenga esa app, si la tiene.
            if (!nrosEnLaSD.empty() && filename.rfind(APP_PATH, 0) == 0 && filename.size() > 4 && enMinusculas(filename.substr(filename.size() - 4)) == ".nro") {
                const auto yaInstalada = nrosEnLaSD.find(enMinusculas(nombreDeArchivo(filename)));
                if (yaInstalada != nrosEnLaSD.end() && yaInstalada->second != filename && rutasDelZip.count(yaInstalada->second) == 0) {
                    brls::Logger::info("{} ya existe en {}, se escribe ahi", filename, yaInstalada->second);
                    filename = yaInstalada->second;
                }
            }

            if (ProgressEvent::instance().getInterupt()) {
                unzCloseCurrentFile(zfile);
                break;
            }
            // De estos dos archivos dependen las protecciones del pack (prodinfo en
            // blanco, dns_mitm, telemetría). Conservar una copia vieja deja la consola
            // desprotegida sin que el usuario se entere, así que se sobrescriben siempre.
            const bool alwaysOverwrite = std::any_of(std::begin(ALWAYS_OVERWRITE_INIS), std::end(ALWAYS_OVERWRITE_INIS),
                                                     [&filename](const char* critical) { return filename == critical; });

            if (appPath != filename) {
                if (!alwaysOverwrite && ((preserveInis == true && filename.substr(filename.length() - 4) == ".ini") || std::find_if(ignoreList.begin(), ignoreList.end(), [&filename](std::string ignored) {
                                                                                                                    u8 res = filename.find(ignored);
                                                                                                                    return (res == 0 || res == 1); }) != ignoreList.end())) {
                    if (!std::filesystem::exists(filename)) {
                        actividad::detalle(actividad::texto("copiando", filename));
                        if (!extractEntry(filename, zfile)) fallos++;
                        copiados++;
                    }
                    else if (filename.back() != '/') {
                        actividad::detalle(actividad::texto("conserva", filename));
                    }
                }
                else {
                    if (filename.back() != '/') {
                        actividad::detalle(actividad::texto("copiando", filename));
                        copiados++;
                    }
                    if ((filename == "/atmosphere/package3") || (filename == "/atmosphere/stratosphere.romfs")) {
                        /* El payload de la app cambia estos .aio por los de verdad
                           al reiniciar. Si no quedaron idénticos al zip (escritura
                           cortada, SD con fallas), se borran: así arranca con los
                           que ya estaban en vez de con uno dañado. */
                        unz_file_info infoAio{};
                        unzGetCurrentFileInfo(zfile, &infoAio, NULL, 0, NULL, 0, NULL, 0);
                        const std::string aio = filename + ".aio";
                        if (!extractEntry(aio, zfile) || !coincideConZip(aio, infoAio.crc, infoAio.uncompressed_size)) {
                            std::filesystem::remove(aio);
                            fallos++;
                            fallaCritica = true;
                        }
                    }
                    else {
                        const bool escrito = extractEntry(filename, zfile);
                        if (!escrito) fallos++;
                        // Un hekate dañado no se copia a los payloads de arranque.
                        if (escrito && filename.substr(0, 14) == "/hekate_ctcaer") {
                            fs::copyFile(filename, UPDATE_BIN_PATH);

                            /* Antes se preguntaba si copiarlo tambien a
                               reboot_payload.bin. Ese archivo es el que
                               Atmosphere usa al reiniciar: sin el, un reinicio
                               devuelve al arranque original en vez de a hekate,
                               que no es lo que espera quien acaba de instalar un
                               pack que arranca por hekate. Responder que no
                               dejaba la consola a medias sin decir por que, asi
                               que se copia siempre. */
                            if (CurrentCfw::running_cfw == CFW::ams) {
                                fs::copyFile(UPDATE_BIN_PATH, REBOOT_PAYLOAD_PATH);
                                actividad::paso(actividad::texto("hekate"));
                            }
                        }
                    }
                }
            }
            ProgressEvent::instance().setStep(i);
            unzCloseCurrentFile(zfile);
            unzGoToNextFile(zfile);
        }
        unzClose(zfile);
        actividad::paso(actividad::texto("copiados", std::to_string(copiados)));
        if (fallos > 0) {
            brls::Logger::error("extract: {} archivos no quedaron igual al zip{}", fallos,
                                fallaCritica ? " (package3/stratosphere.romfs: se quedan los anteriores)" : "");
            ProgressEvent::instance().setStatusCode(STATUS_EXTRACT_FAILED);
        }
        ProgressEvent::instance().setStep(ProgressEvent::instance().getMax());
    }

    std::string findNroInArchive(const std::string& archivePath, const std::string& workingPath, const std::string& stripPrefix)
    {
        unzFile zfile = unzOpen(archivePath.c_str());
        if (!zfile) return "";

        unz_global_info gi;
        if (unzGetGlobalInfo(zfile, &gi) != UNZ_OK) {
            unzClose(zfile);
            return "";
        }

        std::string firstMatch;
        std::string switchMatch;

        for (uLong i = 0; i < gi.number_entry; ++i) {
            char szFilename[0x301] = "";
            unzGetCurrentFileInfo(zfile, NULL, szFilename, sizeof(szFilename), NULL, 0, NULL, 0);

            std::string entry = szFilename;
            if (!stripPrefix.empty() && entry.rfind(stripPrefix, 0) == 0) {
                entry = entry.substr(stripPrefix.length());
            }
            if (entry.length() > 4 && entry.substr(entry.length() - 4) == ".nro") {
                const std::string full = workingPath + entry;
                if (firstMatch.empty()) {
                    firstMatch = full;
                }
                // Un pack puede traer varios nro; el que va a /switch/ es el
                // que el usuario realmente lanza.
                if (switchMatch.empty() && full.rfind("/switch/", 0) == 0) {
                    switchMatch = full;
                    break;
                }
            }

            unzGoToNextFile(zfile);
        }

        unzClose(zfile);
        return switchMatch.empty() ? firstMatch : switchMatch;
    }

    namespace {
        std::mutex instaladosMutex;
        std::string firmaGuardada;
        std::vector<std::string> guardados;

        std::string archivoInstalados() { return std::string(CONFIG_PATH) + "juegos_instalados.txt"; }

        // Firma de los registros del sistema (listarlos es inmediato): cambia al instalar, borrar o actualizar.
        std::string firmaRegistros(std::vector<NsApplicationRecord>& records, s32& recordCount)
        {
            records.assign(MaxTitleCount, NsApplicationRecord{});
            recordCount = 0;
            if (R_FAILED(nsListApplicationRecord(records.data(), MaxTitleCount, 0, &recordCount))) return "";
            /* Solo que juegos hay, ordenados: el sistema entrega los registros por
               ultimo uso (y les cambia la fecha), asi que abrir cualquier juego
               hacia parecer otra lista y se volvia a leer todo en cada apertura. */
            std::vector<u64> ids;
            ids.reserve(recordCount);
            for (s32 i = 0; i < recordCount; i++) ids.push_back(records[i].application_id);
            std::sort(ids.begin(), ids.end());
            std::string firma = "v2";
            for (const u64 id : ids) firma += fmt::format(";{:016X}", id);
            return firma;
        }

        // Con el mutex tomado: la lista en memoria o en la SD si la firma coincide.
        bool cargarInstalados(const std::string& firma)
        {
            if (firma.empty()) return false;
            if (firma == firmaGuardada) return true;
            std::ifstream f(archivoInstalados());
            std::string linea;
            if (!f || !std::getline(f, linea) || linea != firma) return false;
            std::vector<std::string> leidos;
            while (std::getline(f, linea))
                if (!linea.empty()) leidos.push_back(linea);
            firmaGuardada = firma;
            guardados = std::move(leidos);
            return true;
        }

        // Con el mutex tomado: lo ultimo guardado, coincida o no la firma.
        std::set<std::string> titulosAnteriores()
        {
            std::set<std::string> out(guardados.begin(), guardados.end());
            std::ifstream f(archivoInstalados());
            std::string linea;
            if (f && std::getline(f, linea) && linea.rfind("v2;", 0) == 0)
                while (std::getline(f, linea))
                    if (!linea.empty()) out.insert(linea);
            return out;
        }

        // Con el mutex tomado.
        void guardarInstalados(const std::string& firma, std::vector<std::string> titles)
        {
            std::sort(titles.begin(), titles.end());
            firmaGuardada = firma;
            guardados = titles;
            if (firma.empty()) return;
            const std::string archivo = archivoInstalados();
            const std::string tmp = archivo + ".tmp";
            std::ofstream f(tmp, std::ios::trunc);
            f << firma << "\n";
            for (const auto& t : titles) f << t << "\n";
            f.close();
            if (f) {
                std::error_code ec;
                std::filesystem::remove(archivo, ec);
                std::filesystem::rename(tmp, archivo, ec);
            }
        }
    }  // namespace

    bool installedTitlesKnown()
    {
        std::vector<NsApplicationRecord> records;
        s32 recordCount = 0;
        const std::string firma = firmaRegistros(records, recordCount);
        std::lock_guard<std::mutex> lock(instaladosMutex);
        return cargarInstalados(firma);
    }

    std::set<std::string> lastInstalledTitles()
    {
        std::lock_guard<std::mutex> lock(instaladosMutex);
        return titulosAnteriores();
    }

    void rememberInstalledTitles(const std::vector<std::string>& titles)
    {
        std::vector<NsApplicationRecord> records;
        s32 recordCount = 0;
        const std::string firma = firmaRegistros(records, recordCount);
        std::lock_guard<std::mutex> lock(instaladosMutex);
        guardarInstalados(firma, titles);
    }

    std::vector<std::string> getInstalledTitlesNs(const std::function<void(int, int)>& avance)
    {
        /* Con la cache del sistema vacia (tras instalar firmware, por ejemplo)
           leer los datos de control de cada juego tarda ~75 s con 190 juegos, y
           los trucos piden la lista varias veces. Se recuerda (en memoria y en
           la SD) mientras no cambien los registros del sistema. */
        std::vector<NsApplicationRecord> records;
        s32 recordCount = 0;
        const std::string firma = firmaRegistros(records, recordCount);
        std::lock_guard<std::mutex> lock(instaladosMutex);
        if (cargarInstalados(firma)) {
            if (avance) avance(recordCount, recordCount);
            return guardados;
        }
        std::vector<std::string> titles;
        // Al instalar o borrar algo solo se lee lo nuevo: lo demas ya se sabe que esta.
        const std::set<std::string> anteriores = titulosAnteriores();
        auto controlData = std::make_unique<NsApplicationControlData>();
        for (s32 i = 0; i < recordCount; i++) {
            if (avance) avance(i, recordCount);
            u64 controlSize = 0;
            const u64 id = records[i].application_id;
            if (anteriores.count(util::formatApplicationId(id))) {
                titles.push_back(util::formatApplicationId(id));
                continue;
            }
            const Result rc = nsGetApplicationControlData(NsApplicationControlSource_Storage, id, controlData.get(), sizeof(NsApplicationControlData), &controlSize);
            if (R_FAILED(rc) || controlSize < sizeof(controlData->nacp)) continue;
            titles.push_back(util::formatApplicationId(id));
        }
        if (avance) avance(recordCount, recordCount);
        guardarInstalados(firma, titles);
        return guardados;
    }

    std::vector<std::string> excludeTitles(const std::string& path, const std::vector<std::string>& listedTitles)
    {
        std::vector<std::string> titles;
        std::ifstream file(path);
        std::string name;

        if (file.is_open()) {
            std::string line;
            while (std::getline(file, line)) {
                std::transform(line.begin(), line.end(), line.begin(), ::toupper);
                for (size_t i = 0; i < listedTitles.size(); i++) {
                    if (line == listedTitles[i]) {
                        titles.push_back(line);
                        break;
                    }
                }
            }
        }

        std::sort(titles.begin(), titles.end());

        std::vector<std::string> diff;
        std::set_difference(listedTitles.begin(), listedTitles.end(), titles.begin(), titles.end(),
                            std::inserter(diff, diff.begin()));
        return diff;
    }

    int computeOffset(CFW cfw)
    {
        switch (cfw) {
            case CFW::ams:
                std::filesystem::create_directory(AMS_PATH);
                std::filesystem::create_directory(AMS_CONTENTS);
                chdir(AMS_PATH);
                return std::string(CONTENTS_PATH).length();
                break;
            case CFW::rnx:
                std::filesystem::create_directory(REINX_PATH);
                std::filesystem::create_directory(REINX_CONTENTS);
                chdir(REINX_PATH);
                return std::string(CONTENTS_PATH).length();
                break;
            case CFW::sxos:
                std::filesystem::create_directory(SXOS_PATH);
                std::filesystem::create_directory(SXOS_TITLES);
                chdir(SXOS_PATH);
                return std::string(TITLES_PATH).length();
                break;
        }
        return 0;
    }

    void extractCheats(const std::string& archivePath, const std::vector<std::string>& titles, CFW cfw, const std::string& version, bool extractAll, bool marcarFin,
                       const std::function<void(const std::string&)>& alCopiar)
    {
        if (!ensureAvailableStorage(archivePath)) return;

        unzFile zfile = unzOpen(archivePath.c_str());
        unz_global_info gi;
        unzGetGlobalInfo(zfile, &gi);

        ProgressEvent::instance().setTotalSteps(gi.number_entry);
        ProgressEvent::instance().setStep(0);

        int offset = computeOffset(cfw);

        /* Los juegos instalados, por los 13 primeros digitos del Title ID (asi
           se emparejaban antes: cubre las actualizaciones y DLC del juego). */
        std::set<std::string> instalados;
        for (const auto& t : titles) instalados.insert(util::upperCase(t.substr(0, 13)));
        std::string juegoActual;

        /* El nombre de cada entrada sale del indice del zip, que esta en memoria;
           solo se abre (leer su cabecera en la SD) la que se va a extraer. Antes
           se abrian las ~17 000 entradas de la base para extraer unos cientos, y
           eso era casi todo el tiempo de la extraccion. */
        for (uLong i = 0; i < gi.number_entry; ++i) {
            char szFilename[0x301] = "";
            unzGetCurrentFileInfo(zfile, NULL, szFilename, sizeof(szFilename), NULL, 0, NULL, 0);
            const std::string filename = szFilename;

            if (ProgressEvent::instance().getInterupt()) break;

            if ((int)filename.size() > offset + 16 + 7 && caselessCompare(filename.substr(offset + 16, 7), "/cheats") &&
                (extractAll || instalados.count(util::upperCase(filename.substr(offset, 13))))) {
                if (alCopiar) {
                    const std::string juego = util::upperCase(filename.substr(offset, 16));
                    if (juego != juegoActual) alCopiar(juegoActual = juego);
                }
                unzOpenCurrentFile(zfile);
                extractEntry(filename, zfile);
                unzCloseCurrentFile(zfile);
                // Atmosphère rechaza entero un archivo con mas de 127 trucos o mal escrito.
                const std::string nombre = std::filesystem::path(filename).stem().string();
                if (nombre.size() == 16 && isBID(nombre)) {
                    const std::string carpeta = util::getContentsPath() + util::upperCase(filename.substr(offset, 16)) + "/cheats/";
                    trucosArchivo::ajustar(carpeta + util::upperCase(nombre) + ".txt", trucosArchivo::encendidos(carpeta));
                }
            }

            if (i % 64 == 0) ProgressEvent::instance().setStep(i);
            unzGoToNextFile(zfile);
        }
        unzClose(zfile);
        /* Cancelado a medias no se anota la version: quedaba la base "al dia"
           y cada juego sin trucos. */
        if (version != "offline" && version != "" && !ProgressEvent::instance().getInterupt()) {
            util::saveToFile(version, CHEATS_VERSION);
        }
        /* La barra completa es lo que le dice a la pantalla que la etapa
           termino. Quien sigue trabajando despues (los trucos propios de OQB)
           la completa el mismo al final. */
        if (marcarFin) ProgressEvent::instance().setStep(ProgressEvent::instance().getMax());
    }

    void extractAllCheats(const std::string& archivePath, CFW cfw, const std::string& version)
    {
        extractCheats(archivePath, {}, cfw, version, true);
    }

    bool isBID(const std::string& bid)
    {
        for (char const& c : bid) {
            if (!isxdigit(c)) return false;
        }
        return true;
    }

    void writeTitlesToFile(const std::set<std::string>& titles, const std::string& path)
    {
        std::ofstream updatedTitlesFile;
        std::set<std::string>::iterator it = titles.begin();
        updatedTitlesFile.open(path, std::ofstream::out | std::ofstream::trunc);
        if (updatedTitlesFile.is_open()) {
            while (it != titles.end()) {
                updatedTitlesFile << (*it) << std::endl;
                it++;
            }
            updatedTitlesFile.close();
        }
    }

    void removeCheats()
    {
        std::string path = util::getContentsPath();
        ProgressEvent::instance().setTotalSteps(std::distance(std::filesystem::directory_iterator(path), std::filesystem::directory_iterator()) + 1);
        for (const auto& entry : std::filesystem::directory_iterator(path)) {
            if (ProgressEvent::instance().getInterupt()) {
                break;
            }
            removeCheatsDirectory(entry.path().string());
            ProgressEvent::instance().incrementStep(1);
        }
        std::filesystem::remove(CHEATS_VERSION);
        ProgressEvent::instance().setStep(ProgressEvent::instance().getMax());
    }

    void removeOrphanedCheats()
    {
        auto path = util::getContentsPath();
        std::vector<std::string> titles = getInstalledTitlesNs();
        ProgressEvent::instance().setTotalSteps(std::distance(std::filesystem::directory_iterator(path), std::filesystem::directory_iterator()) + 1);
        for (const auto& entry : std::filesystem::directory_iterator(path)) {
            if (ProgressEvent::instance().getInterupt()) {
                break;
            }
            if (std::find_if(titles.begin(), titles.end(), [&entry](std::string title) {
                    return caselessCompare(entry.path().filename(), title);
                }) == titles.end()) {
                removeCheatsDirectory(entry.path().string());
            }
            ProgressEvent::instance().incrementStep(1);
        }
        std::filesystem::remove(CHEATS_VERSION);
        ProgressEvent::instance().setStep(ProgressEvent::instance().getMax());
    }

    bool removeCheatsDirectory(const std::string& entry)
    {
        bool res = true;
        std::string cheatsPath = fmt::format("{}/cheats", entry);
        if (std::filesystem::exists(cheatsPath)) res &= fs::removeDir(cheatsPath);
        if (std::filesystem::is_empty(entry)) res &= fs::removeDir(entry);
        return res;
    }

}  // namespace extract
