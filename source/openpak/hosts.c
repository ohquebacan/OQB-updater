#include "hosts.h"
#include "ceiling.h"
#include "policy.h"
#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <strings.h>
#include <string.h>
#include <sys/stat.h>

// Where a fetched bundle is cached, and where the one this NRO shipped with lives.
#define CACHE_POLICY "/switch/openpak/policy.json"
#ifdef OPENPAK_HOST_TEST
#define ROMFS_POLICY "romfs/openpak/policy.json"   // running on a PC, straight from the repo
#else
#define ROMFS_POLICY "romfs:/openpak/openpak/policy.json"
#endif

// The last resort, used only when neither bundle can be read: what OpenPak redirected
// when this NRO was built. It exists so a console with a corrupt SD card and a romfs
// read error still reaches the network rather than nothing -- "stale beats broken".
//
// It mirrors the shape the published bundle emits, on purpose. An earlier version of
// this list named twenty-seven individual services while the bundle redirected whole
// families, so a console that fell back here behaved measurably differently from one
// that did not, in a way nothing on screen would have explained.
//
// Do not add a title here. The bundle is where hostnames belong now; this list is
// frozen deliberately, and a family already covers any new name under it.
//
// Redirecting a whole family means a console on OpenPak stops reaching Nintendo -- and
// every third party a title dials -- at all: system updates, the eShop CDN and the
// browser included, not only the services we answer for. That is the intended behaviour for this project's audience, and it is why
// choosing Nintendo has to be a complete revert. See README.md.
static openpak_rule builtin_rules[] = {
    // The NAT check probes two addresses from one socket and reads the console's NAT
    // type from what each saw. Both collapsing onto one address is a type it cannot
    // determine, so the second responder names its own box.
    {"nncs2-lp1.n.n.srv.nintendo.net", "145.241.228.207"},
    // Every family the console reaches, each with its apex -- Nintendo's own, the
    // connection test's, and the third parties a title dials directly. OpenPak answers
    // on some and not yet on others; a console on OpenPak reaches OpenPak for all of them.
    {"*.among.us", ""},
    {"among.us", ""},
    {"*.battle.net", ""},
    {"battle.net", ""},
    {"*.demonware.net", ""},
    {"demonware.net", ""},
    {"*.ea.com", ""},
    {"ea.com", ""},
    {"*.epicgames.dev", ""},
    {"epicgames.dev", ""},
    {"*.exitgames.com", ""},
    {"exitgames.com", ""},
    {"*.live.com", ""},
    {"live.com", ""},
    {"*.microsoft.com", ""},
    {"microsoft.com", ""},
    {"*.mojang.com", ""},
    {"mojang.com", ""},
    {"*.nintendo.com", ""},
    {"nintendo.com", ""},
    {"*.nintendo.net", ""},
    {"nintendo.net", ""},
    {"*.nintendowifi.net", ""},
    {"nintendowifi.net", ""},
    {"*.photonengine.io", ""},
    {"photonengine.io", ""},
    {"*.xboxlive.com", ""},
    {"xboxlive.com", ""},
};

static openpak_policy builtin_policy = {
    builtin_rules,
    (int)(sizeof(builtin_rules) / sizeof(*builtin_rules)),
    0,                          // no revision: the fallback is not a published bundle
    OPENPAK_SOURCE_BUILTIN,
    "",                         // no server address of its own: the configured one
};

static const openpak_policy *active;
static openpak_policy *loaded;          // freed on reload; the builtin never is
static char problem[192];
static char dropped_note[256];
static openpak_ceiling ceiling;         // the verified one, or the compiled fallback
static bool profile_fresh;

// With no verified ceiling cached, the families of the frozen list are the ceiling
// (docs/signed-ceiling.md: the compiled list is the first-boot fallback).
static void compiled_ceiling(openpak_ceiling *c) {
    memset(c, 0, sizeof(*c));
    for (int i = 0; i < builtin_policy.count && c->count < OPENPAK_CEILING_MAX; i++)
        if (builtin_rules[i].host[0] == '*')
            snprintf(c->families[c->count++], OPENPAK_FAMILY_MAX, "%s", builtin_rules[i].host + 1);
}

// Best source that parses wins: the profile saved from openpak.org (filtered through the
// ceiling), the downloaded bundle, the bundle this NRO shipped with, the frozen list. A
// source that is present but unusable is reported; one that is simply absent says nothing.
const openpak_policy *openpak_active_policy(void) {
    if (active) return active;
    problem[0] = '\0';
    dropped_note[0] = '\0';

    char path[320], err[160];
    if (!openpak_ceiling_load_cached(&ceiling, err, sizeof(err))) {
        if (err[0]) snprintf(problem, sizeof(problem), "%s", err);
        compiled_ceiling(&ceiling);
    }

    snprintf(path, sizeof(path), "%s%s", openpak_root, OPENPAK_PROFILE_CACHE);
    size_t len = 0;
    char *profile = openpak_read_file(path, 256 * 1024, &len);
    if (profile) {
        loaded = openpak_profile_policy(profile, len, &ceiling,
                                        profile_fresh ? OPENPAK_SOURCE_PROFILE : OPENPAK_SOURCE_PROFILE_SAVED,
                                        dropped_note, sizeof(dropped_note), err, sizeof(err));
        free(profile);
        if (!loaded && !problem[0]) snprintf(problem, sizeof(problem), "saved profile ignored: %s", err);
    }
    if (!loaded) {
        snprintf(path, sizeof(path), "%s%s", openpak_root, CACHE_POLICY);
        loaded = openpak_policy_load(path, OPENPAK_SOURCE_CACHE, err, sizeof(err));
        if (!loaded && err[0] && !problem[0]) snprintf(problem, sizeof(problem), "downloaded bundle ignored: %s", err);
    }
    if (!loaded) {
        loaded = openpak_policy_load(ROMFS_POLICY, OPENPAK_SOURCE_ROMFS, err, sizeof(err));
        if (!loaded && err[0] && !problem[0])
            snprintf(problem, sizeof(problem), "bundled policy ignored: %s", err);
    }
    active = loaded ? loaded : &builtin_policy;
    return active;
}

const char *openpak_policy_problem(void) {
    openpak_active_policy();
    return problem;
}

const char *openpak_policy_dropped(void) {
    openpak_active_policy();
    return dropped_note;
}

const openpak_ceiling *openpak_ceiling_current(void) {
    openpak_active_policy();
    return &ceiling;
}

void openpak_policy_set_fresh(bool fresh) { profile_fresh = fresh; }

void openpak_policy_reload(void) {
    if (loaded) openpak_policy_free(loaded);
    loaded = NULL;
    active = NULL;
}

const char *openpak_root = "";

#ifdef OQB_UPDATER
int oqb_por_lado = 0;
int oqb_lado_emummc = 1;

const char *oqb_lado(const char *p) {
    static const char *const contents[] = {
        "/atmosphere/contents/0100000000000800",  // certificados de confianza
        "/atmosphere/contents/0100000000000803",  // los del navegador
        "/atmosphere/contents/4200000000000F00",  // openpak-fetchd
        "/atmosphere/contents/01FE000000000F00",  // openpak-fetchd, con su numero de antes
        "/atmosphere/contents/0100000000001048",  // OpenPak Rewards (en el lugar de GameShare)
    };
    static char buf[8][512];
    static int next = 0;
    if (!oqb_por_lado || !p) return p;
    const char *rest = NULL;
    const char *side = NULL;
    for (size_t i = 0; i < sizeof(contents) / sizeof(contents[0]); i++) {
        size_t n = strlen(contents[i]);
        if (strncasecmp(p, contents[i], n) == 0 && (p[n] == '\0' || p[n] == '/')) {
            side = oqb_lado_emummc ? "/atmosphere/contents_emummc" : "/atmosphere/contents_sysmmc";
            rest = p + strlen("/atmosphere/contents");
            break;
        }
    }
    if (!side) {
        static const char patches[] = "/atmosphere/exefs_patches/";
        const size_t n = sizeof(patches) - 1;
        if (strncmp(p, patches, n) == 0 &&
            (strncmp(p + n, "openpak", 7) == 0 || strncmp(p + n, "disable_ca_verification", 23) == 0)) {
            side = oqb_lado_emummc ? "/atmosphere/exefs_patches_emummc" : "/atmosphere/exefs_patches_sysmmc";
            rest = p + n - 1;
        }
    }
    if (!side && !oqb_lado_emummc) {
        /* El estado del certificado (respaldo y marcas) por NAND: el de emuMMC
           sigue en system/, como antes; el de sysMMC, en system_sysmmc/. */
        static const char state[] = "/switch/openpak/system";
        const size_t n = sizeof(state) - 1;
        if (strncmp(p, state, n) == 0 && (p[n] == '\0' || p[n] == '/')) {
            side = "/switch/openpak/system_sysmmc";
            rest = p + n;
        }
    }
    if (!side) return p;
    char *out = buf[next];
    next = (next + 1) % 8;
    snprintf(out, sizeof(buf[0]), "%s%s", side, rest);
    return out;
}
#endif

#ifdef OQB_UPDATER
/* OQB: OpenPak por NAND. Las reglas van solo al archivo de la NAND en que se
   activa: emummc.txt o sysmmc.txt. default.txt no se toca. */
static const char *hosts_files[] = {"/atmosphere/hosts/emummc.txt"};
static const int hosts_files_count = 1;

void oqb_set_lado(int emummc) {
    oqb_lado_emummc = emummc ? 1 : 0;
    hosts_files[0] = emummc ? "/atmosphere/hosts/emummc.txt" : "/atmosphere/hosts/sysmmc.txt";
}
#else
static const char *const hosts_files[] = {
    "/atmosphere/hosts/default.txt",
    "/atmosphere/hosts/emummc.txt",
};
static const int hosts_files_count = (int)(sizeof(hosts_files) / sizeof(hosts_files[0]));
#endif
static openpak_mmc_target g_mmc_target = OPENPAK_MMC_BOTH;

void openpak_set_mmc_target(openpak_mmc_target target) {
    if (target == OPENPAK_MMC_EMUMMC || target == OPENPAK_MMC_SYSMMC) g_mmc_target = target;
    else g_mmc_target = OPENPAK_MMC_BOTH;
}

openpak_mmc_target openpak_get_mmc_target(void) {
    return g_mmc_target;
}

static bool hosts_slot_selected(int i, openpak_mmc_target t) {
    if (t == OPENPAK_MMC_EMUMMC) return i == 1;
    if (t == OPENPAK_MMC_SYSMMC) return i == 0;
    return true;
}
// The largest hosts file dns_mitm will load; one byte more and ams_mitm aborts at boot.
#define HOSTS_FILE_MAX 0x8000

// Resolves a hosts path under openpak_root (empty on hardware).
static const char *hosts_path(int i) {
    static char buf[320];
    snprintf(buf, sizeof(buf), "%s%s", openpak_root, hosts_files[i]);
    return buf;
}

// Reads a whole file; returns NULL (and an empty result) when it does not exist yet,
// which is the normal case on a console that has never been redirected.
static char *slurp(const char *path, long *len_out) {
    FILE *f = fopen(path, "rb");
    if (!f) { *len_out = 0; return NULL; }
    fseek(f, 0, SEEK_END);
    long len = ftell(f);
    fseek(f, 0, SEEK_SET);
    char *buf = malloc((size_t)len + 1);
    if (!buf) { fclose(f); *len_out = 0; return NULL; }
    size_t got = fread(buf, 1, (size_t)len, f);
    fclose(f);
    buf[got] = '\0';
    *len_out = (long)got;
    return buf;
}

// Glob matcher for dns_mitm host rules: '*' matches any run of characters, everything else
// is literal. Backtracks pattern to w on mismatch (unlike clibs/wildcardcmp, which turned
// '*.ea.com' into a subsequence match hitting *.r2.cloudflarestorage.com and *.steamgriddb.com).
bool openpak_glob(const char *pattern, const char *string) {
    if (!pattern || !string) return false;
    const char *w = NULL, *s = NULL;
    while (*string) {
        if (*pattern == '*') {
            w = ++pattern;
            s = string;
        } else if (*pattern == *string) {
            pattern++;
            string++;
        } else if (w) {
            pattern = w;
            string = ++s;
        } else {
            return false;
        }
    }
    while (*pattern == '*') pattern++;
    return *pattern == '\0';
}

// The rules as they are written: family wildcards and exact rules first, overrides last.
// OpenPak's ams_mitm (tools/atmosphere-dns-udp.patch) fixes Atmosphère's dns_mitm so UDP
// addrinfo lookups get IPPROTO_UDP (not IPPROTO_TCP) and '%' environment placeholders expand
// before matching, allowing *.nintendo.net plus the nncs2-lp1 override to route NAT checks
// directly to OpenPak's nn-nncs without breaking Pia (2618-0006) or falling through to 90DNS.
static openpak_rule *effective_rules(const openpak_policy *p, int *count) {
    openpak_rule *out = calloc((size_t)p->count + 1, sizeof(*out));
    int n = 0;
    if (!out) { *count = 0; return NULL; }
    // dns_mitm takes the LAST matching line: overrides (a name with its own address) go after
    // the family wildcards, or the wildcard would swallow them.
    for (int pass = 0; pass < 2; pass++)
        for (int h = 0; h < p->count; h++) {
            bool override = p->rules[h].address[0] != '\0';
            if (override != (pass == 1)) continue;
            out[n++] = p->rules[h];
        }
    *count = n;
    return out;
}

// Restores any lines commented out by earlier patcher versions, so both Nintendo recovery
// and upgrading an existing install to the .bak layout preserve the true pre-OpenPak file.
static char *restore_conflicts(const char *text) {
    size_t cap = strlen(text) + 1;
    char *out = malloc(cap);
    if (!out) return NULL;
    size_t n = 0, marker = strlen(OPENPAK_DISABLED);
    const char *p = text;
    while (*p) {
        const char *eol = strchr(p, '\n');
        size_t len = eol ? (size_t)(eol - p + 1) : strlen(p);
        if (len >= marker && strncmp(p, OPENPAK_DISABLED, marker) == 0) {
            memcpy(out + n, p + marker, len - marker);
            n += len - marker;
        } else {
            memcpy(out + n, p, len);
            n += len;
        }
        p += len;
    }
    out[n] = '\0';
    return out;
}

// True when nothing but blank lines is left, i.e. the file holds nothing we did not add.
static bool only_whitespace(const char *text) {
    for (; *text; text++)
        if (*text != ' ' && *text != '\t' && *text != '\r' && *text != '\n') return false;
    return true;
}

// Returns a copy of text with our marked block removed. Caller frees.
static char *strip_block(const char *text) {
    if (!text) return NULL;
    const char *begin = strstr(text, OPENPAK_BEGIN);
    if (!begin) return strdup(text);
    const char *end = strstr(begin, OPENPAK_END);
    const char *resume = end ? end + strlen(OPENPAK_END) : text + strlen(text);
    while (*resume == '\r' || *resume == '\n') resume++;

    size_t head = (size_t)(begin - text);
    size_t tail = strlen(resume);
    char *out = malloc(head + tail + 1);
    if (!out) return NULL;
    memcpy(out, text, head);
    memcpy(out + head, resume, tail);
    out[head + tail] = '\0';
    return out;
}

static char ascii_lower(char c) {
    return (c >= 'A' && c <= 'Z') ? (char)(c + ('a' - 'A')) : c;
}

static bool ci_eq(const char *a, const char *b) {
    for (; *a && *b; a++, b++)
        if (ascii_lower(*a) != ascii_lower(*b)) return false;
    return *a == *b;
}

static bool ci_prefix(const char *s, const char *pre) {
    for (; *pre; s++, pre++)
        if (ascii_lower(*s) != ascii_lower(*pre)) return false;
    return true;
}

static bool ci_suffix(const char *s, const char *suf) {
    size_t sl = strlen(s), sufl = strlen(suf);
    if (sl < sufl) return false;
    return ci_eq(s + sl - sufl, suf);
}

// Atmosphere's dns_mitm checks emummc_<id>.txt before emummc.txt and sysmmc.txt before
// default.txt. Any pre-existing file with one of those names is parked in <name>.bak while
// OpenPak is active so dns_mitm loads our clean emummc.txt / default.txt instead.
static bool is_extra_hosts_name(const char *name, bool backup) {
#ifdef OQB_UPDATER
    /* OQB: OpenPak por NAND. En sysMMC no hay nada que le gane a sysmmc.txt,
       así que no se aparta nada. En emuMMC solo los emummc_<id>.txt (le ganan
       a emummc.txt); sysmmc.txt es de la otra NAND y no se toca. */
    if (!oqb_lado_emummc) return false;
    if (ci_eq(name, "sysmmc.txt") || ci_eq(name, "sysmmc.txt.bak")) return false;
#endif
    const char *sys = backup ? "sysmmc.txt.bak" : "sysmmc.txt";
    const char *suf = backup ? ".txt.bak" : ".txt";
    if (ci_eq(name, sys)) return true;
    size_t nl = strlen(name), sufl = strlen(suf);
    return ci_prefix(name, "emummc_") && ci_suffix(name, suf) && nl > 7 + sufl;
}

static bool extra_hosts_selected(const char *name, openpak_mmc_target t) {
    if (t == OPENPAK_MMC_BOTH) return true;
    bool is_sys = ci_eq(name, "sysmmc.txt") || ci_eq(name, "sysmmc.txt.bak");
    if (t == OPENPAK_MMC_EMUMMC) return !is_sys;
    return is_sys;
}

static int collect_extra_hosts_for(char names[][64], int max, bool backup, openpak_mmc_target target) {
    char dir[320];
    snprintf(dir, sizeof(dir), "%s/atmosphere/hosts", openpak_root);
    DIR *d = opendir(dir);
    if (!d) return 0;
    int n = 0;
    for (struct dirent *e; n < max && (e = readdir(d));) {
        if (strlen(e->d_name) >= 64) continue;
        if (is_extra_hosts_name(e->d_name, backup) && extra_hosts_selected(e->d_name, target))
            snprintf(names[n++], 64, "%.63s", e->d_name);
    }
    closedir(d);
    return n;
}

static int collect_extra_hosts(char names[][64], int max, bool backup) {
    return collect_extra_hosts_for(names, max, backup, OPENPAK_MMC_BOTH);
}

static void ensure_hosts_dir(void) {
    char dir[320];
    snprintf(dir, sizeof(dir), "%s/atmosphere", openpak_root);
    mkdir(dir, 0777);
    snprintf(dir, sizeof(dir), "%s/atmosphere/hosts", openpak_root);
    mkdir(dir, 0777);
}

static bool file_exists(const char *path) {
    struct stat st;
    return stat(path, &st) == 0;
}

static bool remove_file(const char *path) {
    if (remove(path) == 0 || errno == ENOENT) return true;
    chmod(path, 0666);
    return remove(path) == 0 || errno == ENOENT;
}

// ponytail: write to a temp file and rename, so a crash mid-write cannot leave the
// console with a half-written hosts file and no way back to Nintendo.
static bool write_atomic(const char *path, const char *content, char *err, int errlen) {
    char tmp[384];
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    FILE *f = fopen(tmp, "wb");
    if (!f) { snprintf(err, errlen, "cannot write %s", tmp); return false; }
    size_t len = strlen(content);
    bool ok = fwrite(content, 1, len, f) == len && fflush(f) == 0;
    fclose(f);
    if (!ok) { remove_file(tmp); snprintf(err, errlen, "short write on %s", tmp); return false; }
    remove_file(path);
    if (rename(tmp, path) != 0) { snprintf(err, errlen, "cannot replace %s", path); return false; }
    return true;
}

// Saves the console's pre-OpenPak hosts file once as <path>.bak so selecting Nintendo
// restores it verbatim. Existing .bak files are never overwritten on re-apply. If the
// file already carries a legacy OpenPak block (v0.3.40 or earlier), that block is stripped
// and any #openpak-off# lines are restored before saving.
static bool backup_original_once(const char *path, char *err, int errlen) {
    char bak[384];
    snprintf(bak, sizeof(bak), "%s.bak", path);
    if (file_exists(bak)) return true;
    long len = 0;
    char *text = slurp(path, &len);
    if (!text) return true;
    char *stripped = strip_block(text);
    free(text);
    if (!stripped) { snprintf(err, errlen, "out of memory"); return false; }
    char *orig = restore_conflicts(stripped);
    free(stripped);
    if (!orig) { snprintf(err, errlen, "out of memory"); return false; }
    bool ok = true;
    if (!only_whitespace(orig))
        ok = write_atomic(bak, orig, err, errlen);
    free(orig);
    return ok;
}

static bool restore_backup(const char *path, const char *bak, char *err, int errlen) {
    long len = 0;
    char *text = slurp(bak, &len);
    if (!text) { snprintf(err, errlen, "cannot read %s", bak); return false; }
    bool ok = write_atomic(path, text, err, errlen);
    free(text);
    if (!ok) return false;
    remove_file(bak);
    return true;
}

static char *build_block(const char *ip, char *err, int errlen) {
    int rc = 0;
    openpak_rule *rules = effective_rules(openpak_active_policy(), &rc);
    if (!rules) { snprintf(err, errlen, "out of memory"); return NULL; }
    size_t cap = 512 + (size_t)rc * (OPENPAK_HOST_MAX + OPENPAK_ADDR_MAX + 4);
    char *out = malloc(cap);
    if (!out) { free(rules); snprintf(err, errlen, "out of memory"); return NULL; }
    int n = snprintf(out, cap, "%s\n", OPENPAK_BEGIN);
    for (int h = 0; h < rc && n > 0 && (size_t)n < cap; h++)
        n += snprintf(out + n, cap - (size_t)n, "%s %s\n",
                      rules[h].address[0] ? rules[h].address : ip, rules[h].host);
    free(rules);
    if (n > 0 && (size_t)n < cap) snprintf(out + n, cap - (size_t)n, "%s\n", OPENPAK_END);

    // ams_mitm aborts at boot on a hosts file of 0x8000 bytes or more
    // (dnsmitm_host_redirection.cpp: AMS_ABORT_UNLESS(hosts_size < 0x8000)), and a
    // console that fatals before the menu can only be fixed from a PC. Refuse here
    // instead, before anything is written, so the files on the card stay as they were.
    if (strlen(out) >= HOSTS_FILE_MAX) {
        snprintf(err, errlen, "hosts file would be %zu bytes; Atmosphere refuses %d or more",
                 strlen(out), HOSTS_FILE_MAX);
        free(out);
        return NULL;
    }
    return out;
}

openpak_mmc_target openpak_detected_mmc_target(void) {
#ifdef OQB_UPDATER
    // OQB: hosts_files ya es solo el de la NAND elegida (oqb_set_lado).
    return OPENPAK_MMC_BOTH;
#else
    bool has[2] = { false, false };
    for (int i = 0; i < hosts_files_count && i < 2; i++) {
        long len = 0;
        char *text = slurp(hosts_path(i), &len);
        if (!text) continue;
        has[i] = strstr(text, OPENPAK_BEGIN) != NULL;
        free(text);
    }
    if (has[1] && !has[0]) return OPENPAK_MMC_EMUMMC;
    if (has[0] && !has[1]) return OPENPAK_MMC_SYSMMC;
    return OPENPAK_MMC_BOTH;
#endif
}

bool openpak_enabled(void) {
    for (int i = 0; i < hosts_files_count; i++) {
        long len = 0;
        char *text = slurp(hosts_path(i), &len);
        if (!text) continue;
        bool found = strstr(text, OPENPAK_BEGIN) != NULL;
        free(text);
        if (found) return true;
    }
    return false;
}

// Restore a single hosts file (and any parked extras for its MMC side) when the user switches
// from Both -> emuMMC-only or sysMMC-only so the unselected side goes cleanly back to stock.
static bool clean_unselected_slot(int i, char *err, int errlen) {
    char path[320], bak[384];
    snprintf(path, sizeof(path), "%s%s", openpak_root, hosts_files[i]);
    snprintf(bak, sizeof(bak), "%s.bak", path);
    if (file_exists(bak)) {
        return restore_backup(path, bak, err, errlen);
    }
    long len = 0;
    char *text = slurp(path, &len);
    if (!text) return true;
    if (!strstr(text, OPENPAK_BEGIN)) { free(text); return true; }
    char *stripped = strip_block(text);
    free(text);
    if (!stripped) { snprintf(err, errlen, "out of memory"); return false; }
    char *base = restore_conflicts(stripped);
    free(stripped);
    if (!base) { snprintf(err, errlen, "out of memory"); return false; }
    if (only_whitespace(base)) {
        free(base);
        remove_file(path);
        return true;
    }
    bool ok = write_atomic(path, base, err, errlen);
    free(base);
    return ok;
}

bool openpak_enable(const char *ip, char *err, int errlen) {
    char *block = build_block(ip, err, errlen);
    if (!block) return false;

    ensure_hosts_dir();

    // Clean up any unselected hosts slot if switching from Both -> single MMC target.
    for (int i = 0; i < hosts_files_count; i++) {
        if (!hosts_slot_selected(i, g_mmc_target)) {
            if (!clean_unselected_slot(i, err, errlen)) { free(block); return false; }
        }
    }

    // Back up every pre-existing hosts file on the selected target before replacing anything,
    // so a failure never leaves a half-configured SD card or loses the user's original rules.
    for (int i = 0; i < hosts_files_count; i++) {
        if (!hosts_slot_selected(i, g_mmc_target)) continue;
        char path[320];
        snprintf(path, sizeof(path), "%s%s", openpak_root, hosts_files[i]);
        if (!backup_original_once(path, err, errlen)) { free(block); return false; }
    }
    char extras[32][64];
    int nextras = collect_extra_hosts_for(extras, 32, false, g_mmc_target);
    for (int i = 0; i < nextras; i++) {
        char path[384];
        snprintf(path, sizeof(path), "%s/atmosphere/hosts/%s", openpak_root, extras[i]);
        if (!backup_original_once(path, err, errlen)) { free(block); return false; }
    }

    for (int i = 0; i < hosts_files_count; i++) {
        if (!hosts_slot_selected(i, g_mmc_target)) continue;
        char path[320];
        snprintf(path, sizeof(path), "%s%s", openpak_root, hosts_files[i]);
        if (!write_atomic(path, block, err, errlen)) { free(block); return false; }
    }
    free(block);

    for (int i = 0; i < nextras; i++) {
        char path[384];
        snprintf(path, sizeof(path), "%s/atmosphere/hosts/%s", openpak_root, extras[i]);
        if (!remove_file(path)) { snprintf(err, errlen, "cannot park %s", path); return false; }
    }

    // What was just installed, so the next launch can tell whether openpak.org has moved on.
    // Best effort: without the record the installed set is read back from the hosts block.
    char digest[65], e2[96];
    openpak_pending_digest(ip, digest);
    char path[320];
    snprintf(path, sizeof(path), "%s%s", openpak_root, OPENPAK_DIGEST_RECORD);
    openpak_write_file_atomic(path, digest, strlen(digest), e2, sizeof(e2));
    return true;
}

bool openpak_disable(char *err, int errlen) {
    char record[320];
    snprintf(record, sizeof(record), "%s%s", openpak_root, OPENPAK_DIGEST_RECORD);
    remove_file(record);

    for (int i = 0; i < hosts_files_count; i++) {
        char path[320], bak[384];
        snprintf(path, sizeof(path), "%s%s", openpak_root, hosts_files[i]);
        snprintf(bak, sizeof(bak), "%s.bak", path);
        if (file_exists(bak)) {
            if (!restore_backup(path, bak, err, errlen)) return false;
            continue;
        }
        // No .bak: either there was no pre-existing file, or this console was enabled by
        // an older patcher that edited the file in place. Strip our block and undo any
        // legacy #openpak-off# prefixes; remove the file if nothing else remains.
        long len = 0;
        char *text = slurp(path, &len);
        if (!text) continue;
        char *stripped = strip_block(text);
        free(text);
        if (!stripped) { snprintf(err, errlen, "out of memory"); return false; }
        char *base = restore_conflicts(stripped);
        free(stripped);
        if (!base) { snprintf(err, errlen, "out of memory"); return false; }
        if (only_whitespace(base)) {
            free(base);
            remove_file(path);
            continue;
        }
        bool ok = write_atomic(path, base, err, errlen);
        free(base);
        if (!ok) return false;
    }

    char backups[32][64];
    int nbackups = collect_extra_hosts(backups, 32, true);
    for (int i = 0; i < nbackups; i++) {
        char bak[384], orig[384];
        snprintf(bak, sizeof(bak), "%s/atmosphere/hosts/%s", openpak_root, backups[i]);
        size_t nl = strlen(backups[i]);
        snprintf(orig, sizeof(orig), "%s/atmosphere/hosts/%.*s", openpak_root, (int)(nl - 4), backups[i]);
        if (!restore_backup(orig, bak, err, errlen)) return false;
    }
    return true;
}

void openpak_pending_digest(const char *ip, char out[65]) {
    int n = 0;
    openpak_rule *rules = effective_rules(openpak_active_policy(), &n);
    if (!rules) { out[0] = '\0'; return; }
    openpak_policy p = {rules, n, 0, OPENPAK_SOURCE_BUILTIN, ""};
    openpak_policy_digest(&p, ip, out);
    free(rules);
}

// The installed block read back as rules: the address on the first line is the server's,
// any other address is an override. Only for an install made before the digest was recorded.
static bool digest_of_block(char out[65]) {
    for (int i = 0; i < hosts_files_count; i++) {
        long len = 0;
        char *text = slurp(hosts_path(i), &len);
        const char *begin = text ? strstr(text, OPENPAK_BEGIN) : NULL;
        const char *end = begin ? strstr(begin, OPENPAK_END) : NULL;
        if (!end) { free(text); continue; }
        openpak_rule *rules = calloc(OPENPAK_RULES_MAX * 2, sizeof(*rules));
        int count = 0;
        char server[OPENPAK_ADDR_MAX] = "";
        for (const char *p = strchr(begin, '\n'); rules && p && p < end && count < OPENPAK_RULES_MAX * 2; p = strchr(p + 1, '\n')) {
            char addr[OPENPAK_ADDR_MAX], host[OPENPAK_HOST_MAX];
            if (sscanf(p + 1, "%45s %159s", addr, host) != 2 || addr[0] == '#') continue;
            if (!server[0]) snprintf(server, sizeof(server), "%s", addr);
            snprintf(rules[count].host, OPENPAK_HOST_MAX, "%s", host);
            snprintf(rules[count].address, OPENPAK_ADDR_MAX, "%s", strcmp(addr, server) ? addr : "");
            count++;
        }
        free(text);
        if (!rules) return false;
        openpak_policy p = {rules, count, 0, OPENPAK_SOURCE_BUILTIN, ""};
        openpak_policy_digest(&p, server, out);
        free(rules);
        return true;
    }
    return false;
}

bool openpak_installed_digest(char out[65]) {
    if (!openpak_enabled()) return false;
    char path[320];
    snprintf(path, sizeof(path), "%s%s", openpak_root, OPENPAK_DIGEST_RECORD);
    size_t len = 0;
    char *rec = openpak_read_file(path, 256, &len);
    if (rec && len >= 64) {
        memcpy(out, rec, 64);
        out[64] = '\0';
        free(rec);
        return true;
    }
    free(rec);
    return digest_of_block(out);
}

bool openpak_hosts_match(const char *ip) {
    openpak_mmc_target active_target = openpak_enabled() ? openpak_detected_mmc_target() : g_mmc_target;
    char extra[1][64], err[128];
    if (collect_extra_hosts_for(extra, 1, false, active_target)) return false;
    char *block = build_block(ip, err, sizeof(err));
    if (!block) return false;
    bool ok = true;
    for (int i = 0; i < hosts_files_count && ok; i++) {
        if (!hosts_slot_selected(i, active_target)) continue;
        long len = 0;
        char *text = slurp(hosts_path(i), &len);
        ok = text && (size_t)len == strlen(block) && !memcmp(block, text, len);
        free(text);
    }
    free(block);
    return ok;
}
