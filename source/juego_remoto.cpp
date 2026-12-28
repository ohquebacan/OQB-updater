#include "juego_remoto.hpp"

#include <minizip/unzip.h>
#include <switch.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include "deep_clean.hpp"
#include "actividad.hpp"
#include "como_conectarse.hpp"
#include "confirm_page.hpp"
#include "constants.hpp"
#include "current_cfw.hpp"
#include "download.hpp"
#include "extract.hpp"
#include "fs.hpp"
#include "nexus_tab.hpp"
#include "oqb_theme.hpp"
#include "pack_version.hpp"
#include "paginas_comunes.hpp"
#include "progress_event.hpp"
#include "remoto_dibujo.hpp"
#include "utils.hpp"
#include "ventana_aviso.hpp"
#include "vista_oqb.hpp"
#include "worker_page.hpp"

namespace i18n = brls::i18n;
using namespace i18n::literals;
using namespace remoto;

namespace {
    constexpr const char ZIP[] = "/config/aio-switch-updater/remoteplay.zip";
    constexpr const char REGISTRO[] = "/config/aio-switch-updater/remoteplay.json";
    constexpr const char AJUSTES[] = "/config/nxremoteplay/";
    constexpr const char ENCENDIDO[] = "/config/nxremoteplay/hosting_enabled.txt";
    constexpr const char REDES[] = "/config/nxremoteplay/networks.txt";
    constexpr const char REDES_URL[] = "https://ohquebacan.github.io/NX-Remote-Play/redes.txt";
    constexpr const char PREFIJO[] = "Switch SD Card Files/";  // la carpeta del zip que va a la raíz
    constexpr const char MODULO[] = "/atmosphere/contents/4E5852656D6F7465/exefs.nsp";
    constexpr const char NRO[] = "NX-Remote-Play.nro";

    // Lo que trae la 1.0.0-beta.2: para quitarlo si se instaló a mano (sin registro).
    const std::vector<std::string> ARCHIVOS = {
        "/atmosphere/contents/4E5852656D4D656D/exefs.nsp",
        "/atmosphere/contents/4E5852656D6F7465/exefs.nsp",
        "/atmosphere/contents/4E5852656D6F7465/flags/boot2.flag",
        "/atmosphere/exefs_patches/am/0163E6B41B7F5A38437978BF6215A56539511470000000000000000000000000.ips",
        "/atmosphere/exefs_patches/am/93C0B7CC723C922159DD6E1FF4BD2C7C1E08E736000000000000000000000000.ips",
        "/atmosphere/exefs_patches/am/A8069068BE60FC5C27943C565A3C62F166ABF691000000000000000000000000.ips",
        "/atmosphere/exefs_patches/am/B337F7C5AD53E55F3D920FCD394B4DE7C3B7D606000000000000000000000000.ips",
        "/atmosphere/exefs_patches/nxrp_apm_boost/06F8CC6BBDB9DA891D87173C0022811740B8C11E.ips",
        "/atmosphere/exefs_patches/nxrp_apm_boost/62BED3941FFE703C4C0104B5AA97930B9B9A6CC4.ips",
        "/atmosphere/exefs_patches/nxrp_logical_dock/01897CC8A530DB9AEC18A2B4148CE2F0A26A6D39.ips",
        "/atmosphere/exefs_patches/nxrp_logical_dock/2EAC440B206D0026A7CFBA2320BA92F98CB82556.ips",
        "/switch/NX-Remote-Play.nro",
    };

    // Nuestra versión: la oficial con el módulo recompilado para 23.6.
    struct Paquete {
        std::string version = "1.0.0-beta.2-oqb.9";
        std::string url = "https://github.com/ohquebacan/NX-Remote-Play/releases/download/v1.0.0-beta.2%2Boqb.9/NX-Remote-Play-Switch.zip";
        std::string sha256 = "8b92a8c7b625c495dd8b5beb5fefd09337b817b2afc1b60e5ecbfa9ca41779a4";
        std::vector<std::string> firmwares = {"23.0.1", "23.5.0", "23.6.0"};  // en los que arranca
    };

    /* Los módulos comparten 608 hilos del sistema, y con varios encendidos casi no
       queda ninguno: al abrir un juego mientras se transmite, la consola se cae.
       Se apagan sin borrar nada: solo se les quita el arranque. */
    constexpr const char EMUIIBO[] = "/atmosphere/contents/0100000000000352/flags/boot2.flag";
    constexpr const char MISSION[] = "/atmosphere/contents/010000000000BD00/flags/boot2.flag";

    /* Desde la oqb.8 un teléfono entra directo a la consola. Antes hacía falta una Mac
       o PC en el medio. Sin registro (instalado a mano) no se sabe: cuenta como vieja. */
    bool entraTelefono(const std::string& version)
    {
        constexpr const char MARCA[] = "oqb.";
        const size_t i = version.rfind(MARCA);
        return i != std::string::npos && std::atoi(version.c_str() + i + sizeof(MARCA) - 1) >= 8;
    }

    // Se instaló, actualizó o quitó en esta sesión: hace falta reiniciar.
    bool pendiente = false;

    bool existe(const std::string& ruta)
    {
        std::error_code ec;
        return std::filesystem::exists(ruta, ec);
    }

    Paquete paqueteDe(const nlohmann::ordered_json& nxlinks)
    {
        Paquete p;
        const auto it = nxlinks.find("remoteplay");
        if (it == nxlinks.end() || !it->is_object()) return p;
        const auto texto = [&it](const char* k) { return it->contains(k) && (*it)[k].is_string() ? (*it)[k].get<std::string>() : std::string(); };
        const std::string version = texto("version"), url = texto("url"), sha = util::lowerCase(texto("sha256"));
        // Completo o nada: una URL con la suma de otro archivo no se instalaría nunca.
        if (version.empty() || url.empty() || sha.size() != 64) return p;
        p.version = version;
        p.url = url;
        p.sha256 = sha;
        p.firmwares.clear();
        if (it->contains("firmwares") && (*it)["firmwares"].is_array())
            for (const auto& f : (*it)["firmwares"])
                if (f.is_string()) p.firmwares.push_back(f.get<std::string>());
        return p;
    }

    std::string firmware()
    {
        SetSysFirmwareVersion fw{};
        return R_SUCCEEDED(setsysGetFirmwareVersion(&fw)) ? fw.display_version : "";
    }

    // ---- El servicio del sysmodule ----

    enum EstadoRed : u32 { Esperando, Pidiendo, Registrado, Error, Apagado };

    // La respuesta de la orden 104 y la de la 109 (HostingSnapshot.h y ViewersWire.h).
    struct Codigos {
        u32 estado;
        char id[6];
        char clave[6];
        char error[48];
        u32 avisoSegundos;
        char aviso[96];
    };
    static_assert(sizeof(Codigos) == 164);
    struct Conectado {
        s32 presente, lugar, tipo;
        u32 segundos;
        char nombre[97];
        u8 permisos;
        u8 relleno[2];
    };
    static_assert(sizeof(Conectado) == 116);
    struct Persona {
        u32 lugar = 0, segundos = 0;
        bool internet = false;
        std::string nombre;
    };

    class Servicio
    {
    public:
        ~Servicio() { this->cerrar(); }
        void cerrar()
        {
            if (this->abierto) serviceClose(&this->s);
            this->abierto = false;
        }
        bool conectar()
        {
            if (this->abierto) return true;
            // smGetService espera para siempre si el servicio no existe: primero se pregunta.
            if (!CurrentCfw::hayServicio("nxremote")) return false;
            this->abierto = R_SUCCEEDED(smGetService(&this->s, "nxremote"));
            return this->abierto;
        }
        bool leer(Codigos& c)
        {
            if (!this->conectar()) return false;
            if (R_FAILED(serviceDispatchOut(&this->s, 104, c))) {
                this->cerrar();
                return false;
            }
            c.id[5] = c.clave[5] = c.error[47] = c.aviso[95] = 0;
            return true;
        }
        std::vector<Persona> conectados()
        {
            std::vector<Persona> out;
            for (u32 i = 0; i < 3 && this->abierto; ++i) {
                Conectado c{};
                if (R_FAILED(serviceDispatchInOut(&this->s, 109, i, c))) break;
                c.nombre[96] = 0;
                if (c.presente) out.push_back({i, c.segundos, c.tipo == 1, c.nombre[0] ? c.nombre : t("sin_nombre")});
            }
            return out;
        }
        bool encender(bool si)
        {
            const u32 v = si;
            return this->conectar() && R_SUCCEEDED(serviceDispatchIn(&this->s, 106, v));
        }
        /* El módulo contesta con un error tanto si no pudo como si le faltan hilos a la consola:
           esto último lo dice en su aviso (PunchWake_RoomRefused, desde la oqb.7). */
        bool sinEspacio()
        {
            Codigos c{};
            return this->leer(c) && std::string(c.aviso).rfind("The console is too busy", 0) == 0;
        }
        // Cierra su sesión; el módulo no lo deja volver por un minuto.
        bool sacar(u32 lugar) { return this->conectar() && R_SUCCEEDED(serviceDispatchIn(&this->s, 110, lugar)); }
        bool codigosNuevos() { return this->conectar() && R_SUCCEEDED(serviceDispatch(&this->s, 105)); }

    private:
        Service s{};
        bool abierto = false;
    };

    // ---- Instalar y quitar ----

    nlohmann::ordered_json registro()
    {
        if (!existe(REGISTRO)) return nlohmann::ordered_json::object();
        auto j = fs::parseJsonFile(REGISTRO);
        return j.is_object() ? j : nlohmann::ordered_json::object();
    }

    std::vector<std::string> lista(const nlohmann::ordered_json& reg, const char* clave)
    {
        std::vector<std::string> out;
        if (reg.contains(clave) && reg[clave].is_array())
            for (const auto& a : reg[clave])
                if (a.is_string()) out.push_back(a.get<std::string>());
        return out;
    }

    // Dónde quedó la app: el usuario puede tenerla en su propia carpeta. "" si no está.
    std::string rutaApp()
    {
        const std::string ruta = util::resolveNroDestination(NRO);
        return existe(ruta) ? ruta : "";
    }

    bool sumaCorrecta(const std::string& ruta, const std::string& esperada)
    {
        FILE* f = std::fopen(ruta.c_str(), "rb");
        if (!f) return false;
        Sha256Context ctx;
        sha256ContextCreate(&ctx);
        std::vector<u8> buf(256 * 1024);
        size_t n;
        while ((n = std::fread(buf.data(), 1, buf.size(), f)) > 0) sha256ContextUpdate(&ctx, buf.data(), n);
        const bool leido = !std::ferror(f);
        std::fclose(f);
        u8 h[SHA256_HASH_SIZE];
        sha256ContextGetHash(&ctx, h);
        std::string hex;
        for (const u8 b : h) hex += fmt::format("{:02x}", b);
        return leido && hex == esperada;
    }

    // Los archivos del zip, con su ruta en la SD.
    std::vector<std::string> archivosDelZip(const std::string& ruta)
    {
        std::vector<std::string> out;
        unzFile z = unzOpen(ruta.c_str());
        if (!z) return out;
        const std::string prefijo = PREFIJO;
        for (int r = unzGoToFirstFile(z); r == UNZ_OK; r = unzGoToNextFile(z)) {
            char nombre[0x301] = "";
            if (unzGetCurrentFileInfo(z, nullptr, nombre, sizeof(nombre) - 1, nullptr, 0, nullptr, 0) != UNZ_OK) break;
            const std::string n = nombre;
            if (n.rfind(prefijo, 0) == 0 && n.back() != '/') out.push_back("/" + n.substr(prefijo.size()));
        }
        unzClose(z);
        return out;
    }

    /* Borra esos archivos y las carpetas que queden vacías. exefs_patches/am la
       comparten otros parches: por eso va archivo por archivo. */
    bool borrar(const std::vector<std::string>& archivos)
    {
        bool bien = true;
        for (const std::string& a : archivos) {
            const std::string app = std::string(APP_PATH) + NRO;
            const std::string ruta = a == app ? rutaApp() : a;
            if (ruta.empty()) continue;
            std::error_code ec;
            std::filesystem::remove(ruta, ec);
            if (existe(ruta)) {
                bien = false;
                continue;
            }
            for (auto dir = std::filesystem::path(ruta).parent_path(); ; dir = dir.parent_path()) {
                const std::string d = dir.string();
                if (d == "/atmosphere/contents" || d == "/atmosphere/exefs_patches" || d == "/switch" || d.size() < 2) break;
                std::error_code e1, e2;
                if (!std::filesystem::is_empty(dir, e1) || e1 || !std::filesystem::remove(dir, e2)) break;
            }
        }
        return bien;
    }

    // Lo instalado, sin los parches que ya estaban antes de instalarlo.
    std::vector<std::string> instalados()
    {
        const auto reg = registro();
        std::vector<std::string> todos = lista(reg, "archivos");
        if (todos.empty()) todos = ARCHIVOS;
        const auto previos = lista(reg, "previos");
        std::erase_if(todos, [&previos](const std::string& a) { return std::find(previos.begin(), previos.end(), a) != previos.end(); });
        return todos;
    }

    void apagar(nlohmann::ordered_json& reg, const char* bandera)
    {
        std::error_code ec;
        if (!std::filesystem::remove(bandera, ec) || existe(bandera)) return;
        auto apagados = lista(reg, "apagados");
        if (std::find(apagados.begin(), apagados.end(), bandera) == apagados.end()) apagados.push_back(bandera);
        reg["apagados"] = apagados;
    }

    /* El pack de overclock usa más hilos que el normal (Horizon OC 8, sys-clk 2, y
       trae SaltyNX): con Remote Play, emuiibo y Mission Control a la vez no alcanzan
       y la consola se cae con el error 0034. Se anotan aparte de «apagados», que es
       lo que se eligió al instalar: con el pack normal, estos vuelven. */
    bool apagarPorOverclock(nlohmann::ordered_json& reg)
    {
        const auto elegidos = lista(reg, "apagados");
        auto porOc = lista(reg, "por_oc");
        bool alguno = false;
        for (const char* bandera : {EMUIIBO, MISSION}) {
            std::error_code ec;
            if (!std::filesystem::remove(bandera, ec) || existe(bandera)) continue;
            alguno = true;
            const auto esta = [bandera](const std::vector<std::string>& l) { return std::find(l.begin(), l.end(), bandera) != l.end(); };
            if (!esta(elegidos) && !esta(porOc)) porOc.push_back(bandera);
        }
        reg["por_oc"] = porOc;
        return alguno;
    }

    // Con el pack de overclock, si no se eligió dejarlos encendidos con este mismo pack.
    bool tocaApagarPorOverclock(const nlohmann::ordered_json& reg)
    {
        if (!NexusTab::conOverclock()) return false;
        return !reg.contains("oc_dejar") || !reg["oc_dejar"].is_string() || reg["oc_dejar"].get<std::string>() != packVersion::current();
    }

    /* La sala no abrió. Si es porque a la consola no le quedan hilos, reiniciar no sirve:
       lo que ayuda es apagar Mission Control (9) y emuiibo (2). */
    void noAbrio(Servicio& servicio)
    {
        if (!servicio.sinEspacio()) {
            brls::Application::notify(t("no_responde"));
            return;
        }
        const bool mission = existe(MISSION), emuiibo = existe(EMUIIBO);
        auto* d = new VentanaAviso(t(mission && emuiibo ? "llena" : mission ? "llena_mission" : emuiibo ? "llena_emuiibo" : "llena_nada"));
        if (mission || emuiibo)
            d->addButton(t(mission && emuiibo ? "llena_dos" : "oc_apagar"), [d](brls::View*) {
                auto reg = registro();
                for (const char* bandera : {MISSION, EMUIIBO}) apagar(reg, bandera);
                fs::writeJsonToFile(reg, REGISTRO);
                d->close([] { ConfirmPage_AmsUpdate::reiniciar(util::isErista()); });
            });
        d->addButton(t(mission || emuiibo ? "llena_no" : "llena_ok"), [d](brls::View*) { d->close(); });
        d->setCancelable(true);
        d->open();
    }

    // Vuelve a encender lo que apagamos, si su módulo sigue en la SD.
    void encender(const std::vector<std::string>& banderas)
    {
        for (const auto& bandera : banderas) {
            const auto carpeta = std::filesystem::path(bandera).parent_path().parent_path();
            if (existe(bandera) || !existe((carpeta / "exefs.nsp").string())) continue;
            fs::createTree((carpeta / "flags/").string());
            util::saveToFile("", bandera);
        }
    }

    // De lo que apagamos, lo que de verdad se puede volver a encender: está apagado y su módulo sigue en la SD.
    std::vector<std::string> porEncender()
    {
        const auto reg = registro();
        std::vector<std::string> salida;
        for (const char* bandera : {MISSION, EMUIIBO}) {
            const auto esta = [&](const char* clave) { const auto l = lista(reg, clave); return std::find(l.begin(), l.end(), bandera) != l.end(); };
            const auto carpeta = std::filesystem::path(bandera).parent_path().parent_path();
            if ((esta("apagados") || esta("por_oc")) && !existe(bandera) && existe((carpeta / "exefs.nsp").string())) salida.push_back(bandera);
        }
        return salida;
    }

    // «apagados» se queda, aunque vacía: dice que ya se eligió y que actualizar no los apague otra vez.
    void volverAEncender()
    {
        encender(porEncender());
        auto reg = registro();
        reg["apagados"] = nlohmann::ordered_json::array();
        reg["por_oc"] = nlohmann::ordered_json::array();
        reg["oc_dejar"] = packVersion::current();  // con overclock, no volver a preguntar por lo que acaba de elegir
        fs::writeJsonToFile(reg, REGISTRO);
    }

    bool quitar()
    {
        const bool bien = borrar(instalados());
        if (bien) {
            encender(lista(registro(), "apagados"));
            encender(lista(registro(), "por_oc"));
        }
        std::error_code ec;
        if (bien) std::filesystem::remove(REGISTRO, ec);
        return bien;
    }

    // Entera: con su primera y su última línea. Lo de dentro lo revisa el módulo, que sin una lista buena usa las suyas.
    bool listaEntera(const std::string& s)
    {
        const size_t fin = s.find_last_not_of(" \t\r\n");
        if (s.size() > 4096 || fin == std::string::npos || s.rfind("OQB-REDES 1", 0) != 0 || (s[11] != '\n' && s[11] != '\r')) return false;
        const size_t linea = s.rfind('\n', fin);
        return linea != std::string::npos && s.compare(linea + 1, fin - linea, "fin") == 0;
    }

    std::string leerTodo(const char* ruta)
    {
        std::ifstream f(ruta, std::ios::binary);
        return {std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    }

    void instalar(const Paquete& paquete, bool sinMission)
    {
        auto& progreso = ProgressEvent::instance();
        std::error_code ec;
        const long http = download::downloadFile(paquete.url, ZIP, OFF);
        if (progreso.getInterupt() || http != 200) {
            std::filesystem::remove(ZIP, ec);
            if (!progreso.getInterupt()) progreso.setStatusCode(http > 399 ? http : STATUS_DOWNLOAD_FAILED);
            return;
        }
        actividad::paso(actividad::texto("comprobando", actividad::nombre(ZIP)));
        const auto nuevos = archivosDelZip(ZIP);
        if (!sumaCorrecta(ZIP, paquete.sha256) || std::find(nuevos.begin(), nuevos.end(), MODULO) == nuevos.end()) {
            std::filesystem::remove(ZIP, ec);
            progreso.setStatusCode(STATUS_CORRUPT_ARCHIVE);
            return;
        }
        if (!extract::hayEspacioPara(ZIP)) {
            std::filesystem::remove(ZIP, ec);
            progreso.setStatusCode(STATUS_NO_SPACE);
            return;
        }

        const bool estaba = existe(MODULO);
        const auto antes = estaba ? instalados() : std::vector<std::string>{};
        auto previos = estaba ? lista(registro(), "previos") : std::vector<std::string>{};
        if (!estaba)
            for (const auto& a : nuevos)
                if (a.rfind("/atmosphere/exefs_patches/", 0) == 0 && existe(a)) previos.push_back(a);

        // El registro va antes de copiar: si se corta a la mitad, se puede quitar igual.
        nlohmann::ordered_json reg = {{"version", ""}, {"archivos", nuevos}, {"previos", previos}};
        const auto viejo = registro();
        // Una sola vez: si después lo vuelven a encender, al actualizar se respeta.
        const bool yaApagado = viejo.contains("apagados");
        reg["apagados"] = lista(viejo, "apagados");
        reg["por_oc"] = lista(viejo, "por_oc");
        if (viejo.contains("oc_dejar")) reg["oc_dejar"] = viejo["oc_dejar"];
        fs::writeJsonToFile(reg, REGISTRO);

        /* De fábrica comparte la consola desde el primer arranque, y sus códigos
           viajan sin cifrar: aquí queda apagado hasta que el usuario lo encienda. */
        if (!estaba && !existe(ENCENDIDO)) {
            fs::createTree(AJUSTES);
            util::saveToFile("0", ENCENDIDO);
        }

        extract::extract(ZIP, ROOT_PATH, false, [] {}, PREFIJO);
        std::filesystem::remove(ZIP, ec);
        pendiente = true;
        if (progreso.getInterupt() || progreso.getStatusCode() > 399) {
            // A medias no se deja: es un módulo que arranca con la consola.
            quitar();
            return;
        }
        // Lo que traía la versión anterior y esta ya no.
        std::vector<std::string> sobran;
        for (const auto& a : antes)
            if (std::find(nuevos.begin(), nuevos.end(), a) == nuevos.end()) sobran.push_back(a);
        borrar(sobran);
        if (!yaApagado) apagar(reg, EMUIIBO);
        if (sinMission) apagar(reg, MISSION);
        if (tocaApagarPorOverclock(reg)) apagarPorOverclock(reg);
        reg["version"] = paquete.version;
        fs::writeJsonToFile(reg, REGISTRO);
        juegoRemoto::bajarRedes();
    }

    void terminado() { ProgressEvent::instance().setStep(ProgressEvent::instance().getMax()); }

    /* El final de instalar, actualizar y quitar: el módulo cambia al arrancar, así
       que el botón reinicia ahí mismo. Con B queda para después; la sección lo
       sigue ofreciendo (pendiente). */
    class FinReinicio : public ConfirmPage_Deferred
    {
    public:
        FinReinicio(brls::StagedAppletFrame* frame, std::shared_ptr<std::string> mensaje) : ConfirmPage_Deferred(frame, std::move(mensaje))
        {
            this->goHome = false;
            this->button->setLabel(t("reiniciar_ahora"));
            this->button->getClickEvent()->subscribe([](brls::View*) { ConfirmPage_AmsUpdate::reiniciar(util::isErista()); });
            this->registerAction(t("reiniciar_despues"), brls::Key::B, [] {
                brls::Application::popView();
                return true;
            });
        }
    };

    // ---- La sección ----

    constexpr const char VISTO_PATH[] = "/config/aio-switch-updater/juego_remoto_visto";
    int visto = -1;
    bool comparte = false;  // lo último que dijo el servicio

    std::string hace(u32 segundos)
    {
        if (segundos < 60) return t("recien");
        const u32 m = segundos / 60;
        return m < 60 ? fmt::format("{} min", m) : fmt::format("{} h {} min", m / 60, m % 60);
    }

    class Seccion : public vista::Vista
    {
    public:
        explicit Seccion(Paquete paquete) : Vista(262.0f, 0.0f), paquete(std::move(paquete)), fw(firmware())
        {
            this->accion("menus/inicio/abrir"_i18n, brls::Key::A, [this] { this->abrir(); });
            this->tecla(brls::Key::DUP, [this] { this->mover(-1); });
            this->tecla(brls::Key::DDOWN, [this] { this->mover(1); });
            // A la izquierda del todo se vuelve al menú.
            this->registerAction("", brls::Key::DLEFT, [this] { return this->lado(-1); }, true);
            this->registerAction("", brls::Key::DRIGHT, [this] { this->lado(1); return true; }, true);
            this->releer();
            this->servicio.cerrar();
        }

        void willAppear(bool resetState = false) override
        {
            if (!juegoRemoto::visto()) {
                visto = 1;
                util::saveToFile("1", VISTO_PATH);
            }
            this->pausa = false;
            this->releer();
            Vista::willAppear(resetState);
        }

        void willDisappear(bool resetState = false) override
        {
            this->servicio.cerrar();  // atiende a uno a la vez: que su propia app pueda entrar
            Vista::willDisappear(resetState);
        }

    protected:
        void pintar(const vista::Pincel& p) override
        {
            const auto ahora = std::chrono::steady_clock::now();
            if (this->instalado && !this->pausa && ahora - this->consultado > std::chrono::seconds(1)) this->consultar();

            conLetra(p, vista::letraTitulos(p.vg), 1.0f, [&] { p.izq(302.0f, 50.0f, t("titulo_grande"), 40.0f, p.texto, 500.0f); });
            // El proyecto original y su autor, a la altura del título.
            const float autor = p.der(1210.0f, 54.0f, "ElectroTamp", 17.0f, p.texto);
            p.der(1210.0f - autor - 5.0f, 54.0f, t("basada"), 17.0f, p.tenue, 330.0f);
            if (!this->instalado) this->pintarPortada(p);
            else {
                this->pintarSala(p);
                this->pintarPuestos(p);
                this->pintarOpciones(p);
            }
            this->ayuda(brls::Key::A, this->textoA());
        }

    private:
        enum Zona { Arriba, Gente, Opciones };
        static constexpr int PUESTOS = 3;
        struct Opcion {
            std::string titulo;
            std::function<void()> hacer;
            bool rojo = false, conSala = false;  // conSala: solo con la sala abierta
            bool nueva = false;                  // hay otra versión: late para que se note
        };

        bool compartiendo() const { return this->corriendo && this->codigos.estado != Apagado; }

        std::string textoFirmware(const vista::Pincel& p, NVGcolor& c) const
        {
            const auto& f = this->paquete.firmwares;
            if (f.empty() || this->fw.empty()) return "";
            std::string lista;
            for (const auto& v : f) lista += (lista.empty() ? "" : ", ") + v;
            const bool probado = std::find(f.begin(), f.end(), this->fw) != f.end();
            c = probado ? p.verde : p.dorado;
            return probado ? fmt::format("menus/remoto/fw_probado"_i18n, this->fw) : fmt::format("menus/remoto/fw_sin_probar"_i18n, this->fw, lista);
        }

        // Lo que hace el botón grande.
        std::string textoPrincipal() const { return !this->corriendo ? "menus/common/reboot"_i18n : t(this->compartiendo() ? "cerrar_sala" : "abrir_sala"); }

        std::string textoA() const
        {
            if (!this->instalado) return t("instalar");
            if (this->zona == Gente) return t(this->enPuesto(this->indice) ? "sacar" : "invitar");
            if (this->zona == Opciones) return "menus/inicio/abrir"_i18n;
            return this->textoPrincipal();
        }

        // ---- Lo que se sabe del módulo ----

        void consultar()
        {
            this->consultado = std::chrono::steady_clock::now();
            const bool antes = this->corriendo;
            this->corriendo = this->servicio.leer(this->codigos);
            this->gente = this->corriendo ? this->servicio.conectados() : std::vector<Persona>{};
            comparte = this->compartiendo();
            if (antes != this->corriendo) this->armar();
            this->acotar();
        }

        void releer()
        {
            this->instalado = existe(MODULO);
            this->app = this->instalado ? rutaApp() : "";
            const auto reg = registro();
            this->version = reg.contains("version") && reg["version"].is_string() ? reg["version"].get<std::string>() : "";
            this->corriendo = comparte = false;
            this->gente.clear();
            if (this->instalado) this->consultar();
            this->armar();
            this->acotar();
        }

        void armar()
        {
            this->opciones.clear();
            if (!this->instalado) return;
            if (this->version != this->paquete.version) this->opciones.push_back({t("o_actualizar"), [this] { this->flujoInstalar(); }, false, false, true});
            if (this->corriendo) {
                if (pendiente) this->opciones.push_back({"menus/common/reboot"_i18n, [] { ConfirmPage_AmsUpdate::reiniciar(util::isErista()); }});
                this->opciones.push_back({t("o_codigo"), [this] {
                                              const char* aviso = "abre_primero";
                                              if (this->compartiendo()) aviso = this->servicio.codigosNuevos() ? "codigos_pedidos" : "no_responde";
                                              brls::Application::notify(t(aviso));
                                              this->consultado = {};
                                          }, false, true});
            }
            this->opciones.push_back({t("como"), [this] { this->como(); }});
            if (!this->app.empty()) this->opciones.push_back({t("o_otra"), [this] {
                                              // Con --volver, al salir de esa app se regresa a esta.
                                              util::abrirAppInstalada(this->app, "OQB Remote Play", "--volver \"sdmc:" + util::getAppPath() + "\"");
                                          }});
            if (!porEncender().empty())
                this->opciones.push_back({t("o_encender"), [this] { this->flujoEncender(); }});
            this->opciones.push_back({t("o_quitar"), [this] { this->flujoQuitar(); }, true});
        }

        // Quien juega en ese puesto, o nadie.
        const Persona* enPuesto(int lugar) const
        {
            for (const auto& q : this->gente)
                if ((int)q.lugar == lugar) return &q;
            return nullptr;
        }

        // Lo elegido sigue existiendo (cambió la lista).
        void acotar()
        {
            const int n = this->zona == Gente ? PUESTOS : this->zona == Opciones ? (int)this->opciones.size() : 1;
            if (!this->instalado || n == 0) {
                this->zona = Arriba;
                this->indice = 0;
            }
            else
                this->indice = std::clamp(this->indice, 0, n - 1);
        }

        // ---- Moverse y elegir ----

        // Arriba el botón, después los tres puestos y abajo las opciones.
        void mover(int dy)
        {
            if (!this->instalado) return;
            const int zonas = (int)Opciones;
            int z = (int)this->zona + dy;
            if (z < 0 || z > zonas) return;
            this->elegir((Zona)z, 0);
        }

        bool lado(int dx)
        {
            if (!this->instalado || this->zona == Arriba) return false;
            const int n = this->zona == Gente ? PUESTOS : (int)this->opciones.size();
            if (this->indice + dx < 0 || this->indice + dx >= n) return false;
            this->indice += dx;
            return true;
        }

        /* Ya tenía Remote Play y pasó al overclock con una versión que no los apagaba, o
           los volvió a encender. Se pregunta al usar la sección, no al pasar por el menú. */
        bool avisoOverclock()
        {
            if ((!existe(EMUIIBO) && !existe(MISSION)) || !tocaApagarPorOverclock(registro())) return false;
            auto* d = new VentanaAviso(t("oc_aviso"));
            d->addButton(t("oc_dejar"), [d](brls::View*) {
                auto reg = registro();
                reg["oc_dejar"] = packVersion::current();
                fs::writeJsonToFile(reg, REGISTRO);
                d->close();
            });
            d->addButton(t("oc_apagar"), [d](brls::View*) {
                auto reg = registro();
                apagarPorOverclock(reg);
                fs::writeJsonToFile(reg, REGISTRO);
                pendiente = true;
                d->close([] { ConfirmPage_AmsUpdate::reiniciar(util::isErista()); });
            });
            d->setCancelable(true);
            d->open();
            return true;
        }

        void abrir()
        {
            if (this->instalado && this->zona != Opciones && this->avisoOverclock()) return;
            if (!this->instalado) this->flujoInstalar();
            else if (this->zona == Opciones) {
                const auto hacer = this->opciones[this->indice].hacer;  // una copia: la lista puede rearmarse
                hacer();
            }
            else if (this->zona == Gente) {
                // Un puesto libre invita: la ventana con el ID, la clave y los pasos de cada equipo.
                if (const Persona* q = this->enPuesto(this->indice)) this->preguntarSacar(*q);
                else this->como(true);
            }
            else if (!this->corriendo)
                ConfirmPage_AmsUpdate::reiniciar(util::isErista());
            else {
                if (!this->servicio.encender(!this->compartiendo())) noAbrio(this->servicio);
                this->consultar();
            }
        }

        void elegir(Zona z, int i)
        {
            this->zona = z;
            this->indice = i;
            this->acotar();
        }
        bool con(Zona z, int i) { return this->isFocused() && this->zona == z && this->indice == i; }

        // ---- Dibujar ----

        // El color de cada puesto; son los de sus controles (resources/remoto).
        static constexpr u32 JUGADORES[3] = {0x5cc8ff, 0xff7ab8, 0xb39bff};

        void boton(const vista::Pincel& p, float cx, float cy, const std::string& s, float ancho, bool con) const
        {
            if (con) {
                p.boton(cx, cy, s, true, ancho);
                return;
            }
            p.rect(cx - ancho / 2, cy - 28.0f, ancho, 56.0f, 28.0f, vista::Pincel::suave(p.sobreAcento, 0.80f));
            p.borde(cx - ancho / 2, cy - 28.0f, ancho, 56.0f, 28.0f, vista::Pincel::suave(p.acento, 0.60f), 1.5f);
            p.centro(cx, cy, s, 21.0f, p.acento, ancho - 30.0f);
        }

        void pintarPortada(const vista::Pincel& p)
        {
            ficha(p, 302.0f, 84.0f, 908.0f, 540.0f, true, 975.0f, 235.0f, 235.0f);
            imagen(p, "portada", 730.0f, 88.0f, 474.0f, 282.0f);
            conLetra(p, vista::letraGrande(p.vg), 1.0f, [&] {
                p.izq(334.0f, 140.0f, t("p_titulo1"), 62.0f, p.texto, 395.0f);
                p.izq(334.0f, 198.0f, t("p_titulo2"), 62.0f, p.texto, 395.0f);
            });
            p.parrafo(334.0f, 229.0f, t("p_texto"), 20.0f, p.texto, 366.0f, 26.0f);
            this->boton(p, 464.0f, 326.0f, t("instalar"), 260.0f, this->isFocused());
            this->toque(334.0f, 298.0f, 260.0f, 56.0f, [this] { this->abrir(); });
            p.pildora(616.0f, 314.0f, "Beta", p.dorado);
            p.izq(616.0f, 346.0f, t("tamano"), 16.0f, p.tenue, 110.0f);

            const struct { const char* imagen; float y, w, h; const char *titulo, *texto; } razones[3] = {
                {"control_1", 376.0f, 122.0f, 87.7f, "r_1", "r_1b"}, {"llave", 364.0f, 150.0f, 107.0f, "r_2", "r_2b"}, {"router", 364.0f, 150.0f, 107.0f, "r_3", "r_3b"}};
            for (int i = 0; i < 3; ++i) {
                const auto& r = razones[i];
                const float x = 334.0f + i * 287.0f;
                p.rect(x, 424.0f, 270.0f, 126.0f, 14.0f, vista::Pincel::suave(oqb::tarjeta(), p.alfa));
                p.borde(x, 424.0f, 270.0f, 126.0f, 14.0f, vista::Pincel::suave(celeste(), p.alfa * 0.30f), 1.0f);
                imagen(p, r.imagen, x + 135.0f - r.w / 2, r.y, r.w, r.h);
                p.izq(x + 18.0f, 484.0f, t(r.titulo), 19.0f, p.texto, 236.0f);
                p.parrafo(x + 18.0f, 498.5f, t(r.texto), 15.5f, p.tenue, 215.0f, 21.0f);
            }
            p.izq(334.0f, 576.0f, t("equipos"), 16.0f, p.texto, 844.0f);
            const std::string credito = t("credito");
            NVGcolor c = p.verde;
            p.izq(334.0f, 602.0f, this->textoFirmware(p, c), 16.0f, c, 820.0f - p.mide(credito, 15.0f));
            p.der(1178.0f, 602.0f, credito, 15.0f, p.tenue, 300.0f);
        }

        void pintarSala(const vista::Pincel& p)
        {
            const bool abierta = this->compartiendo(), hay = abierta && this->codigos.id[0] && this->codigos.clave[0];
            const char *titulo = "s_cerrada", *sub = "s_cerrada_sub", *nota = "s_cerrada_nota";
            NVGcolor cNota = p.tenue;
            if (!this->corriendo) {
                titulo = "s_reinicia", sub = "s_reinicia_sub", nota = pendiente ? "s_cerrada_nota" : "s_no_arranco";
                if (!pendiente) cNota = p.dorado;
            }
            else if (abierta) {
                nota = "privacidad", cNota = p.dorado;
                if (this->codigos.estado == Error) titulo = "s_abierta", sub = "s_error_sub";
                else if (hay) titulo = "s_abierta", sub = "s_abierta_sub";
                else titulo = "s_abriendo", sub = "s_abriendo_sub";
            }
            ficha(p, 302.0f, 84.0f, 908.0f, 250.0f, abierta, 1048.0f, 176.0f, 170.0f);
            imagen(p, abierta ? "consola" : "consola_apagada", 905.0f, 98.0f, 290.0f, 126.0f);
            // En su pantalla se enciende el control de cada puesto ocupado: capas del mismo tamaño que la consola.
            const char* const encendidos[] = {"consola_1", "consola_2", "consola_3"};
            if (abierta)
                for (const auto& q : this->gente)
                    if (q.lugar < 3) imagen(p, encendidos[q.lugar], 905.0f, 98.0f, 290.0f, 126.0f);
            conLetra(p, vista::letraGrande(p.vg), 1.0f, [&] { p.izq(334.0f, 130.0f, t(titulo), 52.0f, p.texto, 550.0f); });
            p.izq(334.0f, 166.0f, t(sub), 18.0f, p.texto, 562.0f);

            const std::pair<const char*, const char*> grupos[2] = {{"id", this->codigos.id}, {"clave", this->codigos.clave}};
            const NVGcolor orilla = hay ? vista::Pincel::suave(celeste(), p.alfa) : tono(p, GRIS);
            for (int g = 0; g < 2; ++g) {
                const float x0 = 334.0f + g * 298.0f;
                const size_t largo = std::strlen(grupos[g].second);
                p.izq(x0 + 2.0f, 197.0f, t(grupos[g].first), 15.0f, hay ? orilla : p.tenue, 260.0f);
                for (size_t i = 0; i < 5; ++i) {
                    const float x = x0 + i * 54.0f;
                    p.rect(x, 212.0f, 48.0f, 62.0f, 10.0f, vista::Pincel::suave(p.sobreAcento, 0.75f));
                    p.borde(x, 212.0f, 48.0f, 62.0f, 10.0f, vista::Pincel::suave(orilla, hay ? 0.80f : 0.30f), 1.5f);
                    if (hay && i < largo)
                        conLetra(p, vista::letraGrande(p.vg), 0.0f, [&] { p.centro(x + 24.0f, 246.0f, std::string(1, grupos[g].second[i]), 48.0f, p.texto, 44.0f); });
                    else
                        p.rect(x + 18.0f, 241.0f, 12.0f, 4.0f, 2.0f, vista::Pincel::suave(p.tenue, 0.60f));
                }
            }
            p.izq(334.0f, 305.0f, t(nota), 16.0f, cNota, 562.0f);
            this->boton(p, 1048.0f, 287.0f, this->textoPrincipal(), 232.0f, this->con(Arriba, 0));
            this->toque(932.0f, 259.0f, 232.0f, 56.0f, [this] {
                this->elegir(Arriba, 0);
                this->abrir();
            });
        }

        void pintarPuestos(const vista::Pincel& p)
        {
            const bool abierta = this->compartiendo();
            for (int i = 0; i < PUESTOS; ++i) {
                const float x = 302.0f + i * 308.0f, y = 402.0f, w = 292.0f, h = 146.0f;
                const Persona* const q = this->enPuesto(i);
                const bool ocupado = q, elegida = this->con(Gente, i);
                tarjeta(p, x, y, w, h, 16.0f);
                if (ocupado) {
                    p.rect(x, y, w, h, 16.0f, tono(p, JUGADORES[i], 0.08f));
                    if (!elegida) p.borde(x, y, w, h, 16.0f, tono(p, JUGADORES[i], 0.70f), 1.5f);
                }
                if (elegida) elegido(p, x, y, w, h, 16.0f);
                const char* const controles[] = {"control_1", "control_2", "control_3"};
                imagen(p, ocupado ? controles[i] : "control_libre", x + 126.0f, 349.0f, 160.0f, 115.0f);
                conLetra(p, vista::letraTitulos(p.vg), 0.0f, [&] {
                    p.izq(x + 20.0f, 440.0f, fmt::format("menus/remoto/jugador"_i18n, i + 1), 40.0f, ocupado ? tono(p, JUGADORES[i]) : vista::Pincel::suave(p.tenue, 0.55f), 100.0f);
                });
                if (!ocupado) {
                    p.izq(x + 20.0f, 490.0f, t(abierta ? "libre" : "vacio"), 20.0f, p.tenue, 252.0f);
                    // Con la sala abierta siempre se ve; cerrada, al elegirlo: su ventana también la abre.
                    const bool invita = abierta || elegida;
                    const float pw = invita ? p.pildora(0, 0, t("invitar"), p.verde, false) : 0.0f;
                    p.izq(x + 20.0f, 519.0f, t(abierta ? "libre_sub" : "vacio_sub"), 16.0f, p.tenue, 252.0f - pw);
                    if (invita) p.pildora(x + w - 12.0f - pw, 519.0f, t("invitar"), p.verde);
                    this->toque(x, y, w, h, [this, i] {
                        this->elegir(Gente, i);
                        this->abrir();
                    });
                    continue;
                }
                const float pw = elegida ? p.pildora(0, 0, t("sacar"), p.rojo, false) : 0.0f;
                p.izq(x + 20.0f, 490.0f, q->nombre, 20.0f, p.texto, 252.0f);
                p.izq(x + 20.0f, 519.0f, t(q->internet ? "por_internet" : "misma_red") + "  ·  " + hace(q->segundos), 16.0f, p.tenue, 252.0f - pw);
                if (elegida) p.pildora(x + w - 12.0f - pw, 519.0f, t("sacar"), p.rojo);
                // El primer toque lo elige y el segundo pregunta si sacarlo.
                this->toque(x, y, w, h, [this, i, elegida] {
                    this->elegir(Gente, i);
                    if (elegida) this->abrir();
                });
            }
        }

        // Un relleno y un borde del color del tema que suben y bajan despacio, sin apagarse del todo.
        static void latido(const vista::Pincel& p, float x, float y, float w, float h, float r)
        {
            const float t = std::chrono::duration<float>(std::chrono::steady_clock::now().time_since_epoch() % std::chrono::minutes(1)).count();
            const float pulso = 0.5f + 0.5f * std::sin(t * 2.0f * (float)M_PI / 2.4f);  // 25 latidos justos por minuto: no salta al dar la vuelta
            p.rect(x, y, w, h, r, vista::Pincel::suave(p.acento, 0.06f + 0.18f * pulso));
            p.borde(x, y, w, h, r, vista::Pincel::suave(p.acento, 0.40f + 0.60f * pulso), 2.0f);
        }

        void pintarOpciones(const vista::Pincel& p)
        {
            const int n = (int)this->opciones.size();
            if (n == 0) return;
            // Todos iguales; si a alguno no le cabe su texto, el espacio se reparte según lo que mide cada uno.
            const float libre = 908.0f - 14.0f * (n - 1);
            std::vector<float> anchos;
            float suma = 0.0f, mayor = 0.0f;
            for (const Opcion& o : this->opciones) {
                anchos.push_back(p.mide(o.titulo, 18.0f));
                suma += anchos.back();
                mayor = std::max(mayor, anchos.back());
            }
            const bool iguales = mayor + 20.0f <= libre / n;
            float x = 302.0f, w = 0.0f;
            for (int i = 0; i < n; ++i, x += w + 14.0f) {
                const Opcion& o = this->opciones[i];
                w = iguales ? libre / n : anchos[i] + (libre - suma) / n;
                tarjeta(p, x, 566.0f, w, 56.0f, 14.0f);
                if (o.nueva) latido(p, x, 566.0f, w, 56.0f, 14.0f);
                if (this->con(Opciones, i)) elegido(p, x, 566.0f, w, 56.0f, 14.0f);
                const bool apagada = o.conSala && !this->compartiendo();
                p.centro(x + w / 2, 594.0f, o.titulo, 18.0f, o.rojo ? p.rojo : o.nueva ? p.acento : apagada ? p.tenue : p.texto, w - 20.0f);
                this->toque(x, 566.0f, w, 56.0f, [this, i] {
                    this->elegir(Opciones, i);
                    this->abrir();
                });
            }
        }

        // ---- Lo que abre ----

        void como(bool invitar = false)
        {
            using comoConectarse::Sala;
            this->soltar();
            auto s = std::make_shared<Servicio>();
            // Si actualizar no cambia nada (el catálogo ofrece otra que tampoco puede), no se ofrece.
            const bool vieja = !entraTelefono(this->version) && this->version != this->paquete.version;
            comoConectarse::mostrar({[s, vieja]() -> Sala {
                                         Codigos c{};
                                         Sala sala;
                                         const bool vivo = s->leer(c);
                                         comparte = vivo && c.estado != Apagado;
                                         if (comparte && c.id[0] && c.clave[0]) sala = {Sala::Abierta, c.id, c.clave};
                                         else if (vivo) sala.estado = !comparte ? Sala::Cerrada : c.estado == Error ? Sala::SinRed : Sala::Abriendo;
                                         // Recién actualizado sigue corriendo el módulo de antes, hasta reiniciar.
                                         sala.telefono = pendiente ? Sala::SinServicio : vieja ? Sala::Vieja : sala.estado;
                                         return sala;
                                     },
                                     [s] {
                                         if (!s->encender(true)) noAbrio(*s);
                                     },
                                     [] { ConfirmPage_AmsUpdate::reiniciar(util::isErista()); },
                                     [this, s] {
                                         s->cerrar();
                                         this->flujoInstalar();
                                     },
                                     [s] { s->cerrar(); }}, invitar);
        }

        // Sacar corta la partida y no deja volver durante un minuto: nunca con un solo toque.
        void preguntarSacar(const Persona& q)
        {
            auto* d = new VentanaAviso(fmt::format("menus/remoto/sacar_pregunta"_i18n, q.nombre));
            d->addButton(t("sacar_no"), [d](brls::View*) { d->close(); });
            d->addButton(t("sacar"), [this, d, q](brls::View*) {
                d->close([this, q] {
                    // Mientras se preguntaba pudo irse, y su puesto ser ya de otro.
                    const auto ahora = this->servicio.conectados();
                    const bool sigue = std::any_of(ahora.begin(), ahora.end(), [&](const Persona& a) { return a.lugar == q.lugar && a.segundos >= q.segundos; });
                    if (sigue) brls::Application::notify(this->servicio.sacar(q.lugar) ? fmt::format("menus/remoto/sacado"_i18n, q.nombre) : t("no_responde"));
                    this->consultado = {};
                });
            });
            d->setCancelable(true);
            d->open();
        }

        // Con otra ventana encima que use el servicio, esta pantalla no vuelve a abrir el servicio: atiende a uno a la vez.
        void soltar()
        {
            this->pausa = true;
            this->servicio.cerrar();
        }

        void flujoEncender()
        {
            const auto apagados = porEncender();
            if (apagados.empty()) return;
            auto* d = new VentanaAviso(t(apagados.size() > 1 ? "encender" : apagados[0] == MISSION ? "encender_mission" : "encender_emuiibo"));
            d->addButton(t("encender_si"), [d](brls::View*) {
                volverAEncender();
                d->close([] { ConfirmPage_AmsUpdate::reiniciar(util::isErista()); });
            });
            d->addButton(t("llena_no"), [d](brls::View*) { d->close(); });
            d->setCancelable(true);
            d->open();
        }

        void flujoInstalar()
        {
            /* Mission Control se elige: quien juega con un control de PS o Xbox lo necesita.
               Solo la primera vez, y si está encendido. Con overclock no hay elección: no alcanzan los hilos. */
            if (!existe(MISSION) || registro().contains("apagados") || tocaApagarPorOverclock(registro())) {
                this->flujoInstalar(false);
                return;
            }
            const auto elegir = [this](VentanaAviso* d, bool apagarlo) {
                return [this, d, apagarlo](brls::View*) { d->close([this, apagarlo] { this->flujoInstalar(apagarlo); }); };
            };
            auto* d = new VentanaAviso(t("mission"));
            d->addButton(t("mission_dejar"), elegir(d, false));
            d->addButton(t("mission_apagar"), elegir(d, true));
            d->setCancelable(true);
            d->open();
        }

        void flujoInstalar(bool sinMission)
        {
            using vista::Explica;
            const auto& f = this->paquete.firmwares;
            const bool probado = f.empty() || std::find(f.begin(), f.end(), this->fw) != f.end();
            std::string lista;
            for (const auto& v : f) lista += (lista.empty() ? "" : ", ") + v;
            auto* frame = new MarcoEtapas();
            frame->setTitle(t("titulo"));
            Explica::Datos d;
            d.sub = probado ? fmt::format("menus/remoto/i_intro"_i18n, this->paquete.version) : fmt::format("menus/remoto/i_intro_fw"_i18n, this->fw, lista);
            d.columnas = {{t("i_pone"), Explica::Tono::Acento, false, {{t("i_a"), t("i_a2")}, {t("i_b"), t("i_b2")}, {t("i_c"), t("i_c2")}}},
                          {t("i_saber"), Explica::Tono::Aviso, false, {{t("i_d"), t("i_d2")}, {t("i_e"), t("i_e2")}, {t("i_f"), t("i_f2")}}}};
            // Lo que se apaga importa más que repetir que está en beta: la portada ya lo dice.
            if ((existe(EMUIIBO) || existe(MISSION)) && tocaApagarPorOverclock(registro())) d.columnas[1].lineas[0] = {t("i_oc"), t("i_oc2")};
            else if (existe(EMUIIBO) && !registro().contains("apagados")) d.columnas[1].lineas[0] = {t("i_emuiibo"), t("i_emuiibo2")};
            d.boton = t("instalar");
            frame->addStage(new Explica(frame, d));
            this->soltar();
            frame->addStage(new WorkerPage(frame, t("instalando"), [paquete = this->paquete, sinMission] {
                instalar(paquete, sinMission);
                terminado();
            }));
            frame->addStage(new FinReinicio(frame, std::make_shared<std::string>(t(this->instalado ? "actualizado" : "instalado"))));
            brls::Application::pushView(frame);
        }

        void flujoQuitar()
        {
            this->soltar();
            auto* frame = new MarcoEtapas();
            frame->setTitle(t("quitar"));
            frame->addStage(new ConfirmPage(frame, t("quitar_pregunta")));
            auto mensaje = std::make_shared<std::string>();
            frame->addStage(new WorkerPage(frame, t("quitando"), [mensaje] {
                Servicio().encender(false);  // deja de compartir ya, sin esperar al reinicio
                *mensaje = t(quitar() ? "quitado" : "quitado_mal");
                pendiente = true;
                terminado();
            }));
            frame->addStage(new FinReinicio(frame, mensaje));
            brls::Application::pushView(frame);
        }

        const Paquete paquete;
        const std::string fw;
        Servicio servicio;
        bool instalado = false, corriendo = false, pausa = false;
        std::string app, version;
        Codigos codigos{};
        std::vector<Persona> gente;
        std::vector<Opcion> opciones;
        std::chrono::steady_clock::time_point consultado{};
        Zona zona = Arriba;
        int indice = 0;
    };
}  // namespace

namespace juegoRemoto {
    brls::View* crear(const nlohmann::ordered_json& nxlinks) { return new Seccion(paqueteDe(nxlinks)); }

    bool visto()
    {
        if (::visto < 0) ::visto = existe(VISTO_PATH) ? 1 : 0;
        return ::visto == 1;
    }
    bool compartiendo() { return comparte; }
    NVGcolor color() { return celeste(); }

    bool instalado() { return existe(MODULO); }

    void bajarRedes()
    {
        std::string texto;
        if (!instalado() || download::textoCorto(REDES_URL, texto, 4, 4096) != 200 || !listaEntera(texto) || leerTodo(REDES) == texto) return;
        fs::createTree(AJUSTES);
        std::ofstream(REDES, std::ios::binary) << texto;
    }

    std::vector<std::string> archivos()
    {
        if (!instalado()) return {};
        auto todos = lista(registro(), "archivos");
        if (todos.empty()) todos = ARCHIVOS;
        // Solo rutas suyas: esta lista frena un borrado, y el registro es un archivo suelto.
        std::erase_if(todos, [](const std::string& a) {
            return a.rfind("/atmosphere/contents/", 0) != 0 && a.rfind("/atmosphere/exefs_patches/", 0) != 0 && a.rfind("/switch/", 0) != 0;
        });
        return todos;
    }

    void trasPack(bool conservar)
    {
        if (!instalado()) return;
        if (!conservar) {
            deep_clean::logPaso(quitar() ? "juego remoto: quitado" : "juego remoto: no se pudo quitar del todo");
            return;
        }
        actividad::paso(actividad::texto("conserva", "OQB Remote Play"));
        // El pack vuelve a encender lo que se apagó para dejarle sitio.
        std::error_code ec;
        auto reg = registro();
        for (const auto& bandera : lista(reg, "apagados")) std::filesystem::remove(bandera, ec);
        // Pack nuevo, elección nueva. Con el de overclock se apagan los dos; con el normal vuelven.
        reg.erase("oc_dejar");
        if (NexusTab::conOverclock()) {
            if (apagarPorOverclock(reg)) actividad::paso(actividad::texto("apagando_oc", "Mission Control y emuiibo"));
        }
        else {
            encender(lista(reg, "por_oc"));
            reg.erase("por_oc");
        }
        fs::writeJsonToFile(reg, REGISTRO);
        deep_clean::logPaso("juego remoto: conservado");
    }
}
