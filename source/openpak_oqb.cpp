#include "openpak_oqb.hpp"

#include <switch.h>

#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <unistd.h>

#include <filesystem>
#include <sstream>
#include <algorithm>
#include <atomic>
#include <fstream>
#include <set>

#include "acople.hpp"
#include "actividad.hpp"
#include "constants.hpp"
#include "download.hpp"
#include "estado_pack.hpp"
#include "extract.hpp"
#include "fs.hpp"
#include "nexus_tab.hpp"
#include "progress_event.hpp"
#include "utils.hpp"

extern "C" {
#include "ca.h"
#include "hosts.h"
#include "installtrust.h"
#include "netfetch.h"
#include "news.h"
#include "nssettings.h"
bool openpak_oqb_install(char* err, int errlen);
bool openpak_oqb_remove(char* err, int errlen);
bool openpak_oqb_marca_quitar(void);
bool openpak_oqb_rewards_install(void);
bool openpak_oqb_rewards_remove(void);
int openpak_oqb_on_emummc(void);
#include "system.h"
}

namespace openpakOqb {

    namespace {
        constexpr const char PACKAGE3[] = "/atmosphere/package3";
        constexpr const char SYSMMC_HOSTS[] = "/atmosphere/hosts/sysmmc.txt";
        constexpr const char PACKAGE3_AIO[] = "/atmosphere/package3.aio";
        constexpr const char EXOSPHERE_SD[] = "/atmosphere/exosphere.bin";
        constexpr const char FUSEE[] = "/bootloader/payloads/fusee.bin";
        constexpr const char HOC_KIP[] = "/atmosphere/kips/hoc.kip";
        constexpr const char RESPALDO[] = "/config/aio-switch-updater/openpak/respaldo/";
        constexpr const char RESPALDO_REG[] = "/config/aio-switch-updater/openpak/respaldo.json";
        // La dirección que usa su app si el perfil de red no trae otra.
        constexpr const char SERVIDOR[] = "145.241.199.19";
        constexpr const char SERVIDOR_TXT[] = "/switch/openpak/server.txt";

        // package3 de las ramas *-openpak (revisión = commit de Atmosphère).
        // Con OpenPak (fase 1), solo en emuMMC y por NAND (normal, OC, Nexus, Nexus OC).
        const std::set<uint32_t> REVISIONES = {0xd1f69a31, 0xe6b5c60c, 0x3a4dbe99, 0xfa0c4511,
                                               0xb69c9057, 0x76aff447, 0x31658c69, 0x4c7c4a21,
                                               0x2b40793f, 0xfce8573d, 0x85f4cbce, 0x05a1e391,
                                               0x28f5f87b, 0x0fc0502e,  // Nexus 1.8.0 y Nexus OC 1.8.0
                                               0x6480d1ad, 0xfce27c15, 0xe61d1d77, 0xcae289cf,  // con la lista de arranque arreglada
                                               0x4b2151a8, 0xbe959718, 0x96a964dc, 0x5c0c10fa,  // OpenPak 0.6.2
                                               0xc56a2acf, 0x64c4dbc0, 0x974f1fce, 0xe8bdfe03};  // OpenPak 0.8.2

        // Para esta versión de prueba. El catálogo manda si trae la clave.
        const nlohmann::ordered_json URLS = {
            {"normal", "https://github.com/ohquebacan/OQB-HATS-PACK/releases/download/openpak-prueba/OpenPak-OQB-normal.zip"},
            {"oc", "https://github.com/ohquebacan/OQB-HATS-PACK/releases/download/openpak-prueba/OpenPak-OQB-oc.zip"},
            {"nexus", "https://github.com/ohquebacan/OQB-HATS-PACK/releases/download/openpak-prueba/OpenPak-OQB-nexus.zip"},
            {"nexus-oc", "https://github.com/ohquebacan/OQB-HATS-PACK/releases/download/openpak-prueba/OpenPak-OQB-nexus-oc.zip"},
        };

        // Los zips de OpenPak son Atmosphère 1.12.3; el catálogo manda si trae "ams".
        constexpr const char AMS_OPENPAK[] = "1.12.3";
        // El overclock se guarda dentro del hoc.kip: se aparta para pasarlo al nuevo.
        constexpr const char HOC_AJUSTES[] = "/config/aio-switch-updater/openpak/hoc-ajustes.kip";

        // Todo lo que traen los zips (el loader de Nexus, solo los de Nexus).
        const char* const PISADOS[] = {PACKAGE3, "/atmosphere/stratosphere.romfs", FUSEE, HOC_KIP, "/atmosphere/kips/nexus-loader.kip"};

        std::string error;
        std::vector<std::string> notas;
        // Se activó, reaplicó o desactivó en esta sesión: falta reiniciar.
        // Parches de esta versión que faltan en la SD: se compara una vez, hasta activar o desactivar.
        bool parchesMirados = false;
        std::string parchesFaltan;
        bool cambiado = false;

        bool existe(const std::string& p)
        {
            std::error_code ec;
            return std::filesystem::exists(p, ec);
        }

        std::set<uint32_t> revisiones(const nlohmann::ordered_json& nxlinks)
        {
            std::set<uint32_t> r = REVISIONES;
            const auto op = nxlinks.find("openpak");
            if (op != nxlinks.end() && op->is_object() && op->contains("revisiones") && (*op)["revisiones"].is_array())
                for (const auto& v : (*op)["revisiones"])
                    if (v.is_string()) r.insert(static_cast<uint32_t>(std::strtoul(v.get<std::string>().c_str(), nullptr, 16)));
            return r;
        }

        // Versión del Atmosphère que corre (ExosphereApiVersion): 0xMMmmuu, 0 si no se sabe.
        uint32_t versionEnUso()
        {
            u64 v = 0;
            if (R_FAILED(splInitialize())) return 0;
            const Result rc = splGetConfig(static_cast<SplConfigItem>(65000), &v);
            splExit();
            return R_SUCCEEDED(rc) ? static_cast<uint32_t>(v >> 40) & 0xFFFFFF : 0;
        }

        uint32_t revisionEnUso()
        {
            u64 hash = 0;
            if (R_FAILED(splInitialize())) return 0;
            const Result rc = splGetConfig(static_cast<SplConfigItem>(65003), &hash);  // ExosphereGitCommitHash
            splExit();
            return R_SUCCEEDED(rc) ? static_cast<uint32_t>(hash >> 32) : 0;
        }

        std::string servidor()
        {
            const char* delPerfil = openpak_active_policy()->address;
            std::string ip = delPerfil[0] ? delPerfil : SERVIDOR;
            if (FILE* f = std::fopen(SERVIDOR_TXT, "rb")) {
                char linea[64] = {};
                if (std::fgets(linea, sizeof(linea), f)) {
                    std::string s(linea);
                    s.erase(s.find_last_not_of("\r\n") + 1);
                    if (!s.empty()) ip = s;
                }
                std::fclose(f);
            }
            return ip;
        }

        void terminar()
        {
            parchesMirados = false;  // bien o mal, los parches de la SD pueden ser otros
            ProgressEvent::instance().setStep(ProgressEvent::instance().getMax());
        }

        /* Un paso de la ventana de trabajo: la barra avanza y la línea entra en
           la cascada. La pausa corta deja leer cada paso (sin ella, todo pasa en
           menos de un segundo y solo se ve el último). */
        void avance(int paso, const char* clave, const std::string& valor = "")
        {
            ProgressEvent::instance().setStep(paso);
            actividad::paso(actividad::texto(clave, valor));
            svcSleepThread(350'000'000ULL);
        }
        void detalle(const char* clave, const std::string& valor = "")
        {
            actividad::paso(actividad::texto(clave, valor));
        }
        void detalle(const char* clave, const std::string& valor, const std::string& otro)
        {
            actividad::paso(actividad::texto(clave, valor, otro));
        }
        const char* nombreNand() { return oqb_lado_emummc ? "emuMMC" : "sysMMC"; }
    }  // namespace

    namespace {
        // El nivel del Atmosphère con lo de OpenPak 0.8.2 (marcas en los juegos del HOME y el menú sin esperas).
        constexpr int NIVEL_NUEVO = 4;

        // La marca de nuestro Atmosphère en curso: 0 sin soporte, 1 solo emuMMC, 2 por NAND, 3 con la 0.6.2, 4 con la 0.8.2.
        int nivelLado()
        {
            u8 v = 0;
            u64 tam = 0;
            if (R_FAILED(setsysGetSettingsItemValue("atmosphere", "oqb_openpak_por_lado", &v, sizeof(v), &tam)) || tam != sizeof(v)) return 0;
            return v;
        }

        // La marca que lee nuestro Atmosphère para usar OpenPak en esta NAND.
        std::string marcaLado() { return std::string("/atmosphere/config/openpak/") + (oqb_lado_emummc ? "activo_emummc" : "activo_sysmmc"); }

        /* default.txt con el bloque de OpenPak (de cuando se escribía para las dos
           NAND): vuelve a la copia de antes de OpenPak. */
        constexpr const char DEFAULT_HOSTS[] = "/atmosphere/hosts/default.txt";
        bool defaultConOpenPak()
        {
            std::ifstream f(DEFAULT_HOSTS, std::ios::binary);
            std::string s((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
            return s.find("# >>> openpak >>>") != std::string::npos;
        }
        void restaurarDefault()
        {
            const std::string bak = std::string(DEFAULT_HOSTS) + ".bak";
            if (!defaultConOpenPak() || !existe(bak)) return;
            std::error_code ec;
            std::filesystem::remove(DEFAULT_HOSTS, ec);
            std::filesystem::rename(bak, DEFAULT_HOSTS, ec);
        }
    }  // namespace

    namespace {
        std::string leerTodo(const std::string& ruta)
        {
            std::ifstream f(ruta, std::ios::binary);
            return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        }
        constexpr const char MARCA_EN_LINEA[] = "# OQB: sysNAND en linea";
    }  // namespace

    /* La sysNAND en línea oficial (interruptor de PRODINFO de hekate): su
       sysmmc.txt con la marca, o el PRODINFO real en exosphere.ini. Con
       cualquiera de las dos, OpenPak no se activa en sysMMC: mezclaría el
       certificado real con un servidor que no es de Nintendo. */
    bool sysmmcEnLinea()
    {
        if (leerTodo("/atmosphere/hosts/sysmmc.txt").rfind(MARCA_EN_LINEA, 0) == 0) return true;
        std::istringstream ini(leerTodo("/exosphere.ini"));
        for (std::string l; std::getline(ini, l);) {
            l.erase(std::remove_if(l.begin(), l.end(), [](char c) { return c == ' ' || c == '\t' || c == '\r'; }), l.end());
            if (l == "blank_prodinfo_sysmmc=0") return true;
        }
        return false;
    }

    /* Prepara el código de OpenPak para la NAND en que se arrancó: con nuestro
       Atmosphère, sus títulos y parches van a contents_<lado>/ y
       exefs_patches_<lado>/, y sus reglas a emummc.txt o sysmmc.txt (ver
       oqb_lado en openpak/hosts.c). */
    bool porLado()
    {
        const bool si = nivelLado() >= 1;
        oqb_por_lado = si ? 1 : 0;
        oqb_set_lado(openpak_oqb_on_emummc() == 0 ? 0 : 1);
        return si;
    }

    namespace {
        // Piezas de una instalación de antes, que sirven a emuMMC y a sysMMC.
        // Una carpeta con algo adentro (las de parches quedan vacías al quitarlos).
        bool conArchivos(const std::string& dir)
        {
            std::error_code ec;
            return std::filesystem::is_directory(dir, ec) && !std::filesystem::is_empty(dir, ec);
        }

        bool instaladoParaAmbas()
        {
            return existe("/atmosphere/contents/01FE000000000F00") || conArchivos("/atmosphere/exefs_patches/openpak_bcat_key") ||
                   conArchivos("/atmosphere/exefs_patches/openpak_news_no_dauth") || (defaultConOpenPak() && existe(std::string(DEFAULT_HOSTS) + ".bak"));
        }

        /* Las carpetas de parches de OpenPak que quedaron vacías en exefs_patches/.
           rmdir solo borra una carpeta vacía; en la Switch, remove() no borra carpetas. */
        void borrarCarpetasVacias()
        {
            constexpr const char BASE[] = "/atmosphere/exefs_patches";
            std::vector<std::string> nombres;
            if (DIR* d = opendir(BASE)) {
                while (const dirent* e = readdir(d)) {
                    const std::string n = e->d_name;
                    if (n == "disable_ca_verification" || n.rfind("openpak_", 0) == 0) nombres.push_back(n);
                }
                closedir(d);
            }
            for (const auto& n : nombres) rmdir((std::string(BASE) + "/" + n).c_str());
        }


        // Quita esas piezas con su propio código (las reglas de red no se tocan).
        void quitarParaAmbas()
        {
            const int antes = oqb_por_lado, lado = oqb_lado_emummc;
            oqb_por_lado = 0;
            oqb_set_lado(1);  // lo de antes se manejaba desde emuMMC
            char err[192] = "", nota[192] = "";
            openpak_oqb_remove(err, sizeof(err));
            openpak_ca_remove(err, sizeof(err));
            openpak_patches_remove();
            openpak_fetchd_remove(nota, sizeof(nota));
            openpak_oqb_rewards_remove();
            restaurarDefault();
            borrarCarpetasVacias();
            oqb_por_lado = antes;
            oqb_set_lado(lado);
        }
    }  // namespace

    std::string version()
    {
        constexpr std::string_view v = OPENPAK_VERSION;
        return std::string(v.substr(v.rfind('-') + 1));  // «oqb-0.6.2»
    }

    const std::string& ultimoError() { return error; }
    const std::vector<std::string>& ultimasNotas() { return notas; }

    Estado leer(const nlohmann::ordered_json& nxlinks)
    {
        Estado e;
        e.porLado = porLado();
        e.nivelLado = nivelLado();
        e.porMover = e.porLado && instaladoParaAmbas();
        const bool nexus = NexusTab::instalado();
        const bool oc = existe(HOC_KIP);
        e.variante = nexus ? (oc ? "nexus-oc" : "nexus") : (oc ? "oc" : "normal");
        const std::set<uint32_t> revs = revisiones(nxlinks);
        /* Al instalar, el package3 nuevo queda como package3.aio y pasa a
           package3 al reiniciar. El hash que da exosphère no sirve para saber
           cuál corre: un /atmosphere/exosphere.bin (Nexus) lo reemplaza. */
        const uint32_t sd = estadoPack::revisionPackage3(PACKAGE3);
        const bool hayAio = existe(PACKAGE3_AIO);
        const uint32_t aio = hayAio ? estadoPack::revisionPackage3(PACKAGE3_AIO) : 0;
        /* El que corre lo dice solo (oqb_openpak_por_lado): vale aunque su revisión
           sea más nueva que esta lista. */
        const bool corre = !hayAio && e.nivelLado >= 1;
        const bool sdOk = sd != 0 && (revs.count(sd) || corre);
        e.atmosphereSd = sdOk || (aio != 0 && revs.count(aio));
        e.aioPendiente = hayAio && aio != 0 && revs.count(aio);
        e.reiniciarRed = cambiado;
        e.atmosphereEnUso = sdOk && !hayAio && (corre || existe(EXOSPHERE_SD) || revisionEnUso() == sd);
        e.respaldo = existe(RESPALDO_REG);
        // La 0.5.2 fue la primera por NAND; antes no se distinguían.
        if (e.atmosphereEnUso) e.version = e.nivelLado >= NIVEL_NUEVO ? version() : e.nivelLado == 3 ? "0.6.2" : "0.5.2";
        e.porActualizar = e.atmosphereEnUso && e.nivelLado < NIVEL_NUEVO;
        e.activo = openpak_enabled();
        e.sysmmcEnLinea = sysmmcEnLinea();
        e.activoOtra = existe(std::string("/atmosphere/config/openpak/") + (oqb_lado_emummc ? "activo_sysmmc" : "activo_emummc"));
        // Con el Atmosphère por NAND, sin la marca de esta NAND OpenPak no actúa: falta Reaplicar.
        if (e.activo && e.nivelLado >= 2 && openpak_oqb_on_emummc() >= 0 && !existe(marcaLado())) e.porMover = true;
        e.emummc = openpak_oqb_on_emummc();
        char ver[0x40] = "";
        e.firmwareOk = openpak_firmware_supported(ver, sizeof(ver));
        // Los zips de OpenPak son Atmosphère 1.12.3: uno anterior es de un pack viejo.
        if (const uint32_t ams = versionEnUso()) {
            e.amsEnUso = std::to_string(ams >> 16) + "." + std::to_string((ams >> 8) & 0xFF) + "." + std::to_string(ams & 0xFF);
            e.packViejo = !e.atmosphereEnUso && ams < 0x010C03;
        }
        SetSysFirmwareVersion fw;
        if (R_SUCCEEDED(setsysGetFirmwareVersion(&fw))) e.firmware = fw.display_version;
        return e;
    }

    int firmwareFuera(const Estado& e)
    {
        // El más nuevo de la lista de source/openpak/installtrust.c.
        constexpr int MAS_NUEVO[3] = {23, 6, 0};
        if (e.firmwareOk || e.firmware.empty()) return 0;
        int v[3] = {0, 0, 0};
        if (std::sscanf(e.firmware.c_str(), "%d.%d.%d", &v[0], &v[1], &v[2]) < 1) return 0;
        for (int i = 0; i < 3; i++)
            if (v[i] != MAS_NUEVO[i]) return v[i] > MAS_NUEVO[i] ? 1 : -1;
        return 0;
    }

    std::vector<std::string> parchesPendientes(const Estado& e)
    {
        std::vector<std::string> v;
        // Con otro paso pendiente (Reaplicar por NAND, firmware), ese aviso ya lo dice.
        if (!e.activo || e.porMover || !e.firmwareOk) return v;
        if (!parchesMirados) {
            char sets[768] = "";
            openpak_patches_pending(sets, sizeof(sets));
            parchesFaltan = sets;
            parchesMirados = true;
        }
        std::istringstream in(parchesFaltan);
        for (std::string s; std::getline(in, s, ',');) v.push_back(s);
        return v;
    }

    std::vector<JuegoConParche> juegosConParche(const std::vector<std::string>& parches)
    {
        static const std::vector<std::pair<std::string, JuegoConParche>> TODOS = {
            {"openpak_d2r_trust", {"Diablo II: Resurrected", {0x0100726014352000ULL}}},
            {"openpak_among_us_dtls", {"Among Us", {0x0100B0C013912000ULL}}},
            {"openpak_ctr_key", {"Crash Team Racing", {0x0100F9F00C696000ULL, 0x010040700E22E000ULL}}},
            {"openpak_duck_game_nex_heap", {"Duck Game", {0x0100750001C70000ULL}}},
            {"openpak_pvz_ca", {"Plants vs. Zombies", {0x0100C56010FD8000ULL}}},
            {"openpak_mcd_key", {"Minecraft Dungeons", {0x01006C100EC08000ULL}}},
            {"openpak_s3_private_xp", {"Splatoon 3", {0x0100C2500FC20000ULL}}},
            {"openpak_grounded_friends", {"Grounded", {0x01006F301AE9C000ULL}}},
        };
        std::vector<JuegoConParche> v;
        for (const auto& [set, juego] : TODOS)
            if (std::find(parches.begin(), parches.end(), set) != parches.end()) v.push_back(juego);
        return v;
    }

    std::vector<Aviso> avisos(const Estado& e)
    {
        std::vector<Aviso> v;
        if (e.activo && !e.firmwareOk)
            v.push_back({"aviso_fw", e.firmware});
        else if (e.activo && !e.atmosphereEnUso && !e.aioPendiente)  // con .aio pendiente, la tarjeta ya pide reiniciar
            v.push_back({"aviso_ams", ""});
        if (e.activo && !openpak_fetchd_active()) {
            // Las reglas de red cambiaron desde que se activó (su app avisa igual).
            char instalado[65] = "", pendiente[65] = "";
            const std::string ip = servidor();
            if (openpak_installed_digest(instalado)) {
                openpak_pending_digest(ip.c_str(), pendiente);
                if (pendiente[0] && std::strcmp(instalado, pendiente) != 0) v.push_back({"aviso_reglas", ""});
            }
        }
        // Parches nuevos (o borrados por un pack): se copian con Reaplicar.
        if (const auto faltan = parchesPendientes(e); !faltan.empty()) {
            std::string nombres;
            const auto juegos = juegosConParche(faltan);
            for (size_t i = 0; i < juegos.size() && i < 3; ++i) nombres += (i ? ", " : "") + juegos[i].nombre;
            // Si falta algo más que lo de esos juegos, el aviso es general.
            v.push_back({juegos.size() == faltan.size() && juegos.size() <= 3 ? "aviso_parches_juego" : "aviso_parches", nombres});
        }
        /* Sin el aviso del Loader de su app: mira solo si un kip reemplaza al
           Loader, y nuestro hoc.kip ya trae su parche para abrir los títulos de
           su tienda (su Switch Patcher abrió en una Nexus OC). */
        return v;
    }

    std::string usuarioVinculado()
    {
        Service acc{};
        if (R_FAILED(smGetService(&acc, "acc:su"))) return "";
        std::string nombre;
        AccountUid uids[ACC_USER_LIST_SIZE] = {};
        // IAccountServiceForAdministrator 2: ListAllUsers
        if (R_SUCCEEDED(serviceDispatch(&acc, 2, .buffer_attrs = {SfBufferAttr_HipcPointer | SfBufferAttr_Out}, .buffers = {{uids, sizeof(uids)}}))) {
            for (const auto& u : uids) {
                if (!u.uid[0] && !u.uid[1]) continue;
                // 102: GetBaasAccountManagerForSystemService; su 0: CheckAvailability.
                Service m{};
                if (R_FAILED(serviceDispatchIn(&acc, 102, u, .out_num_objects = 1, .out_objects = &m))) continue;
                const bool disponible = R_SUCCEEDED(serviceDispatch(&m, 0));
                serviceClose(&m);
                if (!disponible) continue;
                // 5: GetProfile; IProfile 1: GetBase (el apodo).
                AccountProfileBase base{};
                Service p{};
                if (R_SUCCEEDED(serviceDispatchIn(&acc, 5, u, .out_num_objects = 1, .out_objects = &p))) {
                    serviceDispatchOut(&p, 1, base);
                    serviceClose(&p);
                }
                nombre = base.nickname[0] ? std::string(base.nickname, strnlen(base.nickname, sizeof(base.nickname))) : "?";
                break;
            }
        }
        serviceClose(&acc);
        return nombre;
    }

    diagnostics diagnosticar(const Estado& e)
    {
        diagnostics d{};
        d.enabled = e.activo;
        const std::string ip = servidor();
        d.hosts_ok = e.activo && openpak_hosts_match(ip.c_str());
        d.reboot = cambiado;
        diag_run(&d);
        return d;
    }

    std::string urlAtmosphere(const nlohmann::ordered_json& nxlinks, const std::string& variante)
    {
        const auto op = nxlinks.find("openpak");
        if (op != nxlinks.end() && op->is_object() && op->contains("atmosphere") && (*op)["atmosphere"].is_object()) {
            const auto& a = (*op)["atmosphere"];
            return a.contains(variante) && a[variante].is_string() ? a[variante].get<std::string>() : "";
        }
        return URLS.contains(variante) ? URLS[variante].get<std::string>() : "";
    }

    // La lee la pantalla mientras el trabajo corre en otro hilo.
    static std::atomic<int> fase{0};
    int faseAtmosphere() { return fase; }
    void empezarAtmosphere() { fase = 0; }

    // `fin`: con false sigue otra parte, y la barra todavía no puede llegar al final.
    static void ponerAtmosphere(const std::string& url, bool fin)
    {
        fase = 0;
        error.clear();
        notas.clear();
        // Respaldo de lo que el zip pisa, solo la primera vez: un respaldo de
        // un Atmosphère con OpenPak no serviría para volver atrás.
        if (!existe(RESPALDO_REG)) {
            fs::removeDir(RESPALDO);
            nlohmann::ordered_json reg = nlohmann::ordered_json::object();
            for (const char* p : PISADOS) {
                const bool hay = existe(p);
                reg[p] = hay;
                if (hay) {
                    const std::string copia = std::string(RESPALDO) + (p + 1);
                    fs::createTree(copia.substr(0, copia.find_last_of('/') + 1));
                    if (!acople::respaldar(p, copia)) {
                        error = "No se pudo respaldar " + std::string(p);
                        terminar();
                        return;
                    }
                }
            }
            fs::writeJsonToFile(reg, RESPALDO_REG);
        }
        long status = 0;
        fase = 1;
        // Sin enlace: el zip ya está en CUSTOM_FILENAME (copiado de la SD para probar).
        if (!url.empty()) util::downloadArchive(url, contentType::custom, status);
        fase = 2;
        if (!util::isArchive(CUSTOM_FILENAME) || !extract::zipIntegro(CUSTOM_FILENAME, true)) {
            error = "La descarga no llegó completa (código " + std::to_string(status) + ")";
            std::filesystem::remove(CUSTOM_FILENAME);
            terminar();
            return;
        }
        // La barra, a cero antes de cambiar de fase: si no, se vería el 100 % de la descarga.
        ProgressEvent::instance().setStep(0);
        fase = 3;
        const bool conAjustes = existe(HOC_KIP) && acople::respaldar(HOC_KIP, HOC_AJUSTES);
        extract::extract(CUSTOM_FILENAME, ROOT_PATH, false);
        if (conAjustes) NexusTab::pasarAjustesHoc(HOC_AJUSTES, HOC_KIP);
        std::filesystem::remove(HOC_AJUSTES);
        std::filesystem::remove(CUSTOM_FILENAME);
        estadoPack::anotarInstalado();
        if (fin) terminar();
    }

    void instalarAtmosphere(const std::string& url) { ponerAtmosphere(url, true); }

    void actualizar(const std::string& url)
    {
        porLado();
        const bool red = openpak_enabled();
        ponerAtmosphere(url, !red);
        if (!red || !error.empty()) return;
        ProgressEvent::instance().setStep(0);
        fase = 4;
        activar();
    }

    Reponer planReponer(const nlohmann::ordered_json& nxlinks, const std::string& atmosphereNuevo)
    {
        Reponer plan;
        const Estado e = leer(nxlinks);
        plan.tenia = e.atmosphereSd || e.activo || e.activoOtra;
        if (!plan.tenia) return plan;
        plan.red = e.activo;
        plan.redOtra = e.activoOtra;
        for (const char* v : {"normal", "oc", "nexus", "nexus-oc"})
            if (const std::string u = urlAtmosphere(nxlinks, v); !u.empty()) plan.urls.emplace_back(v, u);
        std::string ams = AMS_OPENPAK;
        if (const auto op = nxlinks.find("openpak"); op != nxlinks.end() && op->is_object() && op->contains("ams") && (*op)["ams"].is_string())
            ams = (*op)["ams"].get<std::string>();
        if (!e.firmwareOk) plan.motivo = brls::i18n::getStr("menus/acople/no_fw", e.firmware);
        else if (atmosphereNuevo != ams) plan.motivo = brls::i18n::getStr("menus/acople/no_ams", atmosphereNuevo.empty() ? std::string("?") : atmosphereNuevo, ams);
        plan.puede = plan.motivo.empty();
        return plan;
    }

    void olvidarRespaldo()
    {
        fs::removeDir(RESPALDO);
        std::error_code ec;
        std::filesystem::remove(RESPALDO_REG, ec);
    }

    void apartarRespaldo(const std::string& carpeta)
    {
        if (!existe(RESPALDO_REG)) return;
        std::error_code ec;
        fs::createTree(carpeta);
        fs::removeDir(carpeta + "respaldo");
        std::filesystem::remove(carpeta + "respaldo.json", ec);
        std::string de = RESPALDO;
        de.pop_back();
        std::filesystem::rename(de, carpeta + "respaldo", ec);
        if (!ec) std::filesystem::rename(RESPALDO_REG, carpeta + "respaldo.json", ec);
        // A medias no sirve: sin respaldo, OpenPak ofrece reinstalar el pack.
        if (ec) {
            fs::removeDir(carpeta + "respaldo");
            olvidarRespaldo();
        }
    }

    void recuperarRespaldo(const std::string& carpeta)
    {
        olvidarRespaldo();
        if (!existe(carpeta + "respaldo.json") || !existe(carpeta + "respaldo")) return;
        std::error_code ec;
        fs::createTree("/config/aio-switch-updater/openpak/");
        std::string a = RESPALDO;
        a.pop_back();
        std::filesystem::rename(carpeta + "respaldo", a, ec);
        if (!ec) std::filesystem::rename(carpeta + "respaldo.json", RESPALDO_REG, ec);
        if (ec) olvidarRespaldo();
    }

    std::string reponer(const Reponer& plan)
    {
        /* La variante se mira ahora, con el pack y Nexus ya puestos: si Nexus no se
           pudo o no se quiso volver a poner, va la del pack. */
        const bool oc = NexusTab::conOverclock();
        const std::string variante = NexusTab::instalado() ? (oc ? "nexus-oc" : "nexus") : (oc ? "oc" : "normal");
        std::string url;
        for (const auto& [v, u] : plan.urls)
            if (v == variante) url = u;
        if (url.empty()) return brls::i18n::getStr("menus/openpak/no_url");
        olvidarRespaldo();  // el de antes era de otro Atmosphère
        ProgressEvent::instance().setStep(0);
        instalarAtmosphere(url);
        const std::string otro = acople::tomarError();
        std::string e = error.empty() ? otro : error;
        error.clear();
        if (e.empty()) return e;
        /* Desde la fase 3 ya se copiaron archivos: vuelve lo que se acababa de instalar,
           para no arrancar con la mitad de cada uno. */
        const nlohmann::ordered_json reg = fs::parseJsonFile(RESPALDO_REG);
        if (fase >= 3 && reg.is_object())
            for (const char* p : PISADOS) {
                const std::string copia = std::string(RESPALDO) + (p + 1);
                if (existe(copia)) {
                    if (!acople::deshacer(copia, p)) e += " (" + std::string(p) + ")";
                }
                else if (!reg.value(p, true)) std::filesystem::remove(p);
            }
        olvidarRespaldo();
        estadoPack::anotarInstalado();
        return e;
    }

    std::string reponerRed(const Reponer& plan)
    {
        // Con Nexus no se borra nada: si sigue activo, no hay nada que hacer.
        if (!plan.red || (openpak_enabled() && (nivelLado() < 2 || existe(marcaLado())))) return "";
        activar();
        const std::string e = error;
        error.clear();
        return e;
    }

    bool apagadoEnLaOtra(const Reponer& plan)
    {
        return plan.redOtra && !existe(std::string("/atmosphere/config/openpak/") + (oqb_lado_emummc ? "activo_sysmmc" : "activo_emummc"));
    }

    void quitarAtmosphere()
    {
        error.clear();
        notas.clear();
        const nlohmann::ordered_json reg = fs::parseJsonFile(RESPALDO_REG);
        if (!reg.is_object()) {
            error = "No hay respaldo: reinstala el pack desde Packs y firmwares";
            terminar();
            return;
        }
        for (const char* p : PISADOS) {
            const std::string copia = std::string(RESPALDO) + (p + 1);
            if (std::string(p) == HOC_KIP && existe(copia) && existe(p)) NexusTab::pasarAjustesHoc(p, copia);
            if (existe(copia)) {
                std::filesystem::remove(std::string(p) + ".aio");  // si esperaba el reinicio, taparía la copia
                // En la Switch, rename/copia encima de un archivo existente falla.
                std::filesystem::remove(p);
                if (!fs::copyFile(copia, p)) {
                    error = "No se pudo restaurar " + std::string(p);
                    terminar();
                    return;
                }
            }
            else if (!reg.value(p, true))
                std::filesystem::remove(p);
        }
        fs::removeDir(RESPALDO);
        std::filesystem::remove(RESPALDO_REG);
        estadoPack::anotarInstalado();
        terminar();
    }

    void activar()
    {
        error.clear();
        notas.clear();
        actividad::limpiar();
        ProgressEvent::instance().setTotalSteps(9);
        char err[192] = "", nota[192] = "";
        avance(0, "op_revisando");
        const int nand = openpak_oqb_on_emummc();
        if (nand < 0) {
            error = "No se pudo saber si arrancaste en emuMMC o sysMMC";
            terminar();
            return;
        }
        // En sysMMC hace falta nuestro Atmosphère por NAND: el de antes lo dejaba solo en emuMMC.
        /* Un sysmmc.txt.bak que es el archivo «en línea» de antes: al desactivar
           OpenPak se restauraría y la sysMMC quedaría sin bloqueo. Se aparta. */
        if (nand == 0 && leerTodo(std::string(SYSMMC_HOSTS) + ".bak").rfind(MARCA_EN_LINEA, 0) == 0) {
            std::error_code ec;
            std::filesystem::remove(std::string(SYSMMC_HOSTS) + ".bak-enlinea", ec);
            std::filesystem::rename(std::string(SYSMMC_HOSTS) + ".bak", std::string(SYSMMC_HOSTS) + ".bak-enlinea", ec);
        }
        if (nand == 0 && nivelLado() < 2) {
            error = "Para usar OpenPak en sysMMC, instala primero el Atmosphère con OpenPak más reciente (paso 1)";
            terminar();
            return;
        }
        char ver[0x40] = "";
        if (!openpak_firmware_supported(ver, sizeof(ver))) {
            error = "Firmware no compatible con OpenPak";
            terminar();
            return;
        }
        porLado();
        detalle("op_nand_fw", nombreNand(), ver);
        // Con nuestro Atmosphère nuevo, lo de antes (para las dos NAND) se quita y se pone solo en emuMMC.
        if (oqb_por_lado && instaladoParaAmbas()) {
            avance(1, "op_moviendo", nombreNand());
            quitarParaAmbas();
        }
        if (oqb_por_lado) borrarCarpetasVacias();
        // Las reglas de red vigentes de openpak.org (si no hay internet, las guardadas).
        avance(2, "op_reglas");
        openpak_network_refresh(nota, sizeof(nota));
        if (nota[0]) notas.push_back(nota);
        const std::string ip = servidor();
        detalle("op_servidor", ip);

        avance(3, "op_certificado");
        if (!openpak_oqb_install(err, sizeof(err))) {
            error = err;
            terminar();
            return;
        }
        avance(4, "op_confianza");
        const int bundles = openpak_ca_install(err, sizeof(err));
        if (bundles > 0) detalle("op_confianza_ok", std::to_string(bundles));
        avance(5, "op_parches");
        const int parches = openpak_patches_install();
        if (parches > 0) detalle("op_parches_ok", std::to_string(parches));
        avance(6, "op_noticias");
        {
            char e2[128] = "";
            openpak_news_reset_once(e2, sizeof(e2));
        }
        openpak_news_subscribe();
        {
            char e2[128] = "";
            openpak_nssettings_ensure(e2, sizeof(e2));
        }
        if (bundles <= 0 || parches <= 0) {
            error = "No se pudo terminar la instalación de certificados y parches";
            terminar();
            return;
        }
        avance(7, "op_redirigiendo", oqb_lado_emummc ? "emummc.txt" : "sysmmc.txt");
        if (!openpak_enable(ip.c_str(), err, sizeof(err))) {
            error = err;
            terminar();
            return;
        }
        cambiado = true;
        // Una versión anterior apartaba sysmmc.txt (y la sysNAND tomaba las reglas de OpenPak).
        if (oqb_lado_emummc && !existe(SYSMMC_HOSTS) && existe(std::string(SYSMMC_HOSTS) + ".bak")) {
            std::error_code ec;
            std::filesystem::rename(std::string(SYSMMC_HOSTS) + ".bak", SYSMMC_HOSTS, ec);
        }
        // La marca de esta NAND: sin ella, nuestro Atmosphère no usa su certificado ni sus redirecciones.
        if (oqb_por_lado) {
            fs::createTree("/atmosphere/config/openpak/");
            std::ofstream(marcaLado()).flush();
        }
        /* fetchd solo refresca las reglas de emummc.txt y default.txt: en sysMMC
           no serviría (las reglas van en sysmmc.txt) y ocuparía memoria. */
        nota[0] = '\0';
        if (oqb_lado_emummc) {
            avance(8, "op_fetchd");
            if (!openpak_fetchd_install(nota, sizeof(nota)) && nota[0]) notas.push_back(nota);
        }
        // La estrella del HOME. Sin esto OpenPak funciona igual: se avisa y se sigue.
        if (!openpak_oqb_rewards_install()) notas.push_back(brls::i18n::getStr("menus/openpak/nota_rewards"));
        avance(9, "op_listo", nombreNand());
        terminar();
    }

    void desactivar()
    {
        error.clear();
        notas.clear();
        actividad::limpiar();
        ProgressEvent::instance().setTotalSteps(6);
        char err[192] = "", nota[192] = "";
        avance(0, "op_revisando");
        porLado();
        if (oqb_por_lado && instaladoParaAmbas()) quitarParaAmbas();
        if (oqb_por_lado) borrarCarpetasVacias();
        avance(1, "op_q_certificado");
        if (!openpak_oqb_remove(err, sizeof(err))) {
            error = err;
            terminar();
            return;
        }
        avance(2, "op_q_confianza");
        openpak_ca_remove(err, sizeof(err));
        avance(3, "op_q_parches");
        openpak_patches_remove();
        if (!openpak_oqb_rewards_remove()) notas.push_back(brls::i18n::getStr("menus/openpak/nota_rewards_q"));
        openpak_news_unsubscribe();
        err[0] = '\0';
        avance(4, "op_q_reglas", oqb_lado_emummc ? "emummc.txt" : "sysmmc.txt");
        if (!openpak_disable(err, sizeof(err))) {
            error = err;
            terminar();
            return;
        }
        cambiado = true;
        {
            std::error_code ec;
            std::filesystem::remove(marcaLado(), ec);
        }
        // Los íconos del HOME, como estaban. Son de las dos NAND: se quitan al apagar la última.
        if (!existe("/atmosphere/config/openpak/activo_emummc") && !existe("/atmosphere/config/openpak/activo_sysmmc")) {
            openpak_oqb_marca_quitar();
        }
        // fetchd es de emuMMC (en sysMMC no se instala).
        if (oqb_lado_emummc) {
            avance(5, "op_q_fetchd");
            if (!openpak_fetchd_remove(nota, sizeof(nota)) && nota[0]) notas.push_back(nota);
        }
        avance(6, "op_q_listo", nombreNand());
        terminar();
    }
}  // namespace openpakOqb
