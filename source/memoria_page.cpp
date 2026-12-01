#include "memoria_page.hpp"

#include <switch.h>

#include <algorithm>
#include <filesystem>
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

    /* La barra grande de arriba: sistema (gris), agregados (verde) y libre, con
       su leyenda. Lo del sistema depende del firmware y de Atmosphère; lo que
       importa para agregar sysmodules es lo libre. */
    class BarraMemoria : public brls::View
    {
    public:
        BarraMemoria(uint64_t total, uint64_t sistema, uint64_t agregados) : total(total), sistema(sistema), agregados(agregados)
        {
            this->setHeight(300);
        }
        void layout(NVGcontext*, brls::Style*, brls::FontStash*) override {}
        /* Enfocable y sin marco: la pantalla abre aquí arriba, y con arriba se
           vuelve; si no, la lista bajaba al primer módulo y esto quedaba cortado. */
        brls::View* getDefaultFocus() override { return this; }
        // Sin el marco de foco, pero avisando a la lista para que se desplace hasta aquí.
        void onFocusGained() override
        {
            this->focused = true;
            if (this->hasParent()) this->getParent()->onChildFocusGained(this);
        }
        void onFocusLost() override { this->focused = false; }
        void draw(NVGcontext* vg, int x, int y, unsigned width, unsigned height, brls::Style* style, brls::FrameContext* ctx) override
        {
            const uint64_t libre = total > sistema + agregados ? total - sistema - agregados : 0;
            const double mbLibre = libre / (1024.0 * 1024.0);
            const NVGcolor cLibre = this->a(mbLibre < 8 ? oqb::rojoTexto() : mbLibre < 16 ? oqb::doradoTexto() : oqb::verdeTexto());
            const float px = x + 10.0f, w = width - 20.0f;
            float py = y + 10.0f;
            nvgFontFaceId(vg, ctx->fontStash->regular);

            nvgFontSize(vg, 26.0f);
            nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_TOP);
            nvgFillColor(vg, cLibre);
            nvgBeginPath(vg);
            nvgText(vg, px, py, fmt::format("menus/memoria/libres"_i18n, mb(libre)).c_str(), nullptr);
            py += 44.0f;

            // La barra.
            const float bh = 22.0f, t = (float)total;
            const float ws = w * (sistema / t), wa = w * (agregados / t);
            nvgBeginPath(vg);
            nvgRoundedRect(vg, px, py, w, bh, 8.0f);
            nvgFillColor(vg, this->a(oqb::velo(30)));
            nvgFill(vg);
            nvgSave(vg);
            nvgIntersectScissor(vg, px, py, ws + wa, bh);
            nvgBeginPath(vg);
            nvgRoundedRect(vg, px, py, w, bh, 8.0f);
            nvgFillColor(vg, this->a(oqb::acentoFuerte()));
            nvgFill(vg);
            nvgRestore(vg);
            nvgSave(vg);
            nvgIntersectScissor(vg, px, py, ws, bh);
            nvgBeginPath(vg);
            nvgRoundedRect(vg, px, py, w, bh, 8.0f);
            nvgFillColor(vg, this->a(oqb::grisTexto()));
            nvgFill(vg);
            nvgRestore(vg);
            py += bh + 18.0f;

            // La leyenda: un punto de color, el nombre y el tamaño.
            const struct { NVGcolor c; std::string texto; } filas[] = {
                {oqb::grisTexto(), fmt::format("menus/memoria/ley_sistema"_i18n, mb(sistema))},
                {oqb::acentoFuerte(), fmt::format("menus/memoria/ley_agregados"_i18n, mb(agregados))},
                {oqb::velo(60), fmt::format("menus/memoria/ley_libre"_i18n, mb(libre), mb(total))},
            };
            nvgFontSize(vg, 18.0f);
            for (const auto& f : filas) {
                nvgBeginPath(vg);
                nvgCircle(vg, px + 8.0f, py + 10.0f, 7.0f);
                nvgFillColor(vg, this->a(f.c));
                nvgFill(vg);
                nvgFillColor(vg, this->a(ctx->theme->textColor));
                nvgBeginPath(vg);
                nvgText(vg, px + 26.0f, py, f.texto.c_str(), nullptr);
                py += 28.0f;
            }
            py += 6.0f;
            nvgFontSize(vg, 16.0f);
            nvgFillColor(vg, this->a(ctx->theme->descriptionColor));
            nvgTextLineHeight(vg, 1.3f);
            nvgBeginPath(vg);
            nvgTextBox(vg, px, py, w, "menus/memoria/explica"_i18n.c_str(), nullptr);
        }

    private:
        uint64_t total, sistema, agregados;
    };
}

MemoriaPage::MemoriaPage() : brls::AppletFrame(true, true)
{
    brls::List* lista = new brls::List();
    const memoria::Estado e = memoria::leer();

    if (e.ok && e.total) {
        uint64_t sistema = 0, agregados = 0;
        memoria::repartir(e, sistema, agregados);
        lista->addView(new BarraMemoria(e.total, sistema, agregados));
    }
    else
        lista->addView(new brls::Label(brls::LabelStyle::DESCRIPTION, "menus/memoria/no_se_pudo"_i18n, true));

    // Los agregados, uno por uno (los que se pueden apagar).
    lista->addView(new brls::Header("menus/memoria/agregados"_i18n));
    int nAgregados = 0;
    for (const auto& p : e.procesos) {
        if (!p.agregado) continue;
        // Qué hace y de dónde viene; si no lo conocemos, se dice.
        const Conocido* c = conocido(p.programa);
        // Sin toolbox.json el nombre es el número del título: si lo conocemos, el suyo.
        std::string nombre = c && p.nombre == fmt::format("{:016X}", p.programa) ? std::string(c->nombre) : p.nombre;
        std::string sub;
        /* Horizon-OC usa el mismo número que sys-clk (es un derivado): se distingue
           por su loader hoc.kip o su carpeta de ajustes. */
        std::error_code ec;
        const bool horizon = p.programa == 0x00FF0000636C6BFF &&
                             (std::filesystem::exists("/atmosphere/kips/hoc.kip", ec) || std::filesystem::exists("/config/horizon-oc", ec));
        if (horizon) {
            nombre = "Horizon-OC";
            sub = "menus/memoria/m_horizonoc"_i18n + "  ·  " + "menus/memoria/origen_oc"_i18n;
        }
        else if (c) {
            const char* origen = c->origen == 0 ? "menus/memoria/origen_pack" : c->origen == 1 ? "menus/memoria/origen_tienda" : "menus/memoria/origen_conocido";
            sub = i18n::getStr(std::string("menus/memoria/m_") + c->clave) + "  ·  " + i18n::getStr(origen);
        }
        else
            sub = "menus/memoria/origen_desconocido"_i18n;
        brls::ListItem* item = new brls::ListItem(nombre, "", sub);
        item->setValue(p.usado ? mb(p.usado) : "—");
        lista->addView(item);
        ++nAgregados;
    }
    if (!nAgregados) lista->addView(new brls::Label(brls::LabelStyle::DESCRIPTION, "menus/memoria/sin_agregados"_i18n, true));

    // Los del sistema, en una línea que abre la lista completa.
    std::vector<memoria::Proceso> delSistema;
    for (const auto& p : e.procesos)
        if (!p.agregado) delSistema.push_back(p);
    lista->addView(new brls::Header("menus/memoria/sistema"_i18n));
    brls::ListItem* ver = new brls::ListItem(fmt::format("menus/memoria/ver_sistema"_i18n, delSistema.size()), "", "menus/memoria/ver_sistema_sub"_i18n);
    ver->getClickEvent()->subscribe([delSistema](brls::View*) {
        brls::List* l = new brls::List();
        for (const auto& p : delSistema) {
            brls::ListItem* item = new brls::ListItem(p.nombre, "", fmt::format("{:016X}", p.programa));
            item->setValue(p.usado ? mb(p.usado) : "—");
            l->addView(item);
        }
        brls::AppletFrame* frame = new brls::AppletFrame(true, true);
        frame->setContentView(l);
        brls::PopupFrame::open("menus/memoria/sistema"_i18n, frame, "", "");
    });
    lista->addView(ver);

    this->setTitle("menus/memoria/titulo"_i18n);
    this->setContentView(lista);
}
