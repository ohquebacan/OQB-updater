#include "firmware_page.hpp"

#include <switch.h>

#include <filesystem>
#include <memory>
#include <vector>

#include "app_updates.hpp"
#include "confirm_page.hpp"
#include "constants.hpp"
#include "dialogue_page.hpp"
#include "download.hpp"
#include "fs.hpp"
#include "pack_version.hpp"
#include "paginas_comunes.hpp"
#include "progress_event.hpp"
#include "textos.hpp"
#include "utils.hpp"
#include "ventana_aviso.hpp"
#include "worker_page.hpp"

namespace i18n = brls::i18n;
using namespace i18n::literals;

namespace {
    struct Firmware {
        std::string nombre, url;
        std::string etiqueta;  // del catalogo, junto al nombre
        std::string nota;      // va en la confirmacion
        /* Lo que se ofrece junto con este firmware: una app del catalogo ("app",
           por su nombre) y un video tutorial ("video", va en QR). */
        std::string ofertaNombre, ofertaUrl, video;
        /* "pack_minimo": fecha del primer pack que soporta este firmware. Con un
           pack anterior en la SD (o ninguno nuestro) no se deja bajarlo: el
           firmware nuevo con un Atmosphere viejo casi seguro no arranca.
           "9999" = todavia no hay pack para ese firmware. */
        std::string bloqueo;
        bool elTuyo = false;
    };

    std::string numeroDe(const std::string& nombre) { return nombre.rfind("Firmware ", 0) == 0 ? nombre.substr(9) : nombre; }

    std::string texto(const nlohmann::ordered_json& j, const char* clave) { return j.contains(clave) && j[clave].is_string() ? j[clave].get<std::string>() : ""; }

    std::vector<Firmware> leer(const nlohmann::ordered_json& nxlinks, const std::string& actual)
    {
        std::vector<Firmware> lista;
        const auto etiquetas = nxlinks.find("firmwares_etiquetas");
        for (const auto& [nombre, url] : download::getLinksFromJson(util::getValueFromKey(nxlinks, contentTypeNames[(int)contentType::fw].data()))) {
            Firmware f;
            f.nombre = nombre;
            f.url = url;
            const std::string numero = numeroDe(nombre);
            // «23.6.0» o «23.6.0 (algo)».
            f.elTuyo = !actual.empty() && numero.rfind(actual, 0) == 0 && (numero.size() == actual.size() || !(std::isdigit((unsigned char)numero[actual.size()]) || numero[actual.size()] == '.'));
            if (etiquetas != nxlinks.end() && etiquetas->is_object() && etiquetas->contains(nombre) && (*etiquetas)[nombre].is_object()) {
                const auto& e = (*etiquetas)[nombre];
                f.etiqueta = textos::catalogo(texto(e, "etiqueta"));
                f.nota = textos::catalogo(texto(e, "nota"));
                f.video = texto(e, "video");
                const std::string minimo = texto(e, "pack_minimo");
                if (!minimo.empty()) {
                    const std::string pack = packVersion::current();
                    const std::string fechaPack = pack.empty() ? std::string() : packVersion::installed(pack);
                    if (minimo.rfind("9999", 0) == 0) f.bloqueo = fmt::format("menus/firmware/sin_pack"_i18n, numero);
                    else if (fechaPack.empty() || fechaPack < minimo) {
                        // AAAA-MM-DD -> DD/MM/AAAA
                        const std::string bonita = minimo.size() >= 10 ? minimo.substr(8, 2) + "/" + minimo.substr(5, 2) + "/" + minimo.substr(0, 4) : minimo;
                        f.bloqueo = fmt::format("menus/firmware/pack_viejo"_i18n, numero, bonita);
                    }
                }
                const std::string app = texto(e, "app");
                const auto apps = nxlinks.find("apps");
                if (!app.empty() && apps != nxlinks.end() && apps->is_object()) {
                    const std::string u = texto(*apps, app.c_str());
                    // Solo un .nro suelto, y si no esta ya en la SD.
                    if (u.size() > 4 && u.substr(u.size() - 4) == ".nro" && !appUpdates::isInstalled(nxlinks, u)) {
                        f.ofertaNombre = app;
                        f.ofertaUrl = u;
                    }
                }
            }
            lista.push_back(std::move(f));
        }
        return lista;
    }

    void bajar(const nlohmann::ordered_json& nxlinks, const Firmware& f)
    {
        brls::StagedAppletFrame* frame = new MarcoEtapas();
        frame->setTitle("menus/main/download_firmware"_i18n);
        frame->addStage(new ConfirmPage(frame, "menus/common/download"_i18n + f.nombre + (f.nota.empty() ? "" : "\n\n" + f.nota)));
        /* Con un tema o un menu alternativo activo, el firmware nuevo puede no arrancar
           el menu HOME: se avisa y, si sigue, se quita antes de descargar. */
        if (util::hayTemaActivo()) {
            frame->addStage(new DialoguePage_confirm(frame, "menus/main/theme_warning"_i18n));
            frame->addStage(new WorkerPage(frame, "menus/firmware/quitando_tema"_i18n, []() {
                util::quitarTemaActivo();
                ProgressEvent::instance().setStep(ProgressEvent::instance().getMax());
            }));
        }
        // Firmware compatible con Nextendo: ofrecer la app de una vez.
        auto llevarOferta = std::make_shared<bool>(false);
        if (!f.ofertaUrl.empty()) frame->addStage(new DialoguePage_optional(frame, fmt::format("menus/firmware/offer_app"_i18n, f.ofertaNombre), llevarOferta));
        const std::string url = f.url;
        frame->addStage(new WorkerPage(frame, "menus/common/downloading"_i18n, [url]() { util::downloadArchive(url, contentType::fw); }));
        frame->addStage(new WorkerPage(frame, "menus/common/extracting"_i18n, []() { util::extractArchive(contentType::fw); }));
        if (!f.ofertaUrl.empty()) {
            const std::string app = f.ofertaUrl, destino = util::resolveNroDestination(app.substr(app.rfind('/') + 1)), fecha = appUpdates::published(nxlinks, app);
            frame->addStage(new WorkerPage(frame, "menus/common/downloading"_i18n, [llevarOferta, app, destino, fecha]() {
                if (!*llevarOferta) return;
                fs::createTree(destino.substr(0, destino.rfind('/') + 1));
                if (download::bajarYReemplazar(app, destino) == 200) appUpdates::recordInstalled(app, fecha);
            }));
        }
        if (!f.video.empty()) {
            vista::PaginaQr::Datos d;
            d.url = f.video;
            d.pie = "menus/donar/escanea"_i18n;
            d.titulo = "menus/firmware/tutorial_title"_i18n;
            d.sub = "menus/firmware/tu_sub"_i18n;
            d.pasos = {{"menus/firmware/tu_1"_i18n, "menus/firmware/tu_1b"_i18n}, {"menus/firmware/tu_2"_i18n, "menus/firmware/tu_2b"_i18n}, {"menus/firmware/tu_3"_i18n, "menus/firmware/tu_3b"_i18n}};
            d.boton = "menus/common/continue"_i18n;
            d.alPulsar = [frame] { frame->nextStage(); };
            frame->addStage(new vista::PaginaQr(d));
        }
        const std::string listo = "menus/common/all_done"_i18n;
        if (std::filesystem::exists(DAYBREAK_PATH)) frame->addStage(new DialoguePage_fw(frame, listo));
        else frame->addStage(new ConfirmPage_Done(frame, listo));
        brls::Application::pushView(frame);
    }

    class Pagina : public vista::VistaLista
    {
    public:
        explicit Pagina(const nlohmann::ordered_json& nxlinks) : nxlinks(nxlinks)
        {
            const u32 v = hosversionGet();
            this->actual = fmt::format("{}.{}.{}", HOSVER_MAJOR(v), HOSVER_MINOR(v), HOSVER_MICRO(v));
            this->lista_ = leer(nxlinks, this->actual);
            if (!this->lista_.empty()) this->accion("menus/app_update/descargar"_i18n, brls::Key::A, [this] { this->aceptar(); });
        }

    protected:
        int total() const override { return (int)this->lista_.size(); }

        void fila(const vista::Pincel& p, int i, float y, bool) override
        {
            const Firmware& f = this->lista_[i];
            float der = 1150.0f;
            const std::string e = !f.bloqueo.empty() ? "menus/firmware/actualiza_pack"_i18n : f.etiqueta;
            if (!e.empty()) {
                const NVGcolor c = f.bloqueo.empty() ? p.verde : p.dorado;
                der -= p.pildora(0, 0, e, c, false);
                p.pildora(der, y + 30.0f, e, c);
                der -= 20.0f;
            }
            if (f.elTuyo) der -= p.der(der, y + 30.0f, "menus/firmware/el_tuyo"_i18n, 17.0f, p.tenue, 200.0f) + 20.0f;
            p.izq(130.0f, y + 30.0f, f.nombre, 21.0f, p.texto, der - 130.0f);
        }

        void pintar(const vista::Pincel& p) override
        {
            p.izq(130.0f, 134.0f, fmt::format("menus/firmware/tienes"_i18n, this->actual), 30.0f, p.texto);
            p.izq(130.0f, 172.0f, this->lista_.empty() ? "menus/firmware/nada"_i18n : "menus/firmware/tienes_sub"_i18n, 19.0f, p.tenue);
            if (this->total()) this->lista(p, {130.0f, 200.0f, 1020.0f, 60.0f, 7});
        }

        void aceptar() override
        {
            if (this->elegida >= this->total()) return;
            const Firmware& f = this->lista_[this->elegida];
            if (f.bloqueo.empty()) {
                bajar(this->nxlinks, f);
                return;
            }
            VentanaAviso* aviso = new VentanaAviso(f.bloqueo);
            aviso->addButton("menus/common/back"_i18n, [aviso](brls::View*) { aviso->close(); });
            aviso->setCancelable(true);
            aviso->open();
        }

    private:
        const nlohmann::ordered_json nxlinks;
        std::string actual;
        std::vector<Firmware> lista_;
    };
}  // namespace

namespace firmwares {
    void abrir(const nlohmann::ordered_json& nxlinks) { vista::abrir("menus/main/download_firmware"_i18n, new Pagina(nxlinks)); }
}  // namespace firmwares
