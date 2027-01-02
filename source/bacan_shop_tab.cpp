#include "bacan_shop_tab.hpp"

#include <switch.h>

#include <algorithm>
#include <filesystem>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include "app_updates.hpp"
#include "pagina_oqb.hpp"
#include "fs.hpp"
#include "instalar_app.hpp"
#include "list_download_tab.hpp"
#include "pack_list_item.hpp"
#include "pack_version.hpp"
#include "partidas_page.hpp"
#include "protection_page.hpp"
#include "textos.hpp"
#include "trucos_page.hpp"
#include "oqb_theme.hpp"
#include "utils.hpp"
#include "vista_oqb.hpp"

namespace i18n = brls::i18n;
using namespace i18n::literals;

namespace {
    constexpr const char NOMBRE[] = "Bacán Shop";
    constexpr const char VISTO_PATH[] = "/config/aio-switch-updater/bacan_visto";
    int visto = -1;  // -1: todavia no se miro el archivo

    // Menos que esto y es probable que un juego no quepa.
    constexpr double ESPACIO_MINIMO_GB = 10.0;

    /* Las imagenes del romfs se crean una vez por sesion: la pestana se vuelve
       a armar cada vez que se vuelve al inicio. */
    int imagen(NVGcontext* vg, const char* ruta)
    {
        static std::map<std::string, int> cache;
        const auto it = cache.find(ruta);
        if (it != cache.end())
            return it->second;
        const int id = nvgCreateImage(vg, ruta, 0);
        cache[ruta] = id;
        return id;
    }

    void dibujarImagen(NVGcontext* vg, int id, float x, float y, float lado, float radio, float alfa)
    {
        if (id <= 0)
            return;
        nvgBeginPath(vg);
        nvgRoundedRect(vg, x, y, lado, lado, radio);
        nvgFillPaint(vg, nvgImagePattern(vg, x, y, lado, lado, 0, id, alfa));
        nvgFill(vg);
    }

    /* La ficha de arriba: icono, que se hace en la tienda y su estado, con el
       verde de su icono. No recibe foco: las acciones van en sus botones. */
    class Ficha : public brls::View, public ConBoton
    {
    private:
        std::string estado;
        bool aviso;  // en dorado: sin instalar o con version nueva
        static constexpr float MARGEN = 14.0f, ANCHO_BOTON = 156.0f;

    public:
        Ficha(const std::string& estado, bool aviso) : estado(estado), aviso(aviso)
        {
            this->redondos = true;
            this->setHeight(200);
        }

        // Instalada: abrir, grande, y debajo volver a instalar (o actualizar).
        bool dosBotones = false;
        int botones() const override { return this->dosBotones ? 2 : 1; }
        void lugarBoton(int i, float ancho, float alto, float& x, float& y, float& w, float& h) const override
        {
            w = ANCHO_BOTON;
            x = ancho - 28.0f - w;
            h = i == 0 ? 52.0f : 38.0f;
            y = this->dosBotones ? (alto - 104.0f) / 2 + (i == 0 ? 0.0f : 66.0f) : (alto - h) / 2;
        }

        void draw(NVGcontext* vg, int x, int y, unsigned width, unsigned height, brls::Style* style, brls::FrameContext* ctx) override
        {
            const float cx = x, cy = y + MARGEN, cw = width, ch = height - MARGEN * 2, radio = 18.0f;
            const auto conAlfa = [this](float alfa) {
                NVGcolor c = nvgRGB(62, 190, 72);  // el verde de su icono
                c.a = alfa;
                return this->a(c);
            };
            const float fuerza = oqb::oscuro() ? 0.30f : 0.22f;
            nvgBeginPath(vg);
            nvgRoundedRect(vg, cx, cy, cw, ch, radio);
            nvgFillColor(vg, this->a(oqb::tarjeta()));
            nvgFill(vg);
            nvgBeginPath(vg);
            nvgRoundedRect(vg, cx, cy, cw, ch, radio);
            nvgFillPaint(vg, nvgLinearGradient(vg, cx, cy, cx + cw, cy + ch, conAlfa(fuerza), conAlfa(fuerza * 0.32f)));
            nvgFill(vg);
            nvgStrokeColor(vg, conAlfa(0.75f));
            nvgStrokeWidth(vg, 1.5f);
            nvgStroke(vg);

            const float lado = 120.0f, ix = cx + 26.0f, iy = cy + (ch - lado) / 2.0f;
            nvgBeginPath(vg);
            nvgRect(vg, ix - 24, iy - 24, lado + 48, lado + 48);
            nvgFillPaint(vg, nvgBoxGradient(vg, ix, iy + 4, lado, lado, 24.0f, 26.0f, this->a(nvgRGBA(0, 0, 0, oqb::oscuro() ? 130 : 60)), this->a(nvgRGBA(0, 0, 0, 0))));
            nvgFill(vg);
            dibujarImagen(vg, imagen(vg, "romfs:/bacan/icono.png"), ix, iy, lado, 24.0f, this->getAlpha());

            // El nombre ya esta en el titulo de la pagina y en el icono: aca, que se hace.
            const float tx = ix + lado + 28.0f, fin = cx + cw - 28.0f - ANCHO_BOTON - 24.0f;
            const NVGcolor texto = this->a(ctx->theme->textColor);
            const std::string titulo = "menus/bacan/tienda_titulo"_i18n;
            const int fuerte = nvgFindFont(vg, "bebas");
            nvgFontFaceId(vg, fuerte >= 0 ? fuerte : ctx->fontStash->regular);
            nvgFontSize(vg, 42.0f);
            nvgTextLetterSpacing(vg, 1.0f);
            nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
            nvgFillColor(vg, texto);
            nvgBeginPath(vg);
            nvgText(vg, tx, cy + 46.0f, titulo.c_str(), nullptr);
            const float px = tx + nvgTextBounds(vg, 0, 0, titulo.c_str(), nullptr, nullptr) + 14.0f;
            nvgTextLetterSpacing(vg, 0.0f);
            nvgFontFaceId(vg, ctx->fontStash->regular);

            const auto pildora = [&](float bx, float by, float alto, const std::string& t, NVGcolor fondo, NVGcolor letra) {
                nvgFontSize(vg, 14.0f);
                const float w = nvgTextBounds(vg, 0, 0, t.c_str(), nullptr, nullptr) + 24.0f;
                if (bx + w > fin) return w;
                nvgBeginPath(vg);
                nvgRoundedRect(vg, bx, by, w, alto, alto / 2);
                nvgFillColor(vg, fondo);
                nvgFill(vg);
                nvgFillColor(vg, letra);
                nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
                nvgBeginPath(vg);
                nvgText(vg, bx + w / 2, by + alto / 2 + 1, t.c_str(), nullptr);
                return w;
            };
            pildora(px, cy + 31.0f, 26.0f, this->estado, this->a(this->aviso ? nvgRGBA(230, 185, 92, 46) : nvgRGBA(52, 213, 131, 46)),
                    this->a(this->aviso ? oqb::doradoTexto() : oqb::verdeTexto()));

            nvgFontSize(vg, 17.0f);
            nvgTextLineHeight(vg, 1.3f);
            nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_TOP);
            nvgFillColor(vg, texto);
            nvgBeginPath(vg);
            nvgTextBox(vg, tx, cy + 76.0f, fin - tx, "menus/bacan/tienda_lema"_i18n.c_str(), nullptr);

            float fx = tx;
            for (const std::string& p : {"menus/bacan/tienda_p1"_i18n, "menus/bacan/tienda_p2"_i18n, "menus/bacan/tienda_p3"_i18n})
                fx += pildora(fx, cy + 112.0f, 30.0f, p, this->a(oqb::velo(26)), texto) + 8.0f;
            nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_TOP);
        }

        void layout(NVGcontext* vg, brls::Style* style, brls::FontStash* stash) override {}

        // Al terminar una instalacion: la pildora pasa a "Al dia" sin rearmar la pestana.
        void cambiarEstado(const std::string& nuevo, bool conAviso)
        {
            this->estado = nuevo;
            this->aviso = conAviso;
        }
    };

    /* Sin instalar: una sola ficha, grande, con que es, el boton y tres razones.
       Los iconos sobresalen del cuadro de cada una. */
    class FichaGrande : public brls::View, public ConBoton
    {
    public:
        FichaGrande()
        {
            this->redondos = true;
            this->setHeight(436);
        }

        void lugarBoton(int, float, float, float& x, float& y, float& w, float& h) const override
        {
            x = 232.0f;
            y = MARGEN + 148.0f;
            w = 300.0f;
            h = 56.0f;
        }

        void draw(NVGcontext* vg, int ix, int iy, unsigned width, unsigned height, brls::Style*, brls::FrameContext* ctx) override
        {
            const float x = ix, y = iy + MARGEN, w = width, h = height - MARGEN * 2;
            const NVGcolor texto = this->a(ctx->theme->textColor), tenue = this->a(ctx->theme->descriptionColor), verde = this->a(oqb::verdeTexto());
            const auto marca = [this](float alfa) {
                NVGcolor c = nvgRGB(62, 190, 72);  // el verde de su icono
                c.a = alfa;
                return this->a(c);
            };
            const auto cuadro = [vg](float cx, float cy, float cw, float ch, float r, NVGcolor c) {
                nvgBeginPath(vg);
                nvgRoundedRect(vg, cx, cy, cw, ch, r);
                nvgFillColor(vg, c);
                nvgFill(vg);
            };
            const auto escribir = [vg](float tx, float cy, float tam, NVGcolor c, const std::string& t, int lado = NVG_ALIGN_LEFT) {
                nvgFontSize(vg, tam);
                nvgTextAlign(vg, lado | NVG_ALIGN_MIDDLE);
                nvgFillColor(vg, c);
                nvgBeginPath(vg);
                nvgText(vg, tx, cy, t.c_str(), nullptr);
            };

            cuadro(x, y, w, h, 20.0f, this->a(oqb::tarjeta()));
            const float fuerza = oqb::oscuro() ? 0.40f : 0.24f;
            nvgBeginPath(vg);
            nvgRoundedRect(vg, x, y, w, h, 20.0f);
            nvgFillPaint(vg, nvgLinearGradient(vg, x, y, x + w, y + h, marca(fuerza), marca(fuerza * 0.2f)));
            nvgFill(vg);
            nvgStrokeColor(vg, marca(0.75f));
            nvgStrokeWidth(vg, 2.0f);
            nvgStroke(vg);

            dibujarImagen(vg, imagen(vg, "romfs:/bacan/icono.png"), x + 32.0f, y + 30.0f, 168.0f, 30.0f, this->getAlpha());

            const float tx = x + 232.0f, fin = x + w - 32.0f;
            const int grande = vista::letraGrande(vg);
            const std::string titulo = "menus/bacan/g_titulo"_i18n;
            nvgFontFaceId(vg, grande >= 0 ? grande : ctx->fontStash->regular);
            escribir(tx, y + 58.0f, 52.0f, texto, titulo);
            const float px = tx + nvgTextBounds(vg, 0, 0, titulo.c_str(), nullptr, nullptr) + 18.0f;
            nvgFontFaceId(vg, ctx->fontStash->regular);
            const std::string nuestra = "menus/bacan/jksv_nuestra"_i18n;
            nvgFontSize(vg, 16.0f);
            const float pw = nvgTextBounds(vg, 0, 0, nuestra.c_str(), nullptr, nullptr) + 26.0f;
            if (px + pw <= fin) {
                NVGcolor fondo = verde;
                fondo.a *= 0.17f;
                cuadro(px, y + 41.0f, pw, 30.0f, 15.0f, fondo);
                escribir(px + pw / 2, y + 57.0f, 16.0f, verde, nuestra, NVG_ALIGN_CENTER);
            }
            nvgFontSize(vg, 20.0f);
            nvgTextLineHeight(vg, 1.2f);
            nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_TOP);
            nvgFillColor(vg, texto);
            nvgBeginPath(vg);
            nvgTextBox(vg, tx, y + 84.0f, fin - tx, "menus/bacan/g_texto"_i18n.c_str(), nullptr);
            // Al lado del boton, que dibuja la pagina.
            escribir(tx + 326.0f, y + 165.0f, 17.0f, verde, "menus/bacan/g_un_paso"_i18n);
            escribir(tx + 326.0f, y + 190.0f, 16.0f, tenue, "menus/bacan/g_despues"_i18n);

            const struct { const char* icono; float alto; std::string titulo, texto; } razones[3] = {
                {"romfs:/bacan/tienda.png", 104.0f, "menus/bacan/g_1"_i18n, "menus/bacan/g_1b"_i18n},
                {"romfs:/bacan/sigue.png", 90.0f, "menus/bacan/g_2"_i18n, "menus/bacan/g_2b"_i18n},
                {"romfs:/bacan/retro.png", 104.0f, "menus/bacan/g_3"_i18n, "menus/bacan/g_3b"_i18n}};
            const float rw = (w - 64.0f - 32.0f) / 3.0f;
            for (int i = 0; i < 3; ++i) {
                const auto& r = razones[i];
                const float rx = x + 32.0f + i * (rw + 16.0f), ry = y + 226.0f;
                cuadro(rx, ry + 53.0f, rw, 129.0f, 14.0f, this->a(oqb::tarjeta()));
                nvgStrokeColor(vg, marca(0.30f));
                nvgStrokeWidth(vg, 1.0f);
                nvgStroke(vg);
                // Centrado en el borde de arriba del cuadro: la mitad queda fuera.
                if (const int id = imagen(vg, r.icono); id > 0) {
                    int iw = 0, ih = 0;
                    nvgImageSize(vg, id, &iw, &ih);
                    const float dw = ih > 0 ? r.alto * iw / ih : r.alto, dx = rx + (rw - dw) / 2, dy = ry + 53.0f - r.alto / 2;
                    nvgBeginPath(vg);
                    nvgRect(vg, dx, dy, dw, r.alto);
                    nvgFillPaint(vg, nvgImagePattern(vg, dx, dy, dw, r.alto, 0, id, this->getAlpha()));
                    nvgFill(vg);
                }
                escribir(rx + 18.0f, ry + 121.0f, 18.0f, texto, r.titulo);
                nvgFontSize(vg, 15.0f);
                nvgTextLineHeight(vg, 1.15f);
                nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_TOP);
                nvgFillColor(vg, tenue);
                nvgBeginPath(vg);
                nvgTextBox(vg, rx + 18.0f, ry + 137.0f, rw - 30.0f, r.texto.c_str(), nullptr);
            }
            nvgTextLineHeight(vg, 1.0f);
            nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_TOP);
        }

        void layout(NVGcontext*, brls::Style*, brls::FontStash*) override {}

    private:
        static constexpr float MARGEN = 6.0f;
    };

    std::string gb(double valor)
    {
        return fmt::format("{:.1f} GB", valor);
    }

    /* El enlace de una app del catalogo, en la seccion de apps que este. */
    std::string enlace(const nlohmann::ordered_json& nxlinks, const std::string& nombre)
    {
        if (!nxlinks.is_object())
            return "";
        for (auto s = nxlinks.begin(); s != nxlinks.end(); ++s) {
            if (s.key().rfind("apps", 0) != 0 || !s.value().is_object())
                continue;
            // apps_descripciones tambien tiene las apps como clave: solo enlaces.
            const auto it = s.value().find(nombre);
            if (it != s.value().end() && it->is_string() && it->get<std::string>().rfind("http", 0) == 0)
                return it->get<std::string>();
        }
        return "";
    }

    std::string sinEspacios(std::string texto)
    {
        const auto fin = texto.find_last_not_of(" \t\r\n");
        texto.erase(fin == std::string::npos ? 0 : fin + 1);
        return texto;
    }

    /* La version de trucos publicada y la descargada. Vacia la publicada sin
       conexion; vacia la descargada si nunca se bajaron. */
    std::pair<std::string, std::string> versionesTrucos()
    {
        // Ya la pidio la precarga del arranque: no toca la red aqui.
        util::revisarBaseTrucos();
        return {sinEspacios(util::getCheatsVersion()), sinEspacios(util::readFile(CHEATS_VERSION))};
    }

    // Una app sugerida, con su icono para la tarjeta de PaginaOqb.
    class ItemConIcono : public PackListItem, public ConIcono
    {
    public:
        using PackListItem::PackListItem;
    };

    // Lo principal de la seccion (JKSV BACAN y los trucos): su tarjeta ocupa la fila entera.
    class ItemDestacado : public ItemConIcono, public Destacada
    {
    public:
        using ItemConIcono::ItemConIcono;
    };

    class ItemDuo : public ItemConIcono, public MitadDuo
    {
    public:
        using ItemConIcono::ItemConIcono;
    };

    /* El estado de una app: sin ella, A la instala; con version nueva, la
       actualiza; al dia, la abre si tiene un .nro que abrir (los sysmodules y
       plugins no: ahi A la reinstala). */
    void ponerEstado(const nlohmann::ordered_json& nxlinks, const std::string& direccion, PackListItem* item)
    {
        const bool instalada = appUpdates::isInstalled(nxlinks, direccion);
        item->clearValue();
        if (auto* ci = dynamic_cast<ConIcono*>(item)) ci->porInstalar = !instalada;
        if (!instalada)
            item->setValue("menus/bacan/instalar_valor"_i18n, false, false);
        else if (appUpdates::hasUpdate(nxlinks, appUpdates::installed(), direccion))
            item->setWarningValue("menus/apps/new_version"_i18n);
        else
            item->setPositiveValue(appUpdates::rutaParaAbrir(nxlinks, direccion).empty() ? "menus/apps/installed"_i18n : "menus/bacan/abrir_valor"_i18n);
    }

    // Icono, estado y lo que hace A en una app del catalogo.
    void prepararApp(BacanShopTab* lista, const nlohmann::ordered_json& nxlinks, ItemConIcono* item, const std::string& nombre, const std::string& direccion)
    {
        item->iconoRuta = appUpdates::rutaIcono(nxlinks, direccion);
        if (item->iconoRuta.empty()) {
            item->iconoBytes = appUpdates::iconoInstalado(nxlinks, direccion);
            if (item->iconoBytes.empty()) item->iconoRuta = "romfs:/iconos/generico.png";
        }
        ponerEstado(nxlinks, direccion, item);
        const nlohmann::ordered_json links = nxlinks;
        // Se mira al tocar: tras instalarla desde aqui mismo, A ya la abre.
        item->getClickEvent()->subscribe([links, nombre, direccion](brls::View* view) {
            const bool ya = appUpdates::isInstalled(links, direccion) && !appUpdates::hasUpdate(links, appUpdates::installed(), direccion);
            const std::string abrir = ya ? appUpdates::rutaParaAbrir(links, direccion) : "";
            if (!abrir.empty())
                util::abrirAppInstalada(abrir, nombre);
            else
                instalarAppDelCatalogo(links, nombre, direccion);
        });
        lista->sugeridas.emplace_back(item, direccion);
    }

    /* Trucos: la lista que antes tenia su propia pestana, en una ventana. Va
       aqui porque es lo que se usa despues de instalar un juego. */
    void estadoTrucos(PackListItem* item)
    {
        auto* d = dynamic_cast<Destacada*>(item);
        const auto [nueva, tengo] = versionesTrucos();
        if (tengo.empty()) {
            item->setWarningValue("menus/bacan/trucos_sin"_i18n);
            d->botonAviso = "menus/bacan/trucos_bajar"_i18n;
        }
        else if (!nueva.empty() && nueva != tengo) {
            item->setWarningValue(fmt::format("menus/bacan/trucos_nuevos"_i18n, nueva));
            d->botonAviso = "menus/bacan/jksv_actualizar"_i18n;
        }
        else
            item->setPositiveValue("menus/bacan/trucos_al_dia"_i18n);
    }

    PackListItem* agregarTrucos(brls::List* lista)
    {
        ItemDestacado* item = new ItemDestacado("menus/bacan/trucos_titulo"_i18n);
        item->iconoRuta = "romfs:/bacan/trucos.png";
        item->lema = "menus/bacan/trucos_lema"_i18n;
        item->puntos = {"menus/bacan/trucos_p1"_i18n, "menus/bacan/trucos_p2"_i18n, "menus/bacan/trucos_p3"_i18n};
        item->etiqueta = "menus/bacan/trucos_al_dia"_i18n;
        item->boton = "menus/trucos/ver"_i18n;
        item->colorA = item->colorB = nvgRGB(240, 94, 46);  // el naranja de su icono
        item->unColor = true;
        estadoTrucos(item);
        // La pantalla de Trucos: cada juego con su version y si tiene trucos para
        // ella. Bajar o administrar la base queda en esa pantalla, con X.
        item->getClickEvent()->subscribe([](brls::View* view) { trucos::abrir(); });
        lista->addView(item);
        return item;
    }

    // Los juegos instalados con partida completa (partidas.json del catalogo, en nxlinks como "_partidas").
    std::vector<std::pair<u64, std::string>> juegosConPartida(const nlohmann::ordered_json& nxlinks)
    {
        std::vector<std::pair<u64, std::string>> juegos;
        if (!nxlinks.is_object())
            return juegos;
        const auto raiz = nxlinks.find("_partidas");
        if (raiz == nxlinks.end() || !raiz->is_object() || !raiz->contains("partidas") || !(*raiz)["partidas"].is_array())
            return juegos;

        // Solo los IDs de lo instalado: sin leer el NACP de cada juego, que es lo lento.
        std::set<u64> instalados;
        {
            constexpr s32 MAXIMO = 64000;
            std::vector<NsApplicationRecord> registros(MAXIMO);
            s32 total = 0;
            if (R_SUCCEEDED(nsListApplicationRecord(registros.data(), MAXIMO, 0, &total))) {
                for (s32 i = 0; i < total; ++i)
                    instalados.insert(registros[i].application_id);
            }
        }

        std::set<u64> vistos;
        for (const auto& p : (*raiz)["partidas"]) {
            if (!p.is_object() || !p.contains("id") || !p["id"].is_string())
                continue;
            const u64 id = std::strtoull(p["id"].get<std::string>().c_str(), nullptr, 16);
            if (!instalados.count(id) || !vistos.insert(id).second)
                continue;
            juegos.emplace_back(id, p.contains("juego") && p["juego"].is_string() ? p["juego"].get<std::string>() : "");
        }
        return juegos;
    }

    std::vector<uint8_t> iconoDeJuego(u64 id)
    {
        auto control = std::make_unique<NsApplicationControlData>();
        u64 tam = 0;
        if (R_FAILED(nsGetApplicationControlData(NsApplicationControlSource_Storage, id, control.get(), sizeof(NsApplicationControlData), &tam)) || tam <= sizeof(control->nacp))
            return {};
        return {control->icon, control->icon + (tam - sizeof(control->nacp))};
    }

    // Que juegos tienen partida completa y como ponerla. A abre JKSV BACAN, o la instala si falta.
    void abrirPartidas(const nlohmann::ordered_json& nxlinks, const std::string& direccion, const std::vector<std::pair<u64, std::string>>& juegos)
    {
        std::vector<partidas::Juego> lista;
        for (const auto& [id, nombre] : juegos) {
            const u64 cual = id;
            lista.push_back({nombre, [cual] { return iconoDeJuego(cual); }});
        }
        const std::string ruta = appUpdates::isInstalled(nxlinks, direccion) ? appUpdates::rutaParaAbrir(nxlinks, direccion) : "";
        const nlohmann::ordered_json links = nxlinks;
        partidas::abrir(std::move(lista), ruta.empty() ? "menus/bacan/partidas_instalar"_i18n : "menus/bacan/abrir_jksv"_i18n, [links, direccion, ruta] {
            // Se mira al tocar: si se instalo desde esta misma pantalla, ya se puede abrir.
            const std::string ahora = !ruta.empty() ? ruta : appUpdates::isInstalled(links, direccion) ? appUpdates::rutaParaAbrir(links, direccion) : "";
            if (ahora.empty()) instalarAppDelCatalogo(links, "JKSV BACAN", direccion);
            else util::abrirAppInstalada(ahora, "JKSV BACAN");
        });
    }

    /* JKSV BACAN, la nuestra. Las partidas completas se ponen con ella (sabe
       elegir el usuario y respalda la actual antes), asi que van en su tarjeta:
       los juegos instalados que tienen una. */
    constexpr const char JKSV[] = "JKSV BACAN";
    bool agregarJksv(BacanShopTab* lista, const nlohmann::ordered_json& nxlinks)
    {
        const std::string direccion = enlace(nxlinks, JKSV);
        if (direccion.empty())
            return false;
        ItemDestacado* item = new ItemDestacado(JKSV);
        item->etiqueta = "menus/bacan/jksv_nuestra"_i18n;
        item->lema = "menus/bacan/jksv_lema"_i18n;
        item->puntos = {"menus/bacan/jksv_p1"_i18n, "menus/bacan/jksv_p2"_i18n, "menus/bacan/jksv_p3"_i18n};
        item->botonAviso = "menus/bacan/jksv_actualizar"_i18n;
        item->colorA = nvgRGB(38, 198, 218);  // el celeste y el coral de su icono
        item->colorB = nvgRGB(255, 82, 92);
        prepararApp(lista, nxlinks, item, JKSV, direccion);
        if (const auto juegos = juegosConPartida(nxlinks); !juegos.empty()) {
            item->juegos = juegos.size();
            item->franja = juegos.size() == 1 ? "menus/bacan/partidas_franja_uno"_i18n : fmt::format("menus/bacan/partidas_franja"_i18n, juegos.size());
            item->franjaBoton = "menus/bacan/partidas_ver"_i18n;
            item->iconoJuego = [juegos](int i) { return iconoDeJuego(juegos[i].first); };
            const nlohmann::ordered_json links = nxlinks;
            item->registerAction("", brls::Key::X, [links, direccion, juegos] {
                abrirPartidas(links, direccion, juegos);
                return true;
            });
        }
        lista->addView(item);
        return true;
    }

    /* Apps que mejoran la experiencia al jugar. La lista sale del catalogo
       ("bacan_sugeridas" en nx-links.json, un arreglo de nombres) para poder
       cambiarla sin sacar otra version; si no la trae, estas. */
    constexpr const char* SUGERIDAS[] = {"SimpleModDownloader", "SimpleModManager", "SaltyNX", "ARCropolis y Skyline"};

    void agregarSugerencias(BacanShopTab* lista, const nlohmann::ordered_json& nxlinks)
    {
        std::vector<std::string> nombres;
        const auto propia = nxlinks.is_object() ? nxlinks.find("bacan_sugeridas") : nxlinks.end();
        if (nxlinks.is_object() && propia != nxlinks.end() && propia->is_array()) {
            for (const auto& n : *propia) {
                if (n.is_string())
                    nombres.push_back(n.get<std::string>());
            }
        }
        else {
            nombres.assign(std::begin(SUGERIDAS), std::end(SUGERIDAS));
        }

        // Bajar mods y activarlos van juntos, en una tarjeta doble, si estan los dos.
        constexpr const char* BAJAR = "SimpleModDownloader";
        constexpr const char* ACTIVAR = "SimpleModManager";
        const auto bajar = std::find(nombres.begin(), nombres.end(), BAJAR), activar = std::find(nombres.begin(), nombres.end(), ACTIVAR);
        const bool duo = bajar != nombres.end() && activar != nombres.end() && !enlace(nxlinks, BAJAR).empty() && !enlace(nxlinks, ACTIVAR).empty();
        if (duo) {
            nombres.erase(std::remove_if(nombres.begin(), nombres.end(), [&](const std::string& n) { return n == BAJAR || n == ACTIVAR; }), nombres.end());
            nombres.insert(nombres.begin(), {BAJAR, ACTIVAR});
        }
        const auto descs = nxlinks.is_object() ? nxlinks.find("apps_descripciones") : nxlinks.end();
        bool conTitulo = false;
        for (const auto& nombre : nombres) {
            // JKSV BACAN ya tiene su tarjeta, mas arriba.
            const std::string direccion = nombre == JKSV ? "" : enlace(nxlinks, nombre);
            if (direccion.empty())
                continue;
            std::string texto;
            if (nxlinks.is_object() && descs != nxlinks.end() && descs->is_object()) {
                const auto d = descs->find(nombre);
                if (d != descs->end() && d->is_string())
                    texto = textos::catalogo(d->get<std::string>());
            }
            ItemConIcono* item;
            if (duo && (nombre == BAJAR || nombre == ACTIVAR)) {
                ItemDuo* mitad = new ItemDuo(nombre, "", nombre == BAJAR ? "menus/bacan/mods_1_sub"_i18n : "menus/bacan/mods_2_sub"_i18n);
                mitad->paso = nombre == BAJAR ? "menus/bacan/mods_1"_i18n : "menus/bacan/mods_2"_i18n;
                mitad->botonAviso = "menus/bacan/jksv_actualizar"_i18n;
                mitad->color = nombre == BAJAR ? nvgRGB(70, 140, 240) : nvgRGB(120, 200, 70);
                item = mitad;
            }
            else
                item = new ItemConIcono(nombre, "", texto);
            prepararApp(lista, nxlinks, item, nombre, direccion);
            if (!conTitulo) {
                lista->addView(new HeaderOqb("menus/bacan/mejora"_i18n));
                conTitulo = true;
            }
            lista->addView(item);
        }
    }

    // JKSV BACAN con las partidas, los trucos y las sugeridas. Devuelve la tarjeta de trucos (o nullptr).
    PackListItem* agregarExtras(BacanShopTab* lista, const nlohmann::ordered_json& nxlinks, bool conTrucos)
    {
        const bool conJksv = !enlace(nxlinks, JKSV).empty();
        if (conJksv || conTrucos)
            lista->addView(new HeaderOqb(conJksv && conTrucos ? "menus/bacan/trucos_partidas"_i18n : conJksv ? "menus/bacan/tus_partidas"_i18n : "menus/bacan/trucos"_i18n));
        agregarJksv(lista, nxlinks);
        PackListItem* trucos = conTrucos ? agregarTrucos(lista) : nullptr;
        agregarSugerencias(lista, nxlinks);
        return trucos;
    }
}  // namespace

bool BacanShopTab::available(const nlohmann::ordered_json& nxlinks)
{
    return !url(nxlinks).empty();
}

std::string BacanShopTab::url(const nlohmann::ordered_json& nxlinks)
{
    /* La tienda esta en "apps_instaladores", no en "apps": se busca en todas
       las secciones de apps para no depender de donde caiga. */
    return enlace(nxlinks, NOMBRE);
}

bool BacanShopTab::trucosNuevos()
{
    // Solo si ya se bajaron alguna vez: a quien nunca los uso no se le insiste.
    const auto [nueva, tengo] = versionesTrucos();
    return !tengo.empty() && !nueva.empty() && nueva != tengo;
}

bool BacanShopTab::seen()
{
    if (visto < 0) {
        std::error_code ec;
        visto = std::filesystem::exists(VISTO_PATH, ec) ? 1 : 0;
    }
    return visto == 1;
}

void BacanShopTab::willAppear(bool resetState)
{
    if (!seen()) {
        visto = 1;
        std::ofstream(VISTO_PATH).put('1');
    }
    brls::List::willAppear(resetState);
}

void BacanShopTab::refrescarEstado()
{
    const bool instalada = appUpdates::isInstalled(this->links, this->direccion);
    if (!instalada || !this->ficha || !this->accion)
        return;
    const bool nueva = appUpdates::hasUpdate(this->links, appUpdates::installed(), this->direccion);
    const std::string tengo = appUpdates::installedVersion(this->direccion);
    const std::string publicada = appUpdates::publishedVersion(this->links, this->direccion);
    const std::string estado = nueva ? fmt::format("menus/bacan/nueva"_i18n, publicada.empty() ? "?" : publicada)
                                     : (tengo.empty() ? "menus/bacan/al_dia_sin_version"_i18n : fmt::format("menus/bacan/al_dia"_i18n, tengo));
    static_cast<Ficha*>(this->ficha)->cambiarEstado(estado, nueva);
    if (nueva) {
        this->accion->setLabel("menus/bacan/jksv_actualizar"_i18n);
        this->accion->setSubLabel(fmt::format("menus/bacan/actualizar_sub"_i18n, tengo.empty() ? "?" : tengo, publicada.empty() ? "?" : publicada));
        this->accion->setWarningValue("menus/apps/new_version"_i18n);
    }
    else {
        this->accion->setLabel("menus/bacan/reinstalar"_i18n);
        this->accion->setSubLabel("menus/bacan/reinstalar_sub"_i18n);
        this->accion->clearValue();
    }
}

bool BacanShopTab::novedad()
{
    // Termino una instalacion (esta tienda o una app sugerida): se vuelve a mirar.
    return appUpdates::generacionInstalaciones() != this->genInstalaciones;
}

bool BacanShopTab::recargar()
{
    bool cambio = false;
    if (this->novedad()) {
        util::LecturaSwitch lectura;
        // Recien instalada (o quitada): la seccion entera es otra.
        if (appUpdates::isInstalled(this->links, this->direccion) != this->armadaCon) {
            this->ficha = nullptr;
            this->accion = nullptr;
            this->trucos = nullptr;
            this->sugeridas.clear();
            this->clear(true);
            this->armar();
            return true;
        }
        this->genInstalaciones = appUpdates::generacionInstalaciones();
        this->refrescarEstado();
        for (auto& [item, u] : this->sugeridas) ponerEstado(this->links, u, item);
        cambio = true;
    }
    // Al volver de Trucos puede haberse bajado la base.
    if (this->trucos) {
        const std::string antes = this->trucos->getValue();
        estadoTrucos(this->trucos);
        cambio = cambio || this->trucos->getValue() != antes;
    }
    return cambio;
}

BacanShopTab::BacanShopTab(const nlohmann::ordered_json& nxlinks, const std::vector<protection::Check>& checks, bool conTrucos) : brls::List(), checks(checks), conTrucos(conTrucos)
{
    this->links = nxlinks;
    this->direccion = url(nxlinks);
    this->armar();
}

void BacanShopTab::armar()
{
    const nlohmann::ordered_json& nxlinks = this->links;
    const std::string direccion = this->direccion;
    this->genInstalaciones = appUpdates::generacionInstalaciones();
    const bool instalada = appUpdates::isInstalled(nxlinks, direccion);
    const bool nueva = instalada && appUpdates::hasUpdate(nxlinks, appUpdates::installed(), direccion);
    const std::string tengo = appUpdates::installedVersion(direccion);
    const std::string publicada = appUpdates::publishedVersion(nxlinks, direccion);

    // La ficha y la accion principal.
    this->armadaCon = instalada;
    if (!instalada) {
        this->addView(new FichaGrande());
        PackListItem* instalar = new PackListItem("menus/bacan/instalar_valor"_i18n, "", "menus/bacan/instalar_sub"_i18n);
        instalar->setWarningValue("menus/bacan/instalar_valor"_i18n);
        const nlohmann::ordered_json links = nxlinks;
        instalar->getClickEvent()->subscribe([links, direccion](brls::View* view) { instalarAppDelCatalogo(links, NOMBRE, direccion); });
        this->addView(instalar);
        // Las sugeridas también sin la tienda: en una consola nueva no salía nada debajo (1-dic-2026).
        this->trucos = agregarExtras(this, nxlinks, conTrucos);
        return;
    }

    const std::string estado = nueva ? fmt::format("menus/bacan/nueva"_i18n, publicada.empty() ? "?" : publicada)
                                     : (tengo.empty() ? "menus/bacan/al_dia_sin_version"_i18n : fmt::format("menus/bacan/al_dia"_i18n, tengo));
    {
        Ficha* fichaCon = new Ficha(estado, nueva);
        fichaCon->dosBotones = true;
        this->ficha = fichaCon;
        this->addView(fichaCon);
    }

    {
        /* Instalada: el boton de la ficha es abrirla (cierra esta app y abre la
           tienda). Reinstalar o actualizar va en la fila de abajo. */
        PackListItem* abrir = new PackListItem("menus/bacan/abrir_valor"_i18n, "", "menus/bacan/abrir_sub"_i18n);
        abrir->setPositiveValue("menus/bacan/abrir_valor"_i18n);  // relleno con el acento
        const std::string ruta = appUpdates::rutaParaAbrir(nxlinks, direccion);
        abrir->getClickEvent()->subscribe([ruta](brls::View* view) { util::abrirAppInstalada(ruta, NOMBRE); });
        this->addView(abrir);
    }

    {
        const nlohmann::ordered_json links = nxlinks;
        PackListItem* accion;
        if (nueva) {
            PackListItem* item = new PackListItem("menus/bacan/jksv_actualizar"_i18n, "",
                                                  fmt::format("menus/bacan/actualizar_sub"_i18n, tengo.empty() ? "?" : tengo, publicada.empty() ? "?" : publicada));
            item->setWarningValue("menus/apps/new_version"_i18n);
            accion = item;
        }
        else {
            accion = new PackListItem("menus/bacan/reinstalar"_i18n, "", "menus/bacan/reinstalar_sub"_i18n);
        }
        accion->getClickEvent()->subscribe([links, direccion](brls::View* view) { instalarAppDelCatalogo(links, NOMBRE, direccion); });
        this->addView(accion);
        this->accion = accion;
    }

    // Listo para instalar juegos: lo que hace falta para que lo que se baje abra.
    std::vector<PackListItem*> filas;
    int listos = 0;

    {
        std::error_code ec;
        const bool firmas = !packVersion::current().empty() ||
                            std::filesystem::exists("/atmosphere/exefs_patches/es_patches", ec) ||
                            std::filesystem::exists("/atmosphere/kip_patches/fs_patches", ec);
        PackListItem* item = new PackListItem("menus/bacan/firmas"_i18n, "", firmas ? "menus/bacan/firmas_ok_sub"_i18n : "menus/bacan/firmas_mal_sub"_i18n);
        if (firmas) {
            item->setPositiveValue("menus/bacan/incluidas"_i18n);
            ++listos;
        }
        else
            item->setWarningValue("menus/bacan/faltan"_i18n);
        filas.push_back(item);
    }

    {
        u64 tipo = 0;
        const bool emunand = R_SUCCEEDED(splGetConfig(static_cast<SplConfigItem>(65007), &tipo)) && tipo != 0;
        PackListItem* item = new PackListItem("menus/bacan/emunand"_i18n, "", emunand ? "menus/bacan/emunand_ok_sub"_i18n : "menus/bacan/emunand_mal_sub"_i18n);
        if (emunand) {
            item->setPositiveValue("menus/bacan/activa"_i18n);
            ++listos;
        }
        else
            item->setWarningValue("menus/bacan/no_activa"_i18n);
        filas.push_back(item);
    }

    {
        const bool nextendo = protection::failedOnlyByNextendo(checks);
        const bool dns = protection::dnsBlockingOk(checks);
        PackListItem* item = new PackListItem("menus/bacan/dns"_i18n, "",
                                              dns ? "menus/bacan/dns_ok_sub"_i18n : nextendo ? "menus/bacan/dns_nextendo_sub"_i18n : "menus/bacan/dns_mal_sub"_i18n);
        if (dns) {
            item->setPositiveValue("menus/bacan/activo"_i18n);
            ++listos;
        }
        else
            item->setWarningValue(nextendo ? "menus/bacan/apagado_nextendo"_i18n : "menus/bacan/revisar"_i18n);
        item->getClickEvent()->subscribe([](brls::View* view) {
            protecciones::abrir();
        });
        filas.push_back(item);
    }

    {
        s64 libre = 0;
        const bool leido = R_SUCCEEDED(fs::getFreeStorageSD(libre));
        const double libreGb = leido ? (double)libre / 0x40000000 : 0.0;
        const bool alcanza = leido && libreGb >= ESPACIO_MINIMO_GB;
        PackListItem* item = new PackListItem("menus/bacan/espacio"_i18n, "", alcanza ? "menus/bacan/espacio_sub"_i18n : "menus/bacan/espacio_poco_sub"_i18n);
        if (alcanza) {
            item->setPositiveValue(gb(libreGb));
            ++listos;
        }
        else
            item->setWarningValue(leido ? gb(libreGb) : "?");
        filas.push_back(item);
    }

    /* Rediseno: firmas, emuNAND, bloqueo y espacio ya se ven en Inicio; aca no
       se repiten. */
    (void)listos;
    for (PackListItem* f : filas)
        delete f;

    this->trucos = agregarExtras(this, nxlinks, conTrucos);
}
