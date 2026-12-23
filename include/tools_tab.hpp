#pragma once

#include <functional>
#include <json.hpp>
#include <string>
#include <vector>

#include "vista_oqb.hpp"

/* Herramientas: todo en una pantalla. Cuatro cajas con sus opciones y, abajo, lo
   que hace la elegida. */
class ToolsTab : public vista::Vista
{
public:
    // nxlinks: el catalogo, para revisar el pack instalado.
    ToolsTab(const std::string& tag, bool erista, const nlohmann::ordered_json& hideStatus, const nlohmann::ordered_json& nxlinks);

    void willAppear(bool resetState = false) override;

protected:
    void pintar(const vista::Pincel& p) override;

private:
    struct Opcion {
        std::string titulo, desc;
        std::function<void()> hacer;
        std::function<std::string()> valor;  // a la derecha
        std::function<bool()> encendida;     // si es un interruptor
    };
    struct Grupo {
        std::string titulo;
        std::vector<Opcion> opciones;
    };
    void abrir();
    bool lado(int dx);
    void subirBajar(int dy);

    std::vector<Grupo> grupos;
    int grupo = 0, opcion = 0;
    std::string descargados, memoria;  // se miden al mostrarse
};
