#pragma once

#include <json.hpp>
#include <string>
#include <vector>

/* Eliminar una app del catalogo (6.5.1), como en Ports: se borran los archivos
   que trajo su zip (o su .nro) y sus accesos directos. Lo que traen las demas
   apps instaladas y el pack se queda, igual que configuraciones y partidas. */
namespace desinstalar {
    // Instalada y que se puede quitar (no OQB Updater, no un NSP suelto).
    bool sePuede(const nlohmann::ordered_json& nxlinks, const std::string& url);

    // El manifiesto del pack (Apps lo baja): sus archivos de otras apps se quedan.
    void ponerManifiesto(const nlohmann::ordered_json& manifiesto);

    // Borra; corre en un hilo de trabajo. Devuelve el texto para el usuario.
    std::string borrar(const nlohmann::ordered_json& nxlinks, const std::string& nombre, const std::string& url);

    // Pregunta y elimina, con su pantalla de progreso.
    void eliminar(const nlohmann::ordered_json& nxlinks, const std::string& nombre, const std::string& url);

    /* Las apps instaladas que no pueden estar junto a esta (catalogo:
       "apps_conflictos", grupos de nombres), y que se pueden quitar. */
    std::vector<std::pair<std::string, std::string>> enConflicto(const nlohmann::ordered_json& nxlinks, const std::string& url);
}  // namespace desinstalar
