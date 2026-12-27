#pragma once

constexpr const char ROOT_PATH[] = "/";
constexpr const char APP_PATH[] = "/switch/";
constexpr const char NRO_PATH[] = "/switch/OQB-updater.nro";
constexpr const char NRO_PATH_REGEX[] = ".*(/switch/OQB-updater\\.nro).*";
constexpr const char DOWNLOAD_PATH[] = "/config/aio-switch-updater/";
constexpr const char CONFIG_PATH[] = "/config/aio-switch-updater/";
constexpr const char CONFIG_FILE[] = "/config/aio-switch-updater/config.json";
constexpr const char CONFIG_PATH_UNZIP[] = "config\\aio-switch-updater";

constexpr const char RCM_PAYLOAD_PATH[] = "romfs:/aio_rcm.bin";
constexpr const char MARIKO_PAYLOAD_PATH[] = "/payload.bin";
constexpr const char MARIKO_PAYLOAD_PATH_TEMP[] = "/payload.bin.aio";
constexpr const char APARIENCIA_REINICIO[] = "/config/aio-switch-updater/reinicio.txt";

// Codigos propios para ProgressEvent (por encima de 399, la pagina los muestra
// como error y no sigue a la etapa siguiente).
constexpr long STATUS_DOWNLOAD_FAILED = 600;      // sin respuesta o transferencia cortada
constexpr long STATUS_INCOMPLETE_DOWNLOAD = 601;  // el archivo no es un zip completo
constexpr long STATUS_EMPTY_CHEATS = 602;         // la base de trucos bajada no trae ningun truco
constexpr long STATUS_NO_SPACE = 603;             // no hay espacio en la SD para bajar o extraer
constexpr long STATUS_CORRUPT_ARCHIVE = 604;     // el zip trae datos dañados o le falta el package3
constexpr long STATUS_PORT_A_MEDIAS = 606;       // un port se corto y quedo guardado hasta donde iba
constexpr long STATUS_EXTRACT_FAILED = 605;      // no se pudo escribir bien en la SD al extraer

constexpr const char CHANGELOG_URL[] = "https://github.com/HamletDuFromage/aio-switch-updater/releases";

constexpr const char APP_URL[] = "https://github.com/ohquebacan/OQB-updater/releases/latest/download/OQB-updater.zip";
constexpr const char APP_NRO_URL[] = "https://github.com/ohquebacan/OQB-updater/releases/latest/download/OQB-updater.nro";
constexpr const char TAGS_INFO[] = "https://api.github.com/repos/ohquebacan/OQB-updater/releases/latest";
constexpr const char APP_FILENAME[] = "/config/aio-switch-updater/app.zip";

constexpr const char NXLINKS_URL[] = "https://raw.githubusercontent.com/ohquebacan/OQB-HATS-PACK/main/nx-links.json";
// Partidas completas de juegos (se restauran con JKSV BACAN). Viaja dentro de nxlinks como "_partidas".
constexpr const char APPS_PACK_URL[] = "https://raw.githubusercontent.com/ohquebacan/OQB-HATS-PACK/main/apps-pack.json";
constexpr const char APPS_PACK_LOCAL[] = "/config/aio-switch-updater/apps_pack_local.json";
constexpr const char PARTIDAS_URL[] = "https://raw.githubusercontent.com/ohquebacan/OQB-HATS-PACK/main/partidas.json";

constexpr const char CUSTOM_FILENAME[] = "/config/aio-switch-updater/custom.zip";
constexpr const char HEKATE_IPL_PATH[] = "/bootloader/hekate_ipl.ini";

constexpr const char FIRMWARE_URL[] = "https://raw.githubusercontent.com/HamletDuFromage/nx-links/master/firmwares.json";
constexpr const char FIRMWARE_FILENAME[] = "/config/aio-switch-updater/firmware.zip";
constexpr const char FIRMWARE_PATH[] = "/firmware/";

constexpr const char CFW_URL[] = "https://raw.githubusercontent.com/HamletDuFromage/nx-links/master/bootloaders.json";
constexpr const char BOOTLOADER_FILENAME[] = "/config/aio-switch-updater/bootloader.zip";

constexpr const char AMS_URL[] = "https://raw.githubusercontent.com/HamletDuFromage/nx-links/master/cfws.json";
constexpr const char SXOS_URL[] = "https://raw.githubusercontent.com/HamletDuFromage/nx-links/master/sxos.json";
constexpr const char AMS_FILENAME[] = "/config/aio-switch-updater/ams.zip";

constexpr const char HEKATE_URL[] = "https://raw.githubusercontent.com/HamletDuFromage/nx-links/master/hekate.json";

constexpr const char PAYLOAD_URL[] = "https://raw.githubusercontent.com/HamletDuFromage/nx-links/master/payloads.json";

constexpr const char DEEPSEA_META_JSON[] = "https://builder.teamneptune.net/meta.json";
constexpr const char DEEPSEA_BUILD_URL[] = "https://builder.teamneptune.net/build/";
constexpr const char DEEPSEA_PACKAGE_PATH[] = "/config/deepsea/customPackage.json";

// Fecha de subida real de cada pack, publicada por su repositorio. El tag de un
// release no cambia al reemplazar el zip, asi que es lo unico que delata que el
// pack de hoy no es el de la semana pasada.
constexpr const char PACK_VERSIONS_URL[] = "https://raw.githubusercontent.com/ohquebacan/OQB-HATS-PACK/main/pack-versions.json";
// Lo que el usuario instalo, por nombre de archivo.
constexpr const char PACK_VERSIONS_PATH[] = "/config/aio-switch-updater/pack_versions.json";
// Lo mismo para las apps del catalogo: URL -> fecha de subida de su archivo.
// La app de PC/Mac escribe el mismo registro en la SD.
// Donaciones (el QR de la invitacion). El catalogo puede cambiarlo: enlaces.donar.
constexpr const char DONATION_URL[] = "https://www.paypal.com/ncp/payment/F8U8BWLLQ7MY6";
constexpr const char APP_VERSIONS_URL[] = "https://raw.githubusercontent.com/ohquebacan/OQB-HATS-PACK/main/app-versions.json";
constexpr const char APP_VERSIONS_PATH[] = "/config/aio-switch-updater/app_versions.json";
// Iconos de las apps del catalogo: un zip con todos (pocos KB cada uno), que se
// baja solo cuando falta alguno de los que nombra app-versions.json ("icono").
constexpr const char ICONOS_URL[] = "https://raw.githubusercontent.com/ohquebacan/OQB-HATS-PACK/main/iconos.zip";
constexpr const char ICONOS_PATH[] = "/config/aio-switch-updater/iconos/";

constexpr const char CUSTOM_PACKS_PATH[] = "/config/aio-switch-updater/custom_packs.json";
constexpr const char CUSTOM_PACKS_URL[] = "https://raw.githubusercontent.com/ohquebacan/OQB-HATS-PACK/main/custom_packs.json";

/* Base de trucos: sthetix/nx-cheats-db (9-nov-2026). Mismo formato y nombres que
   HamletDuFromage/switch-cheats-db, pero con todo lo de esa base y mas del doble de
   builds (GBAtemp, CheatSlips y otras fuentes), y se publica casi a diario. La de
   Hamlet se quedo en 2026-09-08 (Mario Wonder solo tenia la 1.0.0). Rama main. */
// _complete: la base 2026-09-08 publico contents.zip y titles.zip vacios (116 B, solo la
// carpeta); los trucos estaban en los _complete, que traen tambien los graficos/60 fps.
constexpr const char CHEATS_URL_TITLES[] = "https://github.com/sthetix/nx-cheats-db/releases/latest/download/titles_complete.zip";
constexpr const char CHEATS_URL_CONTENTS[] = "https://github.com/sthetix/nx-cheats-db/releases/latest/download/contents_complete.zip";
constexpr const char GFX_CHEATS_URL_TITLES[] = "https://github.com/sthetix/nx-cheats-db/releases/latest/download/titles_60fps-res-gfx.zip";
constexpr const char GFX_CHEATS_URL_CONTENTS[] = "https://github.com/sthetix/nx-cheats-db/releases/latest/download/contents_60fps-res-gfx.zip";
constexpr const char CHEATS_URL_VERSION[] = "https://github.com/sthetix/nx-cheats-db/releases/latest/download/VERSION";
// Si los archivos de GitHub fallan (8-nov-2026: 504 tras 11 s), el tag del release, que es la misma fecha.
constexpr const char CHEATS_URL_RELEASE[] = "https://api.github.com/repos/sthetix/nx-cheats-db/releases/latest";
constexpr const char LOOKUP_TABLE_URL[] = "https://raw.githubusercontent.com/sthetix/nx-cheats-db/main/versions.json";
constexpr const char LOOKUP_TABLE_CBOR[] = "https://github.com/sthetix/nx-cheats-db/raw/main/versions.cbor";
constexpr const char VERSIONS_DIRECTORY[] = "https://raw.githubusercontent.com/sthetix/nx-cheats-db/main/versions/";
constexpr const char CHEATS_DIRECTORY[] = "https://raw.githubusercontent.com/sthetix/nx-cheats-db/main/cheats/";
constexpr const char CHEATS_DIRECTORY_GBATEMP[] = "https://raw.githubusercontent.com/sthetix/nx-cheats-db/main/cheats_gbatemp/";
constexpr const char CHEATS_DIRECTORY_GFX[] = "https://raw.githubusercontent.com/sthetix/nx-cheats-db/main/cheats_gfx/";
constexpr const char CHEATSLIPS_CHEATS_URL[] = "https://www.cheatslips.com/api/v1/cheats/";
constexpr const char CHEATSLIPS_TOKEN_URL[] = "https://www.cheatslips.com/api/v1/token";
constexpr const char TOKEN_PATH[] = "/config/aio-switch-updater/token.json";
constexpr const char CHEATS_FILENAME[] = "/config/aio-switch-updater/cheats.zip";
constexpr const char CHEATS_EXCLUDE[] = "/config/aio-switch-updater/exclude.txt";
constexpr const char FILES_IGNORE[] = "/config/aio-switch-updater/preserve.txt";
constexpr const char INTERNET_JSON[] = "/config/aio-switch-updater/internet.json";
constexpr const char UPDATED_TITLES_PATH[] = "/config/aio-switch-updater/updated.dat";
constexpr const char CHEATS_VERSION[] = "/config/aio-switch-updater/cheats_version.dat";
// Trucos propios de OQB: los que la base no trae o trae mal (Mario Wonder 1.2.1
// venia con los de la 1.0.0). Se aplican encima de la base.
constexpr const char TRUCOS_SIN_BASE[] = "/config/aio-switch-updater/trucos-sin-base.txt";
constexpr const char TRUCOS_OQB_URL[] = "https://raw.githubusercontent.com/ohquebacan/OQB-HATS-PACK/main/trucos-oqb.json";
constexpr const char TRUCOS_OQB[] = "/config/aio-switch-updater/trucos-oqb.json";
constexpr const char TRUCOS_OQB_PUESTOS[] = "/config/aio-switch-updater/trucos-oqb-puestos.json";
constexpr const char AMS_CONTENTS[] = "/atmosphere/contents/";

// Carpetas de /atmosphere/contents/ que sobreviven al borrado previo a instalar
// un HATS pack, además de lo que el usuario liste en preserve.txt. Van acá para
// que valgan de fábrica, sin que cada usuario tenga que crear ese archivo.
// Archivos de configuración que SIEMPRE se sobrescriben al instalar un pack,
// aunque el usuario pida preservar los .ini. De ellos dependen las protecciones
// del pack y conservar una copia vieja deja la consola desprotegida sin avisar:
//   exosphere.ini  -> blank_prodinfo_sysmmc / blank_prodinfo_emummc
//   system_settings.ini -> enable_dns_mitm y el bloque [ns.notification]
constexpr const char* ALWAYS_OVERWRITE_INIS[] = {
    "/exosphere.ini",
    "/atmosphere/config/system_settings.ini",
};

constexpr const char* AMS_CONTENTS_KEEP[] = {
    "0100B00B51230000",
    // Servicios en segundo plano de apps del catálogo: el pack no los trae, y
    // borrarlos dejaba la app sin música al salir.
    "4200000000535754",  // SpotiBacán
    "4200000000535755",  // Switube
    "4200000000057331",  // NX-MCP
    "420000000000BAC0",  // Bacán Shop: descargas en segundo plano
    "4E5852656D6F7465",  // NX Remote Play (Juego remoto)
    "4E5852656D4D656D",  // su ayudante de memoria
};
constexpr const char REINX_CONTENTS[] = "/ReiNX/contents/";
constexpr const char SXOS_TITLES[] = "/sxos/titles/";
constexpr const char AMS_PATH[] = "/atmosphere/";
constexpr const char SXOS_PATH[] = "/sxos/";
constexpr const char REINX_PATH[] = "/ReiNX/";
constexpr const char CONTENTS_PATH[] = "contents/";
constexpr const char TITLES_PATH[] = "titles/";

constexpr const char COLOR_PICKER_URL[] = "https://git.io/jcpicker";
constexpr const char JC_COLOR_CATALOGO[] = "romfs:/colores/joycon.json";
constexpr const char JC_COLOR_PATH[] = "/config/aio-switch-updater/jc_profiles.json";
constexpr const char PC_COLOR_CATALOGO[] = "romfs:/colores/pro.json";
constexpr const char PC_COLOR_PATH[] = "/config/aio-switch-updater/pc_profiles.json";

constexpr const char PAYLOAD_PATH[] = "/payloads/";
constexpr const char BOOTLOADER_PATH[] = "/bootloader/";
constexpr const char BOOTLOADER_PL_PATH[] = "/bootloader/payloads/";
constexpr const char UPDATE_BIN_PATH[] = "/bootloader/update.bin";
constexpr const char REBOOT_PAYLOAD_PATH[] = "/atmosphere/reboot_payload.bin";
constexpr const char FUSEE_SECONDARY[] = "/atmosphere/fusee-secondary.bin";
constexpr const char FUSEE_MTC[] = "/atmosphere/fusee-mtc.bin";

constexpr const char AMS_DIRECTORY_PATH[] = "/config/aio-switch-updater/atmosphere/";
constexpr const char SEPT_DIRECTORY_PATH[] = "/config/aio-switch-updater/sept/";
constexpr const char FW_DIRECTORY_PATH[] = "/firmware/";

constexpr const char HIDE_TABS_JSON[] = "/config/aio-switch-updater/hide_tabs.json";
// Lo deja la 4.0 al volver al diseno anterior: la 3.2 no muestra entonces el
// aviso emergente de actualizacion (el de abajo y los demas, si). La 4.0 lo
// borra al arrancar.
constexpr const char DISENO_ANTERIOR_PATH[] = "/config/aio-switch-updater/diseno_anterior";
constexpr const char COPY_FILES_TXT[] = "/config/aio-switch-updater/copy_files.txt";
// Lista que puede traer un pack con lo que hay que borrar al instalarlo: lo que
// dejo otro pack y este reemplaza (sys-clk cuando se instala el de overclock).
constexpr const char CLIENTE_PATH[] = "/config/oqb/cliente.json";
constexpr const char CRASH_REPORTS_PATH[] = "/atmosphere/crash_reports";
// Los errores que muestran la pantalla de error de Atmosphere (un sysmodule que
// llama a fatal) dejan su informe aqui, no en crash_reports.
constexpr const char FATAL_REPORTS_PATH[] = "/atmosphere/fatal_reports";
constexpr const char PACK_REMOVE_TXT[] = "/config/aio-switch-updater/pack_remove.txt";
constexpr const char LANGUAGE_JSON[] = "/config/aio-switch-updater/language.json";
constexpr const char HOMEBREW[] = "/config/aio-switch-updater/language.json";

constexpr const char ROMFS_PATH[] = "romfs:/";
constexpr const char ROMFS_FORWARDER[] = "romfs:/aiosu-forwarder.nro";
constexpr const char FORWARDER_PATH[] = "/config/aio-switch-updater/aiosu-forwarder.nro";
// La version nueva tal como sale del zip de actualizacion.
constexpr const char APP_UPDATE_NRO_PATH[] = "/config/aio-switch-updater/OQB-updater.nro";
constexpr const char APP_UPDATE_LOG_PATH[] = "/config/aio-switch-updater/actualizacion.log";

constexpr const char DAYBREAK_PATH[] = "/switch/daybreak.nro";

constexpr const char HIDDEN_AIO_FILE[] = "/config/aio-switch-updater/.aio-switch-updater";

constexpr const char LOCALISATION_FILE[] = "romfs:/i18n/{}/menus.json";

constexpr const int LISTITEM_HEIGHT = 50;

enum class contentType
{
    custom,
    cheats,
    fw,
    app,
    bootloaders,
    ams_cfw,
    payloads,
    hekate_ipl,
    apps,
};

constexpr std::string_view contentTypeNames[9]{"custom", "cheats", "firmwares", "app", "bootloaders", "cfws", "payloads", "hekate_ipl", "apps"};

enum class CFW
{
    rnx,
    sxos,
    ams,
};