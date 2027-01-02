#include "diagnostics_page.hpp"

#include "nexus_tab.hpp"
#include "soporte.hpp"

#include <switch.h>

#include <memory>

#include "constants.hpp"
#include "crash_report.hpp"
#include "textos.hpp"
#include "utils.hpp"
#include "ventana_aviso.hpp"
#include "vista_oqb.hpp"

namespace i18n = brls::i18n;
using namespace i18n::literals;

/* Los juegos y los forwarders estan instalados como titulos, asi que el
   sistema sabe su nombre; para los programas del sistema que mas fallan se
   pone a mano. Si no hay nada, el modulo donde fallo ("tinfoil") dice mas que
   el id. */
std::string crashProgramName(const crash::Group& g)
{
    if (g.programId == "0100000000001000") return "menus/diagnostics/name_home"_i18n;
    if (g.programId == "010000000000100d") return "menus/diagnostics/name_hbl"_i18n;
    if (g.processName == "ovlloader") return "menus/diagnostics/name_overlays"_i18n;

    const u64 tid = std::strtoull(g.programId.c_str(), nullptr, 16);
    auto control = std::make_unique<NsApplicationControlData>();
    u64 size = 0;
    NacpLanguageEntry* entry = nullptr;
    if (R_SUCCEEDED(nsGetApplicationControlData(NsApplicationControlSource_Storage, tid, control.get(), sizeof(NsApplicationControlData), &size)) &&
        size >= sizeof(control->nacp) && util::descomprimirNombres(&control->nacp) && R_SUCCEEDED(nacpGetLanguageEntry(&control->nacp, &entry)) && entry && entry->name[0])
        return entry->name;

    if (!g.module.empty()) return g.module;
    return g.programId;
}

namespace {
    class Pagina : public vista::VistaLista
    {
    public:
        Pagina()
        {
            this->tocarAbre = false;
            this->leer();
            this->accion("menus/diagnostics/soporte"_i18n, brls::Key::X,
                         [] { abrirEnviarSoporte("OQB Updater", NexusTab::diagnosticoSoporte, NexusTab::diagnosticoIncluye()); });
            if (!this->errores.empty()) this->accion("menus/diagnostics/borrar"_i18n, brls::Key::Y, [this] { this->borrar(); });
        }

    protected:
        int total() const override { return (int)this->errores.size(); }

        void fila(const vista::Pincel& p, int i, float y, bool con) override
        {
            const float w = p.der(556.0f, y + 35.0f, this->errores[i].veces, 17.0f, p.acento, 130.0f) + 16.0f;
            p.izq(130.0f, y + 35.0f, this->errores[i].nombre, 19.0f, con ? p.texto : p.claro, 426.0f - w);
        }

        void pintar(const vista::Pincel& p) override
        {
            if (this->errores.empty()) {
                p.visto(154.0f, 142.0f, 24.0f);
                p.izq(200.0f, 130.0f, "menus/diagnostics/nada"_i18n, 28.0f, p.texto);
                p.izq(200.0f, 164.0f, "menus/diagnostics/nada_sub"_i18n, 18.0f, p.tenue);
                return;
            }
            p.izq(130.0f, 115.0f, this->resumen, 17.0f, p.tenue, 450.0f);
            this->lista(p, {130.0f, 138.0f, 426.0f, 70.0f, 7});
            p.rayaVertical(600.0f, 112.0f, 512.0f);

            const Error& e = this->errores[this->elegida];
            p.izq(640.0f, 148.0f, e.nombre, 26.0f, p.texto, 510.0f);
            float y = 184.0f;
            const std::pair<std::string, std::string> datos[] = {{"menus/diagnostics/fallo"_i18n, e.veces}, {"menus/diagnostics/ultima"_i18n, e.fecha}, {"menus/diagnostics/codigo"_i18n, e.codigo}};
            for (const auto& [a, b] : datos) {
                p.izq(640.0f, y + 22.0f, a, 18.0f, p.tenue, 200.0f);
                p.der(1150.0f, y + 22.0f, b, 18.0f, p.claro, 300.0f);
                y += 44.0f;
                p.raya(640.0f, y, 510.0f);
            }
            p.izq(640.0f, y + 38.0f, "menus/diagnostics/puede"_i18n, 18.0f, p.acento);
            float tam = 19.0f;
            while (tam > 14.0f && p.parrafo(640.0f, y + 58.0f, e.causa, tam, p.claro, 510.0f, tam * 1.6f, false) > 636.0f) tam -= 1.0f;
            p.parrafo(640.0f, y + 58.0f, e.causa, tam, p.claro, 510.0f, tam * 1.6f);
        }

    private:
        struct Error {
            std::string nombre, veces, fecha, codigo, causa;
        };

        void leer()
        {
            const auto grupos = crash::group(crash::readAll(std::vector<std::string>{CRASH_REPORTS_PATH, FATAL_REPORTS_PATH}));
            int total = 0;
            for (const auto& g : grupos) {
                total += g.count;
                const std::string causa = textos::aviso(crash::hint(g));
                this->errores.push_back({crashProgramName(g), g.count == 1 ? "menus/diagnostics/once"_i18n : fmt::format("menus/diagnostics/times"_i18n, g.count),
                                         crash::date(g.lastTimestamp), g.lastResult.empty() ? "?" : g.lastResult, causa.empty() ? "menus/diagnostics/sin_causa"_i18n : causa});
            }
            const double mb = (crash::totalSize(CRASH_REPORTS_PATH) + crash::totalSize(FATAL_REPORTS_PATH)) / (1024.0 * 1024.0);
            this->resumen = fmt::format("menus/diagnostics/resumen"_i18n, total, grupos.size(), mb);
        }

        void borrar()
        {
            if (this->errores.empty()) return;
            VentanaAviso* dialog = new VentanaAviso("menus/diagnostics/clear_confirm"_i18n);
            dialog->addButton("menus/common/no"_i18n, [dialog](brls::View*) { dialog->close(); });
            dialog->addButton("menus/common/yes"_i18n, [dialog](brls::View*) {
                dialog->close([] {
                    const int n = crash::removeAll(CRASH_REPORTS_PATH) + crash::removeAll(FATAL_REPORTS_PATH);
                    brls::Application::notify(fmt::format("menus/diagnostics/cleared"_i18n, n));
                    brls::Application::popView();
                });
            });
            dialog->setCancelable(true);
            dialog->peligro(1);
            dialog->open();
        }

        std::vector<Error> errores;
        std::string resumen;
    };
}  // namespace

namespace errores {
    void abrir() { vista::abrir("menus/tools/diagnostics"_i18n, new Pagina()); }
}  // namespace errores
