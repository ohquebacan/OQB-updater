#include "revisar_consola.hpp"

#include <minizip/unzip.h>
#include <sys/stat.h>

#include <borealis.hpp>
#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <set>
#include <vector>

#include "actividad.hpp"
#include "cola.hpp"
#include "confirm_page.hpp"
#include "constants.hpp"
#include "download.hpp"
#include "fs.hpp"
#include "nexus_tab.hpp"
#include "pack_version.hpp"
#include "progress_event.hpp"
#include "utils.hpp"
#include "worker_page.hpp"
#include "zip_vivo.hpp"

namespace i18n = brls::i18n;
using namespace i18n::literals;

namespace revisarConsola {

    namespace {
        using Lista = std::vector<std::pair<std::string, std::uint64_t>>;

        const std::string LISTA = std::string(CONFIG_PATH) + "pack_lista.tam";

        bool empiezaCon(const std::string& s, const std::string& p) { return s.compare(0, p.size(), p) == 0; }
        bool terminaEn(const std::string& s, const std::string& p) { return s.size() >= p.size() && s.compare(s.size() - p.size(), p.size(), p) == 0; }

        void escribir(const std::string& clave, const std::string& fecha, const Lista& lista)
        {
            std::ofstream f(LISTA + ".tmp", std::ios::trunc);
            f << clave << "\t" << fecha << "\n";
            for (const auto& [n, t] : lista) f << t << "\t" << n << "\n";
            f.close();
            std::error_code ec;
            if (f) std::filesystem::rename(LISTA + ".tmp", LISTA, ec);
        }

        // Solo vale si es la lista del pack que esta en la SD (misma clave y fecha).
        bool leer(const std::string& clave, const std::string& fecha, Lista& out)
        {
            std::ifstream f(LISTA);
            std::string linea;
            if (!f || !std::getline(f, linea) || linea != clave + "\t" + fecha) return false;
            while (std::getline(f, linea)) {
                const auto tab = linea.find('\t');
                if (tab == std::string::npos || tab + 1 >= linea.size()) continue;
                out.emplace_back(linea.substr(tab + 1), std::strtoull(linea.c_str(), nullptr, 10));
            }
            return !out.empty();
        }

        /* Lo que la revision no toca, porque cambia a proposito despues de
           instalar el pack:
           - switch/ y los forwarders: las apps se actualizan o se borran.
           - Un sysmodule cuya carpeta entera no esta: se quito o se aparto
             (Nextendo apagado, sys-icon con Nexus). Si la carpeta esta y le
             falta algo, si se revisa.
           - Los .flag: apagar un sysmodule es borrar su boot2.flag.
           - Lo que el usuario puso en preserve.txt.
           - Con Nexus, los archivos que Nexus reemplaza: el del pack no sirve. */
        class Filtro
        {
        public:
            Filtro() : conservar(fs::readLineByLine(FILES_IGNORE)), nexus(NexusTab::instalado()) {}

            bool seRevisa(const std::string& n) const
            {
                if (n.empty() || n.back() == '/') return false;
                if (empiezaCon(n, "switch/") || empiezaCon(n, "NSP FORWARDERS")) return false;
                // Los de la propia app: pack_remove.txt se borra a proposito al instalar.
                if (empiezaCon(n, "config/aio-switch-updater/")) return false;
                if (terminaEn(n, ".flag")) return false;
                const std::string abs = "/" + n;
                for (const auto& c : this->conservar)
                    if (!c.empty() && empiezaCon(abs, c)) return false;
                if (this->nexus)
                    for (const char* p : {"/atmosphere/package3", "/atmosphere/stratosphere.romfs", "/atmosphere/exosphere.bin",
                                          "/atmosphere/kips/", "/bootloader/payloads/fusee.bin"})
                        if (empiezaCon(abs, p)) return false;
                const std::string contents = AMS_CONTENTS;
                if (empiezaCon(abs, contents)) {
                    const auto barra = abs.find('/', contents.size());
                    if (barra == std::string::npos) return false;
                    std::error_code ec;
                    if (!std::filesystem::is_directory(abs.substr(0, barra), ec)) return false;
                }
                return true;
            }

        private:
            std::set<std::string> conservar;
            bool nexus;
        };

        /* Para que sirve cada archivo, en palabras de quien usa la consola. */
        enum Parte { ARRANQUE, HEKATE, MODULOS, PARCHES, TEMAS, AJUSTES, OTROS, N_PARTES };

        Parte parteDe(const std::string& n)
        {
            const bool raiz = n.find('/') == std::string::npos;
            if (raiz && n != "hbmenu.nro") return ARRANQUE;  // payload.bin, boot.dat, fusee.bin...
            if (n == "atmosphere/package3" || n == "atmosphere/stratosphere.romfs" || n == "atmosphere/exosphere.bin" ||
                empiezaCon(n, "atmosphere/kips/") || empiezaCon(n, "bootloader/payloads/"))
                return ARRANQUE;
            if (empiezaCon(n, "bootloader/")) return HEKATE;
            if (empiezaCon(n, "atmosphere/contents/")) return MODULOS;
            if (empiezaCon(n, "atmosphere/exefs_patches/") || empiezaCon(n, "atmosphere/kip_patches/")) return PARCHES;
            if (empiezaCon(n, "themes/")) return TEMAS;
            if (empiezaCon(n, "config/") || empiezaCon(n, "atmosphere/config/") || terminaEn(n, ".ini")) return AJUSTES;
            return OTROS;
        }

        std::string nombreParte(Parte p)
        {
            static const char* const claves[N_PARTES] = {
                "menus/consola/p_arranque", "menus/consola/p_hekate", "menus/consola/p_modulos", "menus/consola/p_parches",
                "menus/consola/p_temas", "menus/consola/p_ajustes", "menus/consola/p_otros"};
            return brls::i18n::getStr(claves[p]);
        }

        // «arranque 12 · Hekate 40 · ...», solo las partes que el pack trae.
        std::string resumen(const int (&cuenta)[N_PARTES])
        {
            std::string r;
            for (int i = 0; i < N_PARTES; ++i) {
                if (cuenta[i] == 0) continue;
                if (!r.empty()) r += "  ·  ";
                r += fmt::format("{} {}", nombreParte(static_cast<Parte>(i)), cuenta[i]);
            }
            return r;
        }

        // Una linea por archivo: su nombre y para que sirve. Como mucho 6.
        std::string detalle(const std::vector<std::string>& malos)
        {
            std::string r;
            const size_t mostrar = std::min<size_t>(malos.size(), 6);
            for (size_t i = 0; i < mostrar; ++i) {
                const std::string& n = malos[i];
                const auto barra = n.rfind('/');
                const std::string base = barra == std::string::npos ? n : n.substr(barra + 1);
                r += fmt::format("\n•  {}  ({})", base, nombreParte(parteDe(n)));
            }
            if (malos.size() > mostrar) r += "\n" + fmt::format("menus/consola/y_mas"_i18n, malos.size() - mostrar);
            return r;
        }

        std::string urlDelPack(const nlohmann::ordered_json& nxlinks, const std::string& clave)
        {
            for (const char* llave : {"cfws", "cfws_v2"}) {
                const auto links = download::getLinksFromJson(util::getValueFromKey(util::getValueFromKey(nxlinks, llave), "Atmosphere"));
                for (const auto& [nombre, url] : links)
                    if (packVersion::keyFromUrl(url) == clave) return url;
            }
            return "";
        }
    }  // namespace

    void guardarLista(const std::string& zipPath, const std::string& clave, const std::string& fecha)
    {
        if (clave.empty()) return;
        unzFile z = unzOpen(zipPath.c_str());
        if (!z) return;
        Lista lista;
        for (int r = unzGoToFirstFile(z); r == UNZ_OK; r = unzGoToNextFile(z)) {
            unz_file_info info;
            char nombre[0x301] = "";
            if (unzGetCurrentFileInfo(z, &info, nombre, sizeof(nombre), nullptr, 0, nullptr, 0) != UNZ_OK) break;
            const std::string n = nombre;
            if (!n.empty() && n.back() != '/') lista.emplace_back(n, info.uncompressed_size);
        }
        unzClose(z);
        if (!lista.empty()) escribir(clave, fecha, lista);
    }

    void abrir(const nlohmann::ordered_json& nxlinks)
    {
        const std::string clave = packVersion::current();
        const std::string fecha = clave.empty() ? "" : packVersion::installed(clave);
        const std::string url = clave.empty() ? "" : urlDelPack(nxlinks, clave);
        auto resultado = std::make_shared<std::string>();

        std::vector<cola::Paso> pasos;
        pasos.push_back({"menus/consola/revisando"_i18n, [clave, fecha, url, resultado]() {
            auto& progress = ProgressEvent::instance();
            actividad::paso("menus/consola/revisando"_i18n);
            progress.setTotalSteps(3);
            progress.setStep(0);
            if (clave.empty()) {
                *resultado = "menus/consola/sin_pack"_i18n;
                progress.setStep(progress.getMax());
                return;
            }
            Lista lista;
            zipvivo::Indice indice;
            if (!leer(clave, fecha, lista)) {
                // Pack instalado antes de esta version: la lista se lee por internet una vez.
                if (!url.empty()) indice = zipvivo::leerIndice(url);
                for (const auto& e : indice.entradas)
                    if (!e.nombre.empty() && e.nombre.back() != '/') lista.emplace_back(e.nombre, e.descomprimido);
                if (lista.empty()) {
                    *resultado = url.empty() ? "menus/consola/sin_url"_i18n : "menus/consola/sin_red"_i18n;
                    progress.setStep(progress.getMax());
                    return;
                }
                escribir(clave, fecha, lista);
            }
            progress.incrementStep(1);

            const Filtro filtro;
            std::vector<std::string> malos;
            int revisados = 0;
            int cuenta[N_PARTES] = {};
            for (const auto& [n, tam] : lista) {
                if (progress.getInterupt()) return;
                if (!filtro.seRevisa(n)) continue;
                revisados++;
                cuenta[parteDe(n)]++;
                struct stat st{};
                const std::string ruta = std::string(ROOT_PATH) + n;
                // Falta, o quedo vacio (lo tipico de una SD con errores de FAT32).
                if (stat(ruta.c_str(), &st) != 0 || (tam > 0 && st.st_size == 0)) malos.push_back(n);
            }
            progress.incrementStep(1);

            if (malos.empty())
                *resultado = fmt::format("menus/consola/bien"_i18n, revisados, resumen(cuenta));
            else {
                brls::Logger::info("consola: faltan {} archivos del pack", malos.size());
                if (indice.entradas.empty() && !url.empty()) indice = zipvivo::leerIndice(url);
                if (indice.entradas.empty() || !indice.apto)
                    *resultado = fmt::format("menus/consola/malos_sin_red"_i18n, malos.size(), detalle(malos));
                else {
                    actividad::paso(fmt::format("menus/consola/reponiendo"_i18n, malos.size()));
                    if (zipvivo::instalarSolo(url, indice, malos) == 200)
                        *resultado = fmt::format("menus/consola/repuestos"_i18n, revisados, malos.size(), detalle(malos));
                    else
                        *resultado = fmt::format("menus/consola/fallo"_i18n, malos.size(), detalle(malos));
                }
            }
            progress.setStep(progress.getMax());
        }});

        const std::string trabajo = "menus/consola/titulo"_i18n;
        brls::StagedAppletFrame* frame = new brls::StagedAppletFrame();
        frame->setTitle(trabajo);
        frame->addStage(WorkerPage::deCola(frame, [trabajo, pasos]() {
            if (const int ya = cola::idDe(trabajo)) return ya;
            return cola::agregar(trabajo, pasos);
        }));
        frame->addStage((new ConfirmPage_Deferred(frame, resultado))->returnToList());
        brls::Application::pushView(frame);
    }

}  // namespace revisarConsola
