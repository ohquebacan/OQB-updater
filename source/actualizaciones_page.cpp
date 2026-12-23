#include "actualizaciones_page.hpp"

#include <switch.h>

#include <json.hpp>
#include <memory>
#include <vector>

#include "constants.hpp"
#include "current_cfw.hpp"
#include "download.hpp"
#include "download_cheats_page.hpp"
#include "utils.hpp"
#include "vista_oqb.hpp"

namespace i18n = brls::i18n;
using namespace i18n::literals;

namespace {
    // Las versiones van de 65536 en 65536: la 131072 es la segunda actualizacion.
    std::string numero(u32 v)
    {
        return v % 65536 ? "v" + std::to_string(v) : std::to_string(v / 65536);
    }

    class Pagina : public vista::VistaLista
    {
    public:
        explicit Pagina(nlohmann::ordered_json v) : versiones(std::move(v))
        {
            this->conFoco = false;
            this->tocarAbre = false;
            if (this->versiones.empty() || util::isApplet()) return;
            std::vector<NsApplicationRecord> registros(64000);
            s32 n = 0;
            if (R_SUCCEEDED(nsListApplicationRecord(registros.data(), (s32)registros.size(), 0, &n)))
                for (s32 i = 0; i < n; ++i) this->porVer.push_back(registros[i].application_id);
        }

    protected:
        int total() const override { return (int)this->juegos.size(); }

        void fila(const vista::Pincel& p, int i, float y, bool) override
        {
            Juego& j = *this->juegos[i];
            j.icono.dibujar(p, 134.0f, y + 14.0f, 84.0f, 10.0f);
            const float w = std::max(p.der(1150.0f, y + 40.0f, fmt::format("menus/tools/act_tienes"_i18n, numero(j.tengo), numero(j.ultima)), 21.0f, p.dorado, 420.0f),
                                     p.der(1150.0f, y + 74.0f, fmt::format("v{}  ›  v{}", j.tengo, j.ultima), 16.0f, p.tenue, 420.0f));
            p.izq(240.0f, y + 40.0f, j.nombre, 24.0f, p.texto, 890.0f - w);
            p.izq(240.0f, y + 74.0f, util::formatApplicationId(j.id), 16.0f, p.tenue, 300.0f);
        }

        void pintar(const vista::Pincel& p) override
        {
            this->revisar();
            const int n = this->total();
            std::string titulo, sub = "menus/tools/act_sub"_i18n;
            NVGcolor c = p.dorado;
            if (util::isApplet()) {
                p.parrafo(130.0f, 110.0f, "menus/common/applet_mode_not_supported"_i18n, 20.0f, p.claro, 1020.0f, 30.0f);
                return;
            }
            if (this->versiones.empty()) {
                titulo = "menus/tools/act_sin_red"_i18n;
                sub = "menus/tools/act_sin_red_sub"_i18n;
            }
            else if (this->vistos < this->porVer.size()) {
                titulo = fmt::format("menus/tools/act_buscando"_i18n, this->vistos, this->porVer.size());
                c = p.texto;
            }
            else if (n) titulo = n == 1 ? "menus/tools/act_uno"_i18n : fmt::format("menus/tools/act_varios"_i18n, n);
            else {
                titulo = this->porVer.empty() ? "menus/tools/act_sin_juegos"_i18n : "menus/tools/act_nada"_i18n;
                c = this->porVer.empty() ? p.texto : p.verde;
            }
            p.izq(130.0f, 126.0f, titulo, 24.0f, c);
            p.izq(130.0f, 158.0f, sub, 18.0f, p.tenue);
            if (n) {
                p.raya(130.0f, 190.0f, 1020.0f);
                this->lista(p, {130.0f, 190.0f, 1020.0f, 112.0f, 4});
            }
        }

    private:
        struct Juego {
            u64 id;
            u32 tengo, ultima;
            std::string nombre;
            vista::Imagen icono;
        };

        // Pocos por cuadro: asi la pantalla responde y se puede salir a la mitad.
        void revisar()
        {
            for (int k = 0; k < 4 && this->vistos < this->porVer.size(); ++k) {
                const u64 id = this->porVer[this->vistos++];
                const auto e = this->versiones.find(util::formatApplicationId(id));
                if (e == this->versiones.end() || !e->is_object() || !e->contains("latest") || !(*e)["latest"].is_number()) continue;
                const u32 ultima = (*e)["latest"], tengo = cheats_util::GetVersion(id);
                if (tengo >= ultima) continue;
                // El nombre y el icono, solo de los que tienen actualizacion: leerlos es lento.
                auto control = std::make_unique<NsApplicationControlData>();
                u64 tam = 0;
                NacpLanguageEntry* idioma = nullptr;
                auto j = std::make_unique<Juego>();
                j->id = id;
                j->tengo = tengo;
                j->ultima = ultima;
                j->nombre = util::formatApplicationId(id);
                if (R_FAILED(nsGetApplicationControlData(NsApplicationControlSource_Storage, id, control.get(), sizeof(NsApplicationControlData), &tam)) || tam <= sizeof(control->nacp))
                    continue;
                j->icono.poner(std::vector<uint8_t>(control->icon, control->icon + (tam - sizeof(control->nacp))));
                if (util::descomprimirNombres(&control->nacp) && R_SUCCEEDED(nacpGetLanguageEntry(&control->nacp, &idioma)) && idioma && idioma->name[0]) j->nombre = idioma->name;
                this->juegos.push_back(std::move(j));
            }
        }

        const nlohmann::ordered_json versiones;
        std::vector<u64> porVer;
        size_t vistos = 0;
        std::vector<std::unique_ptr<Juego>> juegos;
    };
}  // namespace

namespace actualizaciones {
    void abrir()
    {
        nlohmann::ordered_json versiones;
        download::getRequest(LOOKUP_TABLE_URL, versiones);
        vista::abrir("menus/tools/outdated_titles"_i18n, new Pagina(std::move(versiones)));
    }
}  // namespace actualizaciones
