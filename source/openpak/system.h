#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

bool openpak_system_install(char *err, int errlen);
bool openpak_system_remove(char *err, int errlen);
// What the last install/remove did not do for Save Data Cloud (never a failure of either); "" if nothing.
// The details are in /switch/openpak/system/save-data-cloud.log.
const char *openpak_ksp_note(void);
bool openpak_exosphere_blank(bool blank, char *err, int errlen);   // blank_prodinfo_emummc := blank, backup kept
// A Loader KIP in /atmosphere/kips that fusee would load ahead of OpenPak's: its file name.
bool openpak_loader_override(char *name, int len);
// /atmosphere/package3-openpak is one an earlier build wrote: 2 = Atmosphere 1.11.2 (cannot boot 23.x),
// 1 = 1.12.0 (with or without the firmware-23 dns.mitm fix), 1.12.1 or 1.12.2,
// 0 = neither.
int openpak_package_outdated(void);

// Preflight check of stock /atmosphere/package3 on the SD card before setup.
typedef enum {
    OPENPAK_STOCK_OK = 0,         // Official Atmosphere 1.12.3 (5a18bc2f0) verified
    OPENPAK_STOCK_MISSING = 1,    // /atmosphere/package3 missing or unreadable
    OPENPAK_STOCK_WRONG_SIZE = 2, // /atmosphere/package3 wrong file size
    OPENPAK_STOCK_OUTDATED = 3,   // Known older official Atmosphere (version written if non-NULL)
    OPENPAK_STOCK_CUSTOM = 4,     // Custom, modified, or unknown /atmosphere/package3
} openpak_stock_state;
openpak_stock_state openpak_stock_package_check(char *version, int version_len);

// Preflight detection of custom HOME menu replacements (CardsNX, uLaunch, etc.)
// and HOME/overlay RomFS themes (2on1 UI, NXThemes) that bypass OpenPak's
// in-memory qlaunch/overlayDisp branding.
typedef enum {
    OPENPAK_HOME_STOCK = 0,       // Stock Nintendo HOME menu (no custom override detected)
    OPENPAK_HOME_THEME = 1,       // LayeredFS RomFS theme / overhaul (e.g. NXThemes, 2on1 UI)
    OPENPAK_HOME_REPLACEMENT = 2, // Full qlaunch ExeFS replacement (e.g. CardsNX, uLaunch)
} openpak_home_kind;

typedef struct {
    openpak_home_kind kind;
    char name[48];
    bool qlaunch_exefs;
    bool qlaunch_romfs;
    bool overlay_romfs;
} openpak_home_info;

void openpak_custom_home_detect(openpak_home_info *out);
// Pure transformations used by the installer and host-side regression checks.
// Swaps ams_mitm into the official package3; with loader and fusee (both or neither) also the
// store-trust Loader KIP and fusee. Without them it is the package builds before store trust wrote.
bool openpak_package_build(uint8_t *package, size_t size, const uint8_t *kip, size_t kip_size,
                           const uint8_t *loader, size_t loader_size, const uint8_t *fusee, size_t fusee_size);
bool openpak_store_is_ours(const uint8_t *source, size_t source_size, const uint8_t *ca, size_t ca_size);
// The overlay on the SD card is OpenPak's (or not there at all), so a re-apply may replace it.
bool openpak_store_file_is_ours(void);
bool openpak_store_replace(const uint8_t *source, size_t source_size,
                          const uint8_t *ca, size_t ca_size, uint8_t **out, size_t *out_size);

bool openpak_boot_build(const uint8_t *source, size_t size, uint8_t **out, size_t *out_size);
// /atmosphere/config/override_config.ini: the Album opens the Album, the Homebrew Menu only while
// R is held. 1: *out is the file edited to that (from no file: NULL); 0: it already is;
// -1: its hbl setup is somebody else's choice, left alone; -2: out of memory.
int openpak_album_build(const uint8_t *source, size_t size, uint8_t **out, size_t *out_size);
// Never part of Enable/Disable failing: false leaves the file as it is and says why in note.
bool openpak_album_install(char *note, int len);   // true: the Album opens the Album
bool openpak_album_remove(char *note, int len);    // true: the file is as it was before enable
// openpak-fetchd, the boot2 sysmodule that keeps the hosts block current. Call after the hosts files
// are written (it only edits a block that exists). Never part of Enable/Disable failing: false says
// why in note. Remove deletes the title folder, every /atmosphere/openpak-fetchd* file and folder and
// the hosts files' .openpak-prev/.openpak-tmp backups; install is all or nothing.
bool openpak_fetchd_install(char *note, int len);
bool openpak_fetchd_remove(char *note, int len);
// Installed, armed and has completed a cycle (log touched) within 12 hours: the hosts block is kept
// current without the NRO.
bool openpak_fetchd_active(void);

// Console environment helpers for the setup wizard.
// Returns 1 if booted on emuMMC, 0 if sysMMC, -1 if undetermined.
int openpak_running_emummc(void);
// Returns true if /emuMMC/emummc.ini has enabled=1.
bool openpak_emummc_configured(void);

// Stage optional HOC changes before network setup. Finish commits or restores
// the previous HOC files. Recover an interrupted transition at startup.
bool openpak_hoc_recover(void);
bool openpak_hoc_active(void);
bool openpak_hoc_accepted(void);
bool openpak_hoc_begin(bool enable, char *err, int len);
bool openpak_hoc_finish(bool success, char *err, int len);

typedef struct {
    const char *path, *build;
    uint8_t digest[32];
    unsigned timing, voltage, uv, other;
    bool valid;
} HocPreview;
bool openpak_hoc_preview(HocPreview *preview);
bool openpak_hoc_begin_import(bool enable, const HocPreview *preview, char *err, int len);
