#pragma once

#include <json.hpp>
#include <string>

/* Revisar consola: compara lo que hay en la SD con el pack instalado y baja de
   nuevo solo lo que falte o haya quedado vacio. La lista de archivos se guarda
   al instalar el pack, asi que la revision se hace en la consola; internet hace
   falta para reponer, o la primera vez si el pack se instalo antes de esto. */
namespace revisarConsola {

    // Al terminar de instalar el pack, con el zip todavia en la SD.
    void guardarLista(const std::string& zipPath, const std::string& clave, const std::string& fecha);

    void abrir(const nlohmann::ordered_json& nxlinks);

}  // namespace revisarConsola
