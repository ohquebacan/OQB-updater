#include "openpak_marcas.hpp"

#include <switch.h>

#include <algorithm>
#include <atomic>
#include <filesystem>
#include <memory>
#include <thread>
#include <vector>

#include "confirm_page.hpp"
#include "current_cfw.hpp"
#include "openpak_catalogo.hpp"
#include "openpak_juegos.hpp"
#include "remoto_dibujo.hpp"
#include "utils.hpp"
#include "ventana_aviso.hpp"
#include "vista_oqb.hpp"

extern "C" {
#include "system.h"
}

namespace i18n = brls::i18n;
using namespace i18n::literals;
using vista::Pincel;

namespace {

    std::string t(const std::string& clave) { return i18n::getStr("menus/openpak_marcas/" + clave); }

    /* Las marcas que se prenden y se apagan. Cada una tiene su campo en los ajustes de
       OpenPak; la última fila es el color, que se elige aparte. */
    struct Opcion {
        const char* nombre;  // el de sus textos
        bool openpak_home_settings::*campo;
    };
    constexpr Opcion OPCIONES[] = {
        {"gente", &openpak_home_settings::badges},
        {"amigos", &openpak_home_settings::friends},
        {"evento", &openpak_home_settings::event_tags},
        {"flecha", &openpak_home_settings::update_badges},
        {"compat", &openpak_home_settings::supported_marks},
        {"avisos", &openpak_home_settings::toasts},
    };
    constexpr int COLOR = std::size(OPCIONES), FILAS = COLOR + 1;
    constexpr const char* COLORES[] = {"clasico", "medianoche", "neon", "nintendo"};  // en el orden de openpak_home_theme

    /* sys-icon usa el mismo servicio que las marcas y solo cabe uno: si arranca con la
       consola, OpenPak le deja el lugar. Nexus trae el suyo y pone las dos cosas. */
    bool ganaSysIcon()
    {
        std::error_code ec;
        return !CurrentCfw::nexusCorriendo() && std::filesystem::exists("/atmosphere/contents/00FF69636F6EFF00/flags/boot2.flag", ec);
    }

    // Un juego de la consola para la muestra: de preferencia, uno que ya funciona con OpenPak.
    class Muestra
    {
    public:
        Muestra()
        {
            // Nada se escapa del hilo: una excepción suelta cierra la app de golpe.
            const auto trabajo = [this] {
                try {
                    this->buscar();
                }
                catch (...) {
                }
                this->listo = true;
            };
            try {
                this->hilo = std::thread(trabajo);
            }
            catch (...) {
                this->listo = true;  // la consola no da más hilos: la muestra va sin juego
            }
        }
        ~Muestra()
        {
            if (this->hilo.joinable()) this->hilo.join();
        }

        std::atomic<bool> listo{false};
        std::string nombre;
        std::vector<uint8_t> icono;  // JPEG

    private:
        std::thread hilo;

        bool leer(u64 id, const std::string& suNombre)
        {
            auto control = std::make_unique<NsApplicationControlData>();
            u64 tam = 0;
            if (R_FAILED(nsGetApplicationControlData(NsApplicationControlSource_Storage, id, control.get(), sizeof(NsApplicationControlData), &tam)) || tam <= sizeof(control->nacp)) return false;
            this->nombre = suNombre;
            NacpLanguageEntry* idioma = nullptr;
            if (this->nombre.empty() && R_SUCCEEDED(nacpGetLanguageEntry(&control->nacp, &idioma)) && idioma)
                this->nombre.assign(idioma->name, strnlen(idioma->name, sizeof(idioma->name)));
            this->icono.assign(control->icon, control->icon + (std::min<u64>(tam, sizeof(NsApplicationControlData)) - sizeof(control->nacp)));
            return true;
        }

        void buscar()
        {
            std::vector<openpakCatalogo::Titulo> catalogo;
            const auto instalados = openpakJuegos::instalados(catalogo);
            // `instalados` trae también las otras regiones del mismo juego: se prueba cada una.
            for (const auto& x : catalogo) {
                if (x.nivel != openpakCatalogo::Nivel::Funciona) continue;
                for (const auto id : x.ids)
                    if (instalados.count(id) && this->leer(id, x.nombre)) return;
            }
            for (const auto id : instalados)
                if (this->leer(id, "")) return;
        }
    };

    class Pagina : public vista::Vista
    {
    public:
        Pagina() : Vista(30.0f, 0.0f), sysIcon(ganaSysIcon())
        {
            openpak_home_settings_load(&this->ajustes);
            for (const char* capa : {"gente", "amigos", "evento", "compat", "flecha"})
                this->capas.emplace_back(capa, std::make_unique<vista::Imagen>())
                    .second->poner(fmt::format("romfs:/openpak/marcas/{}.png", capa));
            this->logo.poner("romfs:/openpak/logo.png");
            this->accion(t("cambiar"), brls::Key::A, [this] { this->cambiar(); });
            this->accion("menus/vista/volver"_i18n, brls::Key::B, [] { brls::Application::popView(); });
            this->tecla(brls::Key::DUP, [this] { this->elegida = std::max(0, this->elegida - 1); });
            this->tecla(brls::Key::DDOWN, [this] { this->elegida = std::min(FILAS - 1, this->elegida + 1); });
        }

    protected:
        void pintar(const Pincel& p) override
        {
            remoto::conLetra(p, vista::letraTitulos(p.vg), 1.0f, [&] { p.izq(56.0f, 54.0f, t("titulo"), 40.0f, p.texto, 800.0f); });
            p.der(1224.0f, 54.0f, t("al_momento"), 17.0f, p.tenue, 340.0f);
            for (int i = 0; i < FILAS; ++i) this->pintarFila(p, i);
            this->pintarMuestra(p);
            this->pintarNota(p);
        }

    private:
        static constexpr float X = 56.0f, ANCHO = 676.0f, ALTO = 65.0f, LADO_X = 756.0f, LADO_ANCHO = 468.0f;

        openpak_home_settings ajustes{};
        const bool sysIcon;
        int elegida = 0;
        Muestra muestra;
        bool puesta = false;
        vista::Imagen icono, logo;
        std::vector<std::pair<std::string, std::unique_ptr<vista::Imagen>>> capas;

        void pintarFila(const Pincel& p, int i)
        {
            const float y = 92.0f + 73.0f * i, medio = y + ALTO / 2;
            const bool con = i == this->elegida;
            remoto::tarjeta(p, X, y, ANCHO, ALTO, 14.0f);
            if (con) {
                p.rect(X, y, ANCHO, ALTO, 14.0f, Pincel::suave(p.acento, 0.07f));
                remoto::elegido(p, X, y, ANCHO, ALTO, 14.0f);
            }
            const std::string nombre = i == COLOR ? "color" : OPCIONES[i].nombre;
            float ocupa = 50.0f;
            if (i == COLOR) {
                const float fx = X + ANCHO - 32.0f;
                nvgBeginPath(p.vg);
                nvgMoveTo(p.vg, fx, medio - 6.0f);
                nvgLineTo(p.vg, fx + 6.0f, medio);
                nvgLineTo(p.vg, fx, medio + 6.0f);
                nvgStrokeColor(p.vg, p.tenue);
                nvgStrokeWidth(p.vg, 2.0f);
                nvgStroke(p.vg);
                ocupa = p.der(fx - 10.0f, medio, t(COLORES[this->color()]), 17.0f, p.acento, 200.0f) + 20.0f;
            }
            else
                this->interruptor(p, X + ANCHO - 26.0f, medio, this->ajustes.*OPCIONES[i].campo);
            const float ancho = ANCHO - 22.0f - 26.0f - ocupa - 16.0f;
            p.izq(X + 22.0f, y + 22.0f, t(nombre), 19.0f, p.texto, ancho);
            p.izq(X + 22.0f, y + 45.0f, t(nombre + "_sub"), 15.0f, p.tenue, ancho);
            this->toque(X, y, ANCHO, ALTO, [this, i] {
                this->elegida = i;
                this->cambiar();
            });
        }

        // El de la app es verde y más chico: aquí va con el color del tema, como los de la sección.
        void interruptor(const Pincel& p, float der, float cy, bool si) const
        {
            p.rect(der - 50.0f, cy - 13.5f, 50.0f, 27.0f, 13.5f, si ? p.fuerte : Pincel::suave(p.tenue, 0.28f));
            p.punto(si ? der - 12.0f : der - 37.0f, cy, 10.0f, si ? p.sobreAcento : p.tenue);
        }

        int color() const { return std::clamp(this->ajustes.home_theme, 0, static_cast<int>(std::size(COLORES)) - 1); }

        bool seVe(const std::string& capa) const
        {
            if (this->sysIcon) return false;
            if (capa == "gente") return this->ajustes.badges && !this->ajustes.friends;
            if (capa == "amigos") return this->ajustes.badges && this->ajustes.friends;  // el mismo número, en azul
            if (capa == "evento") return this->ajustes.event_tags;
            if (capa == "compat") return this->ajustes.supported_marks;
            return this->ajustes.update_badges;
        }

        // Un ícono como en el menú HOME: su fondo gris y el nombre abajo, sea cual sea el tema de la app.
        void pintarMuestra(const Pincel& p)
        {
            if (!this->puesta && this->muestra.listo) {
                this->puesta = true;
                if (!this->muestra.icono.empty()) this->icono.poner(std::move(this->muestra.icono));
            }
            p.rect(LADO_X, 92.0f, LADO_ANCHO, 349.0f, 16.0f, Pincel::suave(nvgRGB(45, 45, 45), p.alfa));
            constexpr float IX = 862.0f, IY = 114.0f, LADO = 256.0f;
            if (!this->puesta) return;
            if (!this->icono.dibujar(p, IX, IY, LADO, 0.0f)) {
                p.rect(IX, IY, LADO, LADO, 0.0f, Pincel::suave(nvgRGB(80, 80, 80), p.alfa));
                this->logo.dibujar(p, IX + 64.0f, IY + 64.0f, 128.0f, 0.0f);
            }
            for (const auto& [nombre, imagen] : this->capas)
                if (this->seVe(nombre)) imagen->dibujar(p, IX, IY, LADO, 0.0f);
            p.centro(LADO_X + LADO_ANCHO / 2, 405.0f, this->muestra.nombre.empty() ? t("tu_juego") : this->muestra.nombre, 19.0f, Pincel::suave(nvgRGB(47, 211, 230), p.alfa), LADO_ANCHO - 40.0f);
        }

        void pintarNota(const Pincel& p) const
        {
            constexpr float Y = 457.0f, H = 138.0f;
            const std::string cual = this->sysIcon ? "sysicon" : "chat";
            p.rect(LADO_X, Y, LADO_ANCHO, H, 14.0f, Pincel::suave(p.dorado, 0.10f));
            p.rect(LADO_X, Y + 16.0f, 4.0f, H - 32.0f, 2.0f, p.dorado);
            p.izq(LADO_X + 24.0f, Y + 27.0f, t(cual), 18.0f, p.texto, LADO_ANCHO - 48.0f);
            p.parrafo(LADO_X + 24.0f, Y + 43.0f, t(cual + "_sub"), 15.0f, p.claro, LADO_ANCHO - 48.0f, 22.0f);
        }

        void cambiar()
        {
            if (this->elegida == COLOR) {
                this->elegirColor();
                return;
            }
            openpak_home_settings nuevos = this->ajustes;
            bool& valor = nuevos.*OPCIONES[this->elegida].campo;
            valor = !valor;
            this->aplicar(nuevos);
        }

        // Lo guarda y lo manda al menú HOME. Si la SD no deja, todo queda como estaba.
        bool aplicar(const openpak_home_settings& nuevos)
        {
            if (!openpak_home_settings_apply_live(&nuevos, nullptr)) {
                openpak_home_settings_save(&this->ajustes);
                util::showDialogBoxInfo(t("fallo"));
                return false;
            }
            this->ajustes = nuevos;
            return true;
        }

        void elegirColor()
        {
            auto* d = new VentanaAviso(t("color"), t("color_que"));
            for (int i = 0; i < static_cast<int>(std::size(COLORES)); ++i)
                d->addButton(t(COLORES[i]), [this, d, i](brls::View*) { d->close([this, i] { this->ponerColor(i); }); });
            d->principal(this->color());
            d->open();
        }

        void ponerColor(int i)
        {
            if (i == this->color()) return;
            openpak_home_settings nuevos = this->ajustes;
            nuevos.home_theme = i;
            if (!this->aplicar(nuevos)) return;
            const bool erista = util::isErista();
            auto* d = new VentanaAviso(t("color_listo"), t(erista ? "color_reinicia" : "color_apaga"));
            // «Más tarde» va primero: una segunda A sin querer no apaga la consola.
            d->addButton("menus/openpak/pa_luego"_i18n, [d](brls::View*) { d->close(); });
            d->addButton(erista ? "menus/common/reboot"_i18n : "menus/common/shut_down"_i18n, [d, erista](brls::View*) { d->close([erista] { ConfirmPage_AmsUpdate::reiniciar(erista); }); });
            d->open();
        }
    };

}  // namespace

namespace openpakMarcas {

    void abrir() { brls::Application::pushView(new vista::Marco(new Pagina())); }

}  // namespace openpakMarcas
