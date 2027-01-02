#include "ca.h"
#include "hosts.h"

#include <dirent.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

// Atmosphère patch sets shipped with this NRO and installed alongside the host rules:
//
//   nro_patches/disable_browser_ca_verification  — the web applet, so the link page loads
//   exefs_patches/disable_ca_verification        — the ssl sysmodule, for system services
//
//   exefs_patches/openpak_bcat_key               — BCAT verifies News containers with OpenPak's key
//   exefs_patches/openpak_news_no_dauth          — News memory download skips the Nintendo edge token
//   exefs_patches/openpak_news_list_no_dauth     — the News list and titles/topics fetches skip it too
//   exefs_patches/openpak_ctr_key                — Crash Team Racing trusts OpenPak's Demonware key
//   exefs_patches/openpak_duck_game_nex_heap     — Duck Game's NEX heap request fits the console
//   exefs_patches/openpak_among_us_dtls          — Among Us pins its Hazel DTLS trust to OpenPak's certificate
//   exefs_patches/openpak_d2r_trust              — Diablo II: Resurrected trusts OpenPak's CA on its game server
//   exefs_patches/openpak_pvz_ca                 — PvZ: Battle for Neighborville trusts OpenPak's CA for EA
//   exefs_patches/openpak_mcd_key                — Minecraft Dungeons trusts OpenPak's RSA-4096 entitlements key
//   exefs_patches/openpak_s3_private_xp          — Splatoon 3 v12.0.1 awards normal XP/rewards in Private Battles
//   exefs_patches/openpak_grounded_friends       — Grounded v1.13 unblocks Switch-only multiplayer lobby creation
//   (openpak_astro_key was removed again: the pak read recovered Astroneer's
//   production pair, so unpatched consoles work; remove_superseded deletes it.)
//
// The first two are community patches (upstream exefs_patches repositories); the News set
// comes from news/tools/news-patch. The key and memory-download patches were proven on
// hardware by the News probe (v0.19); the list patch skips the same edge-token helper before
// the /v1/list/ and titles/<tid>/topics requests, which otherwise abort against OpenPak.
// The game patches are the documented exceptions to "no game patches", all data-only, each
// for a check that lives in the game's own code where no system-level fix reaches: the CTR key
// (servers/demonware tools/ctr-key-patch) swaps the key CTR checks its login replies against,
// and the PvZ CA (platforms/switch/games/plants-vs-zombies tools/pvz-ca) swaps one CA of the
// list the title's own DirtySDK TLS trusts (EA's GOS 2015 CA) for the OpenPak CA.
// The Duck Game patch (owner-approved 2026-10-25) is keyed to the v1.0.4 update's main (build id
// D5446193E5BC2E4C17F552597E14DDB7, title 0100750001C70000). The game declares its NEX pool as
// 0x10C800 bytes over a 0x100000 array, so a NEX thread stack lands on its zlib packet buffer and a
// real console aborts on the first packet. NEX keeps its full pool; the patch moves the zlib output
// buffer to just past it (20 instructions, switch-nex tools/duck-game-zlib-move). The first version
// shrank the NEX pool instead and broke online play.
// The Among Us patch (owner-approved 2026-10-24, reconfirmed 2026-10-25) re-aims the title's
// own Hazel DTLS certificate pin (platforms/switch/games/among-us tools/dtls-trust): every online
// game/auth connection opens a Hazel DTLS session whose certificate the game pins by exact match,
// which no nn::ssl or CA-store change reaches. The patch keeps the exact-match pin but points it
// at OpenPak's fixed DTLS certificate (and only it); the original and any other certificate stay
// rejected. Update v3997696, build id 19A77A3165441065F8B2B43A54A4F2AB.
// The D2R trust (platforms/switch/games/battlenet tools/d2r-trust) replaces the CA bundle the
// title's own OpenSSL trusts for its game server.
// The Astroneer key (owner-approved 2026-10-27, shipped once in v0.3.31) is
// superseded the same day: the paks turned out plaintext and the production
// pair (2EE4D000/18dbde6c) serves unpatched consoles, so the empty-key patch
// must not linger to fight the real key. The set is gone from patch_sets;
// remove_superseded deletes its directory (update v2293760 build
// 35DD08251AEDF2D208E594A0390157E9 and base v0 build
// B707145B9C35A12A1D493F479B7F8538).
// The PvZ CA patch is followed by the Minecraft Dungeons key patch (owner-approved 2026-12-20,
// common/minecraft-dungeons tools/mcd-key-patch): the title verifies POST /entitlements/nintendo
// RS256 JWTs against a 799-byte RSA-4096 public key PEM pinned in main's .rodata (0x633B893 in
// memory, 0x633B993 header-included, update v1.17.0.0 build 13F573E3017996E41E3018A128EA6944).
// The patch swaps only those 799 bytes for OpenPak's RSA-4096 public key; every instruction stays
// as shipped.
// The Splatoon 3 Private Battle XP patch (owner-approved 2026-12-20, update v12.0.1 build
// 90550D9101B015325E1A1C2D4195ADB462422D52) NOPs the six Private Battle (GameMode 5) early-return
// branches in battle EXP calculation (0x351ED00), Versus reward calculation (0x3520044), and
// VersusReward CloudSave writing (0x34BEB74, 0x34BEC34, 0x34BECAC, 0x34BF0B4 header-included) so
// 2-8 player Private Battles award normal XP/Cash/Gear/Catalog progression while Anarchy/X/Fest
// stats and spectators remain untouched. Pair with NPLN_S3_PRIVATE_XP=false on the server or move
// openpak_s3_private_xp to superseded removal to switch it off later.
// The Grounded v1.13 friend user-info patch (title 01006F301AE9C000, update v1.13 / 1.4.7.4815 Rel,
// build B46B22D9AC7E567BED7F1330B017C107) fixes a deadlock in FPlatformUserBridgeSwitch::QueryUserInfo
// (0x2265474): the shipped function ignores its completion delegate parameter (x3), calls synchronous
// FOnlineUserSwitch::QueryUserInfo (0x233ef90), and returns true (`and w0, w19, #0x1` at vaddr
// 0x226578C / header-included 0x226588C). When Crossplay is disabled and any Switch friend matches in
// PlayFab, FOnlineAsyncTaskPlayFabReadFriendList State 11 waits forever for the discarded delegate,
// wedging FOnlineAsyncTaskManagerPlayFab and preventing CreateSession ("Creating Lobby...") and
// FindSessions from ever starting. Patching that single return instruction to `mov w0, wzr` (false)
// lets State 11 advance immediately after the synchronous query completes.
// All are keyed by build id: a console uses whichever file matches the build it is running,
// so the whole set ships and the console picks. Without the browser one, no certificate we
// install is ever consulted; without the News pair, News stays silent on OpenPak.
static const char *const patch_sets[][2] = {
    {"romfs:/openpak/patches/nro_patches/disable_browser_ca_verification",
     "/atmosphere/nro_patches/disable_browser_ca_verification"},
    {"romfs:/openpak/patches/exefs_patches/disable_ca_verification",
     "/atmosphere/exefs_patches/disable_ca_verification"},
    {"romfs:/openpak/patches/exefs_patches/openpak_bcat_key",
     "/atmosphere/exefs_patches/openpak_bcat_key"},
    {"romfs:/openpak/patches/exefs_patches/openpak_news_no_dauth",
     "/atmosphere/exefs_patches/openpak_news_no_dauth"},
    {"romfs:/openpak/patches/exefs_patches/openpak_news_list_no_dauth",
     "/atmosphere/exefs_patches/openpak_news_list_no_dauth"},
    {"romfs:/openpak/patches/exefs_patches/openpak_ctr_key",
     "/atmosphere/exefs_patches/openpak_ctr_key"},
    {"romfs:/openpak/patches/exefs_patches/openpak_duck_game_nex_heap",
     "/atmosphere/exefs_patches/openpak_duck_game_nex_heap"},
    {"romfs:/openpak/patches/exefs_patches/openpak_among_us_dtls",
     "/atmosphere/exefs_patches/openpak_among_us_dtls"},
    {"romfs:/openpak/patches/exefs_patches/openpak_d2r_trust",
     "/atmosphere/exefs_patches/openpak_d2r_trust"},
    {"romfs:/openpak/patches/exefs_patches/openpak_pvz_ca",
     "/atmosphere/exefs_patches/openpak_pvz_ca"},
    {"romfs:/openpak/patches/exefs_patches/openpak_mcd_key",
     "/atmosphere/exefs_patches/openpak_mcd_key"},
    {"romfs:/openpak/patches/exefs_patches/openpak_s3_private_xp",
     "/atmosphere/exefs_patches/openpak_s3_private_xp"},
    {"romfs:/patches/exefs_patches/openpak_grounded_friends",
     "/atmosphere/exefs_patches/openpak_grounded_friends"},
};
static const int patch_set_count = (int)(sizeof(patch_sets) / sizeof(patch_sets[0]));

// Files an earlier hand install left under another directory name. Atmosphère applies every
// matching IPS it finds, so a stale copy would keep patching with an old CA after an update.
// Both install and remove delete them, by name; the directory goes once it is empty.
static const char *const superseded_dir = "/atmosphere/exefs_patches/openpak-d2r";
static const char *const superseded_files[] = {
    "4DE22400C997ED2373F0643E9FE9B079DB0E8D72.ips",
    "DB0507F36B84200AC05F75D76ED5026F903E6C9.ips",
    "DB0507F36B84200AC05F75D76ED5026F903E6C90.ips",
};
// Earlier switch-patcher builds shipped the D2R v1.0.34.0 IPS under a 39-character stem
// (dropping the trailing '0' nibble of 0x90). Atmosphere's IsIpsFileForModule rejects
// odd-length filenames; remove the dead file when reinstalling or switching back.
static const char *const superseded_dir_d2r_odd = "/atmosphere/exefs_patches/openpak_d2r_trust";
static const char *const superseded_files_d2r_odd[] = {
    "DB0507F36B84200AC05F75D76ED5026F903E6C9.ips",
};
// Retired Astro key patch (v0.3.31 only): the production pair serves unpatched
// consoles, so a stale copy must not keep patching with the empty key.
static const char *const superseded_dir_astro = "/atmosphere/exefs_patches/openpak_astro_key";
static const char *const superseded_files_astro[] = {
    "35DD08251AEDF2D208E594A0390157E9.ips",
    "B707145B9C35A12A1D493F479B7F8538.ips",
};
// Malformed 18-byte browser patches from the retired upstream text DB (PATCH header +
// 4-byte offset + EOF, truncated to 32-hex stems). Remove any stale copies on apply/remove.
static const char *const superseded_dir_browser_bad = "/atmosphere/nro_patches/disable_browser_ca_verification";
static const char *const superseded_files_browser_bad[] = {
    "0EAD6D768D4A11E90B37D43E57DF304F.ips",
    "9069ED81FA5CE2493F1DBF934D9791D4.ips",
    "9438504C378C0CEFA0337113AB93DA17.ips",
    "B9D56879C3C08E3E2FD79DF952715D38.ips",
};

#ifdef OQB_UPDATER
#define LADO(p) oqb_lado(p)
#else
#define LADO(p) (p)
#endif

static int remove_superseded_one(const char *dir, const char *const *files, size_t n) {
    int removed = 0;
    char path[512];
    for (size_t i = 0; i < n; i++) {
        snprintf(path, sizeof(path), "%s%s/%s", openpak_root, LADO(dir), files[i]);
        if (remove(path) == 0) removed++;
    }
    snprintf(path, sizeof(path), "%s%s", openpak_root, LADO(dir));
    rmdir(path); // only succeeds when nothing else is in it
    return removed;
}

static int remove_superseded(void) {
    int removed = remove_superseded_one(superseded_dir, superseded_files,
        sizeof(superseded_files) / sizeof(superseded_files[0]));
    removed += remove_superseded_one(superseded_dir_d2r_odd, superseded_files_d2r_odd,
        sizeof(superseded_files_d2r_odd) / sizeof(superseded_files_d2r_odd[0]));
    removed += remove_superseded_one(superseded_dir_astro, superseded_files_astro,
        sizeof(superseded_files_astro) / sizeof(superseded_files_astro[0]));
    removed += remove_superseded_one(superseded_dir_browser_bad, superseded_files_browser_bad,
        sizeof(superseded_files_browser_bad) / sizeof(superseded_files_browser_bad[0]));
    return removed;
}

static void make_dirs(const char *full) {
    char buf[320];
    snprintf(buf, sizeof(buf), "%s", full);
    for (char *p = buf + 1; *p; p++) {
        if (*p != '/') continue;
        *p = '\0';
        mkdir(buf, 0777);
        *p = '/';
    }
    mkdir(buf, 0777);
}

static bool copy_one(const char *from, const char *to) {
    FILE *in = fopen(from, "rb");
    if (!in) return false;
    FILE *out = fopen(to, "wb");
    if (!out) { fclose(in); return false; }
    char buf[4096];
    size_t n;
    bool ok = true;
    while ((n = fread(buf, 1, sizeof(buf), in)) > 0)
        if (fwrite(buf, 1, n, out) != n) { ok = false; break; }
    fclose(in);
    fclose(out);
    if (!ok) remove(to);
    return ok;
}

int openpak_patches_install(void) {
    remove_superseded();
    int written = 0;
    for (int i = 0; i < patch_set_count; i++) {
        char dest_dir[320];
        snprintf(dest_dir, sizeof(dest_dir), "%s%s", openpak_root, LADO(patch_sets[i][1]));
        make_dirs(dest_dir);

        DIR *d = opendir(patch_sets[i][0]);
        if (!d) continue;
        for (struct dirent *e; (e = readdir(d)) != NULL;) {
            const char *dot = strrchr(e->d_name, '.');
            if (!dot || strcmp(dot, ".ips") != 0) continue;
            char from[512], to[512];
            snprintf(from, sizeof(from), "%s/%s", patch_sets[i][0], e->d_name);
            snprintf(to, sizeof(to), "%s/%s", dest_dir, e->d_name);
            if (copy_one(from, to)) written++;
        }
        closedir(d);
    }
    return written;
}

// Removes only the files this tool installed, by name, so a patch the user put there by hand
// or one belonging to another tool is left alone.
int openpak_patches_remove(void) {
    int removed = remove_superseded();
    for (int i = 0; i < patch_set_count; i++) {
        DIR *d = opendir(patch_sets[i][0]);
        if (!d) continue;
        for (struct dirent *e; (e = readdir(d)) != NULL;) {
            const char *dot = strrchr(e->d_name, '.');
            if (!dot || strcmp(dot, ".ips") != 0) continue;
            char to[512];
            snprintf(to, sizeof(to), "%s%s/%s", openpak_root, LADO(patch_sets[i][1]), e->d_name);
            if (remove(to) == 0) removed++;
        }
        closedir(d);
    }
    return removed;
}

#ifdef OQB_UPDATER
static bool same_file(const char *a, const char *b) {
    FILE *fa = fopen(a, "rb");
    if (!fa) return true;  // nothing of ours to compare with
    FILE *fb = fopen(b, "rb");
    if (!fb) { fclose(fa); return false; }
    char ba[4096], bb[4096];
    bool same = true;
    for (;;) {
        const size_t na = fread(ba, 1, sizeof(ba), fa), nb = fread(bb, 1, sizeof(bb), fb);
        if (na != nb || memcmp(ba, bb, na) != 0) { same = false; break; }
        if (na < sizeof(ba)) break;
    }
    fclose(fa);
    fclose(fb);
    return same;
}

/* OQB: cuantos juegos de parches de esta version faltan o son distintos en la SD.
   Deja en sets los nombres de sus carpetas, separados por comas. */
int openpak_patches_pending(char *sets, int len) {
    int pending = 0;
    if (len > 0) sets[0] = '\0';
    for (int i = 0; i < patch_set_count; i++) {
        DIR *d = opendir(patch_sets[i][0]);
        if (!d) continue;
        bool same = true;
        for (struct dirent *e; same && (e = readdir(d)) != NULL;) {
            const char *dot = strrchr(e->d_name, '.');
            if (!dot || strcmp(dot, ".ips") != 0) continue;
            char from[512], to[512];
            snprintf(from, sizeof(from), "%s/%s", patch_sets[i][0], e->d_name);
            snprintf(to, sizeof(to), "%s%s/%s", openpak_root, LADO(patch_sets[i][1]), e->d_name);
            same = same_file(from, to);
        }
        closedir(d);
        if (same) continue;
        const int n = (int)strlen(sets);
        snprintf(sets + n, (size_t)(len - n), "%s%s", pending ? "," : "", strrchr(patch_sets[i][1], '/') + 1);
        pending++;
    }
    return pending;
}
#endif
