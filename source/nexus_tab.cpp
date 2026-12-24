#include "nexus_tab.hpp"

#include "acople.hpp"
#include "openpak_oqb.hpp"

#include <switch.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <set>
#include <regex>
#include <sstream>
#include <thread>
#include <vector>

#include "confirm_page.hpp"
#include "constants.hpp"
#include "current_cfw.hpp"
#include "download.hpp"
#include "extract.hpp"
#include "dialogue_page.hpp"
#include "ventana_aviso.hpp"
#include "forwarder.hpp"
#include "fs.hpp"
#include "nexus_eject.hpp"
#include "oqb_theme.hpp"
#include "pack_list_item.hpp"
#include "pack_version.hpp"
#include "paginas_comunes.hpp"
#include "pagina_oqb.hpp"
#include "soporte.hpp"
#include "progress_event.hpp"
#include "utils.hpp"
#include "worker_page.hpp"

namespace i18n = brls::i18n;
using namespace i18n::literals;

namespace {

    constexpr const char INI[] = "/atmosphere/config/system_settings.ini";
    // Nombre y tamaño de los juegos del USB, vistos la ultima vez que estuvo conectado.
    constexpr const char VISTOS_USB[] = "/config/aio-switch-updater/nexus_usb_vistos.json";
    constexpr const char REGISTRO[] = "/config/aio-switch-updater/nexus_bacan.json";
    constexpr const char RESPALDO[] = "/config/aio-switch-updater/nexus_respaldo/";
    constexpr const char ESTADO_USB[] = "/atmosphere/logs/usb_storage_status.txt";
    constexpr const char ESTADO_EXPULSAR[] = "/atmosphere/logs/usb_eject_status.txt";
    constexpr const char COMANDO_EXPULSAR[] = "/atmosphere/logs/usb_eject_command.bin";
    constexpr const char TRAZA_USB[] = "/atmosphere/logs/usb_loader_trace.txt";
    constexpr const char LOG_APP[] = "/config/nexusmanager/log.txt";
    // Registro por pasos de Nexus (mover, borrar, reparar): ahí queda el código
    // exacto de cada falla, por ejemplo «move-open-destination rc=…».
    constexpr const char LOG_NEXUS[] = "/switch/nexusmanager/nexus.log";
    // Por qué Atmosphère rechazó la última expulsión y quién tenía el USB.
    constexpr const char MOTIVO_EXPULSAR[] = "/atmosphere/logs/usb_eject_busy.txt";
    constexpr const char TITLE_MAP[] = "/atmosphere/usb_content/title_map.bin";
    constexpr const char USB_BADGES[] = "/atmosphere/usb_badges";
    constexpr const char NRO[] = "/switch/nexusmanager/NexusManager.nro";
    constexpr const char OVL[] = "/switch/.overlays/nexus-bacan.ovl";
    constexpr const char ULTRAHAND[] = "/switch/.overlays/ovlmenu.ovl";
    constexpr const char FUSEE[] = "/bootloader/payloads/fusee.bin";
    constexpr const char SOPORTE[] = "/oqb/soporte/";

    // Lo que el pack de Nexus pisa y se respalda antes (y se restaura al volver).
    /* Las dos piezas propias del pack de overclock (sus entradas de Hekate las
       cargan con kip1= y secmon=). Nexus las cambia por las suyas con HOC + USB
       y se respaldan como lo demas. */
    constexpr const char HOC_KIP[] = "/atmosphere/kips/hoc.kip";
    constexpr const char EXOSPHERE[] = "/atmosphere/exosphere.bin";
    // En el zip, las versiones para el pack de overclock vienen aparte y solo se ponen si hace falta.
    constexpr const char ZIP_OC[] = "/nexus-oc/";
    // El respaldo de OpenPak de antes de Nexus (es del pack): vuelve al quitar Nexus.
    constexpr const char RESPALDO_OPENPAK[] = "/config/aio-switch-updater/nexus_respaldo/openpak/";
    // Lo escribe Nexus Bacán tras cada escaneo del USB (usb_resumen.cpp).
    constexpr const char RESUMEN_USB[] = "/config/nexusmanager/usb-juegos.json";
    constexpr const char* PISADOS[] = {"/atmosphere/package3", "/atmosphere/stratosphere.romfs", FUSEE, HOC_KIP, EXOSPHERE};
    /* sys-icon y Nexus piden el mismo servicio (ns:am2): con los dos, la consola
       se queda en el logo. Nexus ya pone los íconos propios solo, así que al
       instalarlo el módulo se guarda en el respaldo y al volver al pack normal
       se repone. Los íconos (/atmosphere/contents/<juego>/icon*.jpg) no se tocan. */
    constexpr const char SYS_ICON[] = "/atmosphere/contents/00FF69636F6EFF00";
    constexpr const char SYS_ICON_RESPALDO[] = "/config/aio-switch-updater/nexus_respaldo/sys-icon";
    /* Nexus 1.4.0+: el USB vive en un loader aparte (como en Nexus HS3R1/RF2),
       así el pack de overclock usa el hoc.kip de HOC sin cambios. Hekate lo
       carga solo con una línea kip1= en cada entrada; sin ella la consola
       arranca igual, pero los juegos del USB no abren. */
    constexpr const char KIP_NEXUS[] = "/atmosphere/kips/nexus-loader.kip";
    constexpr const char LINEA_KIP_NEXUS[] = "kip1=atmosphere/kips/nexus-loader.kip";

    bool existe(const std::string& ruta)
    {
        std::error_code ec;
        return std::filesystem::exists(ruta, ec);
    }

    /* El overlay de Horizon-OC guarda los ajustes del overclock dentro del
       hoc.kip, en su tabla «CUST». Al cambiar un hoc.kip por otro se pasan los
       ajustes del que habia, para no perder la configuracion del usuario. Solo
       si las dos tablas son de la misma version (revision y version del kip);
       si no, el nuevo queda con los valores de fabrica. */
    constexpr size_t TABLA_HOC = 0x68C8;  // sizeof(ams::ldr::hoc::CustomizeTable) en HOC 2.6.0 (rev 7)

    bool pasarAjustesHoc(const std::string& desde, const std::string& hacia)
    {
        auto leer = [](const std::string& ruta, std::string& out) {
            std::ifstream f(ruta, std::ios::binary);
            out.assign((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
            return f.good() || f.eof();
        };
        std::string a, b;
        if (!leer(desde, a) || !leer(hacia, b)) return false;
        const size_t ia = a.find("CUST"), ib = b.find("CUST");
        if (ia == std::string::npos || ib == std::string::npos) return false;
        if (ia + TABLA_HOC > a.size() || ib + TABLA_HOC > b.size()) return false;
        if (a.compare(ia, 12, b, ib, 12) != 0) return false;  // CUST + revision + version del kip
        if (a.compare(ia, TABLA_HOC, b, ib, TABLA_HOC) == 0) return true;   // ya iguales
        b.replace(ib, TABLA_HOC, a, ia, TABLA_HOC);
        const std::string tmp = hacia + ".tmp";
        {
            std::ofstream o(tmp, std::ios::binary | std::ios::trunc);
            if (!o.write(b.data(), b.size())) return false;
        }
        std::error_code ec;
        std::filesystem::remove(hacia, ec);  // en la Switch, rename no pisa uno existente
        std::filesystem::rename(tmp, hacia, ec);
        return !ec;
    }

    std::string texto(const nlohmann::ordered_json& j, const char* clave)
    {
        const auto v = j.find(clave);
        return v != j.end() && v->is_string() ? v->get<std::string>() : "";
    }

    std::string leerTodo(const std::string& ruta, size_t ultimos = 0)
    {
        std::ifstream f(ruta, std::ios::binary);
        if (!f) return "";
        std::stringstream s;
        s << f.rdbuf();
        std::string t = s.str();
        if (ultimos && t.size() > ultimos) t = "[...]\n" + t.substr(t.size() - ultimos);
        return t;
    }

    std::string recortar(std::string s)
    {
        while (!s.empty() && std::isspace((unsigned char)s.back())) s.pop_back();
        size_t i = 0;
        while (i < s.size() && std::isspace((unsigned char)s[i])) ++i;
        return s.substr(i);
    }

    // --- system_settings.ini --------------------------------------------------
    /* Nexus lee las dos lineas del USB SOLO de la seccion [atmosphere]: en otra
       seccion las ignora, no arranca su servicio y los juegos quedan en negro. */
    bool esLineaUsb(const std::string& linea)
    {
        const std::string t = recortar(linea);
        return t.rfind("enable_usb_content", 0) == 0;
    }

    bool iniTieneUsb()
    {
        std::ifstream f(INI);
        std::string linea, seccion;
        bool contenido = false, ruta = false;
        while (std::getline(f, linea)) {
            const std::string t = recortar(linea);
            if (!t.empty() && t[0] == '[') {
                seccion = t;
                continue;
            }
            if (seccion != "[atmosphere]" || !esLineaUsb(t)) continue;
            const auto igual = t.find('=');
            if (igual == std::string::npos) continue;
            const std::string clave = recortar(t.substr(0, igual)), valor = recortar(t.substr(igual + 1));
            const bool on = valor == "u8!0x1";
            if (clave == "enable_usb_content") contenido = on;
            else if (clave == "enable_usb_content_route") ruta = on;
        }
        return contenido && ruta;
    }

    bool ponerUsbEnIni(bool encender)
    {
        std::vector<std::string> lineas;
        {
            std::ifstream f(INI);
            std::string linea;
            while (std::getline(f, linea)) {
                if (!linea.empty() && linea.back() == '\r') linea.pop_back();
                if (!esLineaUsb(linea)) lineas.push_back(linea);
            }
        }
        if (encender) {
            const std::vector<std::string> usb = {"enable_usb_content = u8!0x1", "enable_usb_content_route = u8!0x1"};
            auto it = std::find_if(lineas.begin(), lineas.end(), [](const std::string& l) { return recortar(l) == "[atmosphere]"; });
            if (it == lineas.end()) {
                if (!lineas.empty() && !recortar(lineas.back()).empty()) lineas.push_back("");
                lineas.push_back("[atmosphere]");
                lineas.insert(lineas.end(), usb.begin(), usb.end());
            }
            else
                lineas.insert(it + 1, usb.begin(), usb.end());
        }
        fs::createTree("/atmosphere/config/");
        const std::string tmp = std::string(INI) + ".tmp";
        {
            std::ofstream f(tmp, std::ios::trunc);
            if (!f) return false;
            for (const auto& l : lineas) f << l << "\n";
            if (!f) return false;
        }
        std::error_code ec;
        std::filesystem::remove(INI, ec);
        std::filesystem::rename(tmp, INI, ec);
        return !ec;
    }

    // --- hekate_ipl.ini: el loader de Nexus ------------------------------------
    /* Agrega (o quita) la línea del loader de Nexus debajo de fss0= en cada
       entrada de arranque con CFW. No toca nada más: las entradas propias del
       usuario, el overclock (kip1 de hoc.kip, secmon) y [config] quedan igual.
       Las entradas STOCK no cargan kips, así que se dejan. Si una entrada ya
       carga toda la carpeta (kip1=atmosphere/kips/*), no hace falta. */
    bool ponerLoaderEnHekate(bool poner)
    {
        std::ifstream f(HEKATE_IPL_PATH, std::ios::binary);
        if (!f) return !poner;  // sin hekate_ipl.ini no hay nada que tocar
        std::stringstream ss;
        ss << f.rdbuf();
        f.close();
        const std::string todo = ss.str();
        const std::string nl = todo.find("\r\n") != std::string::npos ? "\r\n" : "\n";

        // Separar en entradas: [nombre] ... hasta la siguiente.
        std::vector<std::string> lineas;
        {
            std::istringstream in(todo);
            std::string l;
            while (std::getline(in, l)) {
                if (!l.empty() && l.back() == '\r') l.pop_back();
                lineas.push_back(l);
            }
        }
        auto esLinea = [](const std::string& l) { return recortar(l) == LINEA_KIP_NEXUS; };
        std::vector<std::string> out;
        bool cambio = false;
        for (size_t i = 0; i < lineas.size(); ++i) {
            const std::string t = recortar(lineas[i]);
            if (esLinea(lineas[i])) {
                if (!poner) { cambio = true; continue; }
                out.push_back(lineas[i]);
                continue;
            }
            out.push_back(lineas[i]);
            if (!poner || t.rfind("fss0=", 0) != 0) continue;
            // Mirar el resto de esta entrada.
            bool stock = false, yaEsta = false, todaLaCarpeta = false;
            for (size_t j = i + 1; j < lineas.size(); ++j) {
                const std::string u = recortar(lineas[j]);
                if (!u.empty() && u[0] == '[') break;
                if (u == "stock=1") stock = true;
                if (esLinea(lineas[j])) yaEsta = true;
                if (u == "kip1=atmosphere/kips/*") todaLaCarpeta = true;
            }
            // También hacia atrás hasta el encabezado (por si fss0 no es la primera línea).
            for (size_t j = i; j-- > 0;) {
                const std::string u = recortar(lineas[j]);
                if (!u.empty() && u[0] == '[') break;
                if (u == "stock=1") stock = true;
                if (esLinea(lineas[j])) yaEsta = true;
                if (u == "kip1=atmosphere/kips/*") todaLaCarpeta = true;
            }
            if (!stock && !yaEsta && !todaLaCarpeta) {
                out.push_back(LINEA_KIP_NEXUS);
                cambio = true;
            }
        }
        if (!cambio) return true;
        const std::string tmp = std::string(HEKATE_IPL_PATH) + ".tmp";
        {
            std::ofstream o(tmp, std::ios::binary | std::ios::trunc);
            if (!o) return false;
            for (size_t i = 0; i < out.size(); ++i) o << out[i] << ((i + 1 < out.size() || !todo.empty()) ? nl : "");
            if (!o) return false;
        }
        std::error_code ec;
        std::filesystem::remove(HEKATE_IPL_PATH, ec);
        std::filesystem::rename(tmp, HEKATE_IPL_PATH, ec);
        return !ec;
    }

    // --- Estado del USB --------------------------------------------------------
    /* Nexus escribe el estado en la SD cada pocos segundos. Se lee de ahi y no
       del servicio: preguntarle con el USB a medio montar podia quedarse esperando. */
    struct Estado {
        bool archivo = false, activado = false, montado = false, listo = false;
        std::string formato;
        u64 libre = 0, total = 0;
        bool conectado() const { return montado && listo; }
    };

    Estado leerEstado()
    {
        Estado e;
        std::ifstream f(ESTADO_USB);
        if (!f) return e;
        e.archivo = true;
        std::string linea;
        while (std::getline(f, linea)) {
            const auto igual = linea.find('=');
            if (igual == std::string::npos) continue;
            const std::string k = recortar(linea.substr(0, igual)), v = recortar(linea.substr(igual + 1));
            const unsigned long long n = std::strtoull(v.c_str(), nullptr, 0);
            if (k == "enabled") e.activado = n != 0;
            else if (k == "mounted") e.montado = n != 0;
            else if (k == "ready") e.listo = n != 0;
            else if (k == "filesystem") e.formato = v;
            else if (k == "free_space") e.libre = n;
            else if (k == "total_space") e.total = n;
        }
        return e;
    }

    std::string gb(u64 bytes)
    {
        char b[32];
        std::snprintf(b, sizeof(b), "%.1f", double(bytes) / (1024.0 * 1024 * 1024));
        std::string s = b;
        std::replace(s.begin(), s.end(), '.', ',');
        return s;
    }

    /* Los juegos movidos al USB, de la tabla de rutas de Nexus (title_map.bin:
       cabecera de 16 bytes "USBT", version 1 y cantidad; luego 16 bytes por
       titulo). Juego, actualizacion y DLC cuentan como un solo juego. */
    std::vector<u64> juegosEnUsb()
    {
        std::set<u64> juegos;
        const std::string b = leerTodo(TITLE_MAP);
        auto u32At = [&b](size_t p) { u32 v; std::memcpy(&v, b.data() + p, 4); return v; };
        auto u64At = [&b](size_t p) { u64 v; std::memcpy(&v, b.data() + p, 8); return v; };
        if (b.size() >= 16 && u32At(0) == 0x54425355 && u32At(4) == 1) {
            const u32 n = u32At(8);
            if (b.size() == 16 + size_t(n) * 16)
                for (u32 i = 0; i < n; ++i) {
                    const u64 id = u64At(16 + size_t(i) * 16);
                    if (id) juegos.insert(id & ~0x1FFFULL);
                }
        }
        /* Los que el USB trae de otra consola no estan en la tabla de esta: Nexus
           los registra al conectarlo y les pone la marca del HOME. Esas marcas
           (/atmosphere/usb_badges/<id>-0.ubg) dicen que juegos ve en el USB. */
        std::error_code ec;
        for (const auto& e : std::filesystem::directory_iterator(USB_BADGES, ec)) {
            const std::string n = e.path().filename().string();
            if (n.size() != 22 || n.compare(16, 6, "-0.ubg") != 0) continue;
            const std::string hex = n.substr(0, 16);
            char* fin = nullptr;
            const u64 id = std::strtoull(hex.c_str(), &fin, 16);
            // Solo juegos (01...): los accesos directos (05...) tambien pueden llevar la marca.
            if (fin && *fin == 0 && (id >> 56) == 0x01) juegos.insert(id & ~0x1FFFULL);
        }
        return {juegos.begin(), juegos.end()};
    }

    std::string nombreJuego(u64 id)
    {
        auto control = std::make_unique<NsApplicationControlData>();
        u64 size = 0;
        NacpLanguageEntry* entrada = nullptr;
        /* Primero la cache del sistema (no lee el juego, sirve aunque el USB no
           este); si no esta ahi, del contenido. */
        for (const auto fuente : {NsApplicationControlSource_CacheOnly, NsApplicationControlSource_Storage})
            if (R_SUCCEEDED(nsGetApplicationControlData(fuente, id, control.get(), sizeof(NsApplicationControlData), &size)) &&
                size >= sizeof(control->nacp) && util::descomprimirNombres(&control->nacp) && R_SUCCEEDED(nacpGetLanguageEntry(&control->nacp, &entrada)) && entrada && entrada->name[0])
                return entrada->name;
        return fmt::format("{:016X}", id);
    }

    // --- Registro ----------------------------------------------------------------
    nlohmann::ordered_json registro()
    {
        const nlohmann::ordered_json j = fs::parseJsonFile(REGISTRO);
        return j.is_object() ? j : nlohmann::ordered_json::object();
    }

    std::string firmware()
    {
        SetSysFirmwareVersion ver;
        return R_SUCCEEDED(setsysGetFirmwareVersion(&ver)) ? std::string(ver.display_version) : "";
    }

    bool firmwareCompatible(const nlohmann::ordered_json& datos, const std::string& fw)
    {
        const auto lista = datos.find("firmwares");
        if (lista == datos.end() || !lista->is_array()) return false;
        for (const auto& f : *lista)
            if (f.is_string() && f.get<std::string>() == fw) return true;
        return false;
    }

    std::string claveDe(const std::string& url) { return packVersion::keyFromUrl(url); }

    /* El pack de overclock arranca con su propio hoc.kip y exosphere.bin, y con
       los de HOC solos los juegos del USB no abren (Celeste y un port,
       13-nov-2026): hoc.kip reemplaza al loader y el de HOC no tiene el USB. Un
       zip de Nexus con "oc": true en el catalogo trae los dos con HOC 2.6.0 +
       USB, y se ponen en vez de los del pack. Se mira la clave del pack y el arranque. */
    bool packConOverclock()
    {
        std::string clave = packVersion::current();
        std::transform(clave.begin(), clave.end(), clave.begin(), [](unsigned char c) { return std::tolower(c); });
        if (clave.find("-oc-") != std::string::npos) return true;
        std::string ini = leerTodo(HEKATE_IPL_PATH);
        std::transform(ini.begin(), ini.end(), ini.begin(), [](unsigned char c) { return std::tolower(c); });
        return ini.find("kips/hoc.kip") != std::string::npos;
    }

    // La clave del pack normal que corresponde al de overclock (OQB-HATS-PACK-OC-23.0.zip -> OQB-HATS-PACK-23.0.zip).
    std::string clavePackNormal()
    {
        std::string clave = packVersion::current();
        const auto p = clave.find("-OC-");
        if (p != std::string::npos) clave.erase(p, 3);
        return clave;
    }

    // --- Ventanas ----------------------------------------------------------------
    /* Un aviso con OK, centrado: el Dialog de borealis crece solo hacia abajo
       cuando el texto no entra y quedaba por debajo de la mitad. */
    void aviso(const std::string& texto)
    {
        VentanaAviso* d = new VentanaAviso(texto);
        d->addButton("menus/common/ok"_i18n, [d](brls::View*) { d->close(); });
        d->setCancelable(true);
        d->open();
    }

    std::string diagnostico();

    // «1.  Titulo\nTexto» por bloques separados con una linea en blanco. Los que no tienen texto no son temas.
    std::vector<vista::Temas::Tema> temasDe(const std::string& cuerpo)
    {
        std::vector<vista::Temas::Tema> temas;
        for (size_t i = 0; i < cuerpo.size();) {
            size_t fin = cuerpo.find("\n\n", i);
            if (fin == std::string::npos) fin = cuerpo.size();
            const std::string bloque = cuerpo.substr(i, fin - i);
            i = fin + 2;
            const size_t salto = bloque.find('\n');
            if (salto == std::string::npos) continue;
            size_t t = 0;
            while (t < salto && (std::isdigit((unsigned char)bloque[t]) || bloque[t] == '.' || bloque[t] == ' ')) ++t;
            temas.push_back({bloque.substr(t, salto - t), bloque.substr(salto + 1), "", ""});
        }
        return temas;
    }

    void abrirGuia(const nlohmann::ordered_json& datos)
    {
        std::vector<vista::Temas::Tema> temas;
        const auto pasos = datos.find("pasos");
        if (pasos != datos.end() && pasos->is_array())
            for (const auto& p : *pasos)
                if (p.is_object()) temas.push_back({texto(p, "titulo"), texto(p, "texto"), "", ""});
        if (temas.empty()) temas = temasDe("menus/nexus/guia_texto"_i18n);
        // Donde se habla de mover juegos: lo que no se mueve.
        if (temas.size() > 1) temas[1].nota = "menus/nexus/guia_nota"_i18n;
        vista::abrir("menus/nexus/guia_ventana"_i18n, new vista::Temas(std::move(temas), true));
    }

    class SiFalla : public vista::Temas
    {
    public:
        SiFalla() : Temas(temasDe("menus/nexus/si_falla_texto"_i18n), false)
        {
            this->accion("menus/diagnostics/soporte"_i18n, brls::Key::X, [] { abrirEnviarSoporte("OQB Updater", diagnostico, NexusTab::diagnosticoIncluye()); });
        }
    };

    // El acceso directo de Nexus Bacán en el menú HOME (el mismo forwarder que las demás apps).
    Result crearAcceso()
    {
        fwd::Config config;
        Result rc = fwd::configFromNro(NRO, config);
        if (R_FAILED(rc)) return rc;
        fwd::aplicarIconoPropio(config);
        rc = fwd::install(config, [](int step, int total) {
            ProgressEvent::instance().setTotalSteps(total);
            ProgressEvent::instance().setStep(step);
        });
        /* El HOME guarda el ícono de cada título en caché: al rehacer el acceso
           con el mismo ID seguía mostrando el anterior. Se le pide que vuelva a
           leerlos todos (InvalidateAllApplicationControlCache, ns:am cmd 405). */
        if (R_SUCCEEDED(rc)) {
            Service am{};
            if (R_SUCCEEDED(nsGetApplicationManagerInterface(&am))) {
                (void)serviceDispatch(&am, 405);
                serviceClose(&am);
            }
        }
        return rc;
    }

    /* Saca sys-icon de /atmosphere/contents y lo deja en el respaldo de Nexus.
       Si ya había uno guardado (una reinstalación de Nexus), se queda el nuevo. */
    void apartarSysIcon(nlohmann::ordered_json& reg)
    {
        std::error_code ec;
        if (!std::filesystem::is_directory(SYS_ICON, ec)) return;
        fs::createTree(RESPALDO);
        fs::removeDir(SYS_ICON_RESPALDO);
        std::filesystem::rename(SYS_ICON, SYS_ICON_RESPALDO, ec);
        if (ec) {
            // Si no se pudo mover, al menos que no arranque junto con Nexus.
            std::filesystem::remove(std::string(SYS_ICON) + "/flags/boot2.flag", ec);
            reg["sysicon"] = "apagado";
            return;
        }
        reg["sysicon"] = "respaldo";
    }

    // Al volver al pack normal: sys-icon vuelve a su lugar, si estaba.
    void reponerSysIcon()
    {
        std::error_code ec;
        if (!std::filesystem::is_directory(SYS_ICON_RESPALDO, ec) || std::filesystem::exists(SYS_ICON, ec)) return;
        fs::createTree("/atmosphere/contents/");
        std::filesystem::rename(SYS_ICON_RESPALDO, SYS_ICON, ec);
    }

    /* Extrae el zip de Nexus ya descargado y deja todo listo: respaldo del pack
       (si Nexus no estaba), OC, system_settings.ini, hekate_ipl.ini y registro.
       Lo usan la instalacion de la seccion Nexus USB y la de despues de un pack. */
    void extraerNexus(const std::string& url, const std::string& fecha, std::shared_ptr<std::string> sinAcceso, bool trasPack = false)
    {
        if (!util::isArchive(CUSTOM_FILENAME)) {
            ProgressEvent::instance().setStatusCode(STATUS_INCOMPLETE_DOWNLOAD);
            ProgressEvent::instance().setStep(ProgressEvent::instance().getMax());
            return;
        }
        if (!extract::hayEspacioPara(CUSTOM_FILENAME)) {
            ProgressEvent::instance().setStatusCode(STATUS_NO_SPACE);
            ProgressEvent::instance().setStep(ProgressEvent::instance().getMax());
            return;
        }
        nlohmann::ordered_json reg = registro();
        /* El respaldo es del pack normal: si Nexus ya estaba (una version
           nueva encima, o puesto a mano), los archivos de ahora son de
           Nexus y no se respaldan. Sin respaldo, volver al pack normal lo
           reinstala desde Packs y firmwares. */
        // Recien instalado un pack, lo que hay es del pack aunque el .ini siga con el USB.
        const bool yaEstaba = !trasPack && iniTieneUsb();
        if (!yaEstaba) {
            fs::removeDir(RESPALDO);
            fs::createTree(std::string(RESPALDO) + "atmosphere/");
            fs::createTree(std::string(RESPALDO) + "bootloader/payloads/");
            fs::createTree(std::string(RESPALDO) + "atmosphere/kips/");
            nlohmann::ordered_json habia = nlohmann::ordered_json::object();
            for (const char* p : PISADOS) {
                const bool hay = existe(p);
                habia[p] = hay;
                if (hay) acople::respaldar(p, std::string(RESPALDO) + (p + 1));
            }
            reg["respaldo"] = habia;
            reg["pack_base"] = packVersion::current();
            openpakOqb::apartarRespaldo(RESPALDO_OPENPAK);
        }
        else openpakOqb::olvidarRespaldo();  // era de la version anterior de Nexus
        const bool habiaFusee = existe(FUSEE);
        /* Si el zip nuevo no trae el loader de Nexus (una versión anterior a
           la 1.4.0), no debe quedar el de antes ni su línea en hekate. */
        std::filesystem::remove(KIP_NEXUS);
        extract::extract(CUSTOM_FILENAME, ROOT_PATH, false);
        /* El zip trae fusee.bin para que coincida con el package3 nuevo,
           pero solo se deja si el pack normal lo tenia (si no, sobra). */
        if (!habiaFusee && !(reg["respaldo"].is_object() && reg["respaldo"].value(FUSEE, false)))
            std::filesystem::remove(FUSEE);
        /* Pack de overclock: el hoc.kip y el exosphere.bin de Nexus (HOC 2.6.0
           + USB) reemplazan a los del pack. Con el pack normal no se usan. */
        const std::string kipOc = std::string(ZIP_OC) + "atmosphere/kips/hoc.kip";
        const std::string exoOc = std::string(ZIP_OC) + "atmosphere/exosphere.bin";
        reg["oc"] = false;
        if (packConOverclock() && existe(kipOc) && existe(exoOc)) {
            fs::createTree("/atmosphere/kips/");
            if (existe(HOC_KIP)) reg["oc_ajustes"] = pasarAjustesHoc(HOC_KIP, kipOc);
            fs::copyFile(kipOc, HOC_KIP);
            fs::copyFile(exoOc, EXOSPHERE);
            reg["oc"] = true;
        }
        fs::removeDir(ZIP_OC);
        apartarSysIcon(reg);
        if (!ponerUsbEnIni(true) || !ponerLoaderEnHekate(existe(KIP_NEXUS))) {
            ProgressEvent::instance().setStatusCode(STATUS_NO_SPACE);
            ProgressEvent::instance().setStep(ProgressEvent::instance().getMax());
            return;
        }
        reg["version"] = fecha;
        reg["clave"] = claveDe(url);
        fs::writeJsonToFile(reg, REGISTRO);
        std::filesystem::remove(CUSTOM_FILENAME);
        if (existe(NRO) && !fwd::exists(NRO)) *sinAcceso = NRO;
        /* Si ya tenía acceso, se rehace: el ícono y el nombre se copian al
           crearlo, así que con una versión nueva de la app el acceso viejo
           seguía mostrando el ícono anterior. */
        else if (existe(NRO) && fwd::exists(NRO)) {
            const Result r = crearAcceso();
            if (R_FAILED(r)) { nlohmann::ordered_json reg2 = registro(); reg2["acceso_error"] = fwd::resultToString(r); fs::writeJsonToFile(reg2, REGISTRO); }
        }
        ProgressEvent::instance().setStep(ProgressEvent::instance().getMax());
    }

    void instalar(const std::string& url, const std::string& fecha, bool erista, const openpakOqb::Reponer& openpak, const std::string& zipLocal = "", bool sinExplica = false)
    {
        brls::StagedAppletFrame* frame = new MarcoEtapas();
        frame->setTitle("menus/nexus/instalar"_i18n);
        /* Si ya se aviso que el pack esta pendiente y se eligio instalar igual,
           no se suma otra pantalla de explicacion: un solo aviso. */
        if (!sinExplica) {
            using vista::Explica;
            Explica::Datos d;
            d.titulo = "menus/nexus/in_titulo"_i18n;
            d.etiqueta = "menus/nexus/pruebas"_i18n;
            d.sub = "menus/nexus/in_sub"_i18n;
            d.filas = {{"menus/nexus/in_a"_i18n, Explica::Tono::Acento, "menus/nexus/in_a2"_i18n},
                       {"menus/nexus/in_b"_i18n, Explica::Tono::Bien, "menus/nexus/in_b2"_i18n},
                       {"menus/nexus/in_c"_i18n, Explica::Tono::Aviso, "menus/nexus/in_c2"_i18n}};
            d.pregunta = "menus/nexus/in_p"_i18n;
            d.respuesta = "menus/nexus/in_r"_i18n;
            d.boton = "menus/nexus/instalar_titulo"_i18n;
            frame->addStage(new Explica(frame, d));
        }
        // Tenia OpenPak: Nexus trae su propio Atmosphère y lo pisa. Se ofrece mantenerlo.
        auto conOpenPak = std::make_shared<bool>(openpak.tenia && openpak.puede);
        if (openpak.tenia) {
            acople::Datos a;
            a.sub = "menus/acople/sub_nexus"_i18n;
            a.base = "Nexus Bacán";
            a.tarjetas = {{acople::Tarjeta::Que::OpenPak, "menus/acople/op_si"_i18n, "menus/acople/op_no"_i18n, openpak.motivo, conOpenPak}};
            a.boton = "menus/nexus/instalar_titulo"_i18n;
            frame->addStage(new acople::Elegir(frame, a));
        }
        frame->addStage(new WorkerPage(frame, "menus/common/downloading"_i18n, [url, zipLocal]() {
            if (!zipLocal.empty() && existe(zipLocal)) {
                fs::createTree(DOWNLOAD_PATH);
                fs::copyFile(zipLocal, CUSTOM_FILENAME);
                ProgressEvent::instance().setStep(ProgressEvent::instance().getMax());
            }
            else
                util::downloadArchive(url, contentType::custom);
        }));
        auto sinAcceso = std::make_shared<std::string>();  // la ruta del .nro si falta su acceso directo
        auto crear = std::make_shared<bool>(false);
        frame->addStage(new WorkerPage(frame, "menus/common/extracting"_i18n, [url, fecha, sinAcceso]() {
            extraerNexus(url, fecha, sinAcceso);
        }));
        // Si ya tiene acceso directo, la pregunta se saltea sola.
        frame->addStage(new DialoguePage_optional(frame, "menus/nexus/acceso_pregunta"_i18n, crear, sinAcceso));
        frame->addStage(new WorkerPage(frame, "menus/apps/forwarder_creating"_i18n, [crear, sinAcceso]() {
            if (*crear && !sinAcceso->empty()) {
                const Result rc = crearAcceso();
                if (R_FAILED(rc)) {
                    nlohmann::ordered_json reg = registro();
                    reg["acceso_error"] = fwd::resultToString(rc);
                    fs::writeJsonToFile(reg, REGISTRO);
                }
            }
            ProgressEvent::instance().setStep(ProgressEvent::instance().getMax());
        }));
        if (openpak.tenia && openpak.puede) {
            auto fallos = std::make_shared<std::vector<std::string>>();
            frame->addStage(new WorkerPage(frame, "menus/acople/trabajando"_i18n, [openpak, conOpenPak, fallos]() {
                if (*conOpenPak) acople::ponerOpenPak(openpak, *fallos);
            }));
            frame->addStage(new acople::Fallos(frame, fallos));
        }
        frame->addStage(new ConfirmPage_AmsUpdate(frame, "menus/nexus/instalado_reinicia"_i18n, erista));
        brls::Application::pushView(frame);
    }

    void volverAlNormal(bool erista, std::function<bool(const std::string&)> reinstalarPack)
    {
        const nlohmann::ordered_json reg = registro();
        const bool conRespaldo = reg.contains("respaldo") && reg["respaldo"].is_object() &&
                                 existe(std::string(RESPALDO) + "atmosphere/package3");
        if (!conRespaldo) {
            /* Sin respaldo (se borro a mano, o se instalo con otra version): se
               apaga el USB y se reinstala el pack, que trae su propio Atmosphère. */
            ponerUsbEnIni(false);
            ponerLoaderEnHekate(false);
            std::filesystem::remove(KIP_NEXUS);
            std::filesystem::remove(REGISTRO);
            reponerSysIcon();
            const std::string base = packVersion::current();
            if (reinstalarPack && !base.empty() && reinstalarPack(base)) return;
            aviso("menus/nexus/sin_respaldo"_i18n);
            return;
        }
        brls::StagedAppletFrame* frame = new MarcoEtapas();
        frame->setTitle("menus/nexus/volver"_i18n);
        frame->addStage(new ConfirmPage(frame, "menus/nexus/volver_explica"_i18n));
        frame->addStage(new WorkerPage(frame, "menus/nexus/volver_trabajando"_i18n, [reg]() {
            for (const char* p : PISADOS) {
                const std::string copia = std::string(RESPALDO) + (p + 1);
                // El overclock que se ajusto con Nexus puesto sigue igual con el hoc.kip original.
                if (std::string(p) == HOC_KIP && existe(copia) && existe(p)) pasarAjustesHoc(p, copia);
                if (existe(copia)) {
                    std::filesystem::remove(std::string(p) + ".aio");  // si esperaba el reinicio, taparia la copia
                    fs::copyFile(copia, p);
                }
                else if (!reg["respaldo"].value(p, true)) std::filesystem::remove(p);
            }
            openpakOqb::recuperarRespaldo(RESPALDO_OPENPAK);
            ponerUsbEnIni(false);
            ponerLoaderEnHekate(false);
            std::filesystem::remove(KIP_NEXUS);
            /* La app y el overlay sin el Atmosphère de Nexus no sirven. Las
               rutas de los juegos (/atmosphere/usb_content) se quedan: al
               reinstalar Nexus, esos juegos vuelven a abrir desde el USB. */
            std::filesystem::remove(NRO);
            std::filesystem::remove(OVL);
            reponerSysIcon();
            fs::removeDir(RESPALDO);
            std::filesystem::remove(REGISTRO);
            ProgressEvent::instance().setStep(ProgressEvent::instance().getMax());
        }));
        frame->addStage(new ConfirmPage_AmsUpdate(frame, "menus/nexus/volver_reinicia"_i18n, erista));
        brls::Application::pushView(frame);
    }

    // Con el pack de overclock: explica y ofrece instalar el pack normal (la misma instalacion de Packs).
    void ofrecerPackNormal(std::function<bool(const std::string&)> reinstalarPack)
    {
        VentanaAviso* d = new VentanaAviso("menus/nexus/pack_oc_explica"_i18n);
        const std::string normal = clavePackNormal();
        d->addButton("menus/nexus/pack_oc_instalar"_i18n, [d, reinstalarPack, normal](brls::View*) {
            d->close([reinstalarPack, normal] {
                if (!reinstalarPack || normal.empty() || !reinstalarPack(normal)) aviso("menus/nexus/pack_oc_manual"_i18n);
            });
        });
        d->addButton("menus/common/cancel"_i18n, [d](brls::View*) { d->close(); });
        d->setCancelable(true);
        d->open();
    }

    u64 ahoraMs() { return armTicksToNs(armGetSystemTick()) / 1000000ULL; }

    bool leerExpulsion(nexus_eject::Snapshot& s)
    {
        const std::string t = leerTodo(ESTADO_EXPULSAR);
        return !t.empty() && nexus_eject::Parse(t.data(), t.size(), s);
    }

    /* Nexus no expulsa con un juego o una app abierta, y OQB Updater es una app.
       Se pide la expulsion y se cierra la app: Nexus espera hasta 15 s a que se
       cierre, expulsa y avisa con su notificacion. */
    void expulsar()
    {
        if (!leerEstado().conectado()) {
            aviso("menus/nexus/expulsar_sin_usb"_i18n);
            return;
        }
        VentanaAviso* d = new VentanaAviso("menus/nexus/expulsar_explica"_i18n);
        d->addButton("menus/nexus/expulsar_cerrar"_i18n, [d](brls::View*) {
            nexus_eject::Snapshot s{};
            bool escrito = false;
            if (leerExpulsion(s)) {
                nexus_eject::Request r{};
                r.magic = nexus_eject::Magic;
                r.boot = s.boot;
                r.sample_ms = ahoraMs();
                r.generation = s.generation;
                r.nonce = (armGetSystemTick() << 1) | 1;
                r.action = nexus_eject::Eject;
                if (FILE* f = std::fopen(COMANDO_EXPULSAR, "wb")) {
                    escrito = std::fwrite(&r, 1, sizeof(r), f) == sizeof(r);
                    std::fclose(f);
                }
            }
            d->close([escrito] {
                if (escrito) brls::Application::quit();
                else aviso("menus/nexus/expulsar_sin_servicio"_i18n);
            });
        });
        d->addButton("menus/common/cancel"_i18n, [d](brls::View*) { d->close(); });
        d->setCancelable(true);
        d->open();
    }

    // Un .txt con todo lo que sirve para soporte (sin claves, tickets ni partidas).
    /* Para los casos de «tras el reposo no abre nada» o «se queda en el logo»:
       la SD (tamaño real, espacio, CID para ver el fabricante), lo que corre al
       arrancar, y los errores que Atmosphère guardó. Nada de esto lleva claves. */
    void diagnosticoSd(std::ofstream& f)
    {
        f << "\n== SD\n";
        if (FsFileSystem* sd = fsdevGetDeviceFileSystem("sdmc")) {
            s64 libre = 0, total = 0;
            fsFsGetFreeSpace(sd, "/", &libre);
            fsFsGetTotalSpace(sd, "/", &total);
            f << "Espacio: " << fmt::format("{:.1f} GB libres de {:.1f} GB", libre / 1e9, total / 1e9) << "\n";
        }
        FsDeviceOperator op;
        if (R_SUCCEEDED(fsOpenDeviceOperator(&op))) {
            bool puesta = false;
            s64 velocidad = -1, area = -1;
            u8 cid[0x10] = {};
            fsDeviceOperatorIsSdCardInserted(&op, &puesta);
            fsDeviceOperatorGetSdCardSpeedMode(&op, &velocidad);
            fsDeviceOperatorGetSdCardUserAreaSize(&op, &area);
            const Result rc = fsDeviceOperatorGetSdCardCid(&op, cid, sizeof(cid), sizeof(cid));
            fsDeviceOperatorClose(&op);
            f << "Insertada: " << (puesta ? "si" : "no") << " · Modo de velocidad: " << velocidad << "\n";
            f << "Tamano de la tarjeta (segun la tarjeta): " << (area >= 0 ? fmt::format("{:.1f} GB", area / 1e9) : "?") << "\n";
            f << "CID: ";
            if (R_SUCCEEDED(rc)) for (u8 b : cid) f << fmt::format("{:02X}", b);
            else f << fmt::format("no se pudo leer (0x{:X})", rc);
            f << "\n";
        }
    }

    // Módulos de /atmosphere/contents: los que traen exefs.nsp corren solos y
    // son los que pueden chocar con Nexus. El resto son mods de juegos.
    void diagnosticoModulos(std::ofstream& f)
    {
        f << "\n== Modulos en /atmosphere/contents\n";
        std::error_code ec;
        size_t otros = 0;
        std::vector<std::string> lineas;
        for (const auto& d : std::filesystem::directory_iterator("/atmosphere/contents", ec)) {
            if (!d.is_directory(ec)) continue;
            const auto p = d.path();
            if (!existe((p / "exefs.nsp").string())) { ++otros; continue; }
            std::string nombre;
            try {
                std::ifstream tj((p / "toolbox.json").string());
                if (tj) nombre = texto(nlohmann::ordered_json::parse(tj), "name");
            } catch (...) {}
            lineas.push_back(p.filename().string() + (existe((p / "flags/boot2.flag").string()) ? "  arranca solo" : "  sin boot2") +
                             (nombre.empty() ? "" : "  " + nombre));
        }
        std::sort(lineas.begin(), lineas.end());
        for (const auto& l : lineas) f << "  " << l << "\n";
        f << "Otras carpetas (mods de juegos): " << otros << "\n";
        f << "Archivos en /atmosphere:\n";
        for (const auto& d : std::filesystem::directory_iterator("/atmosphere", ec))
            if (d.is_regular_file(ec)) f << "  " << d.path().filename().string() << "  " << d.file_size(ec) << "\n";
    }

    // Los últimos errores que guardó Atmosphère (los nombres llevan la fecha) y el texto del más reciente.
    void diagnosticoErrores(std::ofstream& f)
    {
        for (const char* carpeta : {"/atmosphere/crash_reports", "/atmosphere/fatal_reports"}) {
            std::error_code ec;
            std::vector<std::string> nombres;
            for (const auto& d : std::filesystem::directory_iterator(carpeta, ec))
                if (d.is_regular_file(ec)) nombres.push_back(d.path().filename().string());
            std::sort(nombres.begin(), nombres.end());
            f << "\n== " << carpeta << " (" << nombres.size() << ", ultimos 10)\n";
            for (size_t i = nombres.size() > 10 ? nombres.size() - 10 : 0; i < nombres.size(); ++i) f << "  " << nombres[i] << "\n";
            if (!nombres.empty() && nombres.back().size() > 4 && nombres.back().substr(nombres.back().size() - 4) == ".log") {
                std::string t = leerTodo(std::string(carpeta) + "/" + nombres.back());
                if (t.size() > 3000) t = t.substr(0, 3000) + "\n[...]";
                f << "-- " << nombres.back() << "\n" << t << "\n";
            }
        }
    }

    std::string diagnostico()
    {
        fs::createTree(SOPORTE);
        const std::time_t t = std::time(nullptr);
        std::tm local{};
        localtime_r(&t, &local);
        char nombre[64];
        std::strftime(nombre, sizeof(nombre), "nexus-%Y%m%d-%H%M.txt", &local);
        const std::string ruta = std::string(SOPORTE) + nombre;
        std::ofstream f(ruta, std::ios::trunc);
        if (!f) return "";
        const Estado e = leerEstado();
        const nlohmann::ordered_json reg = registro();
        f << "== Nexus Bacán · diagnóstico\n";
        f << "OQB Updater: " << APP_VERSION << "\n";
        f << "Firmware: " << firmware() << "\n";
        f << "Atmosphère: " << CurrentCfw::getAmsInfo() << "\n";
        f << "Consola: " << (util::isErista() ? "Erista" : "Mariko") << "\n";
        f << "Pack: " << packVersion::current() << " · " << packVersion::installed(packVersion::current()) << "\n";
        f << "Registro Nexus: " << reg.dump() << "\n";
        f << "USB en la configuracion: " << (iniTieneUsb() ? "si" : "no") << "\n";
        f << "App: " << (existe(NRO) ? "si" : "no") << " · Overlay: " << (existe(OVL) ? "si" : "no")
          << " · Ultrahand: " << (existe(ULTRAHAND) ? "si" : "no") << "\n";
        const auto juegos = juegosEnUsb();
        f << "Juegos en el USB (" << juegos.size() << "):\n";
        for (u64 id : juegos) f << "  " << fmt::format("{:016X}", id) << "  " << nombreJuego(id) << "\n";
        diagnosticoSd(f);
        diagnosticoModulos(f);
        f << "\n== " << HEKATE_IPL_PATH << "\n" << leerTodo(HEKATE_IPL_PATH, 16 * 1024);
        diagnosticoErrores(f);
        f << "\n== system_settings.ini (lineas del USB)\n";
        {
            std::ifstream ini(INI);
            std::string l, seccion;
            while (std::getline(ini, l)) {
                const std::string r = recortar(l);
                if (!r.empty() && r[0] == '[') seccion = r;
                if (esLineaUsb(r)) f << seccion << " " << r << "\n";
            }
        }
        f << "\n== " << ESTADO_USB << "\n" << (e.archivo ? leerTodo(ESTADO_USB) : "(no existe)\n");
        f << "\n== " << ESTADO_EXPULSAR << "\n" << leerTodo(ESTADO_EXPULSAR);
        f << "\n== " << TRAZA_USB << " (final)\n" << leerTodo(TRAZA_USB, 64 * 1024);
        f << "\n== " << LOG_APP << " (final)\n" << leerTodo(LOG_APP, 64 * 1024);
        f << "\n== " << LOG_NEXUS << " (final)\n" << leerTodo(LOG_NEXUS, 64 * 1024);
        f << "\n== " << MOTIVO_EXPULSAR << "\n" << leerTodo(MOTIVO_EXPULSAR);
        f << "\n";
        return f ? ruta : "";
    }

    /* Arriba de la seccion con Nexus instalado: el USB, los juegos que tiene y
       la SD, en tres cajas. Se vuelve a leer el estado cada pocos segundos. */
    // --- Vistas propias del rediseno (maqueta 14-nov-2026) -------------------------
    NVGcolor violeta() { return oqb::oscuro() ? nvgRGB(192, 168, 238) : nvgRGB(90, 60, 170); }

    void textoArriba(NVGcontext* vg, float x, float y, float tam, NVGcolor c, const std::string& t)
    {
        nvgFontSize(vg, tam);
        nvgFillColor(vg, c);
        nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_TOP);
        nvgBeginPath(vg);
        nvgText(vg, x, y, t.c_str(), nullptr);
    }

    // Un parrafo partido en lineas; devuelve cuantas uso.
    int lineasDe(NVGcontext* vg, float x, float y, float ancho, float alto, int maximo, const std::string& t)
    {
        const char* p = t.c_str();
        const char* fin = p + t.size();
        NVGtextRow fila[1];
        int i = 0;
        for (; i < maximo && p < fin; ++i) {
            if (nvgTextBreakLines(vg, p, fin, ancho, fila, 1) <= 0) break;
            nvgBeginPath(vg);
            nvgText(vg, x, y + i * alto, fila[0].start, fila[0].end);
            p = fila[0].next;
        }
        return i;
    }

    void caja(NVGcontext* vg, float x, float y, float w, float h, NVGcolor relleno, NVGcolor borde)
    {
        nvgBeginPath(vg);
        nvgRoundedRect(vg, x, y, w, h, 14.0f);
        nvgFillColor(vg, relleno);
        nvgFill(vg);
        nvgStrokeColor(vg, borde);
        nvgStrokeWidth(vg, 1.0f);
        nvgStroke(vg);
    }

    /* Un aviso como franja, con su boton a la derecha: PaginaOqb dibuja ahi la
       entrada que la sigue (Actualizar, Reactivar...). Dorado si algo falta,
       violeta si es una novedad. */
    class Franja : public brls::View, public ConBoton
    {
        std::string fuerte, resto;
        bool dorado;

    public:
        Franja(std::string fuerte, std::string resto, bool dorado) : fuerte(std::move(fuerte)), resto(std::move(resto)), dorado(dorado) { this->setHeight(86); }
        void layout(NVGcontext*, brls::Style*, brls::FontStash*) override {}
        void draw(NVGcontext* vg, int x, int y, unsigned width, unsigned height, brls::Style*, brls::FrameContext* ctx) override
        {
            NVGcolor c = this->dorado ? oqb::doradoTexto() : violeta();
            NVGcolor fondo = c, borde = c;
            fondo.a = 0.10f;
            borde.a = 0.45f;
            caja(vg, x, y, width, height, this->a(fondo), this->a(borde));
            nvgFontFaceId(vg, ctx->fontStash->regular);
            const float tw = width - 40.0f - this->reservaDerecha;
            nvgFontSize(vg, 18.0f);
            nvgFillColor(vg, this->a(ctx->theme->textColor));
            const int n = lineasDe(vg, x + 20, y + 16, tw, 23.0f, 1, this->fuerte);
            nvgFontSize(vg, 15.0f);
            nvgFillColor(vg, this->a(ctx->theme->descriptionColor));
            lineasDe(vg, x + 20, y + 16 + n * 24.0f, tw, 19.0f, 2, this->resto);
        }
    };

    /* El fondo de la carta (morado que se apaga hacia la derecha) y, si `lado` no es 0, el icono
       de Nexus. Devuelve donde empieza el texto. */
    float cartaNexus(NVGcontext* vg, float x, float y, float w, float h, float lado, float alfa)
    {
        const auto conAlfa = [alfa](NVGcolor c) {
            c.a *= alfa;
            return c;
        };
        const bool oscuro = oqb::oscuro();
        nvgBeginPath(vg);
        nvgRoundedRect(vg, x, y, w, h, 20.0f);
        nvgFillPaint(vg, nvgLinearGradient(vg, x, y, x + w * 0.92f, y + h * 0.6f, conAlfa(oscuro ? nvgRGB(71, 48, 128) : nvgRGB(214, 200, 248)),
                                           conAlfa(oscuro ? nvgRGB(23, 18, 36) : nvgRGB(243, 239, 252))));
        nvgFill(vg);
        NVGcolor borde = violeta();
        borde.a = 0.8f;
        nvgStrokeColor(vg, conAlfa(borde));
        nvgStrokeWidth(vg, 2.0f);
        nvgStroke(vg);

        if (lado <= 0.0f) return 32.0f;

        // El icono de la app en el HOME, con sus medidas (256 x 256).
        const float ix = x + 28.0f, iy = y + (h - lado) / 2, e = lado / 256.0f;
        const NVGcolor neon = conAlfa(nvgRGB(191, 232, 4));
        nvgBeginPath(vg);
        nvgRoundedRect(vg, ix, iy, lado, lado, lado * 0.18f);
        nvgFillColor(vg, conAlfa(nvgRGB(14, 13, 18)));
        nvgFill(vg);
        nvgStrokeColor(vg, neon);
        nvgStrokeWidth(vg, 2.0f);
        nvgStroke(vg);
        nvgBeginPath(vg);
        nvgMoveTo(vg, ix + 45 * e, iy + 61 * e);
        for (const auto& [px, py] : {std::pair{74, 61}, {74, 168}, {181, 168}, {181, 61}, {210, 61}, {210, 194}, {45, 194}})
            nvgLineTo(vg, ix + px * e, iy + py * e);
        nvgClosePath(vg);
        nvgRect(vg, ix + 94 * e, iy + 104 * e, 25 * e, 27 * e);
        nvgRect(vg, ix + 137 * e, iy + 104 * e, 25 * e, 27 * e);
        nvgFillColor(vg, neon);
        nvgFill(vg);
        return 28.0f + lado + 30.0f;
    }

    // Un titulo en la letra grande; devuelve su ancho.
    float tituloCarta(NVGcontext* vg, int regular, float x, float cy, float tam, float ancho, NVGcolor c, const std::string& t)
    {
        const int grande = vista::letraGrande(vg);
        nvgFontFaceId(vg, grande >= 0 ? grande : regular);
        nvgFontSize(vg, tam);
        float w = nvgTextBounds(vg, 0, 0, t.c_str(), nullptr, nullptr);
        if (w > ancho) {
            nvgFontSize(vg, tam * ancho / w);
            w = ancho;
        }
        nvgFillColor(vg, c);
        nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
        nvgBeginPath(vg);
        nvgText(vg, x, cy, t.c_str(), nullptr);
        nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_TOP);
        nvgFontFaceId(vg, regular);
        return w;
    }

    // Sin Nexus: que es, el boton Instalar (la entrada que la sigue) y que se gana.
    class Presentacion : public brls::View, public ConBoton
    {
        std::string nota;
        static constexpr float ALTO = 262.0f, LADO = 190.0f, TX = 28.0f + LADO + 30.0f;

    public:
        explicit Presentacion(std::string nota) : nota(std::move(nota))
        {
            this->redondos = true;
            this->setHeight(ALTO);
        }
        void lugarBoton(int, float, float, float& x, float& y, float& w, float& h) const override
        {
            x = TX;
            y = 146.0f;
            w = 290.0f;
            h = 54.0f;
        }
        void layout(NVGcontext*, brls::Style*, brls::FontStash*) override {}
        void draw(NVGcontext* vg, int ix, int iy, unsigned width, unsigned height, brls::Style*, brls::FrameContext* ctx) override
        {
            const float y = iy, w = width;
            const int regular = ctx->fontStash->regular;
            const NVGcolor texto = this->a(ctx->theme->textColor), tenue = this->a(ctx->theme->descriptionColor);
            const float x = ix + cartaNexus(vg, ix, y, w, height, LADO, this->getAlpha()), fin = ix + w - 28.0f;

            const std::string pruebas = "menus/nexus/pruebas"_i18n;
            nvgFontFaceId(vg, regular);
            nvgFontSize(vg, 16.0f);
            const float pw = nvgTextBounds(vg, 0, 0, pruebas.c_str(), nullptr, nullptr) + 26.0f;
            const float px = x + tituloCarta(vg, regular, x, y + 48.0f, 54.0f, fin - x - pw - 18.0f, texto, "menus/nexus/p_titulo"_i18n) + 18.0f;
            NVGcolor fondo = this->a(oqb::doradoTexto());
            fondo.a *= 0.17f;
            nvgBeginPath(vg);
            nvgRoundedRect(vg, px, y + 31.0f, pw, 30.0f, 15.0f);
            nvgFillColor(vg, fondo);
            nvgFill(vg);
            textoArriba(vg, px + 13.0f, y + 38.0f, 16.0f, this->a(oqb::doradoTexto()), pruebas);

            nvgFontSize(vg, 19.0f);
            nvgFillColor(vg, texto);
            lineasDe(vg, x, y + 80.0f, fin - x, 27.0f, 2, "menus/nexus/p_texto"_i18n);

            nvgFontSize(vg, 16.0f);
            nvgFillColor(vg, this->a(violeta()));
            lineasDe(vg, x + 318.0f, y + 152.0f, fin - x - 318.0f, 22.0f, 1, this->nota);
            nvgFillColor(vg, tenue);
            lineasDe(vg, x + 318.0f, y + 176.0f, fin - x - 318.0f, 22.0f, 1, "menus/nexus/p_quitar"_i18n);

            float vx = x;
            for (const std::string& t : {"menus/nexus/p_1"_i18n, "menus/nexus/p_2"_i18n}) {
                const NVGcolor c = this->a(oqb::acentoClaro());
                nvgStrokeColor(vg, c);
                nvgStrokeWidth(vg, 2.6f);
                nvgLineCap(vg, NVG_ROUND);
                nvgLineJoin(vg, NVG_ROUND);
                nvgBeginPath(vg);
                nvgMoveTo(vg, vx + 1, y + 231.0f);
                nvgLineTo(vg, vx + 6, y + 236.0f);
                nvgLineTo(vg, vx + 15, y + 225.0f);
                nvgStroke(vg);
                textoArriba(vg, vx + 25.0f, y + 222.0f, 16.0f, texto, t);
                vx += 25.0f + nvgTextBounds(vg, 0, 0, t.c_str(), nullptr, nullptr) + 34.0f;
            }
        }
    };

    /* Lo que Nexus vio en el USB en su ultimo escaneo, tambien los juegos de otra
       consola (/config/nexusmanager/usb-juegos.json, lo escribe Nexus). Se junta
       con los de esta consola: id -> {nombre, estado}. Estado: "aqui" (esta en
       esta consola), "agregar" (de otra consola, listo para agregar) o "revisar". */
    struct JuegoUsb {
        std::string nombre, estado;
    };
    std::map<u64, JuegoUsb> juegosDelUsb()
    {
        std::map<u64, JuegoUsb> out;
        for (u64 id : juegosEnUsb()) out[id] = {"", "aqui"};
        const nlohmann::ordered_json j = fs::parseJsonFile(RESUMEN_USB);
        if (j.is_object() && j.contains("juegos") && j["juegos"].is_array())
            for (const auto& g : j["juegos"]) {
                if (!g.is_object()) continue;
                const u64 id = std::strtoull(g.value("id", std::string()).c_str(), nullptr, 16);
                if (!id) continue;
                auto& x = out[id];
                if (x.estado != "aqui") x.estado = g.value("estado", std::string("revisar"));
                if (x.nombre.empty()) x.nombre = g.value("nombre", std::string());
            }
        return out;
    }

    /* Arriba de todo con Nexus puesto: como esta el USB en grande y, al lado,
       el espacio del USB y de la SD. Abrir y Expulsar van dentro de la carta. */
    class TarjetaUsb : public brls::View, public ConBoton
    {
        Estado e;
        bool conectadoAlArmar = false;
        size_t juegos = 0, porAgregar = 0;
        s64 sdLibre = -1, sdTotal = -1;
        u64 leido = 0;
        static constexpr float ALTO = 228.0f, TX = 32.0f, DATOS = 430.0f, LLENA = 0.85f;

        // Etiqueta, cuanto queda y la barra de lo usado (uso < 0: sin datos).
        void espacio(NVGcontext* vg, int regular, float x, float y, float w, const std::string& etiqueta, const std::string& valor,
                     const std::string& nota, float uso, NVGcolor color, NVGcolor colorValor, NVGcolor tenue)
        {
            nvgFontFaceId(vg, regular);
            textoArriba(vg, x, y, 18.0f, tenue, etiqueta);
            nvgFontSize(vg, 18.0f);
            nvgFillColor(vg, uso > LLENA ? colorValor : tenue);
            nvgTextAlign(vg, NVG_ALIGN_RIGHT | NVG_ALIGN_MIDDLE);
            nvgBeginPath(vg);
            nvgText(vg, x + w, y + 48.0f, nota.c_str(), nullptr);
            const float libre = nota.empty() ? w : w - 14.0f - nvgTextBounds(vg, 0, 0, nota.c_str(), nullptr, nullptr);
            nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_TOP);
            tituloCarta(vg, regular, x, y + 47.0f, 46.0f, libre, colorValor, valor);
            nvgBeginPath(vg);
            nvgRoundedRect(vg, x, y + 73.0f, w, 14.0f, 7.0f);
            nvgFillColor(vg, this->a(oqb::velo(40)));
            nvgFill(vg);
            if (uso < 0.0f) return;
            nvgBeginPath(vg);
            nvgRoundedRect(vg, x, y + 73.0f, std::max(14.0f, w * std::clamp(uso, 0.0f, 1.0f)), 14.0f, 7.0f);
            nvgFillColor(vg, color);
            nvgFill(vg);
        }

    public:
        TarjetaUsb()
        {
            this->redondos = true;
            this->setHeight(ALTO);
            this->e = leerEstado();
            this->conectadoAlArmar = this->e.conectado();
            for (const auto& [id, j] : juegosDelUsb()) {
                if (j.estado == "aqui") ++this->juegos;
                else if (j.estado == "agregar") ++this->porAgregar;
            }
            if (FsFileSystem* sd = fsdevGetDeviceFileSystem("sdmc")) {
                fsFsGetFreeSpace(sd, "/", &this->sdLibre);
                fsFsGetTotalSpace(sd, "/", &this->sdTotal);
            }
            this->leido = ahoraMs();
        }
        bool conectado() const { return this->conectadoAlArmar; }
        // Abrir Nexus Bacán siempre; Expulsar solo si el USB estaba al armar la pagina.
        int botones() const override { return this->conectadoAlArmar ? 2 : 1; }
        void lugarBoton(int i, float, float, float& bx, float& by, float& bw, float& bh) const override
        {
            bh = 54.0f;
            by = ALTO - 26.0f - bh;
            bw = i ? 126.0f : this->conectadoAlArmar ? 240.0f : 290.0f;
            bx = TX + (i ? 256.0f : 0.0f);
        }
        void layout(NVGcontext*, brls::Style*, brls::FontStash*) override {}
        void draw(NVGcontext* vg, int ix, int iy, unsigned width, unsigned height, brls::Style*, brls::FrameContext* ctx) override
        {
            if (ahoraMs() - this->leido > 3000) {
                this->e = leerEstado();
                this->leido = ahoraMs();
            }
            const NVGcolor texto = this->a(ctx->theme->textColor), tenue = this->a(ctx->theme->descriptionColor);
            const NVGcolor dorado = this->a(oqb::doradoTexto()), acento = this->a(oqb::acentoFuerte());
            const int regular = ctx->fontStash->regular;
            const float y = iy, x = ix + cartaNexus(vg, ix, y, width, height, 0.0f, this->getAlpha());
            const float dx = ix + width - DATOS, dw = DATOS - 32.0f, tw = dx - 52.0f - x;
            const bool hay = this->e.conectado();

            std::string titulo, sub;
            if (!this->e.archivo) {
                titulo = "menus/nexus/c_apagado"_i18n;
                sub = "menus/nexus/sin_servicio_sub"_i18n;
            }
            else if (hay) {
                titulo = "menus/nexus/c_conectado"_i18n;
                sub = this->juegos == 0 ? "menus/nexus/usb_sin_juegos"_i18n
                      : this->juegos == 1 ? "menus/nexus/c_listo"_i18n
                                          : fmt::format("menus/nexus/c_listos"_i18n, this->juegos);
                // Los que vienen de otra consola y aqui todavia no se agregaron.
                if (this->porAgregar) sub += fmt::format(this->porAgregar == 1 ? "menus/nexus/usb_otra_uno"_i18n : "menus/nexus/usb_otra"_i18n, this->porAgregar);
            }
            else {
                const size_t n = this->juegos + this->porAgregar;
                titulo = "menus/nexus/c_conecta"_i18n;
                sub = n == 0 ? "menus/nexus/usb_conectalo_sin"_i18n : n == 1 ? "menus/nexus/c_esperando_uno"_i18n : fmt::format("menus/nexus/c_esperando"_i18n, n);
            }
            tituloCarta(vg, regular, x, y + 54.0f, 64.0f, tw, texto, titulo);
            // En una linea si entra; si no, mas chico y en dos.
            nvgFontSize(vg, 22.0f);
            nvgFillColor(vg, texto);
            if (nvgTextBounds(vg, 0, 0, sub.c_str(), nullptr, nullptr) <= tw) lineasDe(vg, x, y + 93.0f, tw, 26.0f, 1, sub);
            else {
                nvgFontSize(vg, 17.0f);
                lineasDe(vg, x, y + 90.0f, tw, 21.0f, 2, sub);
            }

            nvgBeginPath(vg);
            nvgRect(vg, dx - 32.0f, y + 26.0f, 1.0f, height - 52.0f);
            NVGcolor raya = this->a(violeta());
            raya.a *= 0.35f;
            nvgFillColor(vg, raya);
            nvgFill(vg);

            const std::string usb = "menus/nexus/c_usb"_i18n;
            if (hay)
                this->espacio(vg, regular, dx, y + 16.0f, dw, this->e.formato.empty() ? usb : usb + "  ·  " + this->e.formato,
                              fmt::format("menus/nexus/c_libres"_i18n, gb(this->e.libre)), fmt::format("menus/nexus/c_de"_i18n, gb(this->e.total)),
                              this->e.total ? 1.0f - float(double(this->e.libre) / double(this->e.total)) : -1.0f, acento, texto, tenue);
            else this->espacio(vg, regular, dx, y + 16.0f, dw, usb, "menus/nexus/c_sin"_i18n, "", -1.0f, acento, dorado, tenue);
            const bool sabe = this->sdTotal > 0 && this->sdLibre >= 0;
            const float uso = sabe ? 1.0f - float(double(this->sdLibre) / double(this->sdTotal)) : -1.0f;
            const bool llena = uso > LLENA;
            this->espacio(vg, regular, dx, y + 121.0f, dw, "menus/nexus/c_sd"_i18n, sabe ? fmt::format("menus/nexus/c_libres"_i18n, gb(this->sdLibre)) : "?",
                          llena ? "menus/nexus/c_llena"_i18n : sabe ? fmt::format("menus/nexus/c_de"_i18n, gb(this->sdTotal)) : "", uso, llena ? dorado : acento,
                          llena ? dorado : texto, tenue);
        }
    };

    // Lo instalado, en una fila de pildoras: verde si esta, dorado si falta.
    class FilaEstado : public brls::View
    {
        std::vector<std::pair<std::string, bool>> items;

    public:
        explicit FilaEstado(std::vector<std::pair<std::string, bool>> items) : items(std::move(items)) { this->setHeight(36); }
        void layout(NVGcontext*, brls::Style*, brls::FontStash*) override {}
        void draw(NVGcontext* vg, int x, int y, unsigned width, unsigned height, brls::Style*, brls::FrameContext* ctx) override
        {
            nvgFontFaceId(vg, ctx->fontStash->regular);
            nvgFontSize(vg, 15.0f);
            float px = x;
            for (const auto& [t, ok] : this->items) {
                // La fuente de la consola no trae ✓: el icono se dibuja (24 px a la izquierda).
                const std::string s = t;
                const float w = nvgTextBounds(vg, 0, 0, s.c_str(), nullptr, nullptr) + 30.0f + 22.0f;
                if (px + w > x + width) break;
                NVGcolor c = ok ? oqb::verdeTexto() : oqb::doradoTexto();
                NVGcolor f = c;
                f.a = 0.10f;
                NVGcolor b = c;
                b.a = ok ? 0.25f : 0.55f;
                nvgBeginPath(vg);
                nvgRoundedRect(vg, px, y + 2, w, height - 4, (height - 4) / 2);
                nvgFillColor(vg, this->a(f));
                nvgFill(vg);
                nvgStrokeColor(vg, this->a(b));
                nvgStrokeWidth(vg, 1.0f);
                nvgStroke(vg);
                const float ix = px + 22.0f, iy = y + height / 2.0f;
                nvgStrokeColor(vg, this->a(c));
                nvgStrokeWidth(vg, 2.4f);
                nvgLineCap(vg, NVG_ROUND);
                nvgLineJoin(vg, NVG_ROUND);
                nvgBeginPath(vg);
                if (ok) {
                    nvgMoveTo(vg, ix - 6, iy);
                    nvgLineTo(vg, ix - 2, iy + 4.5f);
                    nvgLineTo(vg, ix + 6, iy - 5);
                    nvgStroke(vg);
                }
                else {
                    nvgMoveTo(vg, ix, iy - 6);
                    nvgLineTo(vg, ix, iy + 1.5f);
                    nvgStroke(vg);
                    nvgBeginPath(vg);
                    nvgCircle(vg, ix, iy + 5.5f, 1.5f);
                    nvgFillColor(vg, this->a(c));
                    nvgFill(vg);
                }
                nvgFillColor(vg, this->a(ok ? ctx->theme->textColor : c));
                nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
                nvgBeginPath(vg);
                nvgText(vg, px + 38.0f, y + height / 2 + 1, s.c_str(), nullptr);
                nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_TOP);
                px += w + 10.0f;
            }
        }
    };

    /* Quitar: antes de volver al pack, decir que juegos se quedan en el USB (sin
       Nexus no abren) y ofrecer abrir Nexus para traerlos a la SD. */
    u64 tamanoJuego(u64 id)
    {
        /* ApplicationOccupiedSize (switchbrew): 4 entradas de 0x20 bytes, cada una
           { u8 storage; pad[7]; u64 app; u64 patch; u64 dlc }. Si algo no cuadra, 0. */
        NsApplicationOccupiedSize o{};
        if (R_FAILED(nsCalculateApplicationOccupiedSize(id, &o))) return 0;
        u64 total = 0;
        for (int i = 0; i < 4; ++i)
            for (int k = 0; k < 3; ++k) {
                u64 v;
                std::memcpy(&v, o.unk_x0 + i * 0x20 + 8 + k * 8, 8);
                if (v > (1ULL << 40)) return 0;
                total += v;
            }
        return total;
    }

    /* «Tu consola»: tres tarjetas con el valor, su icono en la esquina (✓ bien,
       ! falta, i dato) y el detalle en una linea. Solo informa: lo que falta lo dice el boton. */
    class Requisitos : public brls::View
    {
    public:
        struct Item {
            std::string valor, detalle;
            int estado;  // 1 bien, 0 falta, -1 dato
        };

    private:
        std::vector<Item> items;

    public:
        explicit Requisitos(std::vector<Item> items) : items(std::move(items)) { this->setHeight(72); }
        void layout(NVGcontext*, brls::Style*, brls::FontStash*) override {}
        void draw(NVGcontext* vg, int x, int y, unsigned width, unsigned height, brls::Style*, brls::FrameContext* ctx) override
        {
            const NVGcolor texto = this->a(ctx->theme->textColor), tenue = this->a(ctx->theme->descriptionColor);
            const float hueco = 14.0f, n = std::max<size_t>(1, this->items.size());
            const float w = (width - hueco * (n - 1)) / n;
            for (size_t i = 0; i < this->items.size(); ++i) {
                const Item& it = this->items[i];
                const float cx = x + i * (w + hueco);
                caja(vg, cx, y, w, height, this->a(oqb::tarjeta()), this->a(ctx->theme->sidebarSeparatorColor));
                nvgFontFaceId(vg, ctx->fontStash->regular);
                // El icono de la esquina, dibujado (la fuente de la consola no trae ✓).
                const float ix = cx + w - 24.0f, iy = y + 23.0f;
                const NVGcolor c = this->a(it.estado > 0 ? oqb::verdeTexto() : it.estado == 0 ? oqb::doradoTexto() : ctx->theme->descriptionColor);
                nvgStrokeColor(vg, c);
                nvgStrokeWidth(vg, 2.4f);
                nvgLineCap(vg, NVG_ROUND);
                nvgLineJoin(vg, NVG_ROUND);
                nvgBeginPath(vg);
                if (it.estado > 0) {
                    nvgMoveTo(vg, ix - 6, iy);
                    nvgLineTo(vg, ix - 2, iy + 4.5f);
                    nvgLineTo(vg, ix + 6, iy - 5);
                    nvgStroke(vg);
                }
                else {
                    // ! (falta) o i (dato): un trazo y un punto, al reves.
                    const float arriba = it.estado == 0 ? -6.0f : -1.5f, abajo = it.estado == 0 ? 1.5f : 6.0f;
                    const float punto = it.estado == 0 ? 5.5f : -5.5f;
                    nvgMoveTo(vg, ix, iy + arriba);
                    nvgLineTo(vg, ix, iy + abajo);
                    nvgStroke(vg);
                    nvgBeginPath(vg);
                    nvgCircle(vg, ix, iy + punto, 1.5f);
                    nvgFillColor(vg, c);
                    nvgFill(vg);
                }

                nvgFontSize(vg, 19.0f);
                nvgFillColor(vg, texto);
                nvgBeginPath(vg);
                nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_TOP);
                lineasDe(vg, cx + 20, y + 11, w - 62, 25.0f, 1, it.valor);
                nvgFontSize(vg, 15.0f);
                nvgFillColor(vg, tenue);
                lineasDe(vg, cx + 20, y + 42, w - 40, 20.0f, 1, it.detalle);
            }
        }
    };

    /* Quitar Nexus Bacán: que juegos se quedan en el USB, que pasa con ellos y dos
       salidas, abrir Nexus para pasarlos a la SD o quitarlo igual. */
    class PaginaQuitar : public vista::Vista
    {
    public:
        PaginaQuitar(std::vector<std::pair<std::string, u64>> juegos, size_t total, std::string enSd, bool erista,
                     std::function<bool(const std::string&)> reinstalarPack)
            : juegos(std::move(juegos)), total(total), enSd(std::move(enSd)), erista(erista), reinstalarPack(std::move(reinstalarPack))
        {
            this->accion("menus/bacan/abrir_valor"_i18n, brls::Key::A, [this] { this->seguir(); });
            this->tecla(brls::Key::DLEFT, [this] { this->foco = 0; });
            this->tecla(brls::Key::DRIGHT, [this] { this->foco = 1; });
        }

    protected:
        void pintar(const vista::Pincel& p) override
        {
            this->ayuda(brls::Key::A, this->foco ? "menus/vista/quitar"_i18n : "menus/bacan/abrir_valor"_i18n);
            p.izq(130.0f, 134.0f, "menus/nexus/q_titulo"_i18n, 30.0f, p.texto);
            p.izq(130.0f, 172.0f, "menus/nexus/q_sub"_i18n, 19.0f, p.tenue);

            p.caja(130.0f, 212.0f, 560.0f, 290.0f);
            p.rect(150.0f, 230.0f, 4.0f, 20.0f, 2.0f, p.acento);
            const int regular = brls::Application::getFontStash()->regular, titulos = vista::letraTitulos(p.vg);
            if (titulos >= 0) nvgFontFaceId(p.vg, titulos);
            p.izq(163.0f, 240.0f, "menus/nexus/q_quedan"_i18n, 21.0f, p.acento, 380.0f);
            nvgFontFaceId(p.vg, regular);
            p.der(668.0f, 241.0f, this->total == 1 ? "menus/nexus/q_juego"_i18n : fmt::format("menus/nexus/q_juegos"_i18n, this->total), 16.0f, p.tenue, 120.0f);
            float y = 286.0f;
            for (size_t i = 0; i < this->juegos.size(); ++i, y += 52.0f) {
                const auto& [nombre, bytes] = this->juegos[i];
                if (i) p.raya(152.0f, y - 26.0f, 516.0f);
                p.izq(152.0f, y, nombre.empty() ? "menus/nexus/q_sin_nombre"_i18n : nombre, 19.0f, nombre.empty() ? p.tenue : p.texto, 400.0f);
                if (bytes) p.der(668.0f, y, gb(bytes) + " GB", 17.0f, p.tenue, 110.0f);
            }
            if (this->total > this->juegos.size()) {
                p.raya(152.0f, y - 26.0f, 516.0f);
                p.izq(152.0f, y, fmt::format("menus/nexus/quitar_mas"_i18n, this->total - this->juegos.size()), 18.0f, p.tenue);
            }

            const struct { NVGcolor color; std::string titulo, texto; } filas[] = {
                {p.verde, "menus/nexus/q_1"_i18n, this->enSd}, {p.acento, "menus/nexus/q_2"_i18n, "menus/nexus/q_2b"_i18n}, {p.dorado, "menus/nexus/q_3"_i18n, "menus/nexus/q_3b"_i18n}};
            float fy = 212.0f;
            for (const auto& f : filas) {
                p.caja(710.0f, fy, 440.0f, 86.0f);
                p.punto(734.0f, fy + 30.0f, 6.0f, f.color);
                p.izq(752.0f, fy + 30.0f, f.titulo, 19.0f, f.color, 380.0f);
                p.izq(728.0f, fy + 60.0f, f.texto, 16.0f, p.claro, 404.0f);
                fy += 102.0f;
            }

            p.boton(433.0f, 588.0f, "menus/nexus/q_abrir"_i18n, this->foco == 0, 390.0f);
            p.rect(652.0f, 560.0f, 390.0f, 56.0f, 28.0f, vista::Pincel::suave(p.rojo, this->foco == 1 ? 0.24f : 0.13f));
            if (this->foco == 1) p.borde(646.0f, 554.0f, 402.0f, 68.0f, 34.0f, p.texto, 2.5f);
            p.centro(847.0f, 588.0f, "menus/nexus/q_quitar"_i18n, 21.0f, p.rojo, 360.0f);
            for (int i = 0; i < 2; ++i)
                this->toque(i ? 652.0f : 238.0f, 560.0f, 390.0f, 56.0f, [this, i] {
                    this->foco = i;
                    this->seguir();
                });
        }

    private:
        void seguir()
        {
            if (this->foco == 0) {
                brls::Application::popView(brls::ViewAnimation::FADE, [] { util::abrirAppInstalada(NRO, "Nexus Bacán"); });
                return;
            }
            const bool e = this->erista;
            auto r = this->reinstalarPack;
            brls::Application::popView(brls::ViewAnimation::FADE, [e, r] { volverAlNormal(e, r); });
        }

        const std::vector<std::pair<std::string, u64>> juegos;
        const size_t total;
        const std::string enSd;
        const bool erista;
        const std::function<bool(const std::string&)> reinstalarPack;
        int foco = 0;  // 0: abrir Nexus Bacán, 1: quitar
    };

    /* El nombre para mostrar: el del sistema, si no el que vio Nexus en el USB, y
       vacio si no se sabe (nombreJuego devuelve el ID, que no le dice nada a nadie). */
    std::string nombreVisible(u64 id, const std::map<u64, JuegoUsb>& usb)
    {
        std::string n = recortar(nombreJuego(id));
        if (!n.empty() && n != fmt::format("{:016X}", id)) return n;
        const auto it = usb.find(id);
        return it == usb.end() ? "" : recortar(it->second.nombre);
    }

    /* Nombre y tamaño de cada juego. El tamaño solo se puede leer con el USB puesto:
       se guarda para mostrarlo tambien sin el. Con `releer` en false solo se leen
       los que todavia no estaban guardados. */
    std::map<u64, std::pair<std::string, u64>> recordarJuegos(const std::vector<u64>& ids, bool releer)
    {
        const bool conUsb = leerEstado().conectado();
        const auto usb = juegosDelUsb();
        nlohmann::ordered_json j = fs::parseJsonFile(VISTOS_USB);
        if (!j.is_object()) j = nlohmann::ordered_json::object();
        const nlohmann::ordered_json antes = j;
        std::map<u64, std::pair<std::string, u64>> out;
        for (u64 id : ids) {
            const std::string clave = fmt::format("{:016X}", id);
            std::string nombre;
            u64 bytes = 0;
            if (const auto it = j.find(clave); it != j.end() && it->is_object()) {
                if (const auto n = it->find("nombre"); n != it->end() && n->is_string()) nombre = n->get<std::string>();
                if (const auto b = it->find("bytes"); b != it->end() && b->is_number_unsigned()) bytes = b->get<u64>();
            }
            if (releer || nombre.empty())
                if (const std::string n = nombreVisible(id, usb); !n.empty()) nombre = n;
            if (conUsb && (releer || !bytes))
                if (const u64 b = tamanoJuego(id)) bytes = b;
            out[id] = {nombre, bytes};
            if (!nombre.empty() || bytes) j[clave] = {{"nombre", nombre}, {"bytes", bytes}};
        }
        if (j != antes) {
            try {
                (void)j.dump();  // si algo no es texto valido, falla antes de abrir el archivo
                fs::writeJsonToFile(j, VISTOS_USB);
            }
            catch (...) {
                // Un nombre que no es texto valido: se muestra igual, solo no se guarda.
            }
        }
        return out;
    }

    void quitarNexus(bool erista, std::function<bool(const std::string&)> reinstalarPack)
    {
        const auto ids = juegosEnUsb();
        if (ids.empty()) {
            volverAlNormal(erista, reinstalarPack);
            return;
        }
        // Hasta cuatro con su tamaño (los que tienen nombre primero); si hay mas, tres y el resto contado.
        const auto vistos = recordarJuegos(ids, true);
        std::vector<std::pair<std::string, u64>> juegos;
        for (u64 id : ids) juegos.push_back(vistos.at(id));
        std::stable_partition(juegos.begin(), juegos.end(), [](const auto& j) { return !j.first.empty(); });
        if (juegos.size() > 4) juegos.resize(3);
        s64 libre = -1;
        fs::getFreeStorageSD(libre);
        const std::string enSd = libre >= 0 ? fmt::format("menus/nexus/q_1b"_i18n, gb(libre)) : "menus/nexus/q_1c"_i18n;
        vista::abrir("menus/nexus/quitar"_i18n, new PaginaQuitar(std::move(juegos), ids.size(), enSd, erista, reinstalarPack));
    }

    // El catalogo puede decir con que packs se probo Nexus ("packs": [...]); sin esa lista, cualquiera.
    bool packProbado(const nlohmann::ordered_json& datos, const std::string& clave)
    {
        const auto lista = datos.find("packs");
        if (lista == datos.end() || !lista->is_array()) return true;
        for (const auto& p : *lista)
            if (p.is_string() && p.get<std::string>() == clave) return true;
        return false;
    }

}  // namespace

NexusTab::Reponer NexusTab::planReponer(const nlohmann::ordered_json& nxlinks, const nlohmann::ordered_json& packVersions,
                                        const std::string& packName, const std::string& packKey)
{
    Reponer plan;
    /* Tenia Nexus: su registro sigue en /config (el pack no lo borra) con una
       version. Si se quito desde «Volver al pack normal», el registro no esta. */
    plan.tenia = existe(REGISTRO) && !texto(registro(), "version").empty();
    if (!plan.tenia) return plan;

    const char* clave = nxlinks.is_object() && nxlinks.contains("nexus_bacan_2") && nxlinks["nexus_bacan_2"].is_object() ? "nexus_bacan_2" : "nexus_bacan";
    const nlohmann::ordered_json datos = nxlinks.is_object() && nxlinks.contains(clave) ? nxlinks[clave] : nlohmann::ordered_json::object();
    plan.url = texto(datos, "url");
    plan.fecha = packVersion::published(packVersions, claveDe(plan.url)).date;
    if (plan.url.empty() || plan.fecha.empty()) {
        plan.motivo = "menus/nexus/reponer_sin_catalogo"_i18n;
        return plan;
    }
    // 1) El firmware de la consola tiene que estar en la lista de Nexus.
    if (!firmwareCompatible(datos, firmware())) {
        plan.motivo = fmt::format("menus/nexus/reponer_fw"_i18n, firmware());
        return plan;
    }
    /* 2) El Atmosphère del pack nuevo tiene que ser el mismo con el que se armo
       Nexus: el zip trae su propio package3, y uno de otra version encima de un
       pack para un firmware nuevo podria dejar la consola sin arrancar. El del
       pack sale de su nombre en el catalogo («... · AMS 1.12.2»). */
    const std::string amsPack = amsDePack(packName);
    const std::string amsNexus = texto(datos, "atmosphere");
    if (amsPack.empty() || amsNexus.empty() || amsPack != amsNexus) {
        plan.motivo = fmt::format("menus/nexus/reponer_ams"_i18n, amsPack.empty() ? "?" : amsPack, amsNexus.empty() ? "?" : amsNexus);
        return plan;
    }
    // 3) Si el catalogo limita los packs probados, el nuevo tiene que estar.
    if (!packProbado(datos, packKey)) {
        plan.motivo = "menus/nexus/pack_no_probado"_i18n;
        return plan;
    }
    plan.puede = true;
    return plan;
}

std::string NexusTab::amsDePack(const std::string& nombre)
{
    std::smatch m;
    static const std::regex re(R"(AMS\s*([0-9]+(?:\.[0-9]+)+))", std::regex::icase);
    return std::regex_search(nombre, m, re) ? m[1].str() : "";
}

bool NexusTab::conOverclock() { return packConOverclock(); }

bool NexusTab::pasarAjustesHoc(const std::string& desde, const std::string& hacia) { return ::pasarAjustesHoc(desde, hacia); }

std::string NexusTab::reponer(const Reponer& plan)
{
    util::downloadArchive(plan.url, contentType::custom);
    std::string error = acople::tomarError();
    if (!error.empty()) return error;
    // Lo que se puede saber antes de tocar nada; de ahi en mas ya hay respaldo.
    if (!util::isArchive(CUSTOM_FILENAME)) return util::getErrorMessage(STATUS_INCOMPLETE_DOWNLOAD);
    if (!extract::hayEspacioPara(CUSTOM_FILENAME)) return util::getErrorMessage(STATUS_NO_SPACE);
    extraerNexus(plan.url, plan.fecha, std::make_shared<std::string>(), true);
    error = acople::tomarError();
    if (error.empty()) return error;
    /* Quedo a medias sobre un pack recien puesto: vuelve lo del pack, para no
       arrancar con archivos de los dos. */
    const nlohmann::ordered_json reg = registro();
    for (const char* p : PISADOS) {
        const std::string copia = std::string(RESPALDO) + (p + 1);
        if (existe(copia)) {
            if (!acople::deshacer(copia, p)) error += " (" + std::string(p) + ")";
        }
        else if (reg.contains("respaldo") && reg["respaldo"].is_object() && !reg["respaldo"].value(p, true)) std::filesystem::remove(p);
    }
    ponerUsbEnIni(false);
    ponerLoaderEnHekate(false);
    std::filesystem::remove(KIP_NEXUS);
    return error;
}

void NexusTab::aplicarPrueba(nlohmann::ordered_json& nxlinks)
{
    /* Nexus 1.4.0+ se publica en otra entrada del catálogo («nexus_bacan_2»):
       las versiones viejas de esta app no saben poner el loader de Nexus en
       hekate_ipl.ini y siguen viendo la 1.3.0 en «nexus_bacan». */
    if (nxlinks.is_object() && nxlinks.contains("nexus_bacan_2") && nxlinks["nexus_bacan_2"].is_object() &&
        !texto(nxlinks["nexus_bacan_2"], "url").empty())
        nxlinks["nexus_bacan"] = nxlinks["nexus_bacan_2"];
    constexpr const char PRUEBA[] = "/config/aio-switch-updater/nexus_bacan_prueba.json";
    if (!existe(PRUEBA)) return;
    const nlohmann::ordered_json j = fs::parseJsonFile(PRUEBA);
    if (!j.is_object()) return;
    if (!nxlinks.is_object()) nxlinks = nlohmann::ordered_json::object();
    nxlinks["nexus_bacan"] = j;
}

bool NexusTab::available(const nlohmann::ordered_json& nxlinks)
{
    return nxlinks.is_object() && nxlinks.contains("nexus_bacan") && nxlinks["nexus_bacan"].is_object() &&
           !texto(nxlinks["nexus_bacan"], "url").empty();
}

bool NexusTab::instalado()
{
    return iniTieneUsb() && (existe(REGISTRO) || existe(NRO));
}

bool NexusTab::necesitaAtencion(const nlohmann::ordered_json& nxlinks, const nlohmann::ordered_json& packVersions)
{
    if (!available(nxlinks) || !existe(REGISTRO)) return false;
    if (!iniTieneUsb()) return true;  // el pack normal lo quito al actualizarse
    const nlohmann::ordered_json reg = registro();
    const std::string publicada = packVersion::published(packVersions, claveDe(texto(nxlinks["nexus_bacan"], "url"))).date;
    // Sobre el pack de overclock sin la version con HOC, y ya hay una publicada.
    if (packConOverclock() && !reg.value("oc", false) && nxlinks["nexus_bacan"].value("oc", false)) return true;
    return !publicada.empty() && texto(reg, "version") != publicada;
}

NexusTab::NexusTab(const nlohmann::ordered_json& nxlinks, const nlohmann::ordered_json& packVersions,
                   std::function<bool(const std::string&)> reinstalarPack)
    : brls::List(), nxlinks(nxlinks), packVersions(packVersions), reinstalarPack(std::move(reinstalarPack))
{
    this->firma = firmaActual();
    this->armar();
}

std::string NexusTab::firmaActual()
{
    const nlohmann::ordered_json reg = registro();
    return fmt::format("{}|{}|{}|{}|{}|{}|{}", iniTieneUsb(), existe(NRO), existe(NRO) && fwd::exists(NRO), texto(reg, "version"),
                       reg.value("oc", false), juegosEnUsb().size(), leerEstado().conectado());
}

bool NexusTab::recargar()
{
    const std::string ahora = firmaActual();
    if (ahora == this->firma) return false;
    this->firma = ahora;
    this->clear(true);
    this->armar();
    return true;
}

bool NexusTab::novedad()
{
    // Se conecto o se saco el USB con la pagina a la vista: cambian los botones.
    if (ahoraMs() - this->mirado < 3000) return false;
    this->mirado = ahoraMs();
    return leerEstado().conectado() != this->conectadoAlArmar;
}

NVGcolor NexusTab::colorTitulos() { return violeta(); }

void NexusTab::armar()
{
    this->conectadoAlArmar = leerEstado().conectado();
    if (this->conectadoAlArmar) recordarJuegos(juegosEnUsb(), false);
    const nlohmann::ordered_json& packVersions = this->packVersions;
    const auto reinstalarPack = this->reinstalarPack;
    const nlohmann::ordered_json& datos = this->nxlinks["nexus_bacan"];
    const std::string url = texto(datos, "url");
    /* Solo en el modo de prueba (nexus_bacan_prueba.json en la SD): un zip
       local en vez del publicado. El catalogo publicado nunca trae esta clave. */
    const std::string zipLocal = texto(datos, "zip_local");
    const std::string publicada = packVersion::published(packVersions, claveDe(url)).date;
    const bool erista = util::isErista();
    const nlohmann::ordered_json reg = registro();
    const bool hayRegistro = existe(REGISTRO);
    const bool usbEnIni = iniTieneUsb();
    // Puesto a mano (sin registro de la app) tambien cuenta: el USB encendido y la app en la SD.
    const bool activo = usbEnIni && (hayRegistro || existe(NRO));
    const std::string fw = firmware();
    const bool fwOk = firmwareCompatible(datos, fw);
    const bool conAms = CurrentCfw::running_cfw == CFW::ams;
    // El zip publicado trae la version para el pack de overclock.
    const bool zipConOc = datos.is_object() && datos.value("oc", false);

    const std::string clavePack = packVersion::current();
    const bool overclock = packConOverclock();
    const bool ocBloquea = overclock && !zipConOc;
    const bool packOk = packProbado(datos, clavePack);
    /* Lo que impide instalar, en el orden en que conviene decirlo. Vacio = se puede. */
    auto bloqueo = [conAms, fwOk, ocBloquea, packOk, erista]() -> std::string {
        if (!conAms) return "menus/nexus/sin_ams"_i18n;
        if (!fwOk) return "menus/nexus/fw_no"_i18n;
        if (ocBloquea) return "oc";
        if (!packOk) return "menus/nexus/pack_no_probado"_i18n;
        /* En Mariko la instalación termina al reiniciar con el payload de AIO, que el
           chip carga desde /payload.bin: sin ese archivo quedaría a medias. */
        if (!erista && !existe(MARIKO_PAYLOAD_PATH)) return "menus/errors/mariko_payload_missing"_i18n;
        return "";
    };
    /* Sin nuestro pack instalado desde la app no sabemos qué trae la SD: se
       avisa y se deja elegir entre seguir igual o volver a instalarlo primero. */
    /* Puesto a mano (de MediaFire) no queda registro: si el hekate_ipl.ini tiene
       nuestras entradas de arranque, se toma como nuestro y no se avisa. */
    const auto pareceNuestro = []() {
        std::ifstream ini(HEKATE_IPL_PATH);
        std::stringstream c;
        c << ini.rdbuf();
        const std::string t = c.str();
        return t.find("[SEMI-STOCK CFW]") != std::string::npos && t.find("[EMUNAND CFW]") != std::string::npos;
    };
    const bool sinPackOqb = clavePack.empty() && !pareceNuestro();
    /* Si tiene OpenPak, Nexus lo pisa: el plan para volver a ponerlo se mira al
       instalar (solo su parte del catalogo, que entero pesa cerca de 1 MB). */
    nlohmann::ordered_json deOpenPak = nlohmann::ordered_json::object();
    if (this->nxlinks.is_object() && this->nxlinks.contains("openpak")) deOpenPak["openpak"] = this->nxlinks["openpak"];
    const auto planOpenPak = [deOpenPak, ams = texto(datos, "atmosphere")]() { return openpakOqb::planReponer(deOpenPak, ams); };
    auto intentar = [bloqueo, url, publicada, erista, zipLocal, reinstalarPack, sinPackOqb, clavePack, planOpenPak]() {
        const std::string b = bloqueo();
        /* Nexus se publica probado con el pack al día (Atmosphère, hekate y su
           emummc van juntos): sobre un pack viejo es probable que la emuNAND no
           arranque. Sin conexión no se sabe y no se avisa. */
        std::string pendiente;
        if (b.empty() && !clavePack.empty()) {
            const std::string publicadaPack = packVersion::published(packVersion::fetchPublished(), clavePack).date;
            const std::string instaladaPack = packVersion::installed(clavePack);
            if (!publicadaPack.empty() && !instaladaPack.empty() && instaladaPack.substr(0, 10) < publicadaPack.substr(0, 10))
                pendiente = publicadaPack;
        }
        if (b == "oc") ofrecerPackNormal(reinstalarPack);
        else if (!b.empty()) aviso(b);
        else if (!pendiente.empty()) {
            VentanaAviso* d = new VentanaAviso("menus/nexus/pack_pendiente"_i18n);
            d->addButton("menus/nexus/pack_pendiente_actualizar"_i18n, [d, reinstalarPack, clavePack](brls::View*) {
                d->close([reinstalarPack, clavePack] {
                    if (!reinstalarPack || !reinstalarPack(clavePack)) aviso("menus/nexus/pack_oc_manual"_i18n);
                });
            });
            d->addButton("menus/nexus/sin_pack_igual"_i18n, [d, url, publicada, erista, planOpenPak, zipLocal](brls::View*) {
                d->close([url, publicada, erista, planOpenPak, zipLocal]() { instalar(url, publicada, erista, planOpenPak(), zipLocal, true); });
            });
            d->setCancelable(true);
            d->open();
        }
        else if (sinPackOqb) {
            VentanaAviso* d = new VentanaAviso("menus/nexus/sin_pack_oqb"_i18n);
            d->addButton("menus/nexus/sin_pack_atras"_i18n, [d](brls::View*) { d->close(); });
            d->addButton("menus/nexus/sin_pack_igual"_i18n, [d, url, publicada, erista, planOpenPak, zipLocal](brls::View*) {
                d->close([url, publicada, erista, planOpenPak, zipLocal]() { instalar(url, publicada, erista, planOpenPak(), zipLocal, true); });
            });
            d->setCancelable(true);
            d->open();
        }
        else instalar(url, publicada, erista, planOpenPak(), zipLocal);
    };

    if (!activo) {
        /* Sin Nexus: que hace con el boton al lado; o, si un pack lo apago, la
           franja para reactivarlo. Despues, si la consola sirve. */
        if (hayRegistro && !usbEnIni) {
            const size_t n = juegosEnUsb().size();
            this->addView(new Franja("menus/nexus/franja_desactivado"_i18n,
                                     n ? fmt::format("menus/nexus/franja_desactivado_resto"_i18n, n) : "menus/nexus/franja_desactivado_resto_sin"_i18n, true));
            PackListItem* re = new PackListItem("menus/nexus/reactivar_boton"_i18n);
            re->setWarningValue(" ");
            re->getClickEvent()->subscribe([intentar](brls::View*) { intentar(); });
            this->addView(re);
        }
        else {
            const std::string tam = texto(datos, "tamano");
            this->addView(new Presentacion(tam.empty() ? "menus/nexus/respaldo_nota_sin"_i18n : fmt::format("menus/nexus/respaldo_nota"_i18n, tam)));
            PackListItem* inst = new PackListItem("menus/nexus/instalar"_i18n);
            inst->setWarningValue(" ");
            inst->getClickEvent()->subscribe([intentar](brls::View*) { intentar(); });
            this->addView(inst);
        }

        // Tu consola, como en la maqueta: etiqueta, valor y detalle; el icono dice si sirve.
        this->addView(new HeaderOqb("menus/nexus/tu_consola"_i18n));
        // «OQB-HATS-PACK-OC-23.0.zip» -> «OQB HATS OC 23.0».
        std::string nombrePack = clavePack.substr(0, clavePack.rfind(".zip"));
        if (const auto q = nombrePack.find("PACK-"); q != std::string::npos) nombrePack.erase(q, 5);
        std::replace(nombrePack.begin(), nombrePack.end(), '-', ' ');
        const std::string detallePack = !packOk ? "menus/nexus/pack_no_probado_corto"_i18n
                                        : overclock ? (zipConOc ? "menus/nexus/pack_oc_corto"_i18n : "menus/nexus/pack_oc_falta_corto"_i18n)
                                                    : "menus/nexus/probado"_i18n;
        this->addView(new Requisitos({
            {fmt::format("menus/nexus/r_firmware"_i18n, fw.empty() ? "?" : fw), fwOk ? "menus/nexus/probado"_i18n : "menus/nexus/todavia_no"_i18n, fwOk ? 1 : 0},
            {nombrePack.empty() ? "menus/nexus/pack_desconocido"_i18n : nombrePack, detallePack,
             conAms && !ocBloquea && packOk ? 1 : 0},
            {"menus/nexus/r_disco"_i18n, "menus/nexus/req_disco_sub"_i18n, -1},
        }));
    }
    else {
        /* Avisos arriba de todo, como franja con su boton. */
        if (overclock && !reg.value("oc", false)) {
            this->addView(new Franja("menus/nexus/franja_oc"_i18n, "menus/nexus/franja_oc_resto"_i18n, true));
            PackListItem* re = new PackListItem(zipConOc ? "menus/nexus/reinstalar_boton"_i18n : "menus/nexus/pack_oc_instalar"_i18n);
            re->setWarningValue(" ");
            if (zipConOc) re->getClickEvent()->subscribe([intentar](brls::View*) { intentar(); });
            else re->getClickEvent()->subscribe([reinstalarPack](brls::View*) { ofrecerPackNormal(reinstalarPack); });
            this->addView(re);
        }
        else if (!publicada.empty() && texto(reg, "version") != publicada) {
            this->addView(new Franja("menus/nexus/franja_nueva"_i18n, "menus/nexus/franja_nueva_resto"_i18n, false));
            PackListItem* nueva = new PackListItem("menus/nexus/actualizar_boton"_i18n);
            nueva->setWarningValue(" ");
            nueva->getClickEvent()->subscribe([intentar](brls::View*) { intentar(); });
            this->addView(nueva);
        }

        /* Tu USB y la SD, con lo de todos los dias dentro de la tarjeta: Abrir
           Nexus Bacán siempre y Expulsar si el USB esta conectado. */
        TarjetaUsb* tarjeta = new TarjetaUsb();
        this->addView(tarjeta);
        PackListItem* abrir = new PackListItem("menus/nexus/abrir"_i18n);
        abrir->setWarningValue(" ");  // el boton relleno: lo principal
        abrir->getClickEvent()->subscribe([intentar](brls::View*) {
            if (existe(NRO)) util::abrirAppInstalada(NRO, "Nexus Bacán");
            else intentar();
        });
        this->addView(abrir);
        if (tarjeta->conectado()) {
            brls::ListItem* eject = new brls::ListItem("menus/nexus/expulsar_corto"_i18n);
            eject->getClickEvent()->subscribe([](brls::View*) { expulsar(); });
            this->addView(eject);
        }

        // Lo instalado, de un vistazo.
        const Estado est = leerEstado();
        std::vector<std::pair<std::string, bool>> items = {
            {"menus/nexus/est_ams"_i18n, est.archivo},
            {"menus/nexus/est_app"_i18n, existe(NRO)},
            {"menus/nexus/est_acceso"_i18n, existe(NRO) && fwd::exists(NRO)},
            {"menus/nexus/est_overlay"_i18n, existe(OVL) && existe(ULTRAHAND)},
        };
        if (overclock) items.push_back({"menus/nexus/est_oc"_i18n, reg.value("oc", false)});
        this->addView(new FilaEstado(items));

        // Lo de vez en cuando.
        this->addView(new HeaderOqb("menus/nexus/mantenimiento"_i18n, 3));
        PackListItem* re = new PackListItem("menus/nexus/reinstalar_corto"_i18n, "", "menus/nexus/reinstalar_sub2"_i18n);
        re->getClickEvent()->subscribe([intentar](brls::View*) { intentar(); });
        this->addView(re);
        if (existe(NRO)) {
            /* Sin acceso: crearlo (en dorado). Con acceso: rehacerlo con el ícono y el nombre actuales. */
            const bool tiene = fwd::exists(NRO);
            PackListItem* acceso = new PackListItem(tiene ? "menus/nexus/acceso_rehacer2"_i18n : "menus/nexus/acceso_crear"_i18n, "",
                                                    tiene ? "menus/nexus/acceso_rehacer_sub2"_i18n : "menus/nexus/acceso_crear_sub"_i18n);
            if (!tiene) acceso->setWarningValue("menus/nexus/falta"_i18n);
            acceso->getClickEvent()->subscribe([](brls::View*) {
                brls::StagedAppletFrame* frame = new MarcoEtapas();
                frame->setTitle("menus/nexus/acceso"_i18n);
                auto mensaje = std::make_shared<std::string>();
                frame->addStage(new WorkerPage(frame, "menus/apps/forwarder_creating"_i18n, [mensaje]() {
                    const Result rc = crearAcceso();
                    *mensaje = R_SUCCEEDED(rc) ? "menus/nexus/acceso_listo"_i18n : fmt::format("menus/apps/forwarder_error"_i18n, fwd::resultToString(rc));
                    ProgressEvent::instance().setStep(ProgressEvent::instance().getMax());
                }));
                frame->addStage(new ConfirmPage_Deferred(frame, mensaje));
                brls::Application::pushView(frame);
            });
            this->addView(acceso);
        }
        PackListItem* quitar = new PackListItem("menus/nexus/quitar"_i18n, "", "menus/nexus/quitar_sub"_i18n);
        quitar->setPeligro(true);
        quitar->getClickEvent()->subscribe([erista, reinstalarPack](brls::View*) { quitarNexus(erista, reinstalarPack); });
        this->addView(quitar);
    }

    this->addView(new HeaderOqb("menus/nexus/ayuda"_i18n, 3));
    brls::ListItem* guia = new brls::ListItem("menus/nexus/guia"_i18n, "", "menus/nexus/guia_sub2"_i18n);
    const nlohmann::ordered_json copia = datos;
    guia->getClickEvent()->subscribe([copia](brls::View*) { abrirGuia(copia); });
    this->addView(guia);

    brls::ListItem* falla = new brls::ListItem("menus/nexus/si_falla"_i18n, "", "menus/nexus/si_falla_sub"_i18n);
    falla->getClickEvent()->subscribe([](brls::View*) { vista::abrir("menus/nexus/falla_ventana"_i18n, new SiFalla()); });
    this->addView(falla);

    brls::ListItem* diag = new brls::ListItem("menus/nexus/soporte"_i18n, "", "menus/nexus/soporte_sub"_i18n);
    diag->getClickEvent()->subscribe([](brls::View*) {
        abrirEnviarSoporte("OQB Updater", diagnostico, NexusTab::diagnosticoIncluye());
    });
    this->addView(diag);
}

std::string NexusTab::subtitulo()
{
    if (!instalado()) return "menus/nexus/subtitulo"_i18n;
    const nlohmann::ordered_json reg = registro();
    const std::string v = texto(reg, "version");
    if (v.empty()) return "menus/nexus/subtitulo"_i18n;
    return fmt::format(reg.value("oc", false) ? "menus/nexus/version_sub_oc"_i18n : "menus/nexus/version_sub"_i18n, v);
}

std::string NexusTab::diagnosticoSoporte() { return diagnostico(); }

std::vector<std::string> NexusTab::diagnosticoIncluye()
{
    return {"menus/soporte/inc_versiones"_i18n, "menus/soporte/inc_registros"_i18n, "menus/soporte/inc_juegos"_i18n,
            "menus/soporte/inc_modulos"_i18n};
}
