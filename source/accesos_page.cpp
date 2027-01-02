#include "accesos_page.hpp"

#include <switch.h>

#include <algorithm>
#include <filesystem>
#include <memory>
#include <vector>

#include "actividad.hpp"
#include "app_updates.hpp"
#include "confirm_page.hpp"
#include "constants.hpp"
#include "forwarder.hpp"
#include "progress_event.hpp"
#include "textos.hpp"
#include "utils.hpp"
#include "ventana_aviso.hpp"
#include "vista_oqb.hpp"
#include "worker_page.hpp"

namespace i18n = brls::i18n;
using namespace i18n::literals;

namespace {
    // Los accesos directos que crea esta app usan el prefijo 0x05, fuera del rango
    // de los titulos normales. Sirve para reconocerlos entre todos los instalados.
    bool esAcceso(u64 id) { return (id >> 56) == 0x05; }

    // Los .nro de /switch/ y de /switch/<app>/, que es la otra convencion de hbmenu.
    std::vector<std::string> buscarNros()
    {
        std::vector<std::string> out;
        std::error_code ec;
        for (const auto& e : std::filesystem::directory_iterator(APP_PATH, ec)) {
            std::error_code ec2;
            if (e.is_regular_file(ec2) && e.path().extension() == ".nro") out.push_back(e.path().string());
            else if (e.is_directory(ec2))
                for (const auto& s : std::filesystem::directory_iterator(e.path(), ec2)) {
                    std::error_code ec3;
                    if (s.is_regular_file(ec3) && s.path().extension() == ".nro") out.push_back(s.path().string());
                }
        }
        std::sort(out.begin(), out.end());
        return out;
    }

    void crear(const std::string& nro, const std::string& nombre)
    {
        brls::StagedAppletFrame* frame = new MarcoEtapas();
        frame->setTitle("menus/forwarders/create_title"_i18n);
        frame->addStage((new ConfirmPage(frame, ""))->conIcono("", appUpdates::iconoDeNro(nro), nombre, "menus/forwarders/crear_sub"_i18n));
        auto resultado = std::make_shared<std::string>();
        frame->addStage(new WorkerPage(frame, "menus/apps/forwarder_creating"_i18n, [nro, resultado]() {
            auto& progreso = ProgressEvent::instance();
            fwd::Config config;
            Result rc = fwd::configFromNro(nro, config);
            if (R_SUCCEEDED(rc)) {
                fwd::aplicarIconoPropio(config);
                actividad::paso(actividad::texto("acceso_directo", config.name));
                rc = fwd::install(config, [](int paso, int total) {
                    ProgressEvent::instance().setTotalSteps(total);
                    ProgressEvent::instance().setStep(paso);
                });
            }
            *resultado = R_SUCCEEDED(rc) ? "menus/common/all_done"_i18n : fmt::format("menus/apps/forwarder_error"_i18n, textos::aviso(fwd::resultToString(rc)));
            progreso.setStep(progreso.getMax());
        }));
        frame->addStage(new ConfirmPage_Deferred(frame, resultado));
        brls::Application::pushView(frame);
    }

    class Pagina : public vista::VistaLista
    {
    public:
        Pagina()
        {
            const bool ns = R_SUCCEEDED(nsInitialize());
            for (const auto& ruta : buscarNros()) {
                auto e = std::make_unique<Entrada>();
                e->nombre = fwd::nameFromNro(ruta);
                e->detalle = ruta;
                e->yaEsta = ns && fwd::exists(ruta);
                this->nros.push_back(std::move(e));
            }
            if (ns) nsExit();
            this->leerAccesos();
            this->accion("menus/forwarders/crear"_i18n, brls::Key::A, [this] { this->aceptar(); });
            this->accion("menus/vista/cambiar"_i18n, brls::Key::R, [this] { this->ver(!this->tienes); });
        }

        void willAppear(bool resetState) override
        {
            // Al volver de crear uno: ya puede estar en el HOME.
            if (this->creando) {
                if (R_SUCCEEDED(nsInitialize())) {
                    this->creando->yaEsta = fwd::exists(this->creando->detalle);
                    nsExit();
                }
                this->creando = nullptr;
                this->leerAccesos();
            }
            VistaLista::willAppear(resetState);
        }

    protected:
        int total() const override { return (int)this->lado().size(); }

        void fila(const vista::Pincel& p, int i, float y, bool) override
        {
            Entrada& e = *this->lado()[i];
            if (!e.icono) {
                e.icono = std::make_unique<vista::Imagen>();
                if (this->tienes) e.icono->poner(iconoDe(e.id));
                else e.icono->poner(appUpdates::iconoDeNro(e.detalle));
            }
            if (!e.icono->dibujar(p, 140.0f, y + 12.0f, 68.0f, 8.0f)) {
                // Sin icono: su inicial.
                p.rect(140.0f, y + 12.0f, 68.0f, 68.0f, 8.0f, vista::Pincel::suave(p.acento, 0.16f));
                p.centro(174.0f, y + 46.0f, e.nombre.substr(0, (unsigned char)e.nombre[0] < 128 ? 1 : 2), 26.0f, p.acento, 60.0f);
            }
            float w = 0.0f;
            if (e.yaEsta && !this->tienes) {
                w = p.der(1140.0f, y + 46.0f, "menus/forwarders/ya_esta"_i18n, 17.0f, p.verde, 220.0f) + 40.0f;
                p.visto(1140.0f - w + 20.0f, y + 46.0f, 10.0f);
            }
            p.izq(230.0f, y + 33.0f, e.nombre, 21.0f, p.texto, 900.0f - w);
            p.izq(230.0f, y + 61.0f, e.detalle, 15.0f, p.tenue, 900.0f - w);
        }

        void pintar(const vista::Pincel& p) override
        {
            const std::string pestanas[2] = {"menus/forwarders/tab_crear"_i18n, "menus/forwarders/tab_tienes"_i18n};
            for (int i = 0; i < 2; ++i) {
                const bool con = (i == 1) == this->tienes;
                const float x = 130.0f + i * 250.0f;
                p.rect(x, 106.0f, 236.0f, 44.0f, 22.0f, con ? p.fuerte : vista::Pincel::suave(p.acento, 0.14f));
                p.centro(x + 118.0f, 128.0f, pestanas[i], 19.0f, con ? p.sobreAcento : p.acento, 210.0f);
                this->toque(x, 106.0f, 236.0f, 44.0f, [this, i] { this->ver(i == 1); });
            }
            p.der(1150.0f, 128.0f, this->tienes ? "menus/forwarders/nota_tienes"_i18n : "menus/forwarders/nota_crear"_i18n, 17.0f, p.tenue, 500.0f);
            if (!this->total()) {
                p.izq(130.0f, 200.0f, !this->tienes ? "menus/forwarders/sin_nros"_i18n : util::isApplet() ? "menus/common/applet_mode_not_supported"_i18n : "menus/forwarders/ninguno"_i18n, 20.0f, p.claro);
                return;
            }
            this->lista(p, {130.0f, 170.0f, 1020.0f, 92.0f, 5});
            // Los iconos lejos de lo que se ve se sueltan: pueden ser muchos.
            auto& v = this->lado();
            for (int i = 0; i < (int)v.size(); ++i)
                if (v[i]->icono && std::abs(i - this->elegida) > 14) v[i]->icono.reset();
        }

        void aceptar() override
        {
            if (this->elegida >= this->total()) return;
            Entrada* e = this->lado()[this->elegida].get();
            if (this->tienes) {
                this->borrar(e->id, e->nombre);
                return;
            }
            this->creando = e;
            crear(e->detalle, e->nombre);
        }

    private:
        struct Entrada {
            std::string nombre, detalle;  // detalle: la ruta, o el id del titulo
            u64 id = 0;
            bool yaEsta = false;
            std::unique_ptr<vista::Imagen> icono;
        };
        using Lado = std::vector<std::unique_ptr<Entrada>>;
        Lado& lado() { return this->tienes ? this->puestos : this->nros; }
        const Lado& lado() const { return this->tienes ? this->puestos : this->nros; }

        static bool control(u64 id, NsApplicationControlData& c, u64& tam)
        {
            return R_SUCCEEDED(nsGetApplicationControlData(NsApplicationControlSource_Storage, id, &c, sizeof(c), &tam)) && tam > sizeof(c.nacp);
        }

        static std::vector<uint8_t> iconoDe(u64 id)
        {
            auto c = std::make_unique<NsApplicationControlData>();
            u64 tam = 0;
            if (R_FAILED(nsInitialize())) return {};
            const bool bien = control(id, *c, tam);
            nsExit();
            return bien ? std::vector<uint8_t>(c->icon, c->icon + (tam - sizeof(c->nacp))) : std::vector<uint8_t>();
        }

        void leerAccesos()
        {
            this->puestos.clear();
            if (util::isApplet() || R_FAILED(nsInitialize())) return;
            std::vector<NsApplicationRecord> registros(64000);
            s32 n = 0;
            if (R_SUCCEEDED(nsListApplicationRecord(registros.data(), (s32)registros.size(), 0, &n))) {
                auto c = std::make_unique<NsApplicationControlData>();
                for (s32 i = 0; i < n; ++i) {
                    if (!esAcceso(registros[i].application_id)) continue;
                    auto e = std::make_unique<Entrada>();
                    e->id = registros[i].application_id;
                    e->detalle = e->nombre = util::formatApplicationId(e->id);
                    u64 tam = 0;
                    NacpLanguageEntry* idioma = nullptr;
                    if (control(e->id, *c, tam) && util::descomprimirNombres(&c->nacp) && R_SUCCEEDED(nacpGetLanguageEntry(&c->nacp, &idioma)) && idioma && idioma->name[0])
                        e->nombre = idioma->name;
                    this->puestos.push_back(std::move(e));
                }
            }
            nsExit();
        }

        void ver(bool cuales)
        {
            if (this->tienes == cuales) return;
            this->tienes = cuales;
            this->elegir(0);
            this->ayuda(brls::Key::A, cuales ? "menus/forwarders/borrar"_i18n : "menus/forwarders/crear"_i18n);
        }

        void borrar(u64 id, const std::string& nombre)
        {
            VentanaAviso* d = new VentanaAviso(fmt::format("menus/forwarders/confirm_delete"_i18n, nombre));
            d->addButton("menus/common/no"_i18n, [d](brls::View*) { d->close(); });
            d->addButton("menus/common/yes"_i18n, [this, d, id](brls::View*) {
                // Al terminar de cerrarse la ventana, para no abrir otra encima mientras sale.
                d->close([this, id] {
                    const Result rc = nsDeleteApplicationCompletely(id);
                    if (R_FAILED(rc)) {
                        util::showDialogBoxInfo(fmt::format("menus/forwarders/delete_error"_i18n, textos::aviso(fwd::resultToString(rc))));
                        return;
                    }
                    this->puestos.erase(std::remove_if(this->puestos.begin(), this->puestos.end(), [id](const auto& e) { return e->id == id; }), this->puestos.end());
                    this->elegir(this->elegida);
                    // El que se borro ya no esta en el HOME.
                    if (R_SUCCEEDED(nsInitialize())) {
                        for (auto& e : this->nros)
                            if (e->yaEsta) e->yaEsta = fwd::exists(e->detalle);
                        nsExit();
                    }
                });
            });
            d->setCancelable(true);
            d->peligro(1);
            d->open();
        }

        Lado nros, puestos;
        bool tienes = false;
        Entrada* creando = nullptr;
    };
}  // namespace

namespace accesos {
    void abrir() { vista::abrir("menus/tools/accesos"_i18n, new Pagina()); }
}  // namespace accesos
