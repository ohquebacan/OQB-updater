#include "apps_page.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <functional>
#include <map>

#include "app_updates.hpp"
#include "desinstalar_app.hpp"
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
       versiones anteriores). "apps_recomendadas" arma el chip Recomendadas. */
    {
        const std::string loc = i18n::getCurrentLocale();
        const char* campo = loc.rfind("en", 0) == 0 ? "en" : loc.rfind("pt", 0) == 0 ? "pt" : "nombre";
        const auto cats = nxlinks.find("apps_categorias");
        if (cats != nxlinks.end() && cats->is_array() && !cats->empty()) {
            categoriaDe.clear();
            for (const auto& s : SECCIONES)
                if (std::string(s.clave) != "apps_ports") this->porSeccion.erase(s.clave);
            int k = 0;
            for (const auto& c : *cats) {
                if (!c.is_object() || !c.contains("apps") || !c["apps"].is_array()) continue;
                std::string nombre = c.value(campo, c.value("nombre", std::string()));
                if (nombre.empty()) continue;
                const std::string clave = "cat:" + std::to_string(k++);
                this->catCatalogo.push_back({nombre, clave});
                for (const auto& n : c["apps"]) {
                    if (!n.is_string()) continue;
                    this->porSeccion[clave].push_back(n.get<std::string>());
                    if (!categoriaDe.count(n.get<std::string>())) categoriaDe[n.get<std::string>()] = nombre;
                }
            }
        }
        const auto rec = nxlinks.find("apps_recomendadas");
        if (rec != nxlinks.end() && rec->is_array())
            for (const auto& n : *rec)
                if (n.is_string()) this->porSeccion["_recomendadas"].push_back(n.get<std::string>());
    }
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
            this->apps.push_back(a);
        }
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
        this->apps.push_back(a);
    }
    desinstalar::ponerManifiesto(this->manifiestoPack);
    this->releer(false);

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
        if (this->visibles().empty()) return true;
        if (!this->enPanel) {
            this->enPanel = true;
            return true;
        }
        const auto v = this->visibles();
        const App& a = this->apps[v[this->elegida]];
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
            if (clave == "_nuevas") this->actualizarTodas();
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
        this->elegida = std::max(0, this->elegida - 1);
        return true;
    }, true);
    this->registerAction("", brls::Key::DDOWN, [this] {
        if (this->enCats) {
            this->elegirCategoria(this->catSel + 1);
            return true;
        }
        this->elegida = std::min((int)this->visibles().size() - 1, this->elegida + 1);
        if (this->elegida < 0) this->elegida = 0;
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
        if (!this->enCats && !this->visibles().empty()) this->enPanel = true;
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
    int nuevas = 0;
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
        if (a.estado == 2) ++nuevas;
    }
    this->nuevasCatalogo = nuevas;
    int cuantasInstaladas = 0;
    for (const auto& a : this->apps)
        if (a.pack < 0 && a.soloEn.empty() && a.estado >= 1) ++cuantasInstaladas;
    const std::string antes = this->chips.empty() ? "" : this->chips[this->chip].clave;
    this->chips.clear();
    this->chips.push_back({"menus/inicio/apps_chip_todas"_i18n, ""});
    if (this->porSeccion.count("_recomendadas")) this->chips.push_back({"menus/inicio/apps_chip_recomendadas"_i18n, "_recomendadas"});
    (void)cuantasInstaladas;  // «Instaladas» ya no es filtro: en Todas van agrupadas (6.5.2)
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

void AppsPage::saltarGrupo(int dir)
{
    const auto v = this->visibles();
    if (v.empty()) return;
    int i = std::clamp(this->elegida, 0, (int)v.size() - 1);
    const int e = this->apps[v[i]].estado;
    if (dir > 0) {
        while (i < (int)v.size() && this->apps[v[i]].estado == e) ++i;
        if (i >= (int)v.size()) return;
    }
    else {
        // Al principio del grupo actual; si ya estaba ahi, al principio del anterior.
        while (i > 0 && this->apps[v[i - 1]].estado == e) --i;
        if (i == this->elegida && i > 0) {
            const int e2 = this->apps[v[i - 1]].estado;
            --i;
            while (i > 0 && this->apps[v[i - 1]].estado == e2) --i;
        }
    }
    this->elegida = i;
}

// Las pistas de abajo segun donde esta el foco (la lista o la ficha), como en Ports.
void AppsPage::ponerHints()
{
    const std::string clave = this->chips.empty() ? "" : this->chips[this->chip].clave;
    const auto v = this->visibles();
    const App* a = (this->elegida >= 0 && this->elegida < (int)v.size()) ? &this->apps[v[this->elegida]] : nullptr;
    std::string hA = "menus/ports/hint_ver"_i18n, hX = "menus/ports/hint_buscar"_i18n, hY, hM = "menus/ports/hint_categoria"_i18n;
    if (this->enCats) {
        hA = "menus/apps/cat_elegir"_i18n;
        hX.clear();
        hM.clear();
    }
    else if (!this->enPanel) {
        if (clave == "_nuevas") hY = "menus/inicio/apps_actualizar_todas"_i18n;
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
    std::string t = a.pack >= 0 && this->delPack[a.pack].estado == appsPack::Incompleta ? "menus/apps_pack/boton_completar"_i18n : a.estado == 2 ? "menus/inicio/apps_boton_actualizar"_i18n
                    : a.estado == 1 ? (a.pack < 0 && !this->rutaAcceso().empty() ? "menus/apps/boton_abrir"_i18n : "menus/inicio/apps_boton_reinstalar"_i18n)
                                    : "menus/inicio/apps_boton_instalar"_i18n;
    // Sin el glifo del botón al principio («\uE0E0 Instalar»): el texto va solo en la ficha.
    while (!t.empty() && ((unsigned char)t[0] == 0xEE || t[0] == ' ')) t.erase(0, (unsigned char)t[0] == 0xEE ? 3 : 1);
    return t;
}

void AppsPage::abrirElegida()
{
    const auto v = this->visibles();
    if (this->elegida < 0 || this->elegida >= (int)v.size() || this->rutaAcceso().empty()) return;
    util::abrirAppInstalada(this->rutaAcceso(), this->apps[v[this->elegida]].nombre, "");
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

std::vector<int> AppsPage::visibles() const
{
    std::vector<int> out;
    if (this->chips.empty()) return out;
    const std::string& clave = this->chips[this->chip].clave;
    for (int i = 0; i < (int)this->apps.size(); ++i)
        if (this->pasa(this->apps[i], clave, this->categoria)) out.push_back(i);
    // Primero lo que tiene version nueva, despues lo instalado (cada grupo con su titulo).
    std::stable_sort(out.begin(), out.end(), [this](int x, int y) { return this->apps[x].estado > this->apps[y].estado; });
    return out;
}

void AppsPage::instalar()
{
    const auto v = this->visibles();
    if (this->elegida < 0 || this->elegida >= (int)v.size()) return;
    if (this->apps[v[this->elegida]].pack >= 0) {
        this->instalarDelPack({this->delPack[this->apps[v[this->elegida]].pack]});
        return;
    }
    const std::string& nombre = this->apps[v[this->elegida]].nombre;
    const std::string& soloEn = this->apps[v[this->elegida]].soloEn;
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
    brls::StagedAppletFrame* frame = new brls::StagedAppletFrame();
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
    const auto v = this->visibles();
    if (this->elegida < 0 || this->elegida >= (int)v.size()) return nullptr;
    const App& a = this->apps[v[this->elegida]];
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
    const auto v = this->visibles();
    const int indice = (this->elegida >= 0 && this->elegida < (int)v.size()) ? v[this->elegida] : -1;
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
    const auto v = this->visibles();
    if (ruta.empty() || this->elegida < 0 || this->elegida >= (int)v.size()) return;
    brls::StagedAppletFrame* frame = new brls::StagedAppletFrame();
    frame->setTitle(this->apps[v[this->elegida]].nombre);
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

void AppsPage::draw(NVGcontext* vg, int x, int y, unsigned width, unsigned height, brls::Style* style, brls::FrameContext* ctx)
{
    if (appUpdates::generacionInstalaciones() != this->genInstalaciones) this->releer();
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
        nvgText(vg, bx + 16.0f, ly + 22.0f, cortar(vg, fmt::format("menus/inicio/apps_buscar_en"_i18n, this->apps.size() - this->delPack.size()), bw - 24.0f).c_str(), nullptr);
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
    const auto v = this->visibles();
    if (this->elegida >= (int)v.size()) this->elegida = std::max(0, (int)v.size() - 1);
    const float fila = 64.0f, cab = 36.0f;
    /* En «Todas» e «Instaladas», cada grupo con su título (6.5.2): con versión
       nueva, instaladas y sin instalar. `arriba[i]`: donde empieza la fila i. */
    const bool conGrupos = this->chips[this->chip].clave != "_pack";
    std::vector<float> arriba(v.size());
    std::vector<int> grupoEn(v.size(), -1);  // la fila i abre un grupo (su estado) o -1
    std::map<int, int> cuantos;
    for (int i : v) ++cuantos[this->apps[i].estado];
    {
        float yy = 0;
        int previo = -1;
        for (int idx = 0; idx < (int)v.size(); ++idx) {
            const int e = this->apps[v[idx]].estado;
            if (conGrupos && cuantos.size() > 1 && e != previo) {
                grupoEn[idx] = e;
                yy += cab;
            }
            previo = e;
            arriba[idx] = yy;
            yy += fila;
        }
        this->altoLista = yy;
    }
    // Desplazamiento suave: en pixeles, con inercia al soltar.
    const float alto = y + height - 10.0f - ly;
    if (!v.empty()) {
        const float sy = arriba[this->elegida] - (grupoEn[this->elegida] >= 0 ? cab : 0);
        this->desliz.paso(this->altoLista - alto, sy, arriba[this->elegida] + fila, alto);
    }
    if (!this->desliz.libre() && !v.empty()) {
        int pri = 0, ult = (int)v.size() - 1;
        while (pri < (int)v.size() - 1 && arriba[pri] < this->desliz.limitada() - 0.5f) ++pri;
        while (ult > pri && arriba[ult] + fila > this->desliz.limitada() + alto + 0.5f) --ult;
        this->elegida = std::clamp(this->elegida, pri, ult);
    }
    nvgSave(vg);
    nvgScissor(vg, x, ly, width - panel, y + height - ly);
    for (int idx = 0; idx < (int)v.size(); ++idx) {
        App& a = this->apps[v[idx]];
        const float fy = ly + arriba[idx] - this->desliz.pos;
        if (fy >= ly + alto + 10.0f) break;
        if (fy + fila < ly - cab) continue;
        // El titulo del grupo, encima de su primera fila.
        if (grupoEn[idx] >= 0) {
            const int e = grupoEn[idx];
            const std::string t = fmt::format(e == 2 ? "menus/inicio/apps_grupo_nuevas"_i18n : e == 1 ? "menus/inicio/apps_grupo_instaladas"_i18n : "menus/inicio/apps_grupo_resto"_i18n, cuantos[e]);
            nvgFontSize(vg, 13.0f);
            nvgTextLetterSpacing(vg, 1.0f);
            nvgFillColor(vg, this->a(e == 2 ? oqb::doradoTexto() : e == 1 ? oqb::verdeTexto() : oqb::grisTexto()));
            nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
            nvgBeginPath(vg);
            nvgText(vg, lx + 12.0f, fy - cab / 2 + 4.0f, t.c_str(), nullptr);
            nvgTextLetterSpacing(vg, 0.0f);
        }
        const bool sel = idx == this->elegida;
        // Tocar una app la elige; tocarla otra vez (o el botón de la ficha) la instala.
        Desliz::zona(this, lx, fy, lw, fila, ly, ly + alto + 10.0f, [this, idx, pulsar] {
            if (this->enCats) this->cerrarCategorias(true);
            if (this->elegida == idx) this->enPanel = true;
            else {
                this->elegida = idx;
                this->enPanel = false;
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
        const int img = this->icono(vg, a);
        nvgBeginPath(vg);
        nvgRoundedRect(vg, ix, iy, lado, lado, 10.0f);
        if (img > 0)
            nvgFillPaint(vg, nvgImagePattern(vg, ix, iy, lado, lado, 0, img, this->getAlpha()));
        else
            nvgFillColor(vg, this->a(oqb::velo(30)));
        nvgFill(vg);
        if (img <= 0) {
            nvgFontSize(vg, 14.0f);
            nvgFillColor(vg, texto);
            nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
            nvgBeginPath(vg);
            nvgText(vg, ix + lado / 2, iy + lado / 2, iniciales(a.nombre).c_str(), nullptr);
            nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
        }
        // Estado a la derecha.
        const bool incompleta = a.pack >= 0 && this->delPack[a.pack].estado == appsPack::Incompleta;
        const std::string est = incompleta ? "menus/apps_pack/incompleta"_i18n : a.estado == 2 ? "menus/apps/new_version"_i18n : (a.estado == 1 ? "menus/apps/installed"_i18n : "menus/inicio/apps_sin_instalar"_i18n);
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
        nvgFillColor(vg, this->a(a.estado == 2 ? nvgRGBA(230, 185, 92, oqb::oscuro() ? 46 : 70) : (a.estado == 1 ? nvgRGBA(52, 213, 131, 46) : oqb::velo(16))));
        nvgFill(vg);
        nvgFillColor(vg, this->a(a.estado == 2 ? oqb::doradoTexto() : (a.estado == 1 ? oqb::verdeTexto() : oqb::grisTexto())));
        nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
        nvgBeginPath(vg);
        nvgText(vg, ex + ew / 2, fy + fila / 2 + 1, est.c_str(), nullptr);
        }
        nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
        const float tx = ix + lado + 14.0f, tw = ex - 12.0f - tx;
        nvgFontSize(vg, 18.0f);
        nvgFillColor(vg, texto);
        nvgBeginPath(vg);
        nvgText(vg, tx, fy + 22.0f, cortar(vg, a.nombre, tw).c_str(), nullptr);
        nvgFontSize(vg, 13.0f);
        nvgFillColor(vg, tenue);
        nvgBeginPath(vg);
        nvgText(vg, tx, fy + 44.0f, cortar(vg, a.categoria, tw).c_str(), nullptr);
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
    if (v.empty()) this->enPanel = false;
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
            int n = 0;
            for (const auto& a : this->apps)
                if (this->pasa(a, clave, this->categorias[i].clave)) ++n;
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
    else if (this->elegida < (int)v.size()) {
        App& a = this->apps[v[this->elegida]];
        const float px = fx + 28.0f, pw = fw - 56.0f;
        float py = y + 30.0f;
        const int img = this->icono(vg, a);
        const float lado = 84.0f;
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
                for (char c : a.nombre + " ") {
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
            nvgTextBoxBounds(vg, tx, py + 8.0f, tw, a.nombre.c_str(), nullptr, caja);
            const float ny = caja[3] - caja[1] > 60.0f ? py : py + 8.0f;
            nvgBeginPath(vg);
            nvgTextBox(vg, tx, ny, tw, a.nombre.c_str(), nullptr);
            nvgTextBoxBounds(vg, tx, ny, tw, a.nombre.c_str(), nullptr, caja);
            nvgFontSize(vg, 15.0f);
            nvgFillColor(vg, tenue);
            nvgBeginPath(vg);
            nvgText(vg, tx, caja[3] + 4.0f, cortar(vg, a.categoria, tw).c_str(), nullptr);
        }
        py += lado + 18.0f;
        const appsPack::App* p = a.pack >= 0 ? &this->delPack[a.pack] : nullptr;
        const std::string desc = p ? "menus/apps_pack/desc"_i18n + (p->reinicio ? " " + "menus/apps_pack/desc_reinicio"_i18n : "") : a.desc;
        if (!desc.empty()) {
            nvgFontSize(vg, 16.0f);
            nvgTextLineHeight(vg, 1.35f);
            nvgFillColor(vg, this->a(ctx->theme->textColor));
            float caja[4];
            nvgTextBoxBounds(vg, px, py, pw, desc.c_str(), nullptr, caja);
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
        dato("menus/inicio/apps_tienes"_i18n, a.tengo, texto);
        if (p) {
            dato("menus/apps_pack/en_pack"_i18n, p->version, this->a(a.estado == 2 ? oqb::verdeTexto() : ctx->theme->textColor));
            dato("menus/apps_pack/descarga"_i18n, fmt::format("{:.1f} MB", p->bytes / 1e6), texto);
        }
        else if (a.estado == 2)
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
        const bool eliminable = !p && this->elegidaEliminable() != nullptr;
        const bool conAcceso = !p && !this->rutaAcceso().empty();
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
        boton(px, by, pw, "A", this->textoAccion(a), 0, enFicha(GLFW_GAMEPAD_BUTTON_A));
        nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_TOP);
    }
}

bool AppsPage::onTouchDrag(float dx, float dy, bool fin)
{
    this->desliz.arrastrar(dy, fin);
    return true;
}
