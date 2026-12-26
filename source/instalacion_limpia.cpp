#include "hekate_idioma.hpp"
#include "bt_firmware.hpp"
#include "estado_pack.hpp"
#include "instalacion_limpia.hpp"

#include <borealis.hpp>
#include <GLFW/glfw3.h>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "confirm_page.hpp"
#include "constants.hpp"
#include "deep_clean.hpp"
#include "juego_remoto.hpp"
#include "explica_pack.hpp"
#include "download.hpp"
#include "main_frame.hpp"
#include "revisar_consola.hpp"
#include "pack_version.hpp"
#include "progress_event.hpp"
#include "oqb_theme.hpp"
#include "texto_marcado.hpp"
#include "utils.hpp"
#include "worker_page.hpp"

namespace i18n = brls::i18n;
using namespace i18n::literals;
using deep_clean::estricta::Categoria;

namespace {

    struct Estado {
        std::string nombre, url, clave, fecha;
        nlohmann::ordered_json nxlinks;  // el catalogo: que es un port y que es una app
        deep_clean::estricta::Plan plan;
        deep_clean::estricta::Opciones op;
        bool erista = true;
        bool desdeCero = true;  // «Desde cero»: solo quedan juegos, partidas, emuNAND y respaldos
    };

    std::string tam(uint64_t b)
    {
        std::string s;
        if (b >= (1ull << 30))
            s = fmt::format("{:.1f} GB", b / 1073741824.0);
        else if (b >= (1ull << 20))
            s = fmt::format("{:.0f} MB", b / 1048576.0);
        else
            s = fmt::format("{:.0f} KB", b / 1024.0);
        const std::string coma = "menus/limpia/decimal"_i18n;
        if (coma == ",") {
            const auto p = s.find('.');
            if (p != std::string::npos) s[p] = ',';
        }
        return s;
    }

    /* Cancelar en la vista previa o al confirmar: se cierran los dos marcos (el de
       la vista previa y el del pack elegido) y se vuelve a Herramientas, sin tocar
       la SD. Antes se abria otra ventana principal encima. */
    void volverAlInicio()
    {
        util::volverAtras(2);
    }

    // Los primeros nombres de una categoria, para que se sepa que hay adentro.
    std::string ejemplos(const deep_clean::estricta::Plan& plan, Categoria cat)
    {
        std::string out;
        int n = 0;
        for (const auto& e : plan.elementos) {
            if (e.cat != cat) continue;
            if (n == 3) {
                out += ", …";
                break;
            }
            const auto barra = e.ruta.find_last_of('/');
            out += (n ? ", " : "") + (barra == std::string::npos ? e.ruta : e.ruta.substr(barra + 1));
            ++n;
        }
        return out;
    }

    std::string subtitulo(const deep_clean::estricta::Plan& plan, Categoria cat)
    {
        return fmt::format("menus/limpia/cuenta"_i18n, plan.cuenta[cat], tam(plan.bytes[cat]), ejemplos(plan, cat));
    }

    /* Paso 1: que pack. Los packs propios del catalogo (los que tienen fecha
       publicada); el que esta en la SD va marcado. */
    class EligePack : public brls::List
    {
    public:
        EligePack(brls::StagedAppletFrame* frame, std::shared_ptr<Estado> estado, const nlohmann::ordered_json& nxlinks) : brls::List()
        {
            this->addView(new brls::Label(brls::LabelStyle::DESCRIPTION, "menus/limpia/intro"_i18n, true));
            const auto links = download::getLinksFromJson(util::getValueFromKey(util::getValueFromKey(nxlinks, "cfws"), "Atmosphere"));
            const nlohmann::ordered_json publicadas = packVersion::fetchPublished();
            const std::string actual = packVersion::current();
            int packs = 0;
            for (const auto& link : links) {
                const std::string url = link.second;
                if (!packVersion::couldBeTracked(url)) continue;
                const std::string clave = packVersion::keyFromUrl(url);
                const std::string fecha = packVersion::published(publicadas, clave).date;
                if (fecha.empty()) continue;
                brls::ListItem* item = new brls::ListItem(link.first);
                if (clave == actual) item->setValue("menus/limpia/en_tu_sd"_i18n, true);
                const std::string nombre = link.first;
                item->getClickEvent()->subscribe([frame, estado, url, clave, fecha, nombre](brls::View* view) {
                    if (!estado->erista && !std::filesystem::exists(MARIKO_PAYLOAD_PATH)) {
                        util::showDialogBoxInfo("menus/errors/mariko_payload_missing"_i18n);
                        return;
                    }
                    estado->url = url;
                    estado->clave = clave;
                    estado->fecha = fecha;
                    estado->nombre = nombre;
                    frame->nextStage();
                });
                this->addView(item);
                ++packs;
            }
            if (!packs) this->addView(new brls::Label(brls::LabelStyle::DESCRIPTION, "menus/limpia/sin_packs"_i18n, true));
            this->registerAction("menus/common/back"_i18n, brls::Key::B, [] {
                brls::Application::popView();
                return true;
            });
        }
    };

    // Como limpiar: «Desde cero» o «A elegir» (con interruptores).
    brls::View* eligeModo(brls::StagedAppletFrame* frame, std::shared_ptr<Estado> estado)
    {
        return new EligeLimpieza([estado] { return estado->nombre; }, [frame, estado](bool desdeCero) {
            estado->desdeCero = desdeCero;
            frame->nextStage();
        });
    }

    // La lista completa de lo que se quita y lo que se queda.
    void verLista(std::shared_ptr<Estado> estado)
    {
        static const char* CAT[] = {"menus/limpia/cat_resto", "menus/limpia/cat_app", "menus/limpia/cat_mods", "menus/limpia/cat_tema",
                                    "menus/limpia/cat_raiz", "menus/limpia/cat_port", "menus/limpia/cat_desconocida"};
        static_assert(sizeof(CAT) / sizeof(*CAT) == deep_clean::estricta::N_CATEGORIAS);
        brls::AppletFrame* marco = new brls::AppletFrame(true, true);
        marco->setTitle("menus/limpia/ver_lista"_i18n);
        brls::List* l = new brls::List();
        int n = 0;
        for (const auto& e : estado->plan.elementos) {
            if (++n > 400) {
                l->addView(new brls::Label(brls::LabelStyle::DESCRIPTION, fmt::format("menus/limpia/y_mas"_i18n, estado->plan.elementos.size() - 400), true));
                break;
            }
            const bool queda = e.cat != deep_clean::estricta::RESTOS && estado->op.conservar[e.cat];
            brls::ListItem* it = new brls::ListItem(e.ruta, "", i18n::getStr(CAT[e.cat]) + " · " + tam(e.bytes));
            it->setValue(queda ? "menus/limpia/se_queda"_i18n : "menus/limpia/se_va"_i18n, queda);
            l->addView(it);
        }
        if (estado->plan.elementos.empty())
            l->addView(new brls::Label(brls::LabelStyle::DESCRIPTION, "menus/limpia/nada"_i18n, true));
        marco->setContentView(l);
        brls::Application::pushView(marco);
    }

    /* Paso 4: revisar. Nada se borro todavia: arriba, cuanto se recupera y cuanto
       se conserva; primero lo que se decide y despues lo fijo. */
    class VistaPrevia : public brls::View
    {
        struct Fila {
            std::string titulo, sub;
            int cat;      // la categoria que se decide; -1 = fija
            bool queda;   // en las fijas
        };
        brls::StagedAppletFrame* frame;
        std::shared_ptr<Estado> estado;
        std::vector<Fila> filas;
        int decide = 0;   // cuantas se deciden (van primero)
        int elegida = 0;  // de 0 a decide - 1, las filas; decide = Continuar
        bool avisoNexus = false;

        void elegir(int i)
        {
            this->elegida = std::clamp(i, 0, this->decide);
            this->updateActionHint(brls::Key::A, this->elegida < this->decide ? "menus/limpia/cambiar"_i18n : "menus/limpia/continuar"_i18n);
        }

        void aceptar()
        {
            if (this->elegida < this->decide) {
                bool& c = this->estado->op.conservar[this->filas[this->elegida].cat];
                c = !c;
            }
            else
                this->frame->nextStage();
        }

    public:
        VistaPrevia(brls::StagedAppletFrame* frame, std::shared_ptr<Estado> e) : frame(frame), estado(std::move(e))
        {
            using namespace deep_clean::estricta;
            const auto& plan = this->estado->plan;
            // «Desde cero» solo trae PORTS, DESCONOCIDAS y RESTOS.
            const std::pair<Categoria, const char*> opciones[] = {{PORTS, "menus/limpia/ports"},
                                                                 {DESCONOCIDAS, "menus/limpia/desconocidas"},
                                                                 {APPS, "menus/limpia/apps"},
                                                                 {MODS, "menus/limpia/mods"},
                                                                 {TEMAS, "menus/limpia/temas"},
                                                                 {RAIZ, "menus/limpia/raiz"}};
            for (const auto& o : opciones)
                if (plan.cuenta[o.first]) this->filas.push_back({i18n::getStr(o.second), subtitulo(plan, o.first), o.first, false});
            this->decide = (int)this->filas.size();
            if (plan.cuenta[RESTOS]) {
                if (this->estado->desdeCero)
                    this->filas.push_back({"menus/limpia/no_del_pack"_i18n,
                                           fmt::format("menus/limpia/cuenta"_i18n, plan.cuenta[RESTOS], tam(plan.bytes[RESTOS]), "menus/limpia/no_del_pack_sub"_i18n), -1, false});
                else
                    this->filas.push_back({"menus/limpia/restos"_i18n, subtitulo(plan, RESTOS), -1, false});
            }
            this->filas.push_back({"menus/limpia/juegos"_i18n, "menus/limpia/protegido_sub"_i18n, -1, true});
            this->avisoNexus = this->estado->desdeCero && std::filesystem::exists(std::string(CONFIG_PATH) + "nexus_bacan.json");

            this->registerAction("", brls::Key::DUP, [this] {
                this->elegir(this->elegida - 1);
                return true;
            }, true);
            this->registerAction("", brls::Key::DDOWN, [this] {
                this->elegir(this->elegida + 1);
                return true;
            }, true);
            this->registerAction("menus/limpia/cambiar"_i18n, brls::Key::A, [this] {
                this->aceptar();
                return true;
            });
            this->registerAction("menus/limpia/ver_lista"_i18n, brls::Key::X, [this] {
                verLista(this->estado);
                return true;
            });
            this->registerAction("menus/limpia/cancelar"_i18n, brls::Key::B, [] {
                volverAlInicio();
                return true;
            });
            this->elegir(0);
        }

        brls::View* getDefaultFocus() override { return this; }
        // Sin el recuadro de borealis alrededor de toda la pantalla.
        void onFocusGained() override { this->focused = true; }
        void onFocusLost() override { this->focused = false; }

        void draw(NVGcontext* vg, int x, int y, unsigned width, unsigned height, brls::Style* style, brls::FrameContext* ctx) override
        {
            const float ix = x + 100.0f, ancho = width - 200.0f, der = ix + ancho;
            const NVGcolor texto = this->a(ctx->theme->textColor), tenue = this->a(ctx->theme->descriptionColor);
            const NVGcolor rojo = this->a(oqb::rojoTexto()), verde = this->a(oqb::verdeTexto()), acento = this->a(oqb::acentoClaro());
            const auto suave = [](NVGcolor c, float alfa) {
                c.a *= alfa;
                return c;
            };
            const auto derecha = [&](float hasta, float cy, const std::string& t, float tam, NVGcolor color) {
                nvgFontSize(vg, tam);
                nvgTextAlign(vg, NVG_ALIGN_RIGHT | NVG_ALIGN_MIDDLE);
                nvgFillColor(vg, color);
                nvgBeginPath(vg);
                nvgText(vg, hasta, cy, t.c_str(), nullptr);
                return nvgTextBounds(vg, 0, 0, t.c_str(), nullptr, nullptr);
            };
            nvgSave(vg);
            nvgFontFaceId(vg, ctx->fontStash->regular);
            this->touchZones.clear();

            // Lo que se recupera y lo que se conserva.
            const uint64_t borra = deep_clean::estricta::aBorrar(this->estado->plan, this->estado->op);
            const uint64_t queda = this->estado->plan.usado > borra ? this->estado->plan.usado - borra : 0;
            const std::string recuperas = "menus/limpia/recuperas"_i18n;
            marcado::linea(vg, ix, y + 28.0f, recuperas, 18.0f, ancho * 0.35f, rojo, rojo);
            const float rw = std::min(ancho * 0.35f, nvgTextBounds(vg, 0, 0, recuperas.c_str(), nullptr, nullptr));
            marcado::linea(vg, ix + rw + 10.0f, y + 26.0f, tam(borra), 28.0f, ancho * 0.2f, rojo, rojo);
            const float qw = derecha(der, y + 26.0f, this->estado->plan.usado ? tam(queda) : "—", 28.0f, verde);
            derecha(der - qw - 12.0f, y + 28.0f, "menus/limpia/se_conserva"_i18n, 18.0f, verde);

            const float by = y + 56.0f, bh = 46.0f, r = 12.0f, corte = 4.0f;
            const double total = (double)borra + (double)queda;
            float bw = total > 0.0 ? (float)(ancho * (borra / total)) : 0.0f;
            if (borra) bw = std::max(bw, 26.0f);
            if (queda) bw = std::min(bw, ancho - 26.0f);
            const auto tramo = [&](float tx, float tw, bool izq, bool dcha, NVGcolor color) {
                if (tw <= 0.0f) return;
                nvgBeginPath(vg);
                nvgRoundedRectVarying(vg, tx, by, tw, bh, izq ? r : 0.0f, dcha ? r : 0.0f, dcha ? r : 0.0f, izq ? r : 0.0f);
                nvgFillColor(vg, color);
                nvgFill(vg);
            };
            tramo(ix, queda ? bw - (borra ? corte / 2 : 0.0f) : bw, true, !queda, rojo);
            tramo(ix + bw + (borra ? corte / 2 : 0.0f), ancho - bw - (borra ? corte / 2 : 0.0f), !borra, true, verde);

            // Las filas.
            const int n = (int)this->filas.size();
            // Con el aviso de Nexus debajo, las filas le dejan sitio antes de Continuar.
            const float alto = std::min(74.0f, (this->avisoNexus ? 280.0f : 350.0f) / n);
            const bool chica = alto < 66.0f;
            float fy = y + 128.0f;
            for (int i = 0; i < n; ++i, fy += alto) {
                const Fila& f = this->filas[i];
                const bool con = i == this->elegida && i < this->decide;
                const float medio = fy + alto / 2.0f;
                if (con) {
                    nvgBeginPath(vg);
                    nvgRoundedRect(vg, ix - 14.0f, fy + 1.0f, ancho + 28.0f, alto - 2.0f, 10.0f);
                    nvgFillColor(vg, suave(acento, 0.08f));
                    nvgFill(vg);
                    nvgStrokeColor(vg, acento);
                    nvgStrokeWidth(vg, 3.0f);
                    nvgStroke(vg);
                }
                else if (i + 1 < n && !(i + 1 == this->elegida && i + 1 < this->decide)) {
                    nvgBeginPath(vg);
                    nvgRect(vg, ix, fy + alto, ancho, 1.0f);
                    nvgFillColor(vg, this->a(oqb::velo(45)));
                    nvgFill(vg);
                }
                const bool dec = f.cat >= 0;
                const bool seQueda = dec ? this->estado->op.conservar[f.cat] : f.queda;
                const NVGcolor color = seQueda ? verde : rojo;
                float libre;
                if (dec) {
                    nvgBeginPath(vg);
                    nvgRoundedRect(vg, der - 46.0f, medio - 12.0f, 46.0f, 24.0f, 12.0f);
                    nvgFillColor(vg, seQueda ? color : suave(color, 0.28f));
                    nvgFill(vg);
                    nvgBeginPath(vg);
                    nvgCircle(vg, seQueda ? der - 12.0f : der - 34.0f, medio, 9.0f);
                    nvgFillColor(vg, seQueda ? this->a(oqb::oscuro() ? nvgRGB(12, 28, 14) : nvgRGB(255, 255, 255)) : color);
                    nvgFill(vg);
                    libre = 58.0f + derecha(der - 58.0f, medio + 1.0f, seQueda ? "menus/limpia/se_queda"_i18n : "menus/limpia/se_va"_i18n, 18.0f, color);
                    this->touchZone(ix - 14.0f, fy, ancho + 28.0f, alto, [this, i] {
                        this->elegir(i);
                        this->aceptar();
                    });
                }
                else
                    libre = derecha(der, medio + 1.0f, seQueda ? "menus/limpia/protegido"_i18n : "menus/limpia/se_va"_i18n, 16.0f, suave(color, 0.8f));
                const float tw = ancho - libre - 24.0f;
                marcado::linea(vg, ix, medio - (chica ? 10.0f : 12.0f), f.titulo, chica ? 18.0f : 20.0f, tw, texto, texto);
                marcado::linea(vg, ix, medio + (chica ? 11.0f : 13.0f), f.sub, chica ? 14.0f : 15.0f, tw, tenue, tenue);
            }
            if (this->avisoNexus) {
                nvgFontSize(vg, 16.0f);
                const NVGcolor dorado = this->a(oqb::doradoTexto());
                marcado::parrafoMarcado(vg, ix, fy + 18.0f, ancho, 23.0f, "menus/limpia/cero_nexus"_i18n, dorado, dorado, true);
            }

            // Continuar.
            const bool con = this->elegida == this->decide;
            const float cw = 356.0f, ch = 56.0f, cx = x + width / 2.0f, cy = y + 514.0f;
            nvgBeginPath(vg);
            nvgRoundedRect(vg, cx - cw / 2, cy - ch / 2, cw, ch, ch / 2);
            nvgFillColor(vg, con ? this->a(oqb::acentoFuerte()) : suave(acento, 0.16f));
            nvgFill(vg);
            if (con) {
                nvgBeginPath(vg);
                nvgRoundedRect(vg, cx - cw / 2 - 6.0f, cy - ch / 2 - 6.0f, cw + 12.0f, ch + 12.0f, ch / 2 + 6.0f);
                nvgStrokeColor(vg, texto);
                nvgStrokeWidth(vg, 2.5f);
                nvgStroke(vg);
            }
            nvgFontSize(vg, 21.0f);
            nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
            nvgFillColor(vg, con ? this->a(oqb::oscuro() ? oqb::sobreAcento() : nvgRGB(255, 255, 255)) : acento);
            nvgBeginPath(vg);
            nvgText(vg, cx, cy + 1.0f, "menus/limpia/continuar"_i18n.c_str(), nullptr);
            this->touchZone(cx - cw / 2, cy - ch / 2, cw, ch, [this] {
                this->elegir(this->decide);
                this->aceptar();
            });
            nvgRestore(vg);
        }
    };

    /* Paso 5: confirmar manteniendo A tres segundos, para que no salga de un
       toque sin querer. Soltar antes vuelve a cero. */
    class Mantener : public brls::View
    {
        brls::StagedAppletFrame* frame;
        std::shared_ptr<Estado> estado;
        brls::Label* label;
        brls::Button* boton;
        std::chrono::steady_clock::time_point desde{};
        bool apretando = false, listo = false;
        static constexpr float SEGUNDOS = 3.0f;

    public:
        Mantener(brls::StagedAppletFrame* frame, std::shared_ptr<Estado> estado) : frame(frame), estado(std::move(estado))
        {
            this->label = new brls::Label(brls::LabelStyle::DIALOG, "", true);
            this->label->setHorizontalAlign(NVG_ALIGN_CENTER);
            this->label->setParent(this);
            this->boton = (new brls::Button(brls::ButtonStyle::REGULAR))->setLabel("menus/limpia/mantener"_i18n);
            this->boton->setParent(this);
            this->registerAction("menus/limpia/cancelar"_i18n, brls::Key::B, [] {
                volverAlInicio();
                return true;
            });
        }

        ~Mantener()
        {
            delete this->label;
            delete this->boton;
        }

        void draw(NVGcontext* vg, int x, int y, unsigned width, unsigned height, brls::Style* style, brls::FrameContext* ctx) override
        {
            const std::string texto = fmt::format("menus/limpia/confirmar"_i18n, tam(deep_clean::estricta::aBorrar(estado->plan, estado->op)), estado->nombre);
            if (this->label->getText() != texto) {
                this->label->setText(texto);
                this->invalidate();
            }
            this->label->frame(ctx);
            this->boton->frame(ctx);

            GLFWgamepadstate pad{};
            const bool a = glfwGetGamepadState(GLFW_JOYSTICK_1, &pad) && pad.buttons[GLFW_GAMEPAD_BUTTON_A] == GLFW_PRESS;
            float p = 0.0f;
            if (a && !this->listo) {
                if (!this->apretando) {
                    this->apretando = true;
                    this->desde = std::chrono::steady_clock::now();
                }
                p = std::min(1.0f, std::chrono::duration<float>(std::chrono::steady_clock::now() - this->desde).count() / SEGUNDOS);
            }
            else
                this->apretando = false;

            const float bw = 420.0f, bh = 10.0f, bx = x + (width - bw) / 2.0f, by = this->boton->getY() - 34.0f;
            nvgBeginPath(vg);
            nvgRoundedRect(vg, bx, by, bw, bh, bh / 2.0f);
            nvgFillColor(vg, this->a(ctx->theme->sidebarSeparatorColor));
            nvgFill(vg);
            if (p > 0.0f) {
                nvgBeginPath(vg);
                nvgRoundedRect(vg, bx, by, bw * p, bh, bh / 2.0f);
                nvgFillColor(vg, this->a(oqb::doradoTexto()));
                nvgFill(vg);
            }
            if (p >= 1.0f && !this->listo) {
                this->listo = true;
                this->frame->nextStage();
            }
        }

        void layout(NVGcontext* vg, brls::Style* style, brls::FontStash* stash) override
        {
            this->label->setWidth(this->width * 0.8f);
            this->label->invalidate(true);
            this->label->setBoundaries(this->x + this->width / 2 - this->label->getWidth() / 2, this->y + (this->height - this->label->getHeight() - this->y - style->CrashFrame.buttonHeight) / 2,
                                       this->label->getWidth(), this->label->getHeight());
            this->boton->setBoundaries(this->x + this->width / 2 - style->CrashFrame.buttonWidth / 2, this->y + (this->height - style->CrashFrame.buttonHeight * 3),
                                       style->CrashFrame.buttonWidth, style->CrashFrame.buttonHeight);
            this->boton->invalidate();
        }

        brls::View* getDefaultFocus() override { return this->boton; }
    };

    /* Paso 4 del primer marco: con el plan listo, abre el segundo (vista previa,
       confirmar, limpiar e instalar, reiniciar). Se arma aca y no al principio
       porque la vista previa necesita el plan para construirse. */
    class Puente : public brls::View
    {
        std::shared_ptr<Estado> estado;
        bool hecho = false;

    public:
        explicit Puente(std::shared_ptr<Estado> e) : estado(std::move(e)) {}

        void draw(NVGcontext* vg, int x, int y, unsigned width, unsigned height, brls::Style* style, brls::FrameContext* ctx) override
        {
            if (this->hecho) return;
            this->hecho = true;
            auto estado = this->estado;
            brls::StagedAppletFrame* marco = new MarcoEtapas();
            marco->setTitle("menus/limpia/titulo"_i18n);
            marco->addStage(new VistaPrevia(marco, estado));
            marco->addStage(new Mantener(marco, estado));
            marco->addStage((new WorkerPage(marco, "menus/limpia/trabajando"_i18n, [estado]() {
                deep_clean::estricta::ejecutar(estado->plan, estado->op);
                util::extractArchive(contentType::ams_cfw);
                if (ProgressEvent::instance().getStatusCode() <= 399) {
                    packVersion::recordInstalled(estado->clave, estado->fecha);
                    revisarConsola::guardarLista(AMS_FILENAME, estado->clave, estado->fecha);  // antes de borrar el zip
                    estadoPack::anotarInstalado();
                    hekateIdioma::trasInstalarPack();  // el pack trae hekate en inglés
                    btFirmware::alAbrir();  // la limpieza se lleva bootloader/bluetooth
                    juegoRemoto::trasPack(true);
                    std::error_code ec;
                    std::filesystem::remove(AMS_FILENAME, ec);  // 100+ MB que ya no sirven
                }
            }))->volverNiveles(2));
            marco->addStage(new ConfirmPage_AmsUpdate(marco, "menus/ams_update/reboot_rcm"_i18n, estado->erista));
            brls::Application::pushView(marco);
        }

        void layout(NVGcontext* vg, brls::Style* style, brls::FontStash* stash) override {}
    };

}  // namespace

void instalacionLimpia::abrirCon(const nlohmann::ordered_json& nxlinks, bool erista, const std::string& nombre, const std::string& url)
{
    auto estado = std::make_shared<Estado>();
    estado->erista = erista;
    estado->nxlinks = nxlinks;
    estado->nombre = nombre;
    estado->url = url;
    estado->clave = packVersion::keyFromUrl(url);
    estado->fecha = packVersion::published(packVersion::fetchPublished(), estado->clave).date;
    if (!erista && !std::filesystem::exists(MARIKO_PAYLOAD_PATH)) {
        util::showDialogBoxInfo("menus/errors/mariko_payload_missing"_i18n);
        return;
    }
    brls::StagedAppletFrame* frame = new MarcoEtapas();
    frame->setTitle("menus/limpia/titulo"_i18n);
    frame->addStage(new ExplicaPack(frame, ExplicaPack::Tipo::Limpia, nombre, estado->clave));
    frame->addStage(eligeModo(frame, estado));
    frame->addStage(new WorkerPage(frame, "menus/common/downloading"_i18n, [estado]() {
        deep_clean::logPaso("=== inicio instalacion limpia");
        util::downloadArchive(estado->url, contentType::ams_cfw);
    }));
    frame->addStage(new WorkerPage(frame, "menus/limpia/revisando"_i18n, [estado]() {
        estado->plan = estado->desdeCero ? deep_clean::estricta::armarDesdeCero(AMS_FILENAME, estado->nxlinks) : deep_clean::estricta::armar(AMS_FILENAME, estado->nxlinks);
        if (!estado->plan.valido)
            ProgressEvent::instance().setStatusCode(STATUS_INCOMPLETE_DOWNLOAD);
        ProgressEvent::instance().setStep(ProgressEvent::instance().getMax());
    }));
    frame->addStage(new Puente(estado));
    brls::Application::pushView(frame);
}

void instalacionLimpia::abrir(const nlohmann::ordered_json& nxlinks, bool erista)
{
    auto estado = std::make_shared<Estado>();
    estado->erista = erista;
    estado->nxlinks = nxlinks;
    brls::StagedAppletFrame* frame = new MarcoEtapas();
    frame->setTitle("menus/limpia/titulo"_i18n);
    frame->addStage(new EligePack(frame, estado, nxlinks));
    frame->addStage(eligeModo(frame, estado));
    frame->addStage(new WorkerPage(frame, "menus/common/downloading"_i18n, [estado]() {
        deep_clean::logPaso("=== inicio instalacion limpia");
        util::downloadArchive(estado->url, contentType::ams_cfw);
    }));
    frame->addStage(new WorkerPage(frame, "menus/limpia/revisando"_i18n, [estado]() {
        estado->plan = estado->desdeCero ? deep_clean::estricta::armarDesdeCero(AMS_FILENAME, estado->nxlinks) : deep_clean::estricta::armar(AMS_FILENAME, estado->nxlinks);
        if (!estado->plan.valido)
            ProgressEvent::instance().setStatusCode(STATUS_INCOMPLETE_DOWNLOAD);
        ProgressEvent::instance().setStep(ProgressEvent::instance().getMax());
    }));
    frame->addStage(new Puente(estado));
    brls::Application::pushView(frame);
}
