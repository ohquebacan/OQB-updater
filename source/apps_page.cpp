#include "apps_page.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <functional>
#include <map>

#include "app_updates.hpp"
#include "desinstalar_app.hpp"
#include "fs.hpp"
#include "instalar_app.hpp"
#include "cola_page.hpp"
#include "confirm_page.hpp"
#include "led.hpp"
#include "list_download_tab.hpp"
#include "oqb_theme.hpp"
#include "progress_event.hpp"
#include "ports_page.hpp"
#include "utils.hpp"
#include "worker_page.hpp"

namespace i18n = brls::i18n;
using namespace i18n::literals;

namespace {

    struct Seccion {
        const char* clave;
        const char* etiqueta;
    };
    constexpr Seccion SECCIONES[] = {
        {"apps_emuladores", "menus/apps/sec_emuladores"}, {"apps_mods", "menus/apps/sec_mods"},       {"apps_sysmodules", "menus/apps/sec_sysmodules"},
        {"apps_instaladores", "menus/apps/sec_instaladores"}, {"apps_sistema", "menus/apps/sec_sistema"},
        {"apps_ports", "menus/apps/sec_ports"},
        /* Las nuestras. Al final de la lista para que cada app conserve su
           categoría (la primera sección que la nombra), pero su chip va
           primero, justo después de «Todas». */
        {"apps_oqb", "menus/apps/sec_oqb"},
    };
    /* Secciones que no van en «Todas las aplicaciones» ni en el buscador: los
       ports son más de cien y ahí solo harían ruido. Se ven en su chip. */
    constexpr const char* SOLO_EN_SU_SECCION[] = {"apps_ports"};

    std::string cortar(NVGcontext* vg, const std::string& texto, float ancho)
    {
        if (ancho <= 0) return "";
        if (nvgTextBounds(vg, 0, 0, texto.c_str(), nullptr, nullptr) <= ancho) return texto;
        std::string s = texto;
        while (!s.empty()) {
            do s.pop_back();
            while (!s.empty() && (static_cast<unsigned char>(s.back()) & 0xC0) == 0x80);
            if (!s.empty()) s.pop_back();
            const std::string prueba = s + "…";
            if (nvgTextBounds(vg, 0, 0, prueba.c_str(), nullptr, nullptr) <= ancho) return prueba;
        }
        return "…";
    }

    std::string iniciales(const std::string& n)
    {
        std::string out;
        for (size_t i = 0; i < n.size() && out.size() < 2; ++i)
            if (std::isalnum(static_cast<unsigned char>(n[i])) && (i == 0 || n[i - 1] == ' ' || n[i - 1] == '-')) out += std::toupper(static_cast<unsigned char>(n[i]));
        return out.empty() ? "?" : out;
    }

    // "temas", "recomendadas", "familias" o "agregadas": lo del catálogo ("apps_temas") o, si no está, lo que trae la app.
    nlohmann::ordered_json datosTemas(const nlohmann::ordered_json& nxlinks, const char* parte)
    {
        const auto cat = nxlinks.find("apps_temas");
        if (cat != nxlinks.end() && cat->is_object() && cat->contains(parte)) return (*cat)[parte];
        static const nlohmann::ordered_json propios = fs::parseJsonFile("romfs:/apps/temas.json");
        return propios.is_object() && propios.contains(parte) ? propios[parte] : nlohmann::ordered_json();
    }

    // objeto[campo]: un texto suelto, o {"es": …, "en": …, "pt": …}. Vacío si no hay o no es texto.
    std::string enIdioma(const nlohmann::ordered_json& objeto, const char* campo)
    {
        if (!objeto.is_object() || !objeto.contains(campo)) return "";
        const auto& t = objeto[campo];
        if (t.is_string()) return t.get<std::string>();
        if (!t.is_object()) return "";
        const std::string loc = i18n::getCurrentLocale();
        for (const char* idioma : {loc.rfind("en", 0) == 0 ? "en" : loc.rfind("pt", 0) == 0 ? "pt" : "es", "es"})
            if (t.contains(idioma) && t[idioma].is_string()) return t[idioma].get<std::string>();
        return "";
    }

    /* Quién hizo cada app: un nombre, o {"autor": …, "base": …} si parte del trabajo de otro, o
       {"autor": …, "version": …} si es la versión que alguien hizo de una suya. La lista viene en la
       app; "apps_autores" del catálogo la corrige o le suma las que lleguen después. */
    std::string autorDe(const nlohmann::ordered_json& nxlinks, const std::string& nombre)
    {
        static const nlohmann::ordered_json propios = fs::parseJsonFile("romfs:/apps/autores.json");
        const auto cat = nxlinks.find("apps_autores");
        const bool enCatalogo = cat != nxlinks.end() && cat->is_object() && cat->contains(nombre);
        if (!enCatalogo && (!propios.is_object() || !propios.contains(nombre))) return "";
        const nlohmann::ordered_json& d = enCatalogo ? (*cat)[nombre] : propios[nombre];
        if (d.is_string()) return d.get<std::string>();
        const std::string autor = enIdioma(d, "autor"), base = enIdioma(d, "base"), version = enIdioma(d, "version");
        if (autor.empty()) return "";
        if (!version.empty()) return fmt::format("menus/apps/autor_version"_i18n, autor, version);
        return base.empty() ? autor : fmt::format("menus/apps/autor_base"_i18n, autor, base);
    }

    bool contiene(const nlohmann::ordered_json& objeto, const char* campo, const std::string& valor)
    {
        if (!objeto.is_object() || !objeto.contains(campo) || !objeto[campo].is_array()) return false;
        for (const auto& v : objeto[campo])
            if (v.is_string() && v.get<std::string>() == valor) return true;
        return false;
    }

    // En mayúsculas, con las tildes y la ñ (en UTF-8, C3 A0…BE pasa a C3 80…9E).
    std::string mayusculas(std::string s)
    {
        for (size_t i = 0; i < s.size(); ++i) {
            const unsigned char ch = s[i];
            if (ch < 0x80) s[i] = (char)std::toupper(ch);
            else if (ch == 0xC3 && i + 1 < s.size()) {
                const unsigned char sig = s[++i];
                if (sig >= 0xA0 && sig <= 0xBE && sig != 0xB7) s[i] = (char)(sig - 0x20);
            }
        }
        return s;
    }

    long diaCivil(int a, int m, int d)
    {
        a -= m <= 2;
        const long era = a / 400;
        const int ade = a - era * 400, dda = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
        return era * 146097L + ade * 365 + ade / 4 - ade / 100 + dda - 719468;
    }

    // Cuántos días hace, contados con el calendario de la consola. Sin fecha: un número enorme.
    long diasDesde(const std::string& iso)
    {
        int a, m, d, h = 0, mi = 0;
        if (std::sscanf(iso.c_str(), "%d-%d-%dT%d:%d", &a, &m, &d, &h, &mi) < 3) return 1L << 20;
        const std::time_t cuando = (std::time_t)diaCivil(a, m, d) * 86400 + h * 3600 + mi * 60, ahora = std::time(nullptr);
        std::tm x{}, y{};
        localtime_r(&cuando, &x);
        localtime_r(&ahora, &y);
        return diaCivil(y.tm_year + 1900, y.tm_mon + 1, y.tm_mday) - diaCivil(x.tm_year + 1900, x.tm_mon + 1, x.tm_mday);
    }

    std::string hace(const std::string& iso)
    {
        const long dias = diasDesde(iso);
        if (dias == 0) return "menus/inicio/apps_agregada_hoy"_i18n;
        if (dias == 1) return "menus/inicio/apps_agregada_ayer"_i18n;
        if (dias < 0) return "menus/inicio/apps_agregada_poco"_i18n;  // la hora de la consola está atrasada
        return fmt::format("menus/inicio/apps_agregada_dias"_i18n, dias);
    }

    constexpr int MAX_RECIENTES = 4;
    constexpr long DIAS_RECIENTE = 30;
    constexpr float FILA = 64.0f, CAB = 36.0f, PLEGABLE = 68.0f;

}  // namespace

AppsPage::AppsPage(const nlohmann::ordered_json& nxlinks, const nlohmann::ordered_json& manifiesto) : nxlinks(nxlinks), manifiestoPack(manifiesto)
{
    // Categoria de cada app: la primera seccion que la nombra.
    std::map<std::string, std::string> categoriaDe;
    /* Con la pestana Ports, los ports ya no van en Apps. */
    const bool conPestanaPorts = ports::disponible(nxlinks);
    for (const auto& s : SECCIONES) {
        if (conPestanaPorts && std::string(s.clave) == "apps_ports") continue;
        const auto sec = nxlinks.find(s.clave);
        if (sec == nxlinks.end() || !sec->is_object()) continue;
        for (const auto& [nombre, url] : sec->items()) {
            this->porSeccion[s.clave].push_back(nombre);
            if (!categoriaDe.count(nombre)) categoriaDe[nombre] = i18n::getStr(s.etiqueta);
        }
    }
    /* Categorías del catálogo (6.5.2): "apps_categorias" = [{nombre, en, pt, apps:[...]}].
       Si están, reemplazan a las secciones viejas (que siguen ahí para las
       versiones anteriores). "apps_recomendadas" arma el chip Recomendadas.
       Cada tema (7.5) junta una o más de esas categorías: una app nueva del
       catálogo cae sola en el suyo, y una categoría sin tema queda como está. */
    std::map<std::string, int> ordenDe;
    {
        const std::string loc = i18n::getCurrentLocale();
        const char* campo = loc.rfind("en", 0) == 0 ? "en" : loc.rfind("pt", 0) == 0 ? "pt" : "nombre";
        const auto cats = nxlinks.find("apps_categorias");
        if (cats != nxlinks.end() && cats->is_array() && !cats->empty()) {
            categoriaDe.clear();
            for (const auto& s : SECCIONES)
                if (std::string(s.clave) != "apps_ports") this->porSeccion.erase(s.clave);
            const nlohmann::ordered_json temas = datosTemas(nxlinks, "temas");
            for (const auto& c : *cats) {
                if (!c.is_object() || !c.contains("apps") || !c["apps"].is_array()) continue;
                std::string nombre = c.value(campo, c.value("nombre", std::string()));
                if (nombre.empty()) continue;
                const std::string original = c.value("nombre", nombre);
                int lugar = 1000;
                for (int t = 0; temas.is_array() && t < (int)temas.size(); ++t)
                    if (contiene(temas[t], "categorias", original)) {
                        nombre = enIdioma(temas[t], "nombre");
                        lugar = t;
                        break;
                    }
                std::string clave;
                for (const auto& ya : this->catCatalogo)
                    if (ya.texto == nombre) clave = ya.clave;
                if (clave.empty()) {
                    // «cat:0002»: ordenadas por su clave quedan en el orden de los temas.
                    clave = fmt::format("cat:{:04}", lugar + (lugar == 1000 ? (int)this->catCatalogo.size() : 0));
                    this->catCatalogo.push_back({nombre, clave});
                }
                for (const auto& n : c["apps"]) {
                    if (!n.is_string()) continue;
                    this->porSeccion[clave].push_back(n.get<std::string>());
                    if (!categoriaDe.count(n.get<std::string>())) categoriaDe[n.get<std::string>()] = nombre;
                    ordenDe.emplace(n.get<std::string>(), (int)ordenDe.size());
                }
            }
            std::stable_sort(this->catCatalogo.begin(), this->catCatalogo.end(), [](const Chip& x, const Chip& y) { return x.clave < y.clave; });
        }
        const auto rec = nxlinks.find("apps_recomendadas");
        if (rec != nxlinks.end() && rec->is_array())
            for (const auto& n : *rec)
                if (n.is_string()) this->porSeccion["_recomendadas"].push_back(n.get<std::string>());
        const nlohmann::ordered_json temasRec = datosTemas(nxlinks, "recomendadas");
        if (temasRec.is_array())
            for (const auto& t : temasRec) {
                TemaRecomendado tema{enIdioma(t, "nombre"), {}};
                if (tema.nombre.empty() || !t.contains("apps") || !t["apps"].is_array()) continue;
                for (const auto& n : t["apps"])
                    if (n.is_string()) tema.apps.push_back(n.get<std::string>());
                this->temasRecomendados.push_back(tema);
            }
    }
    // Las fechas de la app, y encima las del catálogo: ahí se anotan las que lleguen después.
    nlohmann::ordered_json fechas = datosTemas(nxlinks, "agregadas");
    if (!fechas.is_object()) fechas = nlohmann::ordered_json::object();
    if (const auto f = nxlinks.find("apps_agregadas"); f != nxlinks.end() && f->is_object()) fechas.update(*f);
    const auto descs = nxlinks.find("apps_descripciones");
    const auto todas = nxlinks.find("apps");
    if (todas != nxlinks.end() && todas->is_object()) {
        for (const auto& [nombre, url] : todas->items()) {
            if (!url.is_string()) continue;
            App a;
            a.nombre = nombre;
            a.url = url.get<std::string>();
            a.categoria = categoriaDe.count(nombre) ? categoriaDe[nombre] : "";
            if (descs != nxlinks.end() && descs->is_object() && descs->contains(nombre) && (*descs)[nombre].is_string()) a.desc = (*descs)[nombre].get<std::string>();
            if (ordenDe.count(nombre)) a.orden = ordenDe[nombre];
            a.autor = autorDe(nxlinks, nombre);
            a.bloqueo = bloqueo::de(nxlinks, "apps", nombre);
            if (fechas.contains(nombre) && fechas[nombre].is_string()) a.agregada = fechas[nombre].get<std::string>();
            this->apps.push_back(a);
        }
    }
    /* La misma app con varias formas de instalarla (CardsNX: como menú HOME,
       como app o NXToggle) va en una fila, y la forma se elige en la ficha. */
    const nlohmann::ordered_json familiasDatos = datosTemas(nxlinks, "familias");
    if (familiasDatos.is_array())
        for (const auto& f : familiasDatos) {
            if (!f.is_object() || !f.contains("opciones") || !f["opciones"].is_array()) continue;
            Familia fam;
            fam.nombre = enIdioma(f, "nombre");
            fam.desc = enIdioma(f, "desc");
            for (const auto& o : f["opciones"]) {
                if (!o.is_object()) continue;
                const std::string app = enIdioma(o, "app");
                for (int i = 0; i < (int)this->apps.size(); ++i)
                    if (this->apps[i].nombre == app && this->apps[i].familia < 0)
                        fam.opciones.push_back({i, enIdioma(o, "titulo"), enIdioma(o, "detalle")});
            }
            // En la ficha caben tres; con menos de dos no hay nada que elegir.
            if (fam.nombre.empty() || fam.opciones.size() < 2 || fam.opciones.size() > 3) continue;
            for (const auto& o : fam.opciones) this->apps[o.app].familia = (int)this->familias.size();
            this->familias.push_back(fam);
        }
    for (const char* clave : SOLO_EN_SU_SECCION) {
        if (conPestanaPorts && std::string(clave) == "apps_ports") continue;
        const auto sec = nxlinks.find(clave);
        if (sec == nxlinks.end() || !sec->is_object()) continue;
        for (const auto& [nombre, url] : sec->items()) {
            if (!url.is_string()) continue;
            App a;
            a.nombre = nombre;
            a.url = url.get<std::string>();
            a.categoria = categoriaDe.count(nombre) ? categoriaDe[nombre] : "";
            a.soloEn = clave;
            a.autor = autorDe(nxlinks, nombre);
            this->apps.push_back(a);
        }
    }
    /* Las apps del pack que hay en la SD: solo en su chip, nunca en «Todas»
       (ahí ya está cada app del catálogo con su propia versión). */
    this->delPack = appsPack::delPackActual(this->manifiestoPack);
    for (int i = 0; i < (int)this->delPack.size(); ++i) {
        const auto& p = this->delPack[i];
        App a;
        a.nombre = p.nombre;
        a.url = p.catalogo;  // para el ícono, si la app está en el catálogo
        a.categoria = p.tipo;
        a.soloEn = "_pack";
        a.pack = i;
        a.autor = autorDe(nxlinks, p.nombre);
        this->apps.push_back(a);
    }
    desinstalar::ponerManifiesto(this->manifiestoPack);
    this->releer(false);
    this->elegirOpciones(-1);

    /* Botones como en Ports (6.5.2): en la lista, A «Ver» pasa a la ficha de la
       derecha; en la ficha, A instala/actualiza/abre, X elimina, Y acceso
       directo y B vuelve a la lista. L/R filtros, − categoría, X buscar y
       ZL/ZR saltan entre grupos, como en la lista de Ports. */
    padInitializeDefault(&this->pad);
    this->registerAction("menus/ports/hint_ver"_i18n, brls::Key::A, [this] {
        if (this->enCats) {
            this->cerrarCategorias(true);
            return true;
        }
        if (this->enPlegable()) {
            this->alternarInstaladas();
            return true;
        }
        if (!this->appElegida()) return true;
        if (!this->enPanel) {
            this->enPanel = true;
            return true;
        }
        const App& a = *this->appElegida();
        if (a.pack < 0 && a.estado == 1 && !this->rutaAcceso().empty())
            this->abrirElegida();
        else
            this->instalar();
        return true;
    });
    this->registerAction("", brls::Key::B, [this] {
        if (this->enCats) {
            this->cerrarCategorias(false);
            return true;
        }
        if (!this->enPanel) return false;
        this->enPanel = false;
        return true;
    }, true);
    this->registerAction("menus/ports/hint_buscar"_i18n, brls::Key::X, [this] {
        if (this->enCats) return true;
        if (this->enPanel) {
            const App* a = this->elegidaEliminable();
            if (a) desinstalar::eliminar(this->nxlinks, a->nombre, a->url);
        }
        else
            ListDownloadTab::openSearch(contentType::apps, this->nxlinks);
        return true;
    });
    this->registerAction("menus/ports/acceso_directo"_i18n, brls::Key::Y, [this] {
        if (this->enCats) return true;
        const std::string clave = this->chips.empty() ? "" : this->chips[this->chip].clave;
        if (!this->enPanel) {
            if (this->puedeActualizarTodas()) this->actualizarTodas();
            else if (clave == "_pack") {
                const auto lista = this->packPendientes();
                if (!lista.empty()) this->instalarDelPack(lista);
            }
            return true;
        }
        if (clave == "_pack") {
            const auto lista = this->packPendientes();
            if (!lista.empty()) this->instalarDelPack(lista);
        }
        else if (!this->rutaAcceso().empty())
            this->crearAcceso();  // ya está en la SD: el acceso directo sin volver a bajarla
        return true;
    });
    this->registerAction("menus/ports/hint_categoria"_i18n, brls::Key::MINUS, [this] {
        if (this->enCats) this->cerrarCategorias(true);
        else if (!this->enPanel) this->abrirCategorias();
        return true;
    });
    this->registerAction("", brls::Key::DUP, [this] {
        if (this->enCats) {
            this->elegirCategoria(this->catSel - 1);
            return true;
        }
        this->mover(-1);
        return true;
    }, true);
    this->registerAction("", brls::Key::DDOWN, [this] {
        if (this->enCats) {
            this->elegirCategoria(this->catSel + 1);
            return true;
        }
        this->mover(1);
        return true;
    }, true);
    this->registerAction("", brls::Key::DLEFT, [this] {
        if (this->enCats) {
            this->cerrarCategorias(true);
            return true;
        }
        if (!this->enPanel) return false;  // vuelve al menu
        this->enPanel = false;
        return true;
    }, true);
    this->registerAction("", brls::Key::DRIGHT, [this] {
        if (!this->enCats && this->appElegida()) this->enPanel = true;
        return true;
    }, true);
    this->registerAction("", brls::Key::L, [this] {
        if (this->enPanel || this->enCats) return true;
        this->chip = (this->chip + this->chips.size() - 1) % std::max<size_t>(1, this->chips.size());
        this->elegida = 0;
        this->desliz.arriba();
        return true;
    }, true);
    this->registerAction("menus/ports/hint_filtro"_i18n, brls::Key::R, [this] {
        if (this->enPanel || this->enCats) return true;
        this->chip = (this->chip + 1) % std::max<size_t>(1, this->chips.size());
        this->elegida = 0;
        this->desliz.arriba();
        return true;
    });
}

AppsPage::~AppsPage()
{
    NVGcontext* vg = brls::Application::getNVGContext();
    for (auto& a : this->apps)
        if (a.imagen > 0) nvgDeleteImage(vg, a.imagen);
    delete this->oculto;
    for (auto& [clave, lista] : this->ocultosSeccion)
        delete lista;
}

// Estado de cada app y los chips (el de "Con actualizacion" solo si hay alguna).
void AppsPage::releer(bool conPack)
{
    this->genInstalaciones = appUpdates::generacionInstalaciones();
    util::LecturaSwitch lectura;  // /switch se lee una vez para todas
    const nlohmann::ordered_json instaladas = appUpdates::installed();
    int pendientes = 0;
    for (auto& a : this->apps) {
        if (a.pack >= 0) {
            appsPack::App& p = this->delPack[a.pack];
            if (conPack) appsPack::releerEstado(p);
            a.estado = p.estado == appsPack::AlDia ? 1 : (p.estado == appsPack::SinInstalar ? 0 : 2);
            a.tengo = p.tengo;
            a.nueva = p.version;
            if (a.estado == 2) ++pendientes;
            continue;
        }
        a.estado = appUpdates::hasUpdate(this->nxlinks, instaladas, a.url) ? 2 : (appUpdates::isInstalled(this->nxlinks, a.url) ? 1 : 0);
        a.tengo = appUpdates::installedVersion(a.url);
        a.nueva = appUpdates::publishedVersion(this->nxlinks, a.url);
    }
    ++this->genLista;
    const int nuevas = this->contar("_nuevas", "");
    const std::string antes = this->chips.empty() ? "" : this->chips[this->chip].clave;
    this->chips.clear();
    this->chips.push_back({"menus/inicio/apps_chip_todas"_i18n, ""});
    if (this->porSeccion.count("_recomendadas")) this->chips.push_back({"menus/inicio/apps_chip_recomendadas"_i18n, "_recomendadas"});
    if (nuevas) this->chips.push_back({fmt::format("menus/inicio/apps_chip_nuevas"_i18n, nuevas), "_nuevas"});
    if (!this->delPack.empty())
        this->chips.push_back({pendientes ? fmt::format("menus/apps_pack/chip"_i18n, pendientes) : "menus/apps_pack/chip_sin"_i18n, "_pack"});
    this->chip = 0;
    for (int i = 0; i < (int)this->chips.size(); ++i)
        if (this->chips[i].clave == antes) this->chip = i;
    // Las categorías, para la lista de R: las nuestras primero.
    this->categorias.clear();
    this->categorias.push_back({"menus/inicio/apps_cat_todas"_i18n, ""});
    for (const auto& c : this->catCatalogo) this->categorias.push_back(c);
    if (this->catCatalogo.empty() && this->porSeccion.count("apps_oqb")) this->categorias.push_back({"menus/apps/sec_oqb"_i18n, "apps_oqb"});
    if (this->catCatalogo.empty())
    for (const auto& s : SECCIONES)
        if (this->porSeccion.count(s.clave) && std::string(s.clave) != "apps_oqb") this->categorias.push_back({i18n::getStr(s.etiqueta), s.clave});
}

/* Categorías en el panel derecho (6.5.2): al moverse, la lista de la izquierda
   ya muestra esa categoría; A la deja, B vuelve a la que estaba. */
void AppsPage::abrirCategorias()
{
    this->catAntes = this->categoria;
    this->catSel = 0;
    for (int i = 0; i < (int)this->categorias.size(); ++i)
        if (this->categorias[i].clave == this->categoria) this->catSel = i;
    if (!this->chips.empty() && this->chips[this->chip].clave == "_pack") {
        this->chip = 0;  // el pack no tiene categorías
        this->elegida = 0;
        this->desliz.arriba();
    }
    this->enPanel = false;
    this->enCats = true;
}

void AppsPage::elegirCategoria(int i)
{
    if (this->categorias.empty()) return;
    i = std::clamp(i, 0, (int)this->categorias.size() - 1);
    if (i == this->catSel && this->categorias[i].clave == this->categoria) return;
    this->catSel = i;
    this->categoria = this->categorias[i].clave;
    this->elegida = 0;
    this->desliz.arriba();
}

void AppsPage::cerrarCategorias(bool quedarse)
{
    if (!quedarse && this->categoria != this->catAntes) {
        this->categoria = this->catAntes;
        this->elegida = 0;
        this->desliz.arriba();
    }
    this->enCats = false;
}

bool AppsPage::pasa(const App& a, const std::string& clave, const std::string& cat) const
{
    if (clave == "_pack") return a.pack >= 0;
    if (a.pack >= 0) return false;
    if (clave == "_instaladas" && a.estado < 1) return false;
    if (clave == "_nuevas" && a.estado != 2) return false;
    if (clave == "_recomendadas") {
        const auto r = this->porSeccion.find("_recomendadas");
        if (!a.soloEn.empty() || r == this->porSeccion.end() || std::find(r->second.begin(), r->second.end(), a.nombre) == r->second.end()) return false;
    }
    if (cat.empty()) return a.soloEn.empty();
    if (!a.soloEn.empty() && a.soloEn != cat) return false;
    const auto it = this->porSeccion.find(cat);
    return it != this->porSeccion.end() && std::find(it->second.begin(), it->second.end(), a.nombre) != it->second.end();
}

// Una fila por app; las que son la misma con varias formas de instalarla, una sola.
std::vector<AppsPage::Fila> AppsPage::todasLasFilas() const
{
    std::vector<Fila> out;
    std::vector<bool> puesta(this->familias.size(), false);
    for (int i = 0; i < (int)this->apps.size(); ++i) {
        const int f = this->apps[i].familia;
        if (f >= 0) {
            if (puesta[f]) continue;
            puesta[f] = true;
        }
        Fila fila;
        fila.app = i;
        fila.familia = f;
        out.push_back(fila);
    }
    // En el orden de los temas, y dentro de cada uno como lo nombra el catálogo.
    std::stable_sort(out.begin(), out.end(), [this](const Fila& x, const Fila& y) { return this->apps[x.app].orden < this->apps[y.app].orden; });
    return out;
}

int AppsPage::estadoDe(const Fila& f) const
{
    if (f.familia < 0) return this->apps[f.app].estado;
    int e = 0;
    for (const auto& o : this->familias[f.familia].opciones) e = std::max(e, this->apps[o.app].estado);
    return e;
}

bool AppsPage::parada(const App& a)
{
    return a.bloqueo && a.pack < 0 && (a.estado != 1 || this->rutaAcceso().empty());
}

// El bloqueo de la fila si está entera sin instalar (de una familia, todas sus formas bloqueadas).
const bloqueo::Bloqueo* AppsPage::paradaFila(const Fila& f) const
{
    if (this->estadoDe(f) != 0) return nullptr;
    const auto suyo = [this](int i) { return this->apps[i].bloqueo ? &this->apps[i].bloqueo : nullptr; };
    if (f.familia < 0) return suyo(f.app);
    const auto& o = this->familias[f.familia].opciones;
    return std::all_of(o.begin(), o.end(), [&](const Opcion& x) { return suyo(x.app); }) ? suyo(o.front().app) : nullptr;
}

bool AppsPage::pasaFila(const Fila& f, const std::string& clave, const std::string& cat) const
{
    if (f.familia < 0) return this->pasa(this->apps[f.app], clave, cat);
    for (const auto& o : this->familias[f.familia].opciones)
        if (this->pasa(this->apps[o.app], clave, cat)) return true;
    return false;
}

int AppsPage::contar(const std::string& clave, const std::string& cat) const
{
    int n = 0;
    for (const auto& f : this->todasLasFilas()) n += this->pasaFila(f, clave, cat);
    return n;
}

/* Las filas de la lista con sus grupos y su lugar. Se rehace solo cuando cambia
   el filtro, la categoría, lo instalado o si se ven las ya instaladas. */
const std::vector<AppsPage::Fila>& AppsPage::filas()
{
    const std::string clave = this->chips.empty() ? "" : this->chips[this->chip].clave;
    const std::string firma = fmt::format("{}|{}|{}|{}|{}", clave, this->categoria, this->verInstaladas, this->genLista, this->chips.size());
    if (firma == this->firmaLista) return this->lista;
    this->firmaLista = firma;
    this->grupos.clear();
    this->lista.clear();
    if (this->chips.empty()) return this->lista;

    std::vector<Fila> pasan;
    for (const auto& f : this->todasLasFilas())
        if (this->pasaFila(f, clave, this->categoria)) pasan.push_back(f);

    if (clave == "_pack") {
        // Las del pack van seguidas: primero lo que tiene versión nueva, después lo instalado.
        std::stable_sort(pasan.begin(), pasan.end(), [this](const Fila& x, const Fila& y) { return this->estadoDe(x) > this->estadoDe(y); });
        this->lista = pasan;
    }
    else {
        auto agregar = [this](const std::string& titulo, Tipo tipo, const std::vector<Fila>& cuales) {
            if (cuales.empty()) return;
            this->grupos.push_back({titulo, tipo, (int)cuales.size()});
            for (Fila f : cuales) {
                f.grupo = (int)this->grupos.size() - 1;
                this->lista.push_back(f);
            }
        };
        std::vector<Fila> nuevas, instaladas, resto;
        for (const auto& f : pasan) (this->estadoDe(f) == 2 ? nuevas : this->estadoDe(f) == 1 ? instaladas : resto).push_back(f);
        agregar("menus/inicio/apps_grupo_actualizar"_i18n, Tipo::Nuevas, nuevas);

        if (clave.empty() && this->categoria.empty()) {
            std::vector<Fila> recientes;
            for (const auto& f : resto)
                if (diasDesde(this->apps[f.app].agregada) <= DIAS_RECIENTE) recientes.push_back(f);
            std::stable_sort(recientes.begin(), recientes.end(), [this](const Fila& x, const Fila& y) { return this->apps[x.app].agregada > this->apps[y.app].agregada; });
            if ((int)recientes.size() > MAX_RECIENTES) recientes.resize(MAX_RECIENTES);
            agregar("menus/inicio/apps_grupo_recientes"_i18n, Tipo::Recientes, recientes);
            for (const auto& r : recientes)
                resto.erase(std::find_if(resto.begin(), resto.end(), [&r](const Fila& f) { return f.app == r.app; }));
        }

        // Los temas de Recomendadas nombran sus apps; lo que no esté en ninguno va con los generales.
        if (clave == "_recomendadas")
            for (const auto& t : this->temasRecomendados) {
                std::vector<Fila> suyas;
                for (const auto& n : t.apps) {
                    const auto it = std::find_if(resto.begin(), resto.end(), [this, &n](const Fila& f) {
                        if (this->apps[f.app].nombre == n) return true;
                        return f.familia >= 0 &&
                               std::any_of(this->familias[f.familia].opciones.begin(), this->familias[f.familia].opciones.end(), [this, &n](const Opcion& o) { return this->apps[o.app].nombre == n; });
                    });
                    if (it == resto.end()) continue;
                    suyas.push_back(*it);
                    resto.erase(it);
                }
                agregar(t.nombre, Tipo::Tema, suyas);
            }
        for (const auto& cat : this->categorias) {
            if (cat.clave.empty()) continue;
            std::vector<Fila> suyas, quedan;
            for (const auto& f : resto) (this->apps[f.app].categoria == cat.texto ? suyas : quedan).push_back(f);
            agregar(cat.texto, Tipo::Tema, suyas);
            resto = quedan;
        }
        agregar("menus/inicio/apps_grupo_otras"_i18n, Tipo::Tema, resto);

        // Lo instalado, plegado. Si no hay nada más en la lista, se ve directamente.
        if (!instaladas.empty()) {
            if (this->grupos.empty()) agregar("menus/inicio/apps_grupo_ya"_i18n, Tipo::Instaladas, instaladas);
            else {
                this->grupos.push_back({"menus/inicio/apps_grupo_ya"_i18n, Tipo::Instaladas, (int)instaladas.size()});
                Fila plegable;
                plegable.grupo = (int)this->grupos.size() - 1;
                this->lista.push_back(plegable);
                if (this->verInstaladas)
                    for (Fila f : instaladas) {
                        f.grupo = plegable.grupo;
                        this->lista.push_back(f);
                    }
            }
        }
    }

    float y = 0;
    int previo = -1;
    for (auto& f : this->lista) {
        f.alto = f.app < 0 ? PLEGABLE : FILA;
        if (f.grupo != previo) {
            // La fila «Ya instaladas» hace de título: el fijo aparece recién cuando ella ya subió.
            this->grupos[f.grupo].y = f.app < 0 ? y + PLEGABLE - CAB : y;
            if (f.app >= 0) y += CAB;
            previo = f.grupo;
        }
        f.y = y;
        y += f.alto;
    }
    this->altoLista = y;
    return this->lista;
}

AppsPage::App* AppsPage::appElegida()
{
    const auto& v = this->filas();
    if (this->elegida < 0 || this->elegida >= (int)v.size() || v[this->elegida].app < 0) return nullptr;
    return &this->apps[this->indiceDe(v[this->elegida])];
}

bool AppsPage::enPlegable()
{
    const auto& v = this->filas();
    return this->elegida >= 0 && this->elegida < (int)v.size() && v[this->elegida].app < 0;
}

void AppsPage::alternarInstaladas()
{
    this->verInstaladas = !this->verInstaladas;
    this->enPanel = false;
}

// Con lo que tiene versión nueva a la vista: en «Todas» y en «Con actualización», sin categoría elegida.
bool AppsPage::puedeActualizarTodas() const
{
    if (this->chips.empty()) return false;
    const std::string& clave = this->chips[this->chip].clave;
    if (clave == "_nuevas") return true;
    if (!clave.empty() || !this->categoria.empty()) return false;
    return std::any_of(this->chips.begin(), this->chips.end(), [](const Chip& c) { return c.clave == "_nuevas"; });
}

/* Qué forma de cada familia queda elegida: la que tiene versión nueva, si no la
   instalada, si no la primera. `dejar` (la que se está mirando) no se toca. */
void AppsPage::elegirOpciones(int dejar)
{
    for (auto& f : this->familias) {
        int mejor = 0;
        bool esta = false;
        for (int i = 0; i < (int)f.opciones.size(); ++i) {
            if (this->apps[f.opciones[i].app].estado > this->apps[f.opciones[mejor].app].estado) mejor = i;
            if (f.opciones[i].app == dejar) esta = true;
        }
        if (!esta) f.elegida = mejor;
    }
}

/* Después de instalar o quitar algo, las filas cambian de grupo: lo elegido
   sigue siendo la misma app. Con la ficha abierta se va con ella aunque haya
   pasado a «Ya instaladas» (ahí se puede abrir); arriba del todo, no se mueve. */
void AppsPage::seguir(int app)
{
    this->elegirOpciones(this->enPanel ? app : -1);
    if (!this->enPanel && this->elegida == 0) return;
    auto buscar = [this, app] {
        const auto& v = this->filas();
        for (int i = 0; i < (int)v.size(); ++i)
            if (v[i].app >= 0 && (v[i].app == app || (v[i].familia >= 0 && v[i].familia == this->apps[app].familia))) return i;
        return -1;
    };
    if (app >= 0) {
        int i = buscar();
        if (i < 0 && this->enPanel) {
            this->verInstaladas = true;
            i = buscar();
        }
        if (i >= 0) {
            this->elegida = i;
            return;
        }
        this->enPanel = false;
    }
    this->elegida = std::clamp(this->elegida, 0, std::max(0, (int)this->filas().size() - 1));
}

// Arriba y abajo: en la lista cambian de app; en la ficha de una con varias formas, de forma.
void AppsPage::mover(int dir)
{
    const auto& v = this->filas();
    if (v.empty()) return;
    this->alInicio = false;
    this->elegida = std::clamp(this->elegida, 0, (int)v.size() - 1);
    const int familia = v[this->elegida].familia;
    if (this->enPanel && familia >= 0) {
        Familia& f = this->familias[familia];
        f.elegida = std::clamp(f.elegida + dir, 0, (int)f.opciones.size() - 1);
        return;
    }
    this->elegida = std::clamp(this->elegida + dir, 0, (int)v.size() - 1);
    if (v[this->elegida].app < 0) this->enPanel = false;
}

void AppsPage::saltarGrupo(int dir)
{
    if (this->enCats) return;
    const auto& v = this->filas();
    if (v.empty()) return;
    int i = std::clamp(this->elegida, 0, (int)v.size() - 1);
    const int g = v[i].grupo;
    if (dir > 0) {
        while (i < (int)v.size() && v[i].grupo == g) ++i;
        if (i >= (int)v.size()) return;
    }
    else {
        // Al principio del grupo actual; si ya estaba ahí, al principio del anterior.
        while (i > 0 && v[i - 1].grupo == g) --i;
        if (i == this->elegida && i > 0) {
            const int g2 = v[i - 1].grupo;
            --i;
            while (i > 0 && v[i - 1].grupo == g2) --i;
        }
    }
    this->elegida = i;
    if (v[i].app < 0) this->enPanel = false;
    // El grupo empieza arriba de la pantalla, no al borde de abajo.
    this->alInicio = v[i].grupo >= 0;
}

// Las pistas de abajo segun donde esta el foco (la lista o la ficha), como en Ports.
void AppsPage::ponerHints()
{
    const std::string clave = this->chips.empty() ? "" : this->chips[this->chip].clave;
    const App* a = this->appElegida();
    std::string hA = "menus/ports/hint_ver"_i18n, hX = "menus/ports/hint_buscar"_i18n, hY, hM = "menus/ports/hint_categoria"_i18n;
    if (this->enCats) {
        hA = "menus/apps/cat_elegir"_i18n;
        hX.clear();
        hM.clear();
    }
    else if (!this->enPanel) {
        if (this->enPlegable()) hA = this->verInstaladas ? "menus/inicio/apps_ocultar"_i18n : "menus/inicio/apps_mostrar"_i18n;
        if (this->puedeActualizarTodas()) hY = "menus/inicio/apps_actualizar_todas"_i18n;
        else if (clave == "_pack" && !this->packPendientes().empty()) hY = "menus/apps_pack/todas_accion"_i18n;
    }
    else {
        hM.clear();
        hX = (a && this->elegidaEliminable()) ? "menus/ports/eliminar"_i18n : "";
        hA = a ? this->textoAccion(*a) : "";
        if (clave == "_pack") hY = this->packPendientes().empty() ? "" : "menus/apps_pack/todas_accion"_i18n;
        else if (!this->rutaAcceso().empty()) hY = "menus/ports/acceso_directo"_i18n;
    }
    const std::string firma = hA + "|" + hX + "|" + hY + "|" + hM;
    if (firma == this->firmaHints) return;
    this->firmaHints = firma;
    // Una tecla que no hace nada aquí se esconde de la barra de abajo.
    if (this->oyentes.empty())
        for (const auto& ac : this->getActions()) this->oyentes[ac.key] = ac.actionListener;
    auto poner = [this](brls::Key k, const std::string& t) {
        this->registerAction(t, k, this->oyentes[k], t.empty());
    };
    poner(brls::Key::A, hA);
    poner(brls::Key::X, hX);
    poner(brls::Key::Y, hY);
    poner(brls::Key::MINUS, hM);
    brls::Application::getGlobalHintsUpdateEvent()->fire();  // que la barra de abajo tome lo que se apago
}

std::string AppsPage::textoAccion(const App& a)
{
    if (this->parada(a)) return a.bloqueo.etiqueta;
    std::string t = a.pack >= 0 && this->delPack[a.pack].estado == appsPack::Incompleta ? "menus/apps_pack/boton_completar"_i18n : a.estado == 2 ? "menus/inicio/apps_boton_actualizar"_i18n
                    : a.estado == 1 ? (a.pack < 0 && !this->rutaAcceso().empty() ? "menus/apps/boton_abrir"_i18n : "menus/inicio/apps_boton_reinstalar"_i18n)
                                    : "menus/inicio/apps_boton_instalar"_i18n;
    // Sin el glifo del botón al principio («\uE0E0 Instalar»): el texto va solo en la ficha.
    while (!t.empty() && ((unsigned char)t[0] == 0xEE || t[0] == ' ')) t.erase(0, (unsigned char)t[0] == 0xEE ? 3 : 1);
    return t;
}

void AppsPage::abrirElegida()
{
    const App* a = this->appElegida();
    if (!a || this->rutaAcceso().empty()) return;
    util::abrirAppInstalada(this->rutaAcceso(), a->nombre, "");
}

void AppsPage::actualizarTodas()
{
    std::vector<std::pair<std::string, std::string>> lista;
    for (const auto& a : this->apps)
        if (a.pack < 0 && a.estado == 2 && a.soloEn.empty()) lista.emplace_back(a.nombre, a.url);
    if (lista.empty()) return;
    encolarActualizaciones(this->nxlinks, lista);
    ColaPage::abrir();
}

void AppsPage::instalar()
{
    const App* a = this->appElegida();
    if (!a) return;
    if (a->pack >= 0) {
        this->instalarDelPack({this->delPack[a->pack]});
        return;
    }
    const std::string& nombre = a->nombre;
    const std::string& soloEn = a->soloEn;
    ListDownloadTab*& lista = soloEn.empty() ? this->oculto : this->ocultosSeccion[soloEn];
    if (!lista) {
        util::LecturaSwitch lectura;  // /switch se lee una vez para toda la lista
        lista = soloEn.empty() ? new ListDownloadTab(contentType::apps, this->nxlinks) : new ListDownloadTab(contentType::apps, this->nxlinks, soloEn);
    }
    for (size_t i = 0; i < lista->getViewsCount(); ++i)
        if (auto* item = dynamic_cast<brls::ListItem*>(lista->getChild(i)))
            if (item->getLabel() == nombre) {
                item->onClick();
                return;
            }
}

std::vector<appsPack::App> AppsPage::packPendientes() const
{
    std::vector<appsPack::App> out;
    for (const auto& p : this->delPack)
        if (p.estado == appsPack::Nueva || p.estado == appsPack::Incompleta) out.push_back(p);
    return out;
}

void AppsPage::instalarDelPack(const std::vector<appsPack::App>& lista)
{
    std::string filas;
    int mostradas = 0;
    for (const auto& a : lista) {
        if (++mostradas > 10) {
            filas += fmt::format("… +{}\n", lista.size() - 10);
            break;
        }
        std::string v = a.version;
        if (!a.tengo.empty() && !a.version.empty() && a.tengo != a.version) v = a.tengo + " → " + a.version;
        filas += a.nombre + (v.empty() ? "" : "   " + v) + "\n";
    }
    brls::StagedAppletFrame* frame = new MarcoEtapas();
    frame->setTitle("menus/apps_pack/titulo"_i18n);
    frame->addStage(new ConfirmPage(frame, fmt::format("menus/apps_pack/confirmar"_i18n, filas)));
    auto mensaje = std::make_shared<std::string>();
    const nlohmann::ordered_json manifiesto = this->manifiestoPack;
    frame->addStage(new WorkerPage(frame, "menus/apps_pack/instalando"_i18n, [lista, manifiesto, mensaje]() {
        const appsPack::Resultado r = appsPack::instalar(manifiesto, lista);
        std::string t = r.bien ? fmt::format("menus/apps_pack/listo"_i18n, r.bien) : "";
        if (r.mal) {
            std::string nombres;
            for (const auto& n : r.fallaron) nombres += (nombres.empty() ? "" : ", ") + n;
            t += (t.empty() ? "" : "\n\n") + fmt::format("menus/apps_pack/fallaron"_i18n, nombres);
        }
        if (r.reiniciar) {
            t += "\n\n" + "menus/apps_pack/reiniciar"_i18n;
            led::reinicio();
        }
        *mensaje = t;
    }));
    frame->addStage((new ConfirmPage_Deferred(frame, mensaje))->returnToList());
    brls::Application::pushView(frame);
}

// La elegida, si está instalada y se puede eliminar (las del pack no: ahí son del pack).
const AppsPage::App* AppsPage::elegidaEliminable()
{
    const App* elegida = this->appElegida();
    if (!elegida) return nullptr;
    const App& a = *elegida;
    if (a.pack >= 0 || a.estado < 1) return nullptr;
    if (a.url != this->eliminableUrl || this->eliminableGen != this->genInstalaciones) {
        this->eliminableUrl = a.url;
        this->eliminableGen = this->genInstalaciones;
        this->eliminableSi = desinstalar::sePuede(this->nxlinks, a.url);
    }
    return this->eliminableSi ? &a : nullptr;
}

/* El .nro que se abre de la app elegida, si ya está en la SD. Se busca solo
   cuando cambia la elegida o se instala algo: cada búsqueda mira la SD. Las del
   pack quedan fuera: ahí Y es «Actualizar todas». */
const std::string& AppsPage::rutaAcceso()
{
    const App* elegida = this->appElegida();
    const int indice = elegida ? (int)(elegida - this->apps.data()) : -1;
    if (indice != this->accesoDe || this->accesoGen != this->genInstalaciones) {
        this->accesoDe = indice;
        this->accesoGen = this->genInstalaciones;
        this->accesoRuta.clear();
        if (indice >= 0) {
            const App& a = this->apps[indice];
            if (a.pack < 0 && a.estado >= 1 && !a.url.empty()) this->accesoRuta = appUpdates::rutaParaAbrir(this->nxlinks, a.url);
        }
    }
    return this->accesoRuta;
}

void AppsPage::crearAcceso()
{
    const std::string ruta = this->rutaAcceso();
    const App* a = this->appElegida();
    if (ruta.empty() || !a) return;
    brls::StagedAppletFrame* frame = new MarcoEtapas();
    frame->setTitle(a->nombre);
    auto mensaje = std::make_shared<std::string>();
    frame->addStage(new WorkerPage(frame, "menus/apps/forwarder_creating"_i18n, [ruta, mensaje]() {
        *mensaje = ListDownloadTab::crearAcceso(ruta);
        ProgressEvent::instance().setStep(ProgressEvent::instance().getMax());
    }));
    frame->addStage((new ConfirmPage_Deferred(frame, mensaje))->returnToList());
    brls::Application::pushView(frame);
}

int AppsPage::icono(NVGcontext* vg, App& app)
{
    if (app.imagen >= 0) return app.imagen;
    app.imagen = 0;
    // Del pack sin ícono del catálogo: el de su .nro, si está en la SD.
    if (app.pack >= 0 && (app.url.empty() || appUpdates::rutaIcono(this->nxlinks, app.url).empty())) {
        const std::string& principal = this->delPack[app.pack].principal;
        if (principal.size() > 4 && principal.substr(principal.size() - 4) == ".nro") {
            std::vector<uint8_t> propio = appUpdates::iconoDeNro("/" + principal);
            if (!propio.empty()) app.imagen = nvgCreateImageMem(vg, 0, propio.data(), propio.size());
            if (app.imagen < 0) app.imagen = 0;
            if (app.imagen > 0 || app.url.empty()) return app.imagen;
        }
    }
    if (app.url.empty()) return 0;
    const std::string ruta = appUpdates::rutaIcono(this->nxlinks, app.url);
    if (!ruta.empty())
        app.imagen = nvgCreateImage(vg, ruta.c_str(), 0);
    else {
        std::vector<uint8_t> propio = appUpdates::iconoInstalado(this->nxlinks, app.url);
        if (!propio.empty()) app.imagen = nvgCreateImageMem(vg, 0, propio.data(), propio.size());
    }
    if (app.imagen < 0) app.imagen = 0;
    return app.imagen;
}

void AppsPage::cuadroIcono(NVGcontext* vg, App& app, const std::string& nombre, float ix, float iy, float lado, float radio)
{
    const int img = this->icono(vg, app);
    nvgBeginPath(vg);
    nvgRoundedRect(vg, ix, iy, lado, lado, radio);
    if (img > 0)
        nvgFillPaint(vg, nvgImagePattern(vg, ix, iy, lado, lado, 0, img, this->getAlpha()));
    else
        nvgFillColor(vg, this->a(oqb::velo(30)));
    nvgFill(vg);
    if (img > 0) return;
    nvgFontSize(vg, lado * 0.32f);
    nvgFillColor(vg, this->a(brls::Application::getTheme()->textColor));
    nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
    nvgBeginPath(vg);
    nvgText(vg, ix + lado / 2, iy + lado / 2, iniciales(nombre).c_str(), nullptr);
    nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
}

// Lo que guarda la fila «Ya instaladas», con el filtro y la categoría de ahora.
std::vector<AppsPage::Fila> AppsPage::instaladasDeLaLista() const
{
    std::vector<Fila> out;
    const std::string clave = this->chips.empty() ? "" : this->chips[this->chip].clave;
    for (const auto& f : this->todasLasFilas())
        if (this->pasaFila(f, clave, this->categoria) && this->estadoDe(f) == 1) out.push_back(f);
    return out;
}

void AppsPage::filaPlegable(NVGcontext* vg, const Fila& f, float lx, float fy, float lw, float top, float bot, bool sel, bool conFoco, brls::FrameContext* ctx)
{
    const float cy = fy + 8.0f, ch = 52.0f, medio = cy + ch / 2;
    Desliz::zona(this, lx, cy, lw, ch, top, bot, [this, &f] {
        if (this->enCats) this->cerrarCategorias(true);
        this->elegida = (int)(&f - this->lista.data());
        this->alInicio = false;
        this->alternarInstaladas();
    });
    const bool marcada = sel && conFoco && !this->enCats;
    nvgBeginPath(vg);
    nvgRoundedRect(vg, lx + 0.5f, cy + 0.5f, lw - 1.0f, ch - 1.0f, 12.0f);
    nvgFillColor(vg, this->a(oqb::tarjeta()));
    nvgFill(vg);
    nvgStrokeColor(vg, this->a(marcada ? ctx->theme->highlightColor1 : ctx->theme->sidebarSeparatorColor));
    nvgStrokeWidth(vg, marcada ? 2.5f : 1.0f);
    nvgStroke(vg);
    const Grupo& g = this->grupos[f.grupo];
    nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
    nvgFontSize(vg, 17.0f);
    nvgFillColor(vg, this->a(ctx->theme->textColor));
    nvgBeginPath(vg);
    float tx = nvgText(vg, lx + 20.0f, medio + 1.0f, g.titulo.c_str(), nullptr) + 10.0f;
    nvgFontSize(vg, 14.0f);
    nvgFillColor(vg, this->a(ctx->theme->descriptionColor));
    nvgBeginPath(vg);
    tx = nvgText(vg, tx, medio + 1.0f, std::to_string(g.cuantos).c_str(), nullptr);
    if (!this->verInstaladas) {
        const auto suyas = this->instaladasDeLaLista();
        const int n = std::min<int>({6, (int)suyas.size(), (int)((lx + lw - 54.0f - tx - 20.0f) / 36.0f)});
        for (int i = 0; i < n; ++i) {
            App& a = this->apps[this->indiceDe(suyas[i])];
            this->cuadroIcono(vg, a, a.nombre, lx + lw - 54.0f - (n - i) * 36.0f, medio - 14.0f, 28.0f, 7.0f);
        }
    }
    const float fx = lx + lw - 28.0f, d = this->verInstaladas ? -3.0f : 3.0f;
    nvgBeginPath(vg);
    nvgMoveTo(vg, fx - 6.0f, medio - d);
    nvgLineTo(vg, fx, medio + d);
    nvgLineTo(vg, fx + 6.0f, medio - d);
    nvgStrokeColor(vg, this->a(ctx->theme->descriptionColor));
    nvgStrokeWidth(vg, 2.0f);
    nvgStroke(vg);
}

void AppsPage::fichaInstaladas(NVGcontext* vg, float fx, float y, float fw, float height, brls::FrameContext* ctx)
{
    const float px = fx + 28.0f, pw = fw - 56.0f;
    const NVGcolor texto = this->a(ctx->theme->textColor), tenue = this->a(ctx->theme->descriptionColor);
    nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_TOP);
    nvgFontSize(vg, 24.0f);
    nvgFillColor(vg, texto);
    nvgBeginPath(vg);
    nvgText(vg, px, y + 30.0f, "menus/inicio/apps_grupo_ya"_i18n.c_str(), nullptr);
    nvgFontSize(vg, 16.0f);
    nvgTextLineHeight(vg, 1.35f);
    nvgFillColor(vg, tenue);
    const std::string t = "menus/inicio/apps_ya_texto"_i18n;
    float caja[4];
    nvgTextBoxBounds(vg, px, y + 72.0f, pw, t.c_str(), nullptr, caja);
    nvgBeginPath(vg);
    nvgTextBox(vg, px, y + 72.0f, pw, t.c_str(), nullptr);
    float py = caja[3] + 16.0f;
    const auto suyas = this->instaladasDeLaLista();
    const float boton = y + height - 24.0f - 46.0f;
    int i = 0;
    for (; i < (int)suyas.size() && i < 6 && py + 36.0f < boton - 40.0f; ++i, py += 50.0f) {
        App& a = this->apps[this->indiceDe(suyas[i])];
        const std::string& nombre = suyas[i].familia >= 0 ? this->familias[suyas[i].familia].nombre : a.nombre;
        this->cuadroIcono(vg, a, nombre, px, py, 36.0f, 8.0f);
        nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
        nvgFontSize(vg, 16.0f);
        nvgFillColor(vg, texto);
        nvgBeginPath(vg);
        nvgText(vg, px + 48.0f, py + 18.0f, cortar(vg, nombre, pw - 48.0f).c_str(), nullptr);
    }
    if (i < (int)suyas.size()) {
        nvgFontSize(vg, 14.0f);
        nvgFillColor(vg, tenue);
        nvgBeginPath(vg);
        nvgText(vg, px, py + 8.0f, fmt::format("menus/inicio/apps_ya_mas"_i18n, suyas.size() - i).c_str(), nullptr);
    }
    // El botón, como el principal de la ficha.
    this->touchZone(px, boton, pw, 46.0f, [this] { this->alternarInstaladas(); });
    const NVGcolor sobre = this->a(oqb::oscuro() ? oqb::sobreAcento() : nvgRGB(255, 255, 255));
    nvgBeginPath(vg);
    nvgRoundedRect(vg, px + 0.5f, boton + 0.5f, pw - 1.0f, 45.0f, 12.0f);
    nvgFillColor(vg, this->a(oqb::esmeralda()));
    nvgFill(vg);
    nvgBeginPath(vg);
    nvgCircle(vg, px + 30.0f, boton + 23.0f, 12.0f);
    nvgFillColor(vg, sobre);
    nvgFill(vg);
    nvgFontSize(vg, 14.0f);
    nvgFillColor(vg, this->a(oqb::esmeralda()));
    nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
    nvgBeginPath(vg);
    nvgText(vg, px + 30.0f, boton + 24.0f, "A", nullptr);
    nvgFontSize(vg, 17.0f);
    nvgFillColor(vg, sobre);
    nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
    nvgBeginPath(vg);
    nvgText(vg, px + 52.0f, boton + 24.0f, (this->verInstaladas ? "menus/inicio/apps_ocultar_todas"_i18n : "menus/inicio/apps_mostrar_todas"_i18n).c_str(), nullptr);
    nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_TOP);
}

void AppsPage::draw(NVGcontext* vg, int x, int y, unsigned width, unsigned height, brls::Style* style, brls::FrameContext* ctx)
{
    if (appUpdates::generacionInstalaciones() != this->genInstalaciones) {
        const App* antes = this->appElegida();
        const int seguida = antes ? (int)(antes - this->apps.data()) : -1;
        this->releer();
        this->seguir(seguida);
    }
    // ZL/ZR: saltar al grupo anterior/siguiente, como en Ports (6.5.2).
    padUpdate(&this->pad);
    if (this->isFocused()) {
        const u64 down = padGetButtonsDown(&this->pad);
        if (down & HidNpadButton_ZR) this->saltarGrupo(1);
        if (down & HidNpadButton_ZL) this->saltarGrupo(-1);
    }
    this->ponerHints();
    if (!this->fuenteIntentada) {
        this->fuenteIntentada = true;
        this->fuente = nvgFindFont(vg, "upheaval");
        if (this->fuente < 0) this->fuente = nvgCreateFont(vg, "upheaval", "romfs:/fonts/upheavtt.ttf");
    }
    const int regular = ctx->fontStash->regular;
    const NVGcolor texto = this->a(ctx->theme->textColor);
    const NVGcolor tenue = this->a(ctx->theme->descriptionColor);
    const NVGcolor fondo = this->a(oqb::tarjeta());
    const NVGcolor borde = this->a(ctx->theme->sidebarSeparatorColor);
    const NVGcolor foco = this->a(ctx->theme->highlightColor1);
    const bool conFoco = this->isFocused();
    this->touchZones.clear();
    auto pulsar = [](int b) { brls::Application::onGamepadButtonPressed((char)b, false); };

    const float panel = 340.0f;
    const float lx = x + 36.0f, lw = width - panel - 36.0f - 24.0f;
    float ly = y + 30.0f;

    // Titulo y buscador.
    nvgFontFaceId(vg, this->fuente >= 0 ? this->fuente : regular);
    nvgFontSize(vg, 40.0f);
    nvgTextLetterSpacing(vg, 1.0f);
    nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
    nvgFillColor(vg, texto);
    nvgBeginPath(vg);
    nvgText(vg, lx, ly + 22.0f, "menus/inicio/titulo_apps"_i18n.c_str(), nullptr);
    const float tituloW = nvgTextBounds(vg, 0, 0, "menus/inicio/titulo_apps"_i18n.c_str(), nullptr, nullptr);
    nvgTextLetterSpacing(vg, 0.0f);
    nvgFontFaceId(vg, regular);
    /* Fila de arriba: el buscador y, a su derecha, la categoría (−). Abajo, los
       filtros con todo el ancho; si no caben, se corren para que el elegido se vea. */
    auto chipDe = [&](float px, float py, float w, float h, const std::string& t, bool sel, std::function<void()> tocar, const char* boton) {
        this->touchZone(px, py, w, h + 4.0f, tocar);
        nvgBeginPath(vg);
        nvgRoundedRect(vg, px, py, w, h, h > 40.0f ? 12.0f : h / 2);
        if (sel) {
            nvgFillColor(vg, texto);
            nvgFill(vg);
        }
        else {
            nvgFillColor(vg, fondo);
            nvgFill(vg);
            nvgStrokeColor(vg, borde);
            nvgStrokeWidth(vg, 1.0f);
            nvgStroke(vg);
        }
        float tx = px + 11.0f;
        if (boton) {
            nvgBeginPath(vg);
            nvgCircle(vg, px + 24.0f, py + h / 2, 11.0f);
            nvgFillColor(vg, sel ? this->a(ctx->theme->backgroundColorRGB) : texto);
            nvgFill(vg);
            nvgFontSize(vg, 16.0f);
            nvgFillColor(vg, sel ? texto : this->a(ctx->theme->backgroundColorRGB));
            nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
            nvgBeginPath(vg);
            nvgText(vg, px + 24.0f, py + h / 2, boton, nullptr);
            tx = px + 44.0f;
        }
        nvgFontSize(vg, boton ? 15.0f : 14.0f);
        nvgFillColor(vg, sel ? this->a(ctx->theme->backgroundColorRGB) : (boton ? texto : tenue));
        nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
        nvgBeginPath(vg);
        nvgText(vg, tx, py + h / 2 + 1, cortar(vg, t, px + w - 8.0f - tx).c_str(), nullptr);
    };
    {
        size_t totalFilas = this->apps.size() - this->delPack.size();
        for (const auto& f : this->familias) totalFilas -= f.opciones.size() - 1;
        std::string catNombre = "menus/inicio/apps_categorias"_i18n;  // sin elegir: «Categorías»
        for (const auto& c : this->categorias)
            if (!this->categoria.empty() && c.clave == this->categoria) catNombre = c.texto;
        const float cw = 220.0f;
        const float bx = lx + tituloW + 20.0f, bw = lx + lw - bx - cw - 10.0f;
        nvgBeginPath(vg);
        nvgRoundedRect(vg, bx, ly, bw, 44.0f, 12.0f);
        this->touchZone(bx, ly, bw, 44.0f, [pulsar] { pulsar(GLFW_GAMEPAD_BUTTON_X); });
        nvgFillColor(vg, fondo);
        nvgFill(vg);
        nvgStrokeColor(vg, borde);
        nvgStrokeWidth(vg, 1.0f);
        nvgStroke(vg);
        nvgFontSize(vg, 16.0f);
        nvgFillColor(vg, tenue);
        nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
        nvgBeginPath(vg);
        nvgText(vg, bx + 16.0f, ly + 22.0f, cortar(vg, fmt::format("menus/inicio/apps_buscar_en"_i18n, totalFilas), bw - 24.0f).c_str(), nullptr);
        chipDe(lx + lw - cw, ly, cw, 44.0f, catNombre, this->enCats || !this->categoria.empty(), [this] {
            if (this->enCats) this->cerrarCategorias(true);
            else this->abrirCategorias();
        }, "-");
    }
    ly += 60.0f;

    /* Filtros como pestañas (6.5.2): el nombre completo y, si tiene, su número
       en una cápsula chica; la elegida en el color del texto con una raya del
       acento debajo. Nunca se corta el texto: si no caben, la fila se corre. */
    {
        struct Pestana { std::string nombre, numero; float wn, wb, w; };
        std::vector<Pestana> ps;
        float total = 0, finElegida = 0;
        for (int i = 0; i < (int)this->chips.size(); ++i) {
            Pestana p;
            const std::string& t = this->chips[i].texto;
            const size_t sep = t.find(" \u00b7 ");
            p.nombre = sep == std::string::npos ? t : t.substr(0, sep);
            p.numero = sep == std::string::npos ? "" : t.substr(sep + std::string(" \u00b7 ").size());
            nvgFontSize(vg, 16.0f);
            p.wn = nvgTextBounds(vg, 0, 0, p.nombre.c_str(), nullptr, nullptr);
            nvgFontSize(vg, 12.0f);
            p.wb = p.numero.empty() ? 0 : std::max(20.0f, nvgTextBounds(vg, 0, 0, p.numero.c_str(), nullptr, nullptr) + 12.0f);
            p.w = p.wn + (p.wb > 0 ? p.wb + 6.0f : 0);
            total += p.w + (i ? 22.0f : 0);
            if (i == this->chip) finElegida = total;
            ps.push_back(p);
        }
        const float corrido = std::max(0.0f, std::min(total - lw + 4.0f, finElegida - lw + 24.0f));
        nvgSave(vg);
        nvgIntersectScissor(vg, lx, ly - 2.0f, lw, 40.0f);
        float cx = lx + 2.0f - corrido;
        for (int i = 0; i < (int)ps.size(); ++i) {
            const Pestana& p = ps[i];
            const bool sel = i == this->chip;
            this->touchZone(cx - 8.0f, ly - 2.0f, p.w + 16.0f, 40.0f, [this, i] {
                this->chip = i;
                this->elegida = 0;
                this->desliz.arriba();
            });
            nvgFontSize(vg, 16.0f);
            nvgFillColor(vg, sel ? texto : tenue);
            nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
            nvgBeginPath(vg);
            nvgText(vg, cx, ly + 14.0f, p.nombre.c_str(), nullptr);
            if (p.wb > 0) {
                const float bx = cx + p.wn + 6.0f;
                nvgBeginPath(vg);
                nvgRoundedRect(vg, bx, ly + 4.0f, p.wb, 20.0f, 10.0f);
                if (sel) {
                    nvgFillColor(vg, this->a(oqb::esmeralda()));
                }
                else
                    nvgFillColor(vg, this->a(oqb::velo(oqb::oscuro() ? 14 : 10)));
                nvgFill(vg);
                nvgFontSize(vg, 12.0f);
                nvgFillColor(vg, sel ? this->a(oqb::oscuro() ? oqb::sobreAcento() : nvgRGB(255, 255, 255)) : tenue);
                nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
                nvgBeginPath(vg);
                nvgText(vg, bx + p.wb / 2, ly + 14.5f, p.numero.c_str(), nullptr);
            }
            if (sel) {
                nvgBeginPath(vg);
                nvgRoundedRect(vg, cx, ly + 31.0f, p.w, 3.0f, 1.5f);
                nvgFillColor(vg, this->a(oqb::esmeralda()));
                nvgFill(vg);
            }
            cx += p.w + 22.0f;
        }
        nvgRestore(vg);
        // Línea fina de base bajo las pestañas.
        nvgBeginPath(vg);
        nvgRect(vg, lx, ly + 34.0f, lw, 1.0f);
        nvgFillColor(vg, borde);
        nvgFill(vg);
        nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
        ly += 48.0f;
    }

    // La lista.
    const auto& v = this->filas();
    if (this->elegida >= (int)v.size()) this->elegida = std::max(0, (int)v.size() - 1);
    const bool conGrupos = !this->grupos.empty();
    const float cab = conGrupos ? CAB : 0.0f;  // el título fijo tapa esto de arriba
    // Desplazamiento suave: en pixeles, con inercia al soltar.
    const float alto = y + height - 10.0f - ly;
    if (!v.empty()) {
        const Fila& f = v[this->elegida];
        const float sy = f.y - cab;
        this->desliz.paso(this->altoLista - alto, sy, this->alInicio ? sy + alto : f.y + f.alto, alto);
    }
    if (!this->desliz.libre() && !v.empty()) {
        int pri = 0, ult = (int)v.size() - 1;
        while (pri < (int)v.size() - 1 && v[pri].y < this->desliz.limitada() + cab - 0.5f) ++pri;
        while (ult > pri && v[ult].y + v[ult].alto > this->desliz.limitada() + alto + 0.5f) --ult;
        this->elegida = std::clamp(this->elegida, pri, ult);
        this->alInicio = false;
    }
    /* El título de un grupo, con su número y una raya hasta el borde. El de
       arriba lleva su botón: Y actualizar todas, o ZL/ZR para cambiar de tema. */
    auto titulo = [&](const Grupo& g, float ty, bool deArriba) {
        // Las filas pasan por debajo: con fondo propio.
        if (deArriba && this->desliz.pos > 0.5f) {
            nvgBeginPath(vg);
            nvgRect(vg, x + 1.0f, ty, width - panel - 1.0f, CAB);
            nvgFillColor(vg, this->a(ctx->theme->backgroundColorRGB));
            nvgFill(vg);
        }
        const float my = ty + 18.5f;
        NVGcolor color = g.tipo == Tipo::Nuevas ? oqb::doradoTexto() : ctx->theme->activeTabColor;
        if (g.tipo != Tipo::Nuevas) color.a *= oqb::oscuro() ? 0.72f : 0.95f;
        nvgFontSize(vg, 13.5f);
        nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
        nvgTextLetterSpacing(vg, 1.3f);
        nvgFillColor(vg, this->a(color));
        nvgBeginPath(vg);
        const std::string t = mayusculas(g.titulo), n = std::to_string(g.cuantos);
        float desde = nvgText(vg, lx + 12.0f, my, t.c_str(), nullptr) + 7.0f;
        nvgTextLetterSpacing(vg, 0.0f);
        nvgFillColor(vg, tenue);
        nvgBeginPath(vg);
        desde = nvgText(vg, desde, my, n.c_str(), nullptr) + 14.0f;

        float hasta = lx + lw - 12.0f;
        auto accion = [&](const std::vector<std::string>& teclas, const std::string& que, std::function<void()> tocar) {
            nvgFontSize(vg, 14.0f);
            const float w = nvgTextBounds(vg, 0, 0, que.c_str(), nullptr, nullptr);
            float tx = hasta - w;
            nvgFillColor(vg, texto);
            nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
            nvgBeginPath(vg);
            nvgText(vg, tx, my, que.c_str(), nullptr);
            tx -= 8.0f;
            for (int i = (int)teclas.size() - 1; i >= 0; --i) {
                const float tw = teclas[i].size() > 1 ? 30.0f : 20.0f;
                nvgBeginPath(vg);
                nvgRoundedRect(vg, tx - tw, my - 10.0f, tw, 20.0f, teclas[i].size() > 1 ? 6.0f : 10.0f);
                nvgFillColor(vg, texto);
                nvgFill(vg);
                nvgFontSize(vg, 13.0f);
                nvgFillColor(vg, this->a(ctx->theme->backgroundColorRGB));
                nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
                nvgBeginPath(vg);
                nvgText(vg, tx - tw / 2, my + 0.5f, teclas[i].c_str(), nullptr);
                tx -= tw + 4.0f;
            }
            if (tocar) this->touchZone(tx, ty, hasta - tx, CAB, tocar);
            hasta = tx - 8.0f;
        };
        if (g.tipo == Tipo::Nuevas && this->puedeActualizarTodas())
            accion({"Y"}, "menus/inicio/apps_actualizar_todas"_i18n, [this] {
                if (!this->enCats) this->actualizarTodas();
            });
        else if (deArriba && this->grupos.size() > 1)
            accion({"ZL", "ZR"}, "menus/inicio/apps_cambiar_tema"_i18n, nullptr);
        if (desde < hasta) {
            nvgBeginPath(vg);
            nvgRect(vg, desde, my, hasta - desde, 1.0f);
            nvgFillColor(vg, this->a(nvgLerpRGBA(borde, ctx->theme->textColor, 0.14f)));
            nvgFill(vg);
        }
        nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
    };
    nvgSave(vg);
    nvgScissor(vg, x, ly, width - panel, y + height - ly);
    const float corte = ly + (this->desliz.pos > 0.5f ? cab : 0.0f);  // de aquí para arriba manda el título fijo
    for (int idx = 0; idx < (int)v.size(); ++idx) {
        const float fila = v[idx].alto;
        const float fy = ly + v[idx].y - this->desliz.pos;
        if (fy >= ly + alto + 10.0f) break;
        if (fy + fila < ly) continue;
        if (v[idx].app < 0) {
            this->filaPlegable(vg, v[idx], lx, fy, lw, corte, ly + alto + 10.0f, idx == this->elegida, conFoco, ctx);
            continue;
        }
        App& a = this->apps[this->indiceDe(v[idx])];
        const Familia* fam = v[idx].familia >= 0 ? &this->familias[v[idx].familia] : nullptr;
        const int estado = this->estadoDe(v[idx]);
        const bloqueo::Bloqueo* parada = this->paradaFila(v[idx]);
        const bool sel = idx == this->elegida;
        // Tocar una app la elige; tocarla otra vez (o el botón de la ficha) la instala.
        Desliz::zona(this, lx, fy, lw, fila, corte, ly + alto + 10.0f, [this, idx] {
            if (this->enCats) this->cerrarCategorias(true);
            if (this->elegida == idx) this->enPanel = true;
            else {
                this->elegida = idx;
                this->enPanel = false;
                this->alInicio = false;
            }
        });
        if (sel) {
            nvgBeginPath(vg);
            nvgRoundedRect(vg, lx, fy + 2, lw, fila - 4, 12.0f);
            nvgFillColor(vg, fondo);
            nvgFill(vg);
            if (conFoco && !this->enPanel && !this->enCats) {
                nvgStrokeColor(vg, foco);
                nvgStrokeWidth(vg, 2.5f);
                nvgStroke(vg);
            }
        }
        const float lado = 44.0f, ix = lx + 12.0f, iy = fy + (fila - lado) / 2;
        this->cuadroIcono(vg, a, fam ? fam->nombre : a.nombre, ix, iy, lado, 10.0f);
        // Estado a la derecha.
        const bool incompleta = a.pack >= 0 && this->delPack[a.pack].estado == appsPack::Incompleta;
        const std::string est = incompleta ? "menus/apps_pack/incompleta"_i18n : estado == 2 ? "menus/apps/new_version"_i18n : estado == 1 ? "menus/apps/installed"_i18n : parada ? parada->etiqueta : fam ? fmt::format("menus/inicio/apps_opciones"_i18n, fam->opciones.size()) : "menus/inicio/apps_sin_instalar"_i18n;
        nvgFontSize(vg, 13.0f);
        const float ew = nvgTextBounds(vg, 0, 0, est.c_str(), nullptr, nullptr) + 20.0f;
        float ex = lx + lw - 14.0f - ew;
        // Con versión nueva y las dos versiones conocidas: «1.8.0 → 1.8.1» en vez de la etiqueta.
        if (a.estado == 2 && !incompleta && !a.tengo.empty() && !a.nueva.empty()) {
            nvgFontSize(vg, 15.0f);
            const std::string viejo = a.tengo + "  →  ";
            const float w1 = nvgTextBounds(vg, 0, 0, viejo.c_str(), nullptr, nullptr), w2 = nvgTextBounds(vg, 0, 0, a.nueva.c_str(), nullptr, nullptr);
            ex = lx + lw - 14.0f - w1 - w2;
            nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
            nvgFillColor(vg, tenue);
            nvgBeginPath(vg);
            nvgText(vg, ex, fy + fila / 2 + 1, viejo.c_str(), nullptr);
            nvgFillColor(vg, this->a(oqb::verdeTexto()));
            nvgBeginPath(vg);
            nvgText(vg, ex + w1, fy + fila / 2 + 1, a.nueva.c_str(), nullptr);
        }
        else {
        nvgBeginPath(vg);
        nvgRoundedRect(vg, ex, fy + fila / 2 - 13, ew, 26.0f, 13.0f);
        nvgFillColor(vg, this->a(estado == 2 || parada ? nvgRGBA(230, 185, 92, oqb::oscuro() ? 46 : 70) : (estado == 1 ? nvgRGBA(52, 213, 131, 46) : oqb::velo(16))));
        nvgFill(vg);
        nvgFillColor(vg, this->a(estado == 2 || parada ? oqb::doradoTexto() : (estado == 1 ? oqb::verdeTexto() : oqb::grisTexto())));
        nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
        nvgBeginPath(vg);
        nvgText(vg, ex + ew / 2, fy + fila / 2 + 1, est.c_str(), nullptr);
        }
        nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
        const float tx = ix + lado + 14.0f, tw = ex - 12.0f - tx;
        nvgFontSize(vg, 18.0f);
        nvgFillColor(vg, texto);
        nvgBeginPath(vg);
        nvgText(vg, tx, fy + 22.0f, cortar(vg, fam ? fam->nombre : a.nombre, tw).c_str(), nullptr);
        nvgFontSize(vg, 13.0f);
        // Debajo, qué hace la app: el tema ya está en el título. Fuera de los temas, cuál es el suyo.
        const Tipo tipo = v[idx].grupo >= 0 ? this->grupos[v[idx].grupo].tipo : Tipo::Instaladas;
        const std::string& desc = fam ? fam->desc : a.desc;
        std::string debajo = tipo == Tipo::Tema && !desc.empty() ? desc : a.categoria;
        std::replace(debajo.begin(), debajo.end(), '\n', ' ');
        float dx = tx;
        if (tipo == Tipo::Recientes) {
            nvgFillColor(vg, this->a(ctx->theme->activeTabColor));
            nvgBeginPath(vg);
            dx = nvgText(vg, tx, fy + 44.0f, hace(this->apps[v[idx].app].agregada).c_str(), nullptr);
            debajo = "  ·  " + debajo;
        }
        nvgFillColor(vg, tenue);
        nvgBeginPath(vg);
        nvgText(vg, dx, fy + 44.0f, cortar(vg, debajo, tx + tw - dx).c_str(), nullptr);
    }
    // Los títulos, encima de las filas: el del grupo que se está viendo queda fijo arriba.
    if (conGrupos && !v.empty()) {
        int actual = 0;
        for (int g = 1; g < (int)this->grupos.size(); ++g)
            if (this->grupos[g].y <= this->desliz.pos + 0.5f) actual = g;
        for (int g = actual + 1; g < (int)this->grupos.size(); ++g) {
            const float ty = ly + this->grupos[g].y - this->desliz.pos;
            if (ty > y + height) break;
            if (this->grupos[g].tipo != Tipo::Instaladas) titulo(this->grupos[g], ty, false);
        }
        // El siguiente lo empuja hacia arriba al llegar. Estirando la lista desde arriba, baja con ella.
        float ty = std::max(ly, ly + this->grupos[actual].y - this->desliz.pos);
        if (actual + 1 < (int)this->grupos.size()) ty = std::min(ty, ly + this->grupos[actual + 1].y - this->desliz.pos - CAB);
        titulo(this->grupos[actual], ty, true);
    }
    if (v.empty()) {
        nvgFontSize(vg, 17.0f);
        nvgFillColor(vg, tenue);
        nvgBeginPath(vg);
        nvgText(vg, lx + 10.0f, ly + 24.0f, "menus/inicio/apps_vacio"_i18n.c_str(), nullptr);
    }
    nvgRestore(vg);

    // La ficha de la elegida (6.5.2): ícono y nombre lado a lado, datos, aviso y botones abajo.
    const float fx = x + width - panel, fw = panel;
    nvgBeginPath(vg);
    nvgRect(vg, fx, y, fw, height);
    nvgFillColor(vg, this->a(oqb::velo(oqb::oscuro() ? 8 : 6)));
    nvgFill(vg);
    nvgBeginPath(vg);
    nvgRect(vg, fx, y, 1, height);
    nvgFillColor(vg, borde);
    nvgFill(vg);
    // Con el foco en la ficha, el panel se marca como la fila elegida en la lista.
    if ((this->enPanel || this->enCats) && conFoco) {
        nvgBeginPath(vg);
        nvgRoundedRect(vg, fx + 8.0f, y + 8.0f, fw - 16.0f, height - 16.0f, 16.0f);
        nvgStrokeColor(vg, foco);
        nvgStrokeWidth(vg, 2.5f);
        nvgStroke(vg);
    }
    if (!this->appElegida()) this->enPanel = false;
    if (this->enCats) {
        // El selector de categorías ocupa la ficha; cada una con cuántas apps tiene con el filtro de arriba.
        const float px = fx + 28.0f, pw = fw - 56.0f;
        nvgFontSize(vg, 24.0f);
        nvgFillColor(vg, texto);
        nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_TOP);
        nvgBeginPath(vg);
        nvgText(vg, px, y + 30.0f, "menus/inicio/apps_categoria"_i18n.c_str(), nullptr);
        const std::string clave = this->chips.empty() ? "" : this->chips[this->chip].clave;
        const float top = y + 76.0f, fh = 50.0f, altoCats = y + height - 24.0f - top;
        const int caben = std::max(1, (int)(altoCats / fh));
        const int desde = std::clamp(this->catSel - caben / 2, 0, std::max(0, (int)this->categorias.size() - caben));
        for (int i = desde; i < (int)this->categorias.size() && i < desde + caben; ++i) {
            const float ry = top + (i - desde) * fh;
            const bool sel = i == this->catSel;
            this->touchZone(fx + 16.0f, ry, fw - 32.0f, fh - 4.0f, [this, i] {
                if (this->enCats && i == this->catSel) this->cerrarCategorias(true);
                else {
                    if (!this->enCats) this->abrirCategorias();
                    this->elegirCategoria(i);
                }
            });
            // La elegida como las pestañas de arriba: texto pleno y una raya del acento debajo.
            if (sel) {
                nvgFontSize(vg, 17.0f);
                const float tw = std::min(pw - 50.0f, nvgTextBounds(vg, 0, 0, this->categorias[i].texto.c_str(), nullptr, nullptr));
                nvgBeginPath(vg);
                nvgRoundedRect(vg, px, ry + (fh - 4.0f) / 2 + 14.0f, tw, 3.0f, 1.5f);
                nvgFillColor(vg, this->a(oqb::esmeralda()));
                nvgFill(vg);
            }
            const int n = this->contar(clave, this->categorias[i].clave);
            nvgFontSize(vg, 17.0f);
            nvgFillColor(vg, sel ? texto : tenue);
            nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
            nvgBeginPath(vg);
            nvgText(vg, px, ry + (fh - 4.0f) / 2, cortar(vg, this->categorias[i].texto, pw - 50.0f).c_str(), nullptr);
            nvgFontSize(vg, 15.0f);
            nvgFillColor(vg, tenue);
            nvgTextAlign(vg, NVG_ALIGN_RIGHT | NVG_ALIGN_MIDDLE);
            nvgBeginPath(vg);
            nvgText(vg, px + pw, ry + (fh - 4.0f) / 2, std::to_string(n).c_str(), nullptr);
        }
        nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_TOP);
    }
    else if (this->enPlegable())
        this->fichaInstaladas(vg, fx, y, fw, height, ctx);
    else if (App* elegidaApp = this->appElegida()) {
        App& a = *elegidaApp;
        Familia* fam = v[this->elegida].familia >= 0 ? &this->familias[v[this->elegida].familia] : nullptr;
        const std::string& nombre = fam ? fam->nombre : a.nombre;
        const float px = fx + 28.0f, pw = fw - 56.0f;
        float py = y + 30.0f;
        const int img = this->icono(vg, a);
        const float lado = 84.0f;
        float finTitulo = 0.0f;  // dónde acaba lo que va al lado del ícono
        nvgBeginPath(vg);
        nvgRoundedRect(vg, px, py, lado, lado, 18.0f);
        if (img > 0)
            nvgFillPaint(vg, nvgImagePattern(vg, px, py, lado, lado, 0, img, this->getAlpha()));
        else
            nvgFillColor(vg, this->a(oqb::velo(30)));
        nvgFill(vg);
        {
            const float tx = px + lado + 16.0f, tw = px + pw - tx;
            nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_TOP);
            // Una palabra que no entra en la línea se achica en vez de partirse a la mitad.
            float tam = 22.0f;
            {
                std::string palabra, larga;
                for (char c : nombre + " ") {
                    if (c == ' ') {
                        if (palabra.size() > larga.size()) larga = palabra;
                        palabra.clear();
                    }
                    else palabra += c;
                }
                for (; tam > 15.0f; tam -= 1.0f) {
                    nvgFontSize(vg, tam);
                    if (nvgTextBounds(vg, 0, 0, larga.c_str(), nullptr, nullptr) <= tw) break;
                }
            }
            nvgFontSize(vg, tam);
            nvgFillColor(vg, texto);
            float caja[4];
            nvgTextLineHeight(vg, 1.15f);
            nvgTextBoxBounds(vg, tx, py + 8.0f, tw, nombre.c_str(), nullptr, caja);
            const float ny = caja[3] - caja[1] > (a.autor.empty() ? 60.0f : 30.0f) ? py : py + 8.0f;
            nvgBeginPath(vg);
            nvgTextBox(vg, tx, ny, tw, nombre.c_str(), nullptr);
            nvgTextBoxBounds(vg, tx, ny, tw, nombre.c_str(), nullptr, caja);
            nvgFontSize(vg, 15.0f);
            nvgFillColor(vg, tenue);
            nvgBeginPath(vg);
            nvgText(vg, tx, caja[3] + 4.0f, cortar(vg, a.categoria, tw).c_str(), nullptr);
            finTitulo = caja[3] + (a.categoria.empty() ? 4.0f : 23.0f);
            if (!a.autor.empty()) {
                // Quién la hizo: «por» apagado y el nombre claro, en dos líneas si es largo.
                const std::string por = "menus/apps/autor_por"_i18n + " ";
                std::string todo = por + a.autor;
                // «base: …» y «versión de …» siguen en la misma línea si entran; si no, van enteros a la segunda.
                if (const size_t salto = todo.find('\n'); salto != std::string::npos) {
                    nvgFontSize(vg, 15.0f);
                    todo[salto] = ' ';
                    if (nvgTextBounds(vg, 0, 0, todo.c_str(), nullptr, nullptr) > tw) todo[salto] = '\n';
                }
                NVGtextRow renglon[3];
                int n = 0;
                // Entero en dos líneas y sin dejar el «por» solo: si no entra, la letra baja un poco.
                for (float tam = 15.0f; tam >= 12.0f; tam -= 0.5f) {
                    nvgFontSize(vg, tam);
                    n = nvgTextBreakLines(vg, todo.c_str(), nullptr, tw, renglon, 3);
                    if (n <= 2 && renglon[0].end - renglon[0].start > (long)por.size()) break;
                }
                n = std::min(n, 2);
                for (int i = 0; i < n; ++i) {
                    float nx = tx;
                    const char* desde = renglon[i].start;
                    if (i == 0) {
                        nvgFillColor(vg, tenue);
                        nvgBeginPath(vg);
                        nx = nvgText(vg, tx, finTitulo, por.c_str(), nullptr);
                        desde = std::min(desde + por.size(), renglon[i].end);
                    }
                    std::string t(desde, renglon[i].end);
                    if (i == 1 && *renglon[i].next) t = cortar(vg, t + " " + renglon[i].next, tw);
                    nvgFillColor(vg, texto);
                    nvgBeginPath(vg);
                    nvgText(vg, nx, finTitulo, t.c_str(), nullptr);
                    finTitulo += 19.0f;
                }
            }
        }
        py = std::max(py + lado, finTitulo) + 18.0f;
        const appsPack::App* p = a.pack >= 0 ? &this->delPack[a.pack] : nullptr;
        const bool eliminable = !p && this->elegidaEliminable() != nullptr;
        const bool conAcceso = !p && !this->rutaAcceso().empty();
        const float topeBotones = y + height - 24.0f - 46.0f - (eliminable ? 56.0f : 0.0f) - (conAcceso ? 56.0f : 0.0f);
        const std::string desc = p ? "menus/apps_pack/desc"_i18n + (p->reinicio ? " " + "menus/apps_pack/desc_reinicio"_i18n : "") : fam ? fam->desc : a.desc;
        // Por qué está bloqueada, en dorado, si su descripción no empieza diciéndolo.
        if (a.bloqueo && desc.rfind(a.bloqueo.etiqueta, 0) != 0) {
            nvgFontSize(vg, 16.0f);
            nvgFillColor(vg, this->a(oqb::doradoTexto()));
            NVGtextRow renglon[4];
            const int n = nvgTextBreakLines(vg, a.bloqueo.motivo.c_str(), nullptr, pw, renglon, 4);
            for (int i = 0; i < n; ++i) {
                std::string t(renglon[i].start, renglon[i].end);
                if (i == 3 && *renglon[i].next) t = cortar(vg, t + " " + renglon[i].next, pw);
                nvgBeginPath(vg);
                nvgText(vg, px, py + i * 21.6f, t.c_str(), nullptr);
            }
            py += n * 21.6f + 10.0f;
        }
        if (!desc.empty() && fam) {
            // Con las formas de instalarla debajo, la descripción no pasa de cuatro líneas.
            nvgFontSize(vg, 16.0f);
            nvgFillColor(vg, texto);
            NVGtextRow renglon[4];
            const int n = nvgTextBreakLines(vg, desc.c_str(), nullptr, pw, renglon, 4);
            for (int i = 0; i < n; ++i) {
                std::string t(renglon[i].start, renglon[i].end);
                if (i == 3 && *renglon[i].next) t = cortar(vg, t + " " + renglon[i].next, pw);
                nvgBeginPath(vg);
                nvgText(vg, px, py + i * 21.6f, t.c_str(), nullptr);
            }
            py += n * 21.6f + 10.0f;
        }
        else if (!desc.empty()) {
            // Una descripción larga se achica un poco para no tapar los datos ni los botones.
            const int datos = p ? 3 : (a.tengo.empty() ? 0 : 1) + (a.estado == 2 ? 1 : 0);
            nvgTextLineHeight(vg, 1.35f);
            nvgFillColor(vg, this->a(ctx->theme->textColor));
            float caja[4];
            for (float tam = 16.0f; tam >= 13.0f; tam -= 0.5f) {
                nvgFontSize(vg, tam);
                nvgTextBoxBounds(vg, px, py, pw, desc.c_str(), nullptr, caja);
                if (caja[3] + 14.0f + datos * 27.0f <= topeBotones) break;
            }
            nvgBeginPath(vg);
            nvgTextBox(vg, px, py, pw, desc.c_str(), nullptr);
            py = caja[3] + 14.0f;
        }
        auto dato = [&](const std::string& etiqueta, const std::string& valor, NVGcolor color) {
            if (valor.empty()) return;
            nvgFontSize(vg, 16.0f);
            nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_TOP);
            nvgFillColor(vg, tenue);
            nvgBeginPath(vg);
            nvgText(vg, px, py, etiqueta.c_str(), nullptr);
            nvgFillColor(vg, color);
            nvgTextAlign(vg, NVG_ALIGN_RIGHT | NVG_ALIGN_TOP);
            nvgBeginPath(vg);
            nvgText(vg, px + pw, py, cortar(vg, valor, pw - 90.0f).c_str(), nullptr);
            nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_TOP);
            py += 27.0f;
        };
        if (fam) {
            // Cómo instalarla: arriba y abajo cambian, y el botón de abajo actúa sobre la marcada.
            NVGcolor color = ctx->theme->activeTabColor;
            color.a *= oqb::oscuro() ? 0.72f : 0.95f;
            nvgFontSize(vg, 13.0f);
            nvgTextLetterSpacing(vg, 1.1f);
            nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_TOP);
            nvgFillColor(vg, this->a(color));
            nvgBeginPath(vg);
            nvgText(vg, px, py, "menus/inicio/apps_elige"_i18n.c_str(), nullptr);
            nvgTextLetterSpacing(vg, 0.0f);
            py += 21.0f;
            for (int i = 0; i < (int)fam->opciones.size(); ++i) {
                const Opcion& o = fam->opciones[i];
                const App& suya = this->apps[o.app];
                const bool marcada = i == fam->elegida;
                const float oh = 56.0f;
                this->touchZone(px, py, pw, oh, [this, fam, i] {
                    if (this->enCats) this->cerrarCategorias(true);
                    fam->elegida = i;
                    this->enPanel = true;
                });
                nvgBeginPath(vg);
                nvgRoundedRect(vg, px + 0.5f, py + 0.5f, pw - 1.0f, oh - 1.0f, 12.0f);
                nvgFillColor(vg, marcada ? this->a(oqb::tarjetaElegida()) : fondo);
                nvgFill(vg);
                nvgStrokeColor(vg, marcada ? this->a(oqb::esmeralda()) : borde);
                nvgStrokeWidth(vg, marcada ? 2.0f : 1.0f);
                nvgStroke(vg);
                nvgBeginPath(vg);
                nvgCircle(vg, px + 24.0f, py + oh / 2, 8.0f);
                nvgStrokeColor(vg, marcada ? this->a(oqb::esmeralda()) : tenue);
                nvgStrokeWidth(vg, 2.0f);
                nvgStroke(vg);
                if (marcada) {
                    nvgBeginPath(vg);
                    nvgCircle(vg, px + 24.0f, py + oh / 2, 4.0f);
                    nvgFillColor(vg, this->a(oqb::esmeralda()));
                    nvgFill(vg);
                }
                // Lo que ya está en la consola lo dice a la derecha.
                float libre = pw - 44.0f - 14.0f;
                if (suya.estado >= 1) {
                    const std::string e = suya.estado == 2 ? "menus/apps/new_version"_i18n : "menus/apps/installed"_i18n;
                    nvgFontSize(vg, 13.0f);
                    nvgFillColor(vg, this->a(suya.estado == 2 ? oqb::doradoTexto() : oqb::verdeTexto()));
                    nvgTextAlign(vg, NVG_ALIGN_RIGHT | NVG_ALIGN_MIDDLE);
                    nvgBeginPath(vg);
                    nvgText(vg, px + pw - 14.0f, py + 19.0f, e.c_str(), nullptr);
                    libre -= nvgTextBounds(vg, 0, 0, e.c_str(), nullptr, nullptr) + 8.0f;
                }
                nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
                nvgFontSize(vg, 16.0f);
                nvgFillColor(vg, texto);
                nvgBeginPath(vg);
                nvgText(vg, px + 44.0f, py + 19.0f, cortar(vg, o.titulo, libre).c_str(), nullptr);
                nvgFontSize(vg, 13.0f);
                nvgFillColor(vg, tenue);
                nvgBeginPath(vg);
                nvgText(vg, px + 44.0f, py + 38.0f, cortar(vg, o.detalle, pw - 58.0f).c_str(), nullptr);
                py += oh + 7.0f;
            }
            nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_TOP);
        }
        else
            dato("menus/inicio/apps_tienes"_i18n, a.tengo, texto);
        if (p) {
            dato("menus/apps_pack/en_pack"_i18n, p->version, this->a(a.estado == 2 ? oqb::verdeTexto() : ctx->theme->textColor));
            dato("menus/apps_pack/descarga"_i18n, fmt::format("{:.1f} MB", p->bytes / 1e6), texto);
        }
        else if (a.estado == 2 && !fam)
            dato("menus/inicio/apps_nueva"_i18n, a.nueva, this->a(oqb::verdeTexto()));
        // Aviso: se activa al reiniciar (menú HOME) o reemplaza a otra instalada.
        if (!p) {
            if (a.url != this->avisoUrl || this->avisoGen != this->genInstalaciones) {
                this->avisoUrl = a.url;
                this->avisoGen = this->genInstalaciones;
                this->aviso.clear();
                const auto home = this->nxlinks.find("apps_menu_home");
                if (home != this->nxlinks.end() && home->is_array())
                    for (const auto& n : *home)
                        if (n.is_string() && n.get<std::string>() == a.nombre) this->aviso = "menus/apps/aviso_reinicio"_i18n;
                const auto choques = desinstalar::enConflicto(this->nxlinks, a.url);
                if (!choques.empty()) {
                    const std::string r = fmt::format("menus/apps/aviso_reemplaza"_i18n, choques.front().first);
                    this->aviso = this->aviso.empty() ? r : r + " " + this->aviso;
                }
            }
            if (!this->aviso.empty()) {
                py += 6.0f;
                nvgFontSize(vg, 15.0f);
                nvgTextLineHeight(vg, 1.3f);
                float caja[4];
                nvgTextBoxBounds(vg, px + 14.0f, py + 11.0f, pw - 28.0f, this->aviso.c_str(), nullptr, caja);
                // Con las formas de instalarla puede no caber sobre los botones: ya instalada, el aviso sobra.
                if (!fam || caja[3] + 17.0f <= topeBotones) {
                nvgBeginPath(vg);
                nvgRoundedRect(vg, px, py, pw, caja[3] - py + 11.0f, 12.0f);
                NVGcolor fa = oqb::esmeralda();
                fa.a = oqb::oscuro() ? 0.14f : 0.18f;
                nvgFillColor(vg, this->a(fa));
                nvgFill(vg);
                nvgFillColor(vg, texto);
                nvgBeginPath(vg);
                nvgTextBox(vg, px + 14.0f, py + 11.0f, pw - 28.0f, this->aviso.c_str(), nullptr);
                }
            }
        }

        /* Botones abajo, como el boceto: la acción principal ancha (A); debajo
           Acceso (Y) y Abrir (ZR) lado a lado; y al final Eliminar (−) con borde rojo. */
        const float bh = 46.0f, gap = 10.0f;
        float by = y + height - 24.0f - bh;
        // estilo: 0 principal, 1 con borde, 2 borde rojo
        auto boton = [&](float bx, float byy, float bw, const char* tecla, const std::string& t, int estilo, std::function<void()> tocar) {
            this->touchZone(bx, byy, bw, bh, tocar);
            const NVGcolor rojo = this->a(nvgRGB(214, 48, 49));
            nvgBeginPath(vg);
            nvgRoundedRect(vg, bx + 0.5f, byy + 0.5f, bw - 1.0f, bh - 1.0f, 12.0f);
            NVGcolor fg = texto;
            if (estilo == 0) {
                nvgFillColor(vg, this->a(oqb::esmeralda()));
                nvgFill(vg);
                fg = this->a(oqb::oscuro() ? oqb::sobreAcento() : nvgRGB(255, 255, 255));
            }
            else {
                nvgStrokeColor(vg, estilo == 2 ? rojo : borde);
                nvgStrokeWidth(vg, estilo == 2 ? 1.5f : 1.0f);
                nvgStroke(vg);
                if (estilo == 2) fg = rojo;
            }
            // El botón dibujado a la izquierda; el texto ya viene sin su glifo (textoAccion).
            const float cx = bx + 30.0f, cy = byy + bh / 2;
            nvgBeginPath(vg);
            nvgCircle(vg, cx, cy, 12.0f);
            nvgFillColor(vg, fg);
            nvgFill(vg);
            nvgFontSize(vg, 14.0f);
            nvgFillColor(vg, estilo == 0 ? this->a(oqb::esmeralda()) : this->a(ctx->theme->backgroundColorRGB));
            nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
            nvgBeginPath(vg);
            nvgText(vg, cx, cy + 1, tecla, nullptr);
            nvgFontSize(vg, 17.0f);
            nvgFillColor(vg, fg);
            nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
            nvgBeginPath(vg);
            nvgText(vg, bx + 52.0f, cy + 1, cortar(vg, t, bw - 62.0f).c_str(), nullptr);
        };
        // Tocar un botón de la ficha hace lo mismo que su tecla con el foco en la ficha.
        auto enFicha = [this, pulsar](int b) {
            return [this, pulsar, b] {
                this->enPanel = true;
                pulsar(b);
            };
        };
        if (eliminable) {
            boton(px, by, pw, "X", "menus/ports/eliminar"_i18n, 2, enFicha(GLFW_GAMEPAD_BUTTON_X));
            by -= bh + gap;
        }
        if (conAcceso) {
            boton(px, by, pw, "Y", "menus/ports/acceso_directo"_i18n, 1, enFicha(GLFW_GAMEPAD_BUTTON_Y));
            by -= bh + gap;
        }
        if (p) {
            const auto pend = this->packPendientes();
            if (!pend.empty()) {
                std::uint64_t total = 0;
                for (const auto& x : pend) total += x.bytes;
                boton(px, by, pw, "Y", fmt::format("menus/apps_pack/todas"_i18n, pend.size(), fmt::format("{:.0f} MB", std::max(1.0, total / 1e6))).substr(4), 1, enFicha(GLFW_GAMEPAD_BUTTON_Y));
                by -= bh + gap;
            }
        }
        // Bloqueada no hay nada que instalar: con borde, y al tocarlo dice por qué.
        boton(px, by, pw, "A", this->textoAccion(a), this->parada(a) ? 1 : 0, enFicha(GLFW_GAMEPAD_BUTTON_A));
        nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_TOP);
    }
}

bool AppsPage::onTouchDrag(float dx, float dy, bool fin)
{
    this->desliz.arrastrar(dy, fin);
    return true;
}
