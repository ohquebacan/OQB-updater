#include "revisar_consola.hpp"

#include <minizip/unzip.h>
#include <sys/stat.h>

#include <borealis.hpp>
#include <algorithm>
#include <cctype>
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
#include "vista_oqb.hpp"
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
            if (!f) return;
            std::error_code ec;
            std::filesystem::remove(LISTA, ec);  // en la Switch, rename no pisa un archivo
            std::filesystem::rename(LISTA + ".tmp", LISTA, ec);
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

        /* Como termino la revision. La llena la tarea, en otro hilo, y la lee la
           pantalla del final. */
        struct Final {
            enum Tipo { SinRevisar, Bien, Repuestos, SinRed, NoBajaron } tipo = SinRevisar;
            std::string motivo;  // por que no se reviso
            int revisados = 0;
            int cuenta[N_PARTES] = {};
            std::vector<std::string> malos;
        };

        class PaginaFinal : public vista::Vista
        {
        public:
            PaginaFinal(std::shared_ptr<Final> f) : f(std::move(f))
            {
                this->accion("menus/vista/volver"_i18n, brls::Key::A, [this] { this->aceptar(); });
            }

        protected:
            void pintar(const vista::Pincel& p) override
            {
                const Final& r = *this->f;
                const int n = (int)r.malos.size();
                const bool repuestos = r.tipo == Final::Repuestos;
                this->ayuda(brls::Key::A, repuestos ? "menus/common/reboot"_i18n : "menus/vista/volver"_i18n);
                std::string titulo, sub;
                switch (r.tipo) {
                    case Final::Bien:
                        titulo = "menus/consola/r_bien"_i18n;
                        sub = fmt::format("menus/consola/r_bien_sub"_i18n, r.revisados);
                        break;
                    case Final::Repuestos:
                        titulo = n == 1 ? "menus/consola/r_uno"_i18n : fmt::format("menus/consola/r_varios"_i18n, n);
                        sub = "menus/consola/r_reinicia"_i18n;
                        break;
                    case Final::SinRed:
                    case Final::NoBajaron:
                        titulo = n == 1 ? "menus/consola/r_mal_uno"_i18n : fmt::format("menus/consola/r_mal"_i18n, n);
                        sub = r.tipo == Final::SinRed ? "menus/consola/r_mal_red"_i18n : "menus/consola/r_mal_fallo"_i18n;
                        break;
                    default: titulo = "menus/consola/r_no"_i18n;
                }
                if (r.tipo == Final::Bien) p.visto(158.0f, 142.0f, 28.0f);
                else p.aviso(158.0f, 142.0f, 28.0f, r.tipo == Final::SinRed || r.tipo == Final::NoBajaron ? p.rojo : p.dorado, n ? std::to_string(n) : "!");
                p.izq(208.0f, 128.0f, titulo, 26.0f, r.tipo == Final::Bien ? p.verde : repuestos || !n ? p.dorado : p.rojo, 942.0f);
                p.izq(208.0f, 160.0f, sub, 19.0f, p.claro, 942.0f);

                if (r.tipo == Final::SinRevisar) {
                    p.parrafo(208.0f, 146.0f, r.motivo, 20.0f, p.claro, 900.0f, 31.0f);
                    return;
                }
                if (r.tipo == Final::Bien) {
                    int i = 0;
                    for (int k = 0; k < N_PARTES; ++k) {
                        if (!r.cuenta[k]) continue;
                        const float x = 130.0f + (i % 2) * 530.0f, y = 200.0f + (i / 2) * 82.0f;
                        p.caja(x, y, 490.0f, 68.0f);
                        p.visto(x + 34.0f, y + 34.0f, 12.0f);
                        std::string nombre = nombreParte(static_cast<Parte>(k));
                        if (!nombre.empty() && (unsigned char)nombre[0] < 128) nombre[0] = std::toupper(nombre[0]);
                        const float w = p.der(x + 468.0f, y + 34.0f, std::to_string(r.cuenta[k]), 22.0f, p.claro, 100.0f);
                        p.izq(x + 62.0f, y + 34.0f, nombre, 20.0f, p.texto, 390.0f - w);
                        ++i;
                    }
                    p.nota(560.0f, "menus/consola/r_bien_nota"_i18n, p.claro);
                    return;
                }
                float y = 196.0f;
                const int mostrar = std::min(n, 5);
                for (int i = 0; i < mostrar; ++i) {
                    const std::string& m = r.malos[i];
                    const auto barra = m.rfind('/');
                    p.raya(130.0f, y, 1020.0f);
                    p.izq(130.0f, y + 32.0f, barra == std::string::npos ? m : m.substr(barra + 1), 21.0f, p.texto, 540.0f);
                    p.izq(700.0f, y + 32.0f, nombreParte(parteDe(m)), 18.0f, p.tenue, 280.0f);
                    p.der(1150.0f, y + 32.0f, repuestos ? "menus/consola/r_repuesto"_i18n : "menus/consola/r_falta"_i18n, 19.0f, repuestos ? p.verde : p.rojo, 160.0f);
                    y += 64.0f;
                }
                p.raya(130.0f, y, 1020.0f);
                std::string resto = fmt::format("menus/consola/r_resto"_i18n, r.revisados - n);
                if (n > mostrar) resto = fmt::format("menus/consola/y_mas"_i18n, n - mostrar) + "  ·  " + resto;
                p.izq(130.0f, y + 26.0f, resto, 19.0f, p.claro);
                p.nota(560.0f, "menus/consola/r_nota"_i18n, p.claro);
            }

        private:
            void aceptar()
            {
                if (this->f->tipo != Final::Repuestos) {
                    brls::Application::popView();
                    return;
                }
                if (util::isErista()) util::rebootToPayload(RCM_PAYLOAD_PATH);
                else if (util::prepareMarikoPayload()) util::shutDown(true);
                else util::showDialogBoxInfo("menus/errors/mariko_payload_failed"_i18n);
            }
            const std::shared_ptr<Final> f;
        };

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
        auto resultado = std::make_shared<Final>();

        std::vector<cola::Paso> pasos;
        pasos.push_back({"menus/consola/revisando"_i18n, [clave, fecha, url, resultado]() {
            auto& progress = ProgressEvent::instance();
            actividad::paso("menus/consola/revisando"_i18n);
            progress.setTotalSteps(3);
            progress.setStep(0);
            if (clave.empty()) {
                resultado->motivo = "menus/consola/sin_pack"_i18n;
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
                    resultado->motivo = url.empty() ? "menus/consola/sin_url"_i18n : "menus/consola/sin_red"_i18n;
                    progress.setStep(progress.getMax());
                    return;
                }
                escribir(clave, fecha, lista);
            }
            progress.incrementStep(1);

            const Filtro filtro;
            std::vector<std::string> malos;
            for (const auto& [n, tam] : lista) {
                if (progress.getInterupt()) return;
                if (!filtro.seRevisa(n)) continue;
                resultado->revisados++;
                resultado->cuenta[parteDe(n)]++;
                struct stat st{};
                const std::string ruta = std::string(ROOT_PATH) + n;
                // Falta, o quedo vacio (lo tipico de una SD con errores de FAT32).
                if (stat(ruta.c_str(), &st) != 0 || (tam > 0 && st.st_size == 0)) malos.push_back(n);
            }
            progress.incrementStep(1);

            resultado->malos = malos;
            if (malos.empty())
                resultado->tipo = Final::Bien;
            else {
                brls::Logger::info("consola: faltan {} archivos del pack", malos.size());
                if (indice.entradas.empty() && !url.empty()) indice = zipvivo::leerIndice(url);
                if (indice.entradas.empty() || !indice.apto)
                    resultado->tipo = Final::SinRed;
                else {
                    actividad::paso(fmt::format("menus/consola/reponiendo"_i18n, malos.size()));
                    resultado->tipo = zipvivo::instalarSolo(url, indice, malos) == 200 ? Final::Repuestos : Final::NoBajaron;
                }
            }
            progress.setStep(progress.getMax());
        }});

        const std::string trabajo = "menus/consola/titulo"_i18n;
        brls::StagedAppletFrame* frame = new MarcoEtapas();
        frame->setTitle(trabajo);
        frame->addStage(WorkerPage::deCola(frame, [trabajo, pasos]() {
            if (const int ya = cola::idDe(trabajo)) return ya;
            return cola::agregar(trabajo, pasos);
        }));
        frame->addStage(new PaginaFinal(resultado));
        brls::Application::pushView(frame);
    }

}  // namespace revisarConsola
