#pragma once

#include <cstdint>
#include <set>
#include <string>
#include <vector>

#include <json.hpp>

namespace deep_clean {
// Restos de otros packs: sincroniza /atmosphere (fuera de contents) y /config
// con lo que trae el zip y conoce el catálogo, quita de /switch los .nro/.ovl
// que no son del pack ni del catálogo y elimina las carpetas de otros CFW de
// la raíz. Espejo de la limpieza profunda de OQB Updater PC: mismas reglas y
// mismas protecciones (carpetas con datos propios, Bacán Shop, sphaira,
// preserve.txt). La limpieza de rutina (/SaltySD, /atmosphere/contents,
// /bootloader) corre antes, en utils::extractArchive.
void removeForeignPackLeftovers(const std::string& archivePath);

// Despues de extraer el pack: borra de /bootloader lo que el zip ya no trae
// (salvo las rutas de `conservar`). Va despues y no antes de extraer: si la
// extraccion se cortaba con bootloader/ ya vacio, hekate quedaba sin Nyx.
void sincronizarBootloader(const std::string& archivePath, const std::set<std::string>& conservar);

// Despues de extraer el pack: quita de bootloader/ini los .ini de otros packs
// en los que ninguna entrada puede arrancar (sus payload=/fss0= no existen).
void quitarInisHuerfanos();

// Escribe una linea en deep_clean.log (append), para seguir la instalacion
// paso a paso desde la SD.
void logPaso(const std::string& paso);

// Vacia el registro. Cada tarea de WorkerPage lo llama al empezar, asi la
// ventana de log nunca muestra restos de una tarea anterior distinta.
void truncarLog();

// Instalacion limpia (Herramientas): deja en la SD, en lo posible, solo lo que
// trae el pack. Primero se arma un plan sin borrar nada (para la vista previa) y
// solo despues de confirmar se ejecuta, anotando cada cosa en limpieza.log.
// Nunca entra al plan: /Nintendo, /emuMMC, /backup, /JKSV, los respaldos de
// Atmosphere, lo de preserve.txt, juegos sueltos (.nsp/.xci), las llaves (.keys)
// ni lo de Nextendo/Prelude.
namespace estricta {
    // PORTS: lo que el catalogo (o el registro de esta app) reconoce como port o
    // emulador, pese lo que pese, y cualquier carpeta de 256 MB o mas.
    // DESCONOCIDAS: apps y carpetas que nadie reconoce. Las dos se quedan por
    // omision: pueden tener partidas, que no se recuperan.
    enum Categoria { RESTOS = 0, APPS, MODS, TEMAS, RAIZ, PORTS, DESCONOCIDAS, N_CATEGORIAS };

    struct Elemento {
        std::string ruta;
        uint64_t bytes = 0;
        Categoria cat = RESTOS;
    };

    struct Plan {
        bool valido = false;
        std::vector<Elemento> elementos;
        uint64_t bytes[N_CATEGORIAS] = {};
        int cuenta[N_CATEGORIAS] = {};
        uint64_t usado = 0;  // ocupado en la SD al armar el plan
    };

    // conservar[cat]: true = esa categoria se queda. RESTOS siempre se borra.
    struct Opciones {
        bool conservar[N_CATEGORIAS] = {false, true, true, true, false, true, true};
    };

    // Lee el zip del pack y recorre la SD. No borra nada. `nxlinks` es el
    // catalogo: de ahi sale que es un port y que es una app.
    Plan armar(const std::string& zipPath, const nlohmann::ordered_json& nxlinks);

    // «Desde cero»: menos los PORTS y las DESCONOCIDAS, todo lo que no sea de la lista
    // de abajo va como RESTOS (se borra siempre). Se queda: /Nintendo, /emuMMC, /backup, /JKSV, las partidas de
    // Checkpoint, los respaldos de Atmósfera (PRODINFO), los juegos de Nexus en el USB
    // (usb_content, usb_badges), los mandos emparejados, juegos sueltos, las llaves,
    // Nextendo/Prelude, preserve.txt y esta app con sus ajustes (sin los registros
    // de Nexus y de ports, que dejan de ser ciertos). No borra nada.
    Plan armarDesdeCero(const std::string& zipPath, const nlohmann::ordered_json& nxlinks);

    uint64_t aBorrar(const Plan& plan, const Opciones& op);

    // Borra lo del plan que no se conserva. Devuelve cuantas cosas quito.
    int ejecutar(const Plan& plan, const Opciones& op);
}  // namespace estricta
}  // namespace deep_clean
