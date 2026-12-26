#pragma once

#include <borealis.hpp>
#include <json.hpp>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "constants.hpp"

class ListDownloadTab : public brls::List
{
private:
    brls::ListItem* listItem;
    nlohmann::ordered_json nxlinks;
    std::string currentCheatsVer = "";
    std::string newCheatsVer = "";
    contentType type;
    // Clave del nx-links.json de la que sale la lista. Vacia = la del tipo.
    // Permite partir las apps en secciones sin tocar la logica de descarga ni
    // la de extraccion, que siguen tratandolo todo como contentType::apps.
    std::string jsonKey;
    // Texto por el que se filtra la lista. Vacio = la lista entera. Filtrar no
    // cambia nada de la descarga: el filtro solo decide que entradas se
    // construyen, asi que una entrada encontrada por el buscador se baja por el
    // mismo camino que la de la lista completa.
    std::string filter;
    bool soloNuevas = false;
    // Las filas de apps con su URL: al terminar una instalacion se vuelve a
    // marcar cada una ("Instalada" / "Version nueva") sin rearmar la lista.
    std::vector<std::pair<brls::ListItem*, std::string>> filasApps;
    int genInstalaciones = 0;
    void createList();
    void createList(contentType type);
    void createCheatSlipItem();
    void createGbatempItem();
    void createGfxItem();
    void setDescription();
    void setDescription(contentType type);
    void displayNotFound();
    // Las entradas que pasan el filtro, en el orden del json.
    std::vector<std::pair<std::string, std::string>> applyFilter(
        const std::vector<std::pair<std::string, std::string>>& links) const;
public:
    // Añade la pregunta del acceso directo, el worker que lo crea y la página
    // de resultado. nroPath puede llenarse recién durante los stages previos.
    // Estatica: la usa tambien instalarAppDelCatalogo (Bacán Shop, Nextendo).
    /// Crea el acceso directo de ese .nro (sin pantalla); devuelve el mensaje final.
    static std::string crearAcceso(const std::string& nro, bool silencioso = false);
    /* De esos .nro, a cuales crearles el acceso al terminar de instalar (7.4.0).
       Nuevo: a todos. Actualizacion: solo si se movio de carpeta; si el usuario
       borro el acceso no se le vuelve a poner. */
    static std::vector<std::string> accesosPorCrear(const std::vector<std::string>& nros, bool nuevo);
    static void addForwarderStages(brls::StagedAppletFrame* stagedFrame, std::shared_ptr<std::string> nroPath);
    /// Varios accesos (un port con multijugador y zombies): una sola pregunta para todos.
    static void addForwarderStages(brls::StagedAppletFrame* stagedFrame, const std::vector<std::string>& nros);

    /* Pide el texto y abre los resultados.
       La ofrece solo el menu de categorias de Apps, que es donde sirve: ahi se
       busca en todo el catalogo sin tener que acertar antes la categoria. Dentro
       de una categoria no aparece — son pocas entradas y se ven de un vistazo —
       ni en las demas listas.
       jsonKey vacia = todo el catalogo del tipo. */
    static void openSearch(contentType type, const nlohmann::ordered_json& nxlinks, const std::string& jsonKey = "");

    /* El icono de la app a la izquierda de su fila: el del catalogo (guardado en
       la SD), si no el del .nro instalado, y si no uno neutro, para que todas
       las filas queden alineadas. */
    static void ponerIcono(brls::ListItem* item, const nlohmann::ordered_json& nxlinks, const std::string& url);

    void draw(NVGcontext* vg, int x, int y, unsigned width, unsigned height, brls::Style* style, brls::FrameContext* ctx) override;

    // Cheat Slips: pide la cuenta la primera vez y abre la lista de juegos.
    static void abrirCheatSlips();

    // soloNuevas: solo las apps con version nueva (Apps > Con actualizacion).
    ListDownloadTab(const contentType type, const nlohmann::ordered_json& nxlinks = nlohmann::ordered_json::object(), const std::string& jsonKey = "", const std::string& filter = "", bool soloNuevas = false);
};