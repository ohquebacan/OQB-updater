#include "estado_pack.hpp"

#include <borealis.hpp>
#include <cstdio>
#include <filesystem>
#include <json.hpp>
#include <switch.h>

#include "arranque.hpp"
#include "constants.hpp"
#include "current_cfw.hpp"
#include "dialogo_centrado.hpp"
#include "fs.hpp"
#include "pack_version.hpp"
#include "utils.hpp"

namespace i18n = brls::i18n;
using namespace i18n::literals;

namespace estadoPack {

    namespace {
        constexpr const char PACKAGE3[] = "/atmosphere/package3";
        constexpr const char PACKAGE3_AIO[] = "/atmosphere/package3.aio";
        // Clave en pack_versions.json; empieza con _ para que no cuente como pack.
        constexpr const char CLAVE_REVISION[] = "_package3";

        // Los que renombra el payload del reinicio final (TegraExplorer, main.c).
        constexpr const char* PENDIENTES[] = {
            "/atmosphere/package3.aio",
            "/atmosphere/stratosphere.romfs.aio",
            "/payload.bin.aio",
        };

        bool hayPendientes()
        {
            std::error_code ec;
            for (const char* p : PENDIENTES)
                if (std::filesystem::exists(p, ec)) return true;
            return false;
        }

        uint32_t revisionAnotada()
        {
            const nlohmann::ordered_json registro = fs::parseJsonFile(PACK_VERSIONS_PATH);
            if (!registro.is_object()) return 0;
            const auto r = registro.find(CLAVE_REVISION);
            if (r == registro.end() || !r->is_number_unsigned()) return 0;
            return r->get<uint32_t>();
        }

        // La revisión del Atmosphère que corre: los 32 bits altos del hash de
        // git que da exosphere (el package3 guarda los mismos 8 dígitos).
        uint32_t revisionEnUso()
        {
            u64 hash = 0;
            if (R_FAILED(splGetConfig(static_cast<SplConfigItem>(65003), &hash))) return 0;
            return static_cast<uint32_t>(hash >> 32);
        }
    }  // namespace

    uint32_t revisionPackage3(const std::string& ruta)
    {
        FILE* f = std::fopen(ruta.c_str(), "rb");
        if (!f) return 0;
        unsigned char cab[0x40] = {};
        const size_t leidos = std::fread(cab, 1, sizeof(cab), f);
        std::fclose(f);
        if (leidos != sizeof(cab) || cab[0] != 'P' || cab[1] != 'K' || cab[2] != '3' || cab[3] != '1') return 0;
        return static_cast<uint32_t>(cab[0x3C]) | (static_cast<uint32_t>(cab[0x3D]) << 8) |
               (static_cast<uint32_t>(cab[0x3E]) << 16) | (static_cast<uint32_t>(cab[0x3F]) << 24);
    }

    Estado revisar()
    {
        // Sin un pack nuestro registrado no se dice nada: la app se usa también sin él.
        if (packVersion::current().empty()) return Estado::Bien;
        if (hayPendientes()) return Estado::SinTerminar;

        if (CurrentCfw::running_cfw != CFW::ams) return Estado::Bien;
        const uint32_t anotada = revisionAnotada();
        if (anotada == 0) return Estado::Bien;  // instalado con una versión que no la anotaba
        // Si el package3 de la SD ya no es el instalado, lo cambió alguien a propósito.
        if (revisionPackage3(PACKAGE3) != anotada) return Estado::Bien;
        const uint32_t enUso = revisionEnUso();
        if (enUso == 0 || enUso == anotada) return Estado::Bien;
        return Estado::SinReiniciar;
    }

    void anotarInstalado()
    {
        std::error_code ec;
        const bool pendiente = std::filesystem::exists(PACKAGE3_AIO, ec);
        const uint32_t revision = revisionPackage3(pendiente ? PACKAGE3_AIO : PACKAGE3);
        nlohmann::ordered_json registro = fs::parseJsonFile(PACK_VERSIONS_PATH);
        if (!registro.is_object()) return;  // recordInstalled ya lo creó; si no está, no se inventa
        if (revision)
            registro[CLAVE_REVISION] = revision;
        else
            registro.erase(CLAVE_REVISION);
        fs::writeJsonToFile(registro, PACK_VERSIONS_PATH);
    }

    bool avisarSiHaceFalta()
    {
        const Estado estado = revisar();
        if (estado == Estado::Bien) return false;

        const bool sinTerminar = estado == Estado::SinTerminar;
        arranque::marca(sinTerminar ? "pack: actualizacion sin terminar" : "pack: falta reiniciar");
        brls::Dialog* d = new DialogoCentrado(sinTerminar ? "menus/estado_pack/sin_terminar"_i18n : "menus/estado_pack/sin_reiniciar"_i18n, 400);
        d->addButton("menus/estado_pack/despues"_i18n, [d](brls::View*) { d->close(); });
        d->addButton(sinTerminar ? "menus/estado_pack/terminar"_i18n : "menus/common/reboot"_i18n, [d, sinTerminar](brls::View*) {
            d->close([sinTerminar] {
                if (!sinTerminar) {
                    util::shutDown(true);  // reinicia por el payload de Atmosphère (hekate)
                    return;
                }
                // Lo mismo que el botón final de la instalación (ConfirmPage_AmsUpdate).
                if (util::isErista()) {
                    util::rebootToPayload(RCM_PAYLOAD_PATH);
                    return;
                }
                if (!util::prepareMarikoPayload()) {
                    util::showDialogBoxInfo("menus/errors/mariko_payload_failed"_i18n);
                    return;
                }
                util::shutDown(true);
            });
        });
        d->setCancelable(true);
        d->open();
        return true;
    }

}  // namespace estadoPack
