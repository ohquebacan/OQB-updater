#include "protection_page.hpp"

#include <algorithm>

#include "paginas_comunes.hpp"
#include "protection.hpp"
#include "textos.hpp"

namespace i18n = brls::i18n;
using namespace i18n::literals;

namespace {
    using vista::Comprobacion;
    using Estado = Comprobacion::Estado;

    Comprobacion::Datos leer()
    {
        const auto checks = protection::runOnConsole();
        Comprobacion::Datos d;
        const auto poner = [&d](Estado e, const char* clave) {
            d.estado = e;
            d.titulo = i18n::getStr(std::string("menus/protection/") + clave);
            d.sub = i18n::getStr(std::string("menus/protection/") + clave + "_sub");
        };
        const bool avisos = std::any_of(checks.begin(), checks.end(), [](const auto& c) { return c.status == protection::Status::Warning; });
        if (protection::failedOnlyByNextendo(checks)) poner(Estado::Revisar, "v_nextendo");
        // Sin fallas del bloqueo DNS no se dice que la consola llega a Nintendo: falta otra cosa (PRODINFO, por ejemplo).
        else if (protection::anyFailed(checks)) poner(Estado::Mal, protection::dnsBlockingOk(checks) ? "v_falta" : "v_mal");
        else if (protection::sysnandOnlineHere(checks)) poner(Estado::Revisar, "v_online");
        else if (avisos) poner(Estado::Revisar, "v_aviso");
        else {
            poner(Estado::Bien, "v_ok");
            if (protection::openPakActive(checks)) d.sub = "menus/protection/v_openpak_sub"_i18n;
        }
        for (const auto& c : checks) {
            const bool ok = c.status == protection::Status::Ok, mal = c.status == protection::Status::Fail && !c.byNextendo;
            const std::string detalle = textos::aviso(c.detail);
            d.pruebas.push_back({textos::aviso(c.name), c.byNextendo ? fmt::format("menus/protection/nextendo_detail"_i18n, detalle) : detalle,
                                 ok ? "menus/protection/ok"_i18n : mal ? "menus/protection/falla"_i18n : c.byNextendo ? "menus/protection/nextendo"_i18n : "menus/protection/warning"_i18n,
                                 ok ? Estado::Bien : mal ? Estado::Mal : Estado::Revisar});
        }
        return d;
    }
}  // namespace

namespace protecciones {
    void abrir() { vista::abrir("menus/tools/protection"_i18n, new Comprobacion(leer)); }
}  // namespace protecciones
