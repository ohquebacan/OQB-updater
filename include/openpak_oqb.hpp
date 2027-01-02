#pragma once

#include <json.hpp>
#include <string>
#include <vector>

extern "C" {
#include "diagnostics.h"
}

/* OpenPak (openpak.org, AGPL-3.0): red en línea alternativa. Su código va en
   source/openpak, sin cambios salvo lo marcado con OQB_UPDATER. Aquí se usa
   sin lo que su app hace en el arranque (package3-openpak, hekate_ipl.ini,
   loader, Álbum): el package3 con sus parches viene en un Atmosphère del pack.

   El catálogo (clave "openpak" de nx-links.json) puede traer:
     "atmosphere": {"normal": url, "oc": url, "nexus": url, "nexus-oc": url}
     "revisiones": ["d1f69a31", ...]   revisiones de package3 con OpenPak
   Si no las trae, se usan las de esta versión de la app. */
namespace openpakOqb {

    // La versión de OpenPak que trae esta app, como la de su proyecto («0.6.2»).
    std::string version();

    struct Estado
    {
        std::string variante;      // normal, oc, nexus o nexus-oc
        bool atmosphereSd = false;  // el package3 de la SD trae los parches
        bool atmosphereEnUso = false;  // y es el que está corriendo
        bool respaldo = false;      // hay respaldo del Atmosphère de antes
        bool activo = false;        // OpenPak activado en la SD (hosts)
        int emummc = -1;            // 1 emuMMC, 0 sysMMC, -1 no se sabe
        std::string firmware;
        bool firmwareOk = false;
        /* El Atmosphère que corre es anterior al de los zips de OpenPak (1.12.3):
           el pack es viejo y cambiar solo package3 y kips no basta. */
        bool packViejo = false;
        std::string amsEnUso;       // versión del Atmosphère que corre, "" si no se sabe
        bool aioPendiente = false;   // package3.aio esperando el reinicio
        bool reiniciarRed = false;   // se activó o desactivó en esta sesión
        bool porLado = false;        // nuestro Atmosphère usa sus piezas por NAND
        int nivelLado = 0;           // 0 sin soporte, 1 solo emuMMC, 2 por NAND, 3 además OpenPak 0.6.2, 4 la 0.8.2
        std::string version;         // la de OpenPak que corre, o "" si no hay
        bool porActualizar = false;  // corre una anterior a la de esta app
        bool sysmmcEnLinea = false;  // sysMMC en línea oficial (hekate): ahí no se activa OpenPak
        bool activoOtra = false;     // activo en la otra NAND (su marca está en la SD)
        bool porMover = false;       // activo, pero sus piezas siguen donde sirven a las dos NAND
    };

    Estado leer(const nlohmann::ordered_json& nxlinks);

    /* Avisos al abrir la sección, como los de su app. Cada uno es la clave
       de su texto en menus/openpak/aviso_*; `kip` lleva el nombre del kip que
       reemplaza a su Loader. */
    struct Aviso
    {
        std::string clave;
        std::string dato;
    };
    std::vector<Aviso> avisos(const Estado& e);

    /* El primer usuario con una cuenta en línea que responde (la de OpenPak al
       vincularlo con la red activa). Las vinculaciones falsas de «cuentas sin
       conexión» no pasan la comprobación. "" si no hay ninguno. */
    std::string usuarioVinculado();

    /* Su diagnóstico de red (certificado, DNS, perfil, inicio de sesión, UDP
       y mapeo). Hace pedidos a la red: correrlo fuera del hilo de la interfaz. */
    diagnostics diagnosticar(const Estado& e);

    /* Firmware fuera de lo que soporta OpenPak: -1 más viejo (hay que actualizar
       el sistema), 1 más nuevo (hay que esperar a OpenPak), 0 soportado o desconocido. */
    int firmwareFuera(const Estado& e);

    /* Las carpetas de parches de esta versión que en la SD faltan o son otras:
       hay que Reaplicar. Vacío con OpenPak apagado. */
    std::vector<std::string> parchesPendientes(const Estado& e);
    struct JuegoConParche { std::string nombre; std::vector<unsigned long long> ids; };
    std::vector<JuegoConParche> juegosConParche(const std::vector<std::string>& parches);

    /* Un pack o Nexus pisan el Atmosphère con OpenPak: si estaba, se puede volver a
       poner en la misma instalación. Solo si el firmware sirve y lo nuevo trae la
       misma versión de Atmosphère que los zips de OpenPak. */
    struct Reponer
    {
        bool tenia = false;   // había OpenPak
        bool red = false;     // y estaba activado en esta NAND
        bool redOtra = false; // o en la otra
        bool puede = false;
        std::string motivo;   // por qué no
        std::vector<std::pair<std::string, std::string>> urls;  // variante -> enlace
    };
    Reponer planReponer(const nlohmann::ordered_json& nxlinks, const std::string& atmosphereNuevo);
    // En un trabajo, con lo nuevo ya extraído. Devuelve el error; con uno, queda lo nuevo sin OpenPak.
    std::string reponer(const Reponer& plan);
    /* Instalar un pack borra de la SD lo que el pack no trae, y ahí van los
       certificados, los parches y las reglas de OpenPak: sin esto quedaba puesto
       pero apagado. Lo activa otra vez en esta NAND, si lo estaba. Devuelve el error. */
    std::string reponerRed(const Reponer& plan);
    // Estaba activado en la otra NAND y ya no: solo se puede activar arrancando en ella.
    bool apagadoEnLaOtra(const Reponer& plan);

    /* El respaldo es de lo que había debajo de OpenPak. Al cambiar eso deja de servir:
       con un pack se olvida; con Nexus se guarda junto al suyo y vuelve con él. */
    void olvidarRespaldo();
    void apartarRespaldo(const std::string& carpeta);
    void recuperarRespaldo(const std::string& carpeta);

    // Enlace del Atmosphère con OpenPak para la variante, o "" si no hay.
    std::string urlAtmosphere(const nlohmann::ordered_json& nxlinks, const std::string& variante);

    /* Pasos que corren en un WorkerPage (fuera del hilo de la interfaz).
       Dejan el resultado en ultimoError(): vacío si salió bien. */
    void instalarAtmosphere(const std::string& url);  // respalda, descarga y extrae
    /* Pasa a la versión de OpenPak de esta app: su Atmosphère y, si estaba
       activado en esta NAND, su red. Un solo reinicio para las dos cosas. */
    void actualizar(const std::string& url);
    /* Por dónde va instalarAtmosphere: 0 respaldo, 1 descarga, 2 comprobación del
       zip y 3 copia a la SD (4: la red, al actualizar). La barra vuelve a cero en cada una. */
    int faseAtmosphere();
    void empezarAtmosphere();  // antes de mostrar el avance: vuelve la fase a 0
    void quitarAtmosphere();                          // vuelve al respaldo
    void activar();  // también reaplica o repara si ya estaba activo
    void desactivar();
    const std::string& ultimoError();
    const std::vector<std::string>& ultimasNotas();
}
