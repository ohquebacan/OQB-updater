#include "memoria_page.hpp"

#include <switch.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <map>

#include <json.hpp>

#include "textos.hpp"
#include "vista_oqb.hpp"

namespace i18n = brls::i18n;
using namespace i18n::literals;

namespace memoria {

    namespace {

        // Los servicios del sistema por su número (los más comunes).
        const std::map<uint64_t, const char*> SISTEMA = {
            {0x00, "fs"}, {0x01, "loader"}, {0x02, "ncm"}, {0x03, "pm"}, {0x04, "sm"}, {0x05, "boot"}, {0x06, "usb"},
            {0x08, "boot2"}, {0x09, "settings"}, {0x0A, "bus"}, {0x0B, "bluetooth"}, {0x0C, "bcat"}, {0x0D, "dmnt (trucos)"},
            {0x0E, "friends"}, {0x0F, "nifm (red)"}, {0x10, "ptm"}, {0x12, "bsdsockets"}, {0x13, "hid (mandos)"},
            {0x14, "audio"}, {0x15, "LogManager"}, {0x16, "wlan"}, {0x18, "ldn"}, {0x19, "nvservices (gráficos)"},
            {0x1A, "pcv"}, {0x1B, "ppc"}, {0x1C, "nvnflinger"}, {0x1D, "pcie"}, {0x1E, "account (cuentas)"},
            {0x1F, "ns"}, {0x20, "nfc"}, {0x21, "psc"}, {0x22, "capsrv (capturas)"}, {0x23, "am"}, {0x24, "ssl"},
            {0x25, "nim"}, {0x26, "cec"}, {0x27, "tspm"}, {0x28, "spl"}, {0x29, "lbl"}, {0x2A, "btm"}, {0x2B, "erpt"},
            {0x2C, "time"}, {0x2D, "vi (pantalla)"}, {0x2E, "pctl"}, {0x2F, "npns"}, {0x30, "eupld"}, {0x31, "glue"},
            {0x32, "eclct"}, {0x33, "es"}, {0x34, "fatal"}, {0x35, "grc"}, {0x36, "creport"}, {0x37, "ro"},
            {0x38, "profiler"}, {0x39, "sdb"}, {0x3A, "migration"}, {0x3B, "jit"}, {0x3C, "jpegdec"}, {0x3D, "safemode"},
            {0x3E, "olsc"}, {0x3F, "dt"}, {0x40, "nd"}, {0x41, "ngct"}, {0x42, "pgl"}, {0x45, "omm"}, {0x46, "eth"},
        };

        std::string nombreDeLaSd(uint64_t programa)
        {
            std::ifstream f(fmt::format("/atmosphere/contents/{:016X}/toolbox.json", programa));
            if (!f) f.open(fmt::format("/atmosphere/contents/{:016x}/toolbox.json", programa));
            if (!f) return "";
            try {
                nlohmann::json j;
                f >> j;
                return j.value("name", "");
            }
            catch (...) {
                return "";
            }
        }

        // Atmosphère (pm:dmnt 65000): el handle del proceso, para preguntarle su memoria.
        Result handleDe(uint64_t pid, Handle* h)
        {
            struct {
                uint64_t programa;
                uint8_t almacen;
                uint8_t relleno[7];
                uint64_t estado[2];
            } salida{};
            return serviceDispatchInOut(pmdmntGetServiceSession(), 65000, pid, salida, .out_handle_attrs = {SfOutHandleAttr_HipcCopy},
                                        .out_handles = h);
        }

        bool esApp(uint64_t programa)
        {
            if (programa >= 0x0100000000001000 && programa < 0x0100000000002000) return true;  // applets (HOME, álbum...)
            if ((programa >> 56) == 0x05) return true;                                          // accesos directos
            if ((programa >> 56) == 0x01 && programa >= 0x0100000000010000) return true;        // juegos y apps
            return false;
        }
    }  // namespace

    Estado leer()
    {
        Estado e;
        e.ok = R_SUCCEEDED(svcGetSystemInfo(&e.total, SystemInfoType_TotalPhysicalMemorySize, INVALID_HANDLE, PhysicalMemorySystemInfo_System)) &&
               R_SUCCEEDED(svcGetSystemInfo(&e.usado, SystemInfoType_UsedPhysicalMemorySize, INVALID_HANDLE, PhysicalMemorySystemInfo_System));

        uint64_t propio = 0;
        svcGetProcessId(&propio, CUR_PROCESS_HANDLE);
        uint64_t pids[256] = {};
        s32 n = 0;
        if (R_FAILED(svcGetProcessList(&n, pids, 256))) n = 0;
        for (s32 i = 0; i < n; ++i) {
            if (pids[i] == propio) continue;
            uint64_t programa = 0;
            if (R_FAILED(pmdmntGetProgramId(&programa, pids[i])) || esApp(programa)) continue;
            Handle h = INVALID_HANDLE;
            uint64_t usado = 0, recursos = 0;
            if (R_SUCCEEDED(handleDe(pids[i], &h))) {
                svcGetInfo(&usado, InfoType_UsedMemorySize, h, 0);
                svcGetInfo(&recursos, InfoType_SystemResourceSizeUsed, h, 0);
                svcCloseHandle(h);
            }
            Proceso p;
            p.programa = programa;
            p.usado = usado + recursos;
            p.nombre = nombreDeLaSd(programa);
            p.agregado = !p.nombre.empty() || (programa >> 56) != 0x01;
            if (p.nombre.empty()) {
                const auto it = (programa & 0xFFFFFFFFFFFFFF00) == 0x0100000000000000 ? SISTEMA.find(programa & 0xFF) : SISTEMA.end();
                p.nombre = it != SISTEMA.end() ? textos::aviso(it->second) : fmt::format("{:016X}", programa);
            }
            e.procesos.push_back(p);
        }
        std::sort(e.procesos.begin(), e.procesos.end(), [](const Proceso& a, const Proceso& b) { return a.usado > b.usado; });
        return e;
    }
}

namespace memoria {
    void repartir(const Estado& e, uint64_t& sistema, uint64_t& agregados)
    {
        agregados = 0;
        for (const auto& p : e.procesos)
            if (p.agregado) agregados += p.usado;
        sistema = e.usado > agregados ? e.usado - agregados : 0;
    }
}

namespace {
    /* Los sysmodules que conocemos: qué hacen y de dónde vienen. 0 del pack OQB,
       1 de la tienda (catálogo de OQB Updater), 2 conocido pero instalado aparte. */
    struct Conocido {
        uint64_t programa;
        const char* clave;  // menus/memoria/m_<clave>
        int origen;
        const char* nombre;  // si el sysmodule no trae toolbox.json
    };
    const Conocido CONOCIDOS[] = {
        {0x420000000007E51A, "ovlloader", 0, "nx-ovlloader"}, {0x420000000000000B, "syspatch", 0, "sys-patch"}, {0x00FF0000636C6BFF, "sysclk", 0, "sys-clk"},
        {0x010000000000BD00, "missioncontrol", 0, "MissionControl"}, {0x0100000000000352, "emuiibo", 0, "emuiibo"},
        {0x4200000000010690, "greeny", 1, "Greeny"}, {0x0100000000057331, "nxmcp", 1, "NX-MCP"}, {0x0000000000534C56, "saltynx", 1, "SaltyNX"},
        {0x690000000000000D, "syscon", 1, "sys-con"}, {0x00FF0000A53BB665, "sysdvr", 1, "SysDVR"}, {0x0100000000000F12, "fizeau", 1, "Fizeau"},
        {0x4E5852656D6F7465, "remoto", 1, "OQB Remote Play"}, {0x4E5852656D4D656D, "remoto", 1, "OQB Remote Play (memoria)"},
        {0x4200000000000010, "ldnmitm", 2, "ldn_mitm"}, {0x420000000000000E, "ftpd", 2, "sys-ftpd"}
    };
    const Conocido* conocido(uint64_t programa)
    {
        for (const auto& c : CONOCIDOS)
            if (c.programa == programa) return &c;
        return nullptr;
    }
}

namespace {
    std::string mb(uint64_t b)
    {
        return b >= 1024 * 1024 ? fmt::format("{:.1f} MB", b / (1024.0 * 1024.0)) : fmt::format("{} KB", (b + 1023) / 1024);
    }

    // Coma decimal, como el resto de la app en español.
    std::string mbTexto(uint64_t b)
    {
        std::string s = mb(b);
        if (i18n::getStr("menus/memoria/coma") == ",") std::replace(s.begin(), s.end(), '.', ',');
        return s;
    }

    struct Fila {
        std::string nombre, sub, valor;
    };

    Fila filaDe(const memoria::Proceso& p)
    {
        // Que hace y de donde viene; si no lo conocemos, se dice.
        const Conocido* c = conocido(p.programa);
        Fila f;
        // Sin toolbox.json el nombre es el numero del titulo: si lo conocemos, el suyo.
        f.nombre = c && p.nombre == fmt::format("{:016X}", p.programa) ? std::string(c->nombre) : p.nombre;
        f.valor = p.usado ? mbTexto(p.usado) : "—";
        /* Horizon-OC usa el mismo numero que sys-clk (es un derivado): se distingue
           por su loader hoc.kip o su carpeta de ajustes. */
        std::error_code ec;
        if (p.programa == 0x00FF0000636C6BFF && (std::filesystem::exists("/atmosphere/kips/hoc.kip", ec) || std::filesystem::exists("/config/horizon-oc", ec))) {
            f.nombre = "Horizon-OC";
            f.sub = "menus/memoria/m_horizonoc"_i18n + "  ·  " + "menus/memoria/origen_oc"_i18n;
        }
        else if (c) {
            const char* origen = c->origen == 0 ? "menus/memoria/origen_pack" : c->origen == 1 ? "menus/memoria/origen_tienda" : "menus/memoria/origen_conocido";
            f.sub = i18n::getStr(std::string("menus/memoria/m_") + c->clave) + "  ·  " + i18n::getStr(origen);
        }
        else
            f.sub = "menus/memoria/origen_desconocido"_i18n;
        return f;
    }

    // Una lista que solo se mira: no hay nada que abrir.
    class Renglones : public vista::VistaLista
    {
    public:
        Renglones(std::vector<Fila> filas) : filas(std::move(filas))
        {
            this->conFoco = false;
            this->tocarAbre = false;
        }

    protected:
        int total() const override { return (int)this->filas.size(); }
        void fila(const vista::Pincel& p, int i, float y, bool) override
        {
            const Fila& f = this->filas[i];
            const float w = p.der(1150.0f, y + 35.0f, f.valor, 19.0f, p.acento, 160.0f) + 20.0f;
            p.izq(130.0f, y + 23.0f, f.nombre, 20.0f, p.texto, 1020.0f - w);
            p.izq(130.0f, y + 48.0f, f.sub, 15.0f, p.tenue, 1020.0f - w);
        }
        void pintar(const vista::Pincel& p) override
        {
            p.raya(130.0f, 100.0f, 1020.0f);
            this->lista(p, {130.0f, 100.0f, 1020.0f, 68.0f, 8});
        }
        const std::vector<Fila> filas;
    };

    // La barra, el limite que pone Atmosphere en cada firmware y los agregados.
    class Pagina : public Renglones
    {
    public:
        Pagina(const memoria::Estado& e, std::vector<Fila> agregados, std::vector<Fila> sistema) : Renglones(std::move(agregados)), e(e)
        {
            memoria::repartir(this->e, this->sis, this->agr);
            this->accion("menus/memoria/ver_corto"_i18n, brls::Key::X, [sistema] { vista::abrir("menus/memoria/sistema"_i18n, new Renglones(sistema)); });
            SetSysFirmwareVersion fw{};
            if (R_SUCCEEDED(setsysGetFirmwareVersion(&fw))) {
                this->mayor = fw.major;
                this->firmware = fw.display_version;
            }
            u64 v = 0;
            if (R_SUCCEEDED(splGetConfig((SplConfigItem)65000, &v))) {
                const unsigned a = (v >> 56) & 0xFF, b = (v >> 48) & 0xFF, c = (v >> 40) & 0xFF;
                this->atmosphere = fmt::format("{}.{}.{}", a, b, c);
                // La 1.12.0 aun no daba los 40 MB en 23.x.
                this->pocos23 = this->mayor >= 23 && (a < 1 || (a == 1 && (b < 12 || (b == 12 && c == 0))));
            }
        }

    protected:
        void pintar(const vista::Pincel& p) override
        {
            if (!this->e.ok || !this->e.total) {
                p.parrafo(130.0f, 112.0f, "menus/memoria/no_se_pudo"_i18n, 20.0f, p.claro, 1020.0f, 30.0f);
                return;
            }
            const uint64_t ocupado = this->sis + this->agr, libre = this->e.total > ocupado ? this->e.total - ocupado : 0;
            const NVGcolor c = libre < 2 * 1024 * 1024 ? p.rojo : libre < 8 * 1024 * 1024 ? p.dorado : p.verde;
            p.izq(130.0f, 120.0f, fmt::format("menus/memoria/n_libres"_i18n, mbTexto(libre)), 30.0f, c, 560.0f);
            p.der(1150.0f, 122.0f, fmt::format("menus/memoria/fw_ams"_i18n, this->firmware, this->atmosphere), 18.0f, p.tenue, 440.0f);

            // Las tres partes, con un corte entre cada una.
            const float ws = 1020.0f * this->sis / this->e.total, wa = std::max(6.0f, 1020.0f * this->agr / this->e.total);
            const struct { float x, w; NVGcolor c; } partes[] = {{0.0f, ws - 2.0f, p.tenue}, {ws + 2.0f, wa, p.fuerte}, {ws + wa + 6.0f, 1020.0f - ws - wa - 6.0f, c}};
            for (const auto& q : partes) {
                if (q.w < 1.0f) continue;
                nvgSave(p.vg);
                nvgIntersectScissor(p.vg, 130.0f + q.x, 146.0f, q.w, 46.0f);
                p.rect(130.0f, 146.0f, 1020.0f, 46.0f, 12.0f, q.c);
                nvgRestore(p.vg);
            }
            float x = 130.0f;
            const std::pair<std::string, NVGcolor> leyenda[] = {{fmt::format("menus/memoria/b_sistema"_i18n, mbTexto(this->sis)), p.tenue},
                                                                {fmt::format("menus/memoria/b_agregados"_i18n, mbTexto(this->agr)), p.fuerte},
                                                                {fmt::format("menus/memoria/b_libre"_i18n, mbTexto(libre)), c}};
            for (const auto& [t, color] : leyenda) {
                p.punto(x + 6.0f, 217.0f, 6.0f, color);
                p.izq(x + 22.0f, 217.0f, t, 17.0f, p.claro, 320.0f);
                x += p.mide(t, 17.0f) + 60.0f;
            }
            p.raya(130.0f, 246.0f, 1020.0f);

            const int mio = this->mayor == 0 ? -1 : this->mayor < 20 ? 0 : this->mayor == 20 ? 1 : this->mayor < 23 ? 2 : 3;
            static const char* const RAZON[4] = {"menus/memoria/r_19", "menus/memoria/r_20", "menus/memoria/r_21", "menus/memoria/r_23"};
            p.izq(130.0f, 274.0f, "menus/memoria/limite"_i18n, 20.0f, p.texto);
            if (mio >= 0) p.izq(130.0f, 302.0f, i18n::getStr(this->pocos23 ? "menus/memoria/r_23v" : RAZON[mio]), 17.0f, this->pocos23 ? p.dorado : p.tenue);
            const std::pair<std::string, const char*> limites[4] = {{"menus/memoria/v_19"_i18n, "40 MB"}, {"20.x", "14 MB"}, {"menus/memoria/v_21"_i18n, "7 MB"}, {"23.x", this->pocos23 ? "16 MB" : "40 MB"}};
            for (int i = 0; i < 4; ++i) {
                const float cx = 130.0f + i * 260.0f;
                const bool con = i == mio;
                p.caja(cx, 322.0f, 240.0f, 60.0f, con);
                p.izq(cx + 18.0f, con ? 343.0f : 352.0f, limites[i].first, 17.0f, con ? p.texto : p.tenue, 120.0f);
                if (con) p.izq(cx + 18.0f, 365.0f, "menus/memoria/tuyo"_i18n, 14.0f, p.acento, 120.0f);
                p.der(cx + 222.0f, 352.0f, limites[i].second, 21.0f, con ? p.acento : p.claro, 90.0f);
            }

            p.izq(130.0f, 418.0f, "menus/memoria/lista"_i18n, 18.0f, p.acento);
            p.der(1150.0f, 418.0f, "menus/memoria/apagar"_i18n, 16.0f, p.tenue);
            p.raya(130.0f, 438.0f, 1020.0f);
            if (this->total()) this->lista(p, {130.0f, 438.0f, 1020.0f, 68.0f, 3});
            else p.parrafo(130.0f, 452.0f, "menus/memoria/sin_agregados"_i18n, 18.0f, p.claro, 1020.0f, 27.0f);
        }

    private:
        const memoria::Estado e;
        uint64_t sis = 0, agr = 0;
        unsigned mayor = 0;
        std::string firmware = "—", atmosphere = "—";
        bool pocos23 = false;
    };
}  // namespace

namespace memoria {
    void abrir()
    {
        const Estado e = leer();
        std::vector<Fila> agregados, sistema;
        for (const auto& p : e.procesos) {
            if (p.agregado) agregados.push_back(filaDe(p));
            else sistema.push_back({p.nombre, fmt::format("{:016X}", p.programa), p.usado ? mbTexto(p.usado) : "—"});
        }
        vista::abrir("menus/memoria/titulo"_i18n, new Pagina(e, std::move(agregados), std::move(sistema)));
    }
}  // namespace memoria
