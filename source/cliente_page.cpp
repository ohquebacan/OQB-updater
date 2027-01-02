#include "cliente_page.hpp"

#include <switch.h>

#include <algorithm>
#include <ctime>
#include <vector>

#include "constants.hpp"
#include "crash_report.hpp"
#include "diagnostics_page.hpp"
#include "pack_version.hpp"
#include "paginas_comunes.hpp"
#include "protection.hpp"
#include "textos.hpp"
#include "utils.hpp"

namespace i18n = brls::i18n;
using namespace i18n::literals;

namespace {

    std::string fechaLegible(const std::string& iso)
    {
        if (iso.size() != 10) return iso;
        return iso.substr(8, 2) + "/" + iso.substr(5, 2) + "/" + iso.substr(0, 4);
    }

    std::string version(u64 v)
    {
        return fmt::format("{}.{}.{}", (v >> 16) & 0xFF, (v >> 8) & 0xFF, v & 0xFF);
    }

    std::string atmosphere()
    {
        u64 v = 0;
        if (R_FAILED(splGetConfig(static_cast<SplConfigItem>(65000), &v))) return "";
        return fmt::format("{}.{}.{}", (v >> 56) & 0xFF, (v >> 48) & 0xFF, (v >> 40) & 0xFF);
    }

    std::string protecciones()
    {
        const auto checks = protection::runOnConsole();
        if (!protection::anyFailed(checks))
            return protection::sysnandOnlineHere(checks) ? "menus/cliente/prot_sysnand_online"_i18n : "menus/cliente/prot_ok"_i18n;
        if (protection::failedOnlyByNextendo(checks)) return "menus/cliente/prot_nextendo"_i18n;
        std::string fallan;
        for (const auto& c : checks)
            if (c.status == protection::Status::Fail) fallan += (fallan.empty() ? "" : ", ") + textos::aviso(c.name);
        return fmt::format("menus/cliente/prot_fail"_i18n, fallan);
    }

    // Todo lo que OQB necesita para dar soporte sin preguntar. Va en el QR, que
    // abre la pagina de OQB; la firma permite saber si es un cliente de verdad.
    nlohmann::ordered_json datosSoporte(const cliente::Estado& e)
    {
        nlohmann::ordered_json d;
        d["id"] = e.idhex;
        d["n"] = e.nombre;
        d["f"] = e.fecha;
        d["s"] = e.firma;
        d["mod"] = util::isErista() ? "Erista (v1)" : "Mariko (v2)";
        d["fw"] = version(hosversionGet());
        d["ams"] = atmosphere();
        d["app"] = APP_VERSION;

        const std::string pack = packVersion::current();
        if (!pack.empty()) {
            std::string nombre = pack.size() > 4 ? pack.substr(0, pack.size() - 4) : pack;
            d["pack"] = nombre + " · " + fechaLegible(packVersion::installed(pack));
        }

        d["prot"] = protecciones();

        char ahora[20];
        const std::time_t t = std::time(nullptr);
        std::tm tm{};
        localtime_r(&t, &tm);
        std::strftime(ahora, sizeof(ahora), "%d/%m/%Y %H:%M", &tm);
        d["t"] = ahora;

        // Los tres programas que fallaron mas recientemente.
        nlohmann::ordered_json err = nlohmann::ordered_json::array();
        const auto grupos = crash::group(crash::readAll(std::vector<std::string>{CRASH_REPORTS_PATH, FATAL_REPORTS_PATH}));
        for (size_t i = 0; i < grupos.size() && i < 3; ++i)
            err.push_back({crashProgramName(grupos[i]), grupos[i].count, grupos[i].lastResult, crash::date(grupos[i].lastTimestamp)});
        d["err"] = err;
        return d;
    }

    void activar(const std::function<void(const cliente::Estado&)>& alActivar)
    {
        cliente::Estado nuevo;
        switch (cliente::activar(nuevo)) {
            case cliente::Activacion::Ok:
                if (alActivar) alActivar(nuevo);
                // Primero se cierra la pagina y despues se avisa: al reves, se cerraba el aviso.
                brls::Application::popView(brls::ViewAnimation::FADE, [nombre = nuevo.nombre] { util::showDialogBoxInfo(fmt::format("menus/cliente/activado"_i18n, nombre)); });
                break;
            case cliente::Activacion::NoRegistrada: util::showDialogBoxInfo("menus/cliente/no_registrada"_i18n); break;
            case cliente::Activacion::SinRed: util::showDialogBoxInfo("menus/cliente/sin_red"_i18n); break;
            case cliente::Activacion::Invalida: util::showDialogBoxInfo("menus/cliente/invalida"_i18n); break;
        }
    }

}  // namespace

namespace clienteOqb {
    void abrir(std::function<void(const cliente::Estado&)> alActivar)
    {
        using vista::PaginaQr;
        const cliente::Estado estado = cliente::cargar();
        if (estado.idhex.empty()) {
            util::showDialogBoxInfo("menus/cliente/no_id"_i18n);
            return;
        }
        PaginaQr::Datos d;
        d.pie = cliente::codigoDe(estado.idhex);
        if (estado.valido) {
            const nlohmann::ordered_json datos = datosSoporte(estado);
            const std::string pack = datos.value("pack", "");
            const auto dato = PaginaQr::Marca::Nada;
            d.url = cliente::urlSoporte(datos);
            d.titulo = estado.nombre;
            d.etiqueta = "menus/cliente/registrado"_i18n;
            d.sub = "menus/cliente/sop_sub"_i18n;
            d.pasos = {{"menus/cliente/fw_ams"_i18n, datos.value("fw", "") + "  ·  " + datos.value("ams", ""), dato},
                       {"menus/cliente/pack"_i18n, pack.empty() ? "menus/cliente/sin_pack"_i18n : pack, dato},
                       {"menus/cliente/prot"_i18n, datos.value("prot", ""), dato},
                       {"menus/cliente/desde"_i18n, fechaLegible(estado.fecha), dato}};
        }
        else {
            // El QR lo escanea OQB al instalar: abre el registro con el codigo ya puesto.
            d.url = cliente::urlRegistro(estado.idhex);
            d.titulo = "menus/cliente/reg_titulo"_i18n;
            d.etiqueta = "menus/cliente/no_registrada_corto"_i18n;
            d.etiquetaBien = false;
            d.sub = "menus/cliente/reg_sub"_i18n;
            d.pasos = {{"menus/cliente/reg_1"_i18n, "menus/cliente/reg_1b"_i18n}, {"menus/cliente/reg_2"_i18n, "menus/cliente/reg_2b"_i18n}, {"menus/cliente/reg_3"_i18n, "menus/cliente/reg_3b"_i18n}};
            d.boton = "menus/cliente/activar"_i18n;
            d.alPulsar = [alActivar] { activar(alActivar); };
        }
        vista::abrir("menus/cliente/titulo"_i18n, new PaginaQr(d));
    }
}  // namespace clienteOqb
