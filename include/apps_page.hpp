#pragma once

#include "desliz.hpp"
#include <borealis.hpp>
#include <switch.h>
#include <json.hpp>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "apps_pack.hpp"

class ListDownloadTab;

/* Rediseno de Apps: buscador arriba, categorias como chips (L/R), la lista de
   apps con su icono y estado, y a la derecha la ficha de la elegida. Instalar o
   actualizar (A) pasa por la entrada de siempre de ListDownloadTab, que se arma
   oculta la primera vez que hace falta: la descarga, el acceso directo y todo
   lo demas siguen siendo los mismos. */
class AppsPage : public brls::View
{
public:
    explicit AppsPage(const nlohmann::ordered_json& nxlinks, const nlohmann::ordered_json& manifiesto = nlohmann::ordered_json::object());
    ~AppsPage() override;

    void draw(NVGcontext* vg, int x, int y, unsigned width, unsigned height, brls::Style* style, brls::FrameContext* ctx) override;
    void layout(NVGcontext* vg, brls::Style* style, brls::FontStash* stash) override {}
    brls::View* getDefaultFocus() override { return this; }
    void onFocusGained() override { this->focused = true; }
    void onFocusLost() override { this->focused = false; }
    bool onTouchDrag(float dx, float dy, bool fin) override;
    // Sin el destello de borealis al apretar A: la pantalla entera se ponía del color del tema.
    void playClickAnimation() override {}

private:
    struct App {
        std::string nombre, url, categoria, desc, tengo, nueva;
        std::string soloEn;  // sección propia fuera de «Todas» (los ports): "" si está en todas
        int estado = 0;  // 0 sin instalar, 1 instalada, 2 version nueva
        int imagen = -1;  // textura del icono (-1 sin pedir, 0 sin icono)
        int pack = -1;    // apps del pack: su lugar en `delPack` (solo en el chip «Del pack»)
    };
    struct Chip {
        std::string texto;
        std::string clave;  // "" todas, "_nuevas" con actualizacion, o la seccion
    };
    nlohmann::ordered_json nxlinks;
    nlohmann::ordered_json manifiestoPack;
    std::vector<appsPack::App> delPack;
    std::vector<App> apps;
    std::vector<Chip> chips;
    std::map<std::string, std::vector<std::string>> porSeccion;  // seccion -> nombres
    int chip = 0, elegida = 0;
    Desliz desliz;
    int genInstalaciones = 0;
    int fuente = -1;
    bool fuenteIntentada = false;
    // El .nro de la app elegida, si ya está en la SD (para el acceso directo con Y).
    int accesoDe = -2, accesoGen = -1;
    std::string accesoRuta;
    ListDownloadTab* oculto = nullptr;  // las entradas de siempre, para instalar
    std::map<std::string, ListDownloadTab*> ocultosSeccion;  // lo mismo para las secciones que no están en «Todas»

    std::vector<int> visibles() const;
    void releer(bool conPack = true);
    void instalar();
    const std::string& rutaAcceso();
    const App* elegidaEliminable();
    // 6.5.2: filtros + categoría (R), grupos por estado, ZL actualizar todas, ZR abrir.
    std::vector<Chip> categorias;
    std::vector<Chip> catCatalogo;  // las de "apps_categorias" del catálogo
    std::string categoria;  // "" todas
    int nuevasCatalogo = 0;
    float altoLista = 0;
    PadState pad;
    void abrirCategorias();
    void actualizarTodas();
    void abrirElegida();
    void saltarGrupo(int dir);
    void ponerHints();
    std::string textoAccion(const App& a);
    bool enPanel = false;
    bool enCats = false;  // el panel derecho muestra el selector de categorías
    int catSel = 0;
    std::string catAntes;
    void elegirCategoria(int i);
    void cerrarCategorias(bool quedarse);
    bool pasa(const App& a, const std::string& clave, const std::string& cat) const;  // el foco en la ficha de la derecha (como la ficha de Ports)
    std::string firmaHints;
    std::map<brls::Key, brls::ActionListener> oyentes;
    // Aviso de la ficha (se activa al reiniciar, reemplaza a otra): se arma al cambiar la elegida.
    std::string avisoUrl, aviso;
    int avisoGen = -1;
    std::string eliminableUrl;
    int eliminableGen = -1;
    bool eliminableSi = false;
    void crearAcceso();
    void instalarDelPack(const std::vector<appsPack::App>& lista);
    std::vector<appsPack::App> packPendientes() const;
    int icono(NVGcontext* vg, App& app);
};
