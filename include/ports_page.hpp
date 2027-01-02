#pragma once

#include "desliz.hpp"
#include <switch.h>

#include <borealis.hpp>
#include <json.hpp>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "bloqueo.hpp"
#include "paginas_comunes.hpp"

/* Pestana Ports (4.6.0): los ports del catalogo como grilla
   de portadas, con chips (L/R) y buscador (X). Los que vienen en varias partes
   («X (PARTE 1)», «X (PARTE 2)») son un solo juego: el catalogo los agrupa en
   "ports" y aca se instalan todas sus partes juntas, una detras de otra
   (bajar, descomprimir y borrar el zip), siguiendo desde la que falte. */
namespace ports {

    struct Parte {
        std::string url;
        long long bytes = 0;  // 0 si el catalogo todavia no lo midio
        long long descomprimido = 0;  // lo que ocupa en la SD (0 si no se sabe)
        bool instalada = false;
        int seccion = 0;  // indice en Port::secciones (0 si el port no tiene secciones)
        bool nueva = false;  // instalada, pero el catalogo tiene otra subida (5.3.0): cuenta como que falta
        /* Actualizacion por partes (5.4.0): el catalogo dice de que subida viene
           ("de") y que archivos cambiaron ("archivos"). Si esta app instalo una
           de las de antes, se bajan solo esos archivos del zip nuevo. */
        std::vector<std::string> parcheDe, parcheArchivos;
        bool soloParche = false;
        long long parcheBytes = 0;  // lo que pesan los archivos que cambiaron (0 si no se sabe)
        // Se corto a la mitad y sigue desde ahi (7.4.0): lo que bajo del zip, el zip entero y lo que ya ocupa.
        long long bajado = 0, deZip = 0, enSd = 0;
    };

    /* Una seccion de un port (4.8.0): el juego base, un DLC, una actualizacion,
       un pack de idioma o versiones que se excluyen (mismo grupo: Espanol /
       Ingles). Obligatoria si no es opcional ni de un grupo. */
    struct Seccion {
        std::string nombre;
        std::string grupo;     // de este grupo se elige una sola
        bool opcional = false;  // se marca o no
        bool marcada = true;    // si es opcional: como viene marcada
    };

    struct Port {
        std::string nombre;
        std::vector<Parte> partes;
        bool actualizacion = false;  // solo una actualizacion de otro port
        std::string nro;             // el .nro en la SD, si esta instalado (para el acceso directo)
        int imagen = -1;             // textura de la portada (-1 sin pedir, 0 sin icono)
        std::string fecha;           // la subida mas nueva de sus partes (ISO 8601), para «Recientes»
        int fijo = 0;                // > 0: arriba en «Recientes», 1 primero (5.2.0)
        bool destacado = false;      // en el filtro «Destacados» (5.2.0)
        std::string creditos;        // quien hizo el port (5.2.2), debajo de la portada
        std::string version;         // su version (5.3.0), en la ficha
        bloqueo::Bloqueo bloqueo;    // el catalogo lo bloquea: se ve, pero no se instala ni se actualiza
        std::string nota;            // como abrirlo bien (5.9.1), debajo de la explicacion
        std::string actualizado;     // AAAA-MM-DD en que se actualizo en el catalogo (5.3.0)
        std::string genero, saga;    // "ports_etiquetas" del catalogo (5.10.0); vacios si no lo trae
        bool versionNueva() const;   // instalado y con alguna parte subida de nuevo
        std::vector<int> partesActualizacion() const;  // las partes con version nueva
        long long bytesActualizacion() const;           // lo que baja la actualizacion (0 si no se sabe)
        std::string reqFirmware;     // "requisitos" (6.1.0): firmware minimo, "23.5.0"; vacio si no pide
        bool reqOverclock = false;   // necesita overclock para correr bien
        bool recienActualizado() const;  // actualizado hace 15 dias o menos

        long long total() const;
        // Del juego base (sin DLC ni actualizacion).
        int instaladas() const;
        // 0 sin instalar, 1 completo, 2 a medias (del juego base).
        int estado() const;
        // Cuanto lleva, de 0 a 99, si una parte se corto a la mitad (7.4.0). -1 si no.
        int porcentaje() const;
        std::string dondeQuedo() const;   // «Parte 1 de 4 · 84 %», o «84 %» si es una sola; vacio si nada quedo a la mitad
        std::string cuantoLleva() const;  // «Llevas 0.9 GB de 5.6 GB»; vacio si no se sabe
        std::vector<Seccion> secciones;  // vacio: un port de siempre (todas las partes juntas)
        std::vector<std::string> accesos;  // las apps con su propio acceso directo (4.8.1); vacio: una sola
        int partesDe(int seccion) const;
        int instaladasDe(int seccion) const;
        long long totalDe(int seccion) const;  // 0 si alguna parte no esta medida
        bool conSecciones() const { return !this->secciones.empty(); }
    };

    bool disponible(const nlohmann::ordered_json& nxlinks);

    // Abre la ficha del port; con A instala lo que falte (o todo de nuevo). Con
    // secciones, se marca en la ficha que instalar.
    void abrir(const nlohmann::ordered_json& nxlinks, const Port& port);

    // Instala esas partes del port, en orden.
    void instalar(const nlohmann::ordered_json& nxlinks, const Port& port, const std::vector<int>& aInstalar);

    /* Al abrir la app: si un port quedo a la mitad (se apago la consola, se cerro
       la app), pregunta si seguir desde ahi, dejarlo para despues o descartarlo.
       Una vez por corte; despues queda en su ficha. False si no hay nada. */
    bool ofrecerContinuar(const nlohmann::ordered_json& nxlinks);

    /* Lo mismo sin pantalla (6.1.0): solo a la cola. Para «Actualizar todos».
       Devuelve el id del trabajo (el que ya estaba, si se llama igual). */
    int encolar(const nlohmann::ordered_json& nxlinks, const Port& port, const std::vector<int>& aInstalar);

    /* Revisa los archivos que trajeron sus zips (6.1.0): los que faltan o no
       pesan lo que dice el zip se bajan otra vez, uno por uno. Lo que el
       juego o el usuario cambian (ajustes, partidas) no se toca. */
    void revisar(const nlohmann::ordered_json& nxlinks, const Port& port);

    /* Manda a soporte (OQB Reportes) un reporte del port: versiones, sus
       archivos contra la lista guardada, los ultimos cierres y sus registros.
       Pasa por la pantalla de siempre: el usuario escribe que le pasa y envia. */
    void reportar(const nlohmann::ordered_json& nxlinks, const Port& port);

    // El firmware de la consola no llega al que pide el port.
    bool firmwareCorto(const Port& port);

    /* Borra el port: solo los archivos que trajeron sus zips (se leen sus
       indices), menos los que tambien traen otros ports instalados. Las
       partidas y lo que el juego creo despues se quedan. Quita sus accesos
       directos y lo olvida en el registro. */
    void eliminar(const nlohmann::ordered_json& nxlinks, const Port& port);

    /* Para eliminar apps (6.5.1): los archivos de un zip del catalogo (lista
       guardada en la SD o su indice por internet; ok=false si no se pudo), lo
       que nunca se borra y las carpetas que se dejan aunque queden vacias. */
    std::vector<std::string> archivosDeZip(const nlohmann::ordered_json& nxlinks, const std::string& url, bool& ok);
    bool rutaIntocable(const std::string& rel);
    bool carpetaQueSeQueda(const std::string& rel);

}  // namespace ports

class CargaPorts;

class PortsPage : public brls::View
{
public:
    PortsPage(const nlohmann::ordered_json& nxlinks, const std::string& donacion);
    ~PortsPage() override;

    void draw(NVGcontext* vg, int x, int y, unsigned width, unsigned height, brls::Style* style, brls::FrameContext* ctx) override;
    void layout(NVGcontext* vg, brls::Style* style, brls::FontStash* stash) override {}
    void willAppear(bool resetState = false) override;
    brls::View* getDefaultFocus() override { return this; }
    bool onTouchDrag(float dx, float dy, bool fin) override;

private:
    nlohmann::ordered_json nxlinks;
    std::vector<ports::Port> todos;
    Desliz desliz;  // grilla (y el carrusel encima) en pixeles, con inercia
    int chip = 0, elegido = 0, columnas = 6;
    void hintVerTodo();  // "B Ver todo" en la barra solo con una busqueda puesta
    std::vector<int> chipsVisibles() const;  // 0 todos, 1 instalados, 2 a medias, 3 en partes, 4 por actualizar
    int porActualizar() const;              // instalados con una version nueva, en la categoria
    void actualizarTodos();                 // Y en «Por actualizar»: todas a la cola
    bool chipHint = false;                  // la barra dice «Actualizar todos» en vez de «Orden»
    int orden = 0;  // 0 recientes, 1 mas pesados, 2 mas livianos, 3 A-Z (Y lo cambia)
    int genInstalaciones = -1;
    int fuente = -1;
    bool fuenteIntentada = false;
    std::string filtro;

    /* Carrusel de destacados (5.2.0): arriba de todo en «Todos» sin buscar;
       se entra con arriba desde la primera fila y pasa solo cada 6 s. */
    bool enCarrusel = false;
    int carr = 0;
    double carrCambio = 0;
    std::vector<int> destacados() const;
    /* Lo que pasa por el carrusel: los destacados y, entre ellos, la tarjeta para
       apoyar el proyecto (DONAR), con su QR. Cada vez que se entra cambia de lugar
       (casi siempre entre las tres primeras) y de frase. */
    static constexpr int DONAR = -1;
    std::vector<int> tarjetas() const;
    void sortearDonar();
    void dibujarDonar(NVGcontext* vg, brls::FrameContext* ctx, float x, float y, float w, float h, bool grande);
    const std::string donacion;
    const vista::Qr qrDonar;
    unsigned lugarDonar = 0, fraseDonar = 0;
    bool hayCarrusel() const;
    /* Stick derecho: recorre la lista rapido, con una barra al costado.
       ZL/ZR: saltan de grupo en grupo segun el orden (letra, mes, tamano). */
    PadState pad;
    float stickX = 0, stickY = 0;
    double stickAcum = 0, ultimoFrame = 0, barraHasta = 0;
    std::string grupoDe(const ports::Port& p) const;
    void saltarGrupo(int dir);
    bool stickActivo() const { return stickX * stickX + stickY * stickY > 0.09f; }

    /* Categorias (5.10.0): un genero, elegido con − en un panel aparte. Se
       combina con los chips, el orden y la busqueda; el carrusel muestra los
       destacados de la categoria (o sus 3 mas recientes). Las sagas no van en
       el panel (lo alargaban demasiado): sirven para buscar («gta»). */
    struct Categoria {
        int tipo = 0;  // 0 todas, 1 genero
        std::string nombre;
        int juegos = 0;
    };
    Categoria cat;
    std::vector<Categoria> categorias;  // la lista del panel, armada al abrirlo
    std::map<std::string, std::vector<std::string>> apodos;  // de cada saga, para buscar
    bool panelCat = false;
    int panelSel = 0;
    float panelDesp = 0, panelDespIni = 0;
    bool panelSeguir = false;  // la cruceta movio la eleccion: el panel la sigue
    bool panelArrastre = false;
    bool enCategoria(const ports::Port& p) const;
    void abrirPanel();
    void elegirCategoria(int i);

    void releer();  // ahora mismo; al dibujar se pide a CargaPorts
    void ponerLista(std::vector<ports::Port> nuevos);
    std::string nombreElegido() const;
    std::vector<int> visibles() const;
    CargaPorts& cargador();
    void recibir(NVGcontext* vg);
    bool releyendo = false;  // se pidio la lista nueva y todavia no llega
    std::unique_ptr<CargaPorts> carga;
    int portada(NVGcontext* vg, ports::Port& p);
    std::map<std::string, int> fondos;  // la portada difuminada de los destacados, por nombre
    int fondoDe(NVGcontext* vg, const ports::Port& p);
    void mover(int delta);
};
