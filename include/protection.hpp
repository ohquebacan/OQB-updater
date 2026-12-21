#pragma once

#include <cstdint>
#include <string>
#include <vector>

// Comprobacion de que las protecciones del pack siguen puestas.
//
// Rotar el package3 (o que una app de terceros toque system_settings.ini)
// puede dejar la consola sin bloqueo DNS sin avisar de nada. Esto lo verifica
// en la propia consola, que es donde importa.
namespace protection {

    enum class Status
    {
        Ok,       // como debe estar
        Warning,  // no es un fallo, pero conviene mirarlo
        Fail,     // la proteccion NO esta activa
    };

    struct Check
    {
        std::string name;  // que se comprobo
        Status status;
        std::string detail;  // por que salio asi
        /* Si esta comprobacion es parte del bloqueo DNS, que es lo que impide
           que la consola hable con Nintendo. Se marca para poder preguntar por
           ese bloqueo concreto sin tener que reconocer comprobaciones por su
           nombre, que es texto y cambia. */
        bool dnsRelated = false;
        /* Fallo porque se esta usando Nextendo, que apaga el bloqueo a
           proposito. Sigue siendo una falla; solo cambia como se explica. */
        bool byNextendo = false;
        /* Esa falla es de la OTRA NAND, no de la que se arranco: p. ej. en
           sysNAND, el emummc.txt y el PRODINFO de emuNAND que dejo Prelude.
           La NAND actual sigue protegida. */
        bool otherNand = false;
        /* La sysNAND puesta en linea a proposito desde el Inicio OQB de hekate
           (sysmmc.txt con la marca de OQB y PRODINFO real), y se arranco en
           ella: no bloquea porque se eligio asi. Es aviso, no falla, pero el
           bloqueo DNS sigue sin estar puesto (dnsBlockingOk lo sabe). */
        bool sysnandOnline = false;
        /* Bien porque OpenPak manda lo de Nintendo a sus servidores: la consola
           no llega a Nintendo. Se marca para explicarlo como OpenPak. */
        bool byOpenPak = false;
    };

    /* Lo que solo se sabe con la consola encendida: como resuelve el DNS de
       verdad y que versiones estan corriendo. Va aparte de los ficheros para
       que las pruebas puedan fingirlo igual que fingen la SD. */
    struct Runtime
    {
        enum class Dns
        {
            NotTested,   // no se probo (las pruebas, o fuera de la consola)
            Blocked,     // un host de Nintendo resolvio a 127.x o 0.0.0.0
            Redirected,  // resolvio a una direccion que sale a internet
            Unresolved,  // no resolvio: sin MITM y sin red no hay forma de saber
        };
        Dns dns = Dns::NotTested;
        std::string dnsDetail;   // el host y la direccion que dio
        std::string dnsAddress;  // solo la direccion, para reconocer a Nextendo
        uint32_t firmware = 0;   // (mayor << 16) | (menor << 8) | micro; 0 = no se sabe
        uint32_t atmosphere = 0; // igual que firmware
        /* En que NAND arranco la consola, segun Exosphere (config 65007).
           Unknown en las pruebas y si no se pudo preguntar: entonces se
           deduce por la carpeta emuMMC de la SD, como antes. */
        enum class Nand
        {
            Unknown,
            Sys,
            Emu,
        };
        Nand nand = Nand::Unknown;
        /* Si el PRODINFO esta en blanco en ESTE arranque, segun Exosphere
           (config 65005). -1 = no se sabe y se lee exosphere.ini. Es mejor
           que el ini: dice lo que de verdad se aplico al arrancar. */
        int blankProdinfo = -1;
    };

    // Ejecuta todas las comprobaciones, en orden de importancia.
    //
    // `root` se antepone a las rutas. En la consola se deja vacio, que es la
    // raiz de la SD; las pruebas le pasan una carpeta temporal con una SD de
    // mentira, porque esta logica decide si avisamos de que la consola esta al
    // descubierto y no deberia verificarse solo leyendola.
    std::vector<Check> run(const std::string& root = "", const Runtime& rt = {});

#ifdef __SWITCH__
    // Prueba el DNS y lee las versiones en la consola.
    Runtime probeRuntime();

    // run() con lo que se mide en la consola. Es lo que usa la app.
    std::vector<Check> runOnConsole();
#endif

    // true si alguna comprobacion fallo.
    bool anyFailed(const std::vector<Check>& checks);

    // Nombre de la comprobacion que solo aparece con Nextendo activo.
    constexpr const char NEXTENDO_CHECK[] = "Nextendo configurado";

    // Aviso que solo aparece con Nextendo activo arrancando en sysNAND.
    constexpr const char NEXTENDO_SYSNAND_CHECK[] = "Nextendo en sysNAND";

    // true si Nextendo redirige pero no muestra el numero de serie.
    bool nextendoIncomplete(const std::vector<Check>& checks);

    /* true si Nextendo esta activo arrancando en sysNAND. Hay quien lo usa
       asi a proposito, asi que es aviso y no corta nada; solo se explica. */
    bool nextendoOnSysnand(const std::vector<Check>& checks);
    // Nextendo esta activo solo en la otra NAND: lo unico que falla es de alla.
    bool nextendoOnlyOtherNand(const std::vector<Check>& checks);
    /** Con nextendoOnlyOtherNand: "emuNAND" o "sysNAND", la NAND donde esta Nextendo (sale del nombre de lo marcado). */
    std::string nextendoOtherNandName(const std::vector<Check>& checks);

    /* true si se arranco en la sysNAND y esta en linea a proposito desde
       hekate. Se explica aparte, como Nextendo: no es un pack roto. */
    bool sysnandOnlineHere(const std::vector<Check>& checks);
    /* true si se arranco en emuNAND y la sysNAND esta en linea a proposito:
       esta NAND sigue protegida, solo se aclara. */
    bool sysnandOnlineOtherNand(const std::vector<Check>& checks);

    // true si hay fallas y todas son por Nextendo.
    bool failedOnlyByNextendo(const std::vector<Check>& checks);
    // true si alguna comprobacion sale bien gracias a OpenPak (activo en esta NAND).
    bool openPakActive(const std::vector<Check>& checks);

    /* true si el bloqueo DNS esta activo: el MITM encendido y un fichero de
       hosts que mande lo de Nintendo a ninguna parte.

       Lo pregunta quien va a hacer algo que solo es seguro con ese bloqueo
       puesto — activar la sincronizacion de hora del sistema hace que la
       consola intente contactar el NTP de Nintendo cada tanto, y lo unico que
       hace que esos intentos no salgan es esto. */
    bool dnsBlockingOk(const std::vector<Check>& checks);

}  // namespace protection
