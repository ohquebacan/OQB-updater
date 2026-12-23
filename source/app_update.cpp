#include "app_update.hpp"

#include <array>
#include <borealis.hpp>
#include <cstdio>

#include "confirm_page.hpp"
#include "constants.hpp"
#include "extract.hpp"
#include "paginas_comunes.hpp"
#include "utils.hpp"
#include "worker_page.hpp"
#include "ventana_aviso.hpp"

namespace i18n = brls::i18n;
using namespace i18n::literals;

namespace appUpdate {

    namespace {
        constexpr const char AppVersion[] = APP_VERSION;

        // El aviso es por arranque, no por vista: entrar y salir de las
        // pestanas no tiene que volver a sacarlo.
        bool noticeShown = false;

        // "7.0.0" -> 7, 0, 0. Lo que no sea numero cuenta como 0.
        std::array<int, 3> partes(const std::string& version)
        {
            std::array<int, 3> n = {0, 0, 0};
            std::sscanf(version.c_str(), "%d.%d.%d", &n[0], &n[1], &n[2]);
            return n;
        }
    }  // namespace

    bool isAvailable(const std::string& tag)
    {
        // Solo si es mayor: el dato de la ultima version puede llegar con retraso, y
        // ofrecia como nueva una anterior a la instalada.
        return !tag.empty() && partes(tag) > partes(AppVersion);
    }

    void pushFlow(const std::string& targetTag, bool hasUpdate)
    {
        brls::StagedAppletFrame* stagedFrame = new MarcoEtapas();
        using vista::Explica;
        stagedFrame->setTitle("OQB Updater");
        Explica::Datos d;
        d.titulo = fmt::format(hasUpdate ? "menus/app_update/nueva_titulo"_i18n : "menus/app_update/again_titulo"_i18n, targetTag);
        d.sub = hasUpdate ? fmt::format("menus/app_update/nueva_sub"_i18n, AppVersion) : "menus/app_update/again_sub"_i18n;
        d.filas = {{"menus/app_update/reemplaza"_i18n, Explica::Tono::Acento, "menus/app_update/reemplaza2"_i18n},
                   {"menus/app_update/queda"_i18n, Explica::Tono::Bien, "menus/app_update/queda2"_i18n},
                   {"menus/app_update/final"_i18n, Explica::Tono::Aviso, util::isForwarder() ? "menus/app_update/final_home"_i18n : "menus/app_update/final_solo"_i18n}};
        d.boton = "menus/app_update/descargar"_i18n;
        stagedFrame->addStage(new Explica(stagedFrame, d));
        stagedFrame->addStage(new WorkerPage(stagedFrame, "menus/common/downloading"_i18n,
                                             []() {
                                                 util::downloadArchive(APP_URL, contentType::app);
                                             }));
        stagedFrame->addStage(new WorkerPage(stagedFrame, "menus/common/extracting"_i18n,
                                             []() {
                                                 // Extrae el NRO a /config/aio-switch-updater/; el
                                                 // forwarder lo mueve a su sitio y lanza el nuevo binario.
                                                 util::extractArchive(contentType::app);
                                             }));
        stagedFrame->addStage(new ConfirmPage_AppUpdate(stagedFrame, util::isForwarder() ? "menus/app_update/done_reopen"_i18n : "menus/common/all_done"_i18n));
        brls::Application::pushView(stagedFrame);
    }

    void showNoticeIfAvailable(const std::string& tag)
    {
        // Marca que dejaba la opcion de volver al diseno anterior, ya retirada:
        // si quedo de una version previa, se borra.
        std::remove(DISENO_ANTERIOR_PATH);
        if (noticeShown || !isAvailable(tag))
            return;
        noticeShown = true;

        VentanaAviso* dialog = new VentanaAviso(
            fmt::format("menus/app_update/notice"_i18n, AppVersion, tag));

        // El dialogo no se cierra solo al pulsar un boton: el callback va
        // suscrito directo al click y cerrar es cosa suya. Y el flujo se abre
        // desde el callback de close(), ya terminada la animacion, para no
        // empujar una vista mientras se esta sacando otra.
        dialog->addButton("menus/app_update/notice_now"_i18n, [dialog, tag](brls::View* view) {
            dialog->close([tag]() { pushFlow(tag, true); });
        });
        dialog->addButton("menus/app_update/notice_later"_i18n, [dialog](brls::View* view) {
            dialog->close();
        });

        // Sin salida a lo bruto: que se elija una de las dos, para que el aviso
        // no se cierre sin querer y pase desapercibido.
        dialog->setCancelable(false);
        dialog->open();
    }

}  // namespace appUpdate
