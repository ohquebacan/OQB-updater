#pragma once

#include <borealis.hpp>
#include <json.hpp>

#include "pagina_oqb.hpp"

/* Sección "OpenPak": reemplaza a la de Nextendo, que cerró. OpenPak es una red
   en línea alternativa (openpak.org). Tres pasos, en orden:
   1. El Atmosphère del pack con los parches de OpenPak (se descarga y se
      instala aquí, con respaldo del de antes).
   2. Activar OpenPak en la SD (solo emuMMC): hosts, certificados, parches y el
      actualizador de hosts. Desactivar lo quita todo.
   3. Lo que se hace a mano: cuenta en openpak.org y vincular el usuario.
   Más la fecha y hora, que antes estaban en Nextendo. */
class OpenPakTab : public brls::List, public Recargable
{
private:
    nlohmann::ordered_json nxlinks;
    std::string firma;
    void armar();

public:
    explicit OpenPakTab(const nlohmann::ordered_json& nxlinks);

    // Si ya se abrió alguna vez: hasta entonces el menú la marca con un punto.
    static bool seen();
    // OpenPak activado y con su Atmosphère en uso: el punto queda encendido.
    static bool working(const nlohmann::ordered_json& nxlinks);

    void willAppear(bool resetState = false) override;
    bool recargar() override;
};
