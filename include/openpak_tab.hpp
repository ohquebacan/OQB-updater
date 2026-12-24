#pragma once

#include <borealis.hpp>
#include <chrono>
#include <json.hpp>
#include <memory>

#include "openpak_juegos.hpp"
#include "openpak_oqb.hpp"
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
    std::string ultimaVersion;  // la publicada de OQB Updater ("" sin conexión)
    // Lo que se consulta en segundo plano al mostrar la sección.
    std::unique_ptr<openpakJuegos::Consulta> consulta;
    std::chrono::steady_clock::time_point ultimaConsulta{};
    openpakJuegos::Resumen juegos;
    std::string servicio;
    int enLinea = -1;  // cuántos hay conectados a OpenPak, o -1
    int visitas = 0;  // openpakJuegos::visitas() cuando se armó el resumen
    std::string firmaTodo(const openpakOqb::Estado& e) const;
    void armar();

public:
    OpenPakTab(const nlohmann::ordered_json& nxlinks, const std::string& ultimaVersion);

    // Si ya se abrió alguna vez: hasta entonces el menú la marca con un punto.
    static bool seen();
    // OpenPak activado y con su Atmosphère en uso: el punto queda encendido.
    static bool working(const nlohmann::ordered_json& nxlinks);

    // Falta algo que hacer (reiniciar, reaplicar…): el menú la marca en dorado.
    static bool necesita();
    // Los de OpenPak: el verde agua de los títulos y el coral de lo que falta.
    static NVGcolor colorTitulos();
    static NVGcolor colorAviso();

    void willAppear(bool resetState = false) override;
    bool recargar() override;
    bool novedad() override { return this->consulta && this->consulta->listo; }
};
