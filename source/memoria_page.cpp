#include "memoria_page.hpp"

#include <switch.h>

#include <algorithm>
#include <fstream>
#include <map>

#include <json.hpp>

#include "oqb_theme.hpp"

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
                p.nombre = it != SISTEMA.end() ? it->second : fmt::format("{:016X}", programa);
            }
            e.procesos.push_back(p);
        }
        std::sort(e.procesos.begin(), e.procesos.end(), [](const Proceso& a, const Proceso& b) { return a.usado > b.usado; });
        return e;
    }
}

namespace {
    std::string mb(uint64_t b)
    {
        return b >= 1024 * 1024 ? fmt::format("{:.1f} MB", b / (1024.0 * 1024.0)) : fmt::format("{} KB", (b + 1023) / 1024);
    }
}

MemoriaPage::MemoriaPage() : brls::AppletFrame(true, true)
{
    brls::List* lista = new brls::List();
    const memoria::Estado e = memoria::leer();

    if (e.ok && e.total) {
        const int pct = static_cast<int>(e.usado * 100 / e.total);
        std::string texto = fmt::format("menus/memoria/resumen"_i18n, mb(e.usado), mb(e.total), pct, mb(e.total - e.usado));
        texto += pct >= 95 ? "menus/memoria/llena"_i18n : pct >= 85 ? "menus/memoria/casi"_i18n : "menus/memoria/bien"_i18n;
        brls::Label* resumen = new brls::Label(brls::LabelStyle::DESCRIPTION, texto, true);
        lista->addView(resumen);
    }
    else
        lista->addView(new brls::Label(brls::LabelStyle::DESCRIPTION, "menus/memoria/no_se_pudo"_i18n, true));

    // Primero los sysmodules de la SD (los que se pueden apagar), después los del sistema.
    for (int grupo = 0; grupo < 2; ++grupo) {
        bool cabecera = false;
        for (const auto& p : e.procesos) {
            if (p.agregado != (grupo == 0)) continue;
            if (!cabecera) {
                lista->addView(new brls::Header(grupo == 0 ? "menus/memoria/agregados"_i18n : "menus/memoria/sistema"_i18n));
                cabecera = true;
            }
            brls::ListItem* item = new brls::ListItem(p.nombre, "", fmt::format("{:016X}", p.programa));
            item->setValue(p.usado ? mb(p.usado) : "—");
            lista->addView(item);
        }
    }
    this->setTitle("menus/memoria/titulo"_i18n);
    this->setContentView(lista);
}
