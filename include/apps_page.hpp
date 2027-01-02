#pragma once

#include "bloqueo.hpp"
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
        int familia = -1;      // las que son la misma app con varias formas de instalarla: una sola fila
        int orden = 1 << 20;   // su lugar dentro del tema
        std::string agregada;  // cuándo entró al catálogo («2026-12-26T04:37Z»), si se sabe
        bloqueo::Bloqueo bloqueo;  // el catálogo la bloquea: se ve, pero no se instala ni se actualiza
        std::string autor;     // quién la hizo, ya en el idioma: «ElectroTamp,\nbase: Marc Robledo»
    };
    struct Opcion {
        int app;
        std::string titulo, detalle;
    };
    struct Familia {
        std::string nombre, desc;
        std::vector<Opcion> opciones;
        int elegida = 0;
    };
    /* La lista por temas (7.5): lo que tiene versión nueva, lo recién agregado,
       cada tema, y al final lo instalado, plegado en una sola fila. */
    enum class Tipo { Nuevas, Recientes, Tema, Instaladas };
    struct Grupo {
        std::string titulo;
        Tipo tipo;
        int cuantos = 0;
        float y = 0;  // donde va su título
    };
    struct Fila {
        int app = -1;      // -1: la fila «Ya instaladas», que muestra u oculta las suyas
        int familia = -1;
        int grupo = -1;
        float y = 0, alto = 0;
    };
    struct TemaRecomendado {
        std::string nombre;
        std::vector<std::string> apps;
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

    std::vector<Familia> familias;
    std::vector<TemaRecomendado> temasRecomendados;
    std::vector<Grupo> grupos;
    std::vector<Fila> lista;
    std::string firmaLista;  // con qué se armó `lista`: se rehace solo si algo de eso cambia
    int genLista = 0;
    bool verInstaladas = false;
    bool alInicio = false;  // tras ZL/ZR: el tema elegido queda arriba de la lista
    const std::vector<Fila>& filas();
    int indiceDe(const Fila& f) const { return f.familia >= 0 ? this->familias[f.familia].opciones[this->familias[f.familia].elegida].app : f.app; }
    int estadoDe(const Fila& f) const;
    bool pasaFila(const Fila& f, const std::string& clave, const std::string& cat) const;
    int contar(const std::string& clave, const std::string& cat) const;
    std::vector<Fila> todasLasFilas() const;
    void elegirOpciones(int dejar);
    void seguir(int app);
    App* appElegida();
    void mover(int dir);
    bool enPlegable();
    bool puedeActualizarTodas() const;
    void alternarInstaladas();
    void releer(bool conPack = true);
    void instalar();
    const std::string& rutaAcceso();
    const App* elegidaEliminable();
    // 6.5.2: filtros + categoría (R), grupos por estado, ZL actualizar todas, ZR abrir.
    std::vector<Chip> categorias;
    std::vector<Chip> catCatalogo;  // las de "apps_categorias" del catálogo
    std::string categoria;  // "" todas
    float altoLista = 0;
    PadState pad;
    void abrirCategorias();
    void actualizarTodas();
    void abrirElegida();
    void saltarGrupo(int dir);
    void ponerHints();
    std::string textoAccion(const App& a);
    bool parada(const App& a);  // bloqueada y sin nada que abrir: el botón solo dice por qué
    const bloqueo::Bloqueo* paradaFila(const Fila& f) const;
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
    void cuadroIcono(NVGcontext* vg, App& app, const std::string& nombre, float x, float y, float lado, float radio);
    void filaPlegable(NVGcontext* vg, const Fila& f, float lx, float fy, float lw, float top, float bot, bool sel, bool conFoco, brls::FrameContext* ctx);
    void fichaInstaladas(NVGcontext* vg, float fx, float y, float fw, float height, brls::FrameContext* ctx);
    std::vector<Fila> instaladasDeLaLista() const;
};
