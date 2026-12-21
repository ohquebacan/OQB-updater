// SPDX-License-Identifier: AGPL-3.0-only
// Save Data Cloud: the hekate side of the FS key-seed-package key swap. See ksp.h and
// docs/save-data-cloud.md; the hekate behaviour cited here is v6.5.4 (bootloader/hos/pkg2.c,
// pkg2_ini_kippatch.c, bdk/utils/ini.c).
#include "ksp.h"
#include "boot_path.h"

#include <ctype.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#ifdef __SWITCH__
#include <switch.h>
static void ksp_sha256(uint8_t out[32], const void *data, size_t n) {
    sha256CalculateHash(out, data, n);
}
static bool ksp_aes128_ctr(const uint8_t key[16], const uint8_t iv[16],
                           uint8_t *dst, const uint8_t *src, size_t n) {
    Aes128CtrContext ctx;
    aes128CtrContextCreate(&ctx, key, iv);
    aes128CtrCrypt(&ctx, dst, src, n);
    return true;
}
#else
#include <openssl/evp.h>
#include <openssl/sha.h>
static void ksp_sha256(uint8_t out[32], const void *data, size_t n) {
    SHA256((const unsigned char *)data, n, out);
}
static bool ksp_aes128_ctr(const uint8_t key[16], const uint8_t iv[16],
                           uint8_t *dst, const uint8_t *src, size_t n) {
    if (n > (size_t)INT_MAX) return false;
    EVP_CIPHER_CTX *ctx = EVP_CIPHER_CTX_new();
    if (!ctx) return false;
    int outl = 0;
    bool ok = EVP_DecryptInit_ex(ctx, EVP_aes_128_ctr(), NULL, key, iv) == 1 &&
              EVP_DecryptUpdate(ctx, dst, &outl, src, (int)n) == 1 &&
              (size_t)outl == n;
    EVP_CIPHER_CTX_free(ctx);
    return ok;
}
#endif

#ifdef OPENPAK_HOST_TEST
char openpak_test_ksp_hash[17];
#endif

// OpenPak's KeySeedPackage-signing public modulus (e = 65537); the saves server holds the private
// half. SHA-256 fc53edd13cffb435f3b5e66c915b04260637b411f103429c1a0cd4d4eaf601be.
const uint8_t openpak_ksp_openpak[256] = {
    0xb9,0xf3,0xed,0xe7,0x09,0x3f,0x7a,0xf3,0x2e,0xfa,0xa8,0xb1,0x81,0x27,0x96,0xc6,
    0x8a,0x10,0x98,0x59,0xce,0x30,0x9c,0x98,0x07,0x94,0x4a,0x81,0xed,0xc7,0xf3,0xe6,
    0x8e,0xe4,0x0c,0xf9,0x3f,0x31,0xcc,0x9e,0x0a,0xea,0x7a,0xb6,0x59,0x25,0x6b,0xe0,
    0x2b,0x51,0xde,0xcb,0xc1,0x63,0xa9,0x30,0x93,0x25,0x6b,0x90,0x6a,0x0e,0x5c,0xed,
    0xc4,0x11,0x2b,0x2d,0xc4,0x9f,0x9a,0xb5,0xb0,0x86,0x3c,0x77,0xb1,0x95,0x16,0xfb,
    0x6e,0x3c,0xc9,0x05,0xc1,0xca,0x52,0x42,0x3f,0x50,0xfb,0xfe,0xf3,0xe7,0xa5,0x80,
    0x83,0xf6,0x05,0xdc,0xd6,0xb5,0x6f,0xc8,0x75,0xc9,0x80,0xac,0xf2,0x45,0x69,0xce,
    0xbf,0x7f,0x69,0x4a,0x33,0x7b,0x01,0xfc,0xa2,0x9d,0x61,0x58,0x0c,0x23,0xf0,0xda,
    0xbf,0x05,0x01,0x01,0xee,0x6d,0x1e,0x9c,0xb8,0xc8,0xf0,0x57,0x88,0x61,0xd7,0x11,
    0x1f,0x73,0x0a,0x12,0x80,0x29,0x1a,0x33,0xc5,0x8c,0xd8,0x25,0xfb,0x83,0x84,0xe7,
    0xca,0x58,0xab,0xbb,0x04,0xf2,0x07,0x47,0xa8,0x17,0xff,0xb3,0x1f,0xdb,0x9b,0x32,
    0xa1,0x59,0x35,0x8c,0xc5,0xa1,0x1c,0xce,0xf0,0x2f,0xea,0x5e,0x07,0x1b,0xc0,0xa8,
    0x78,0x28,0x9e,0xb8,0xc5,0xf5,0x79,0x5e,0xa5,0x4d,0xc1,0x55,0x53,0x5e,0xb2,0x08,
    0xeb,0x54,0x88,0x49,0x71,0x8a,0x67,0x32,0x27,0x09,0xe9,0xa0,0xf5,0x6e,0xa6,0x5a,
    0xf4,0xf3,0x0a,0x1a,0x90,0x36,0xaf,0x60,0x01,0xe6,0x88,0xe6,0xea,0x2a,0x55,0xaa,
    0xaa,0x1d,0xb8,0xe0,0x6e,0xcb,0x6b,0x11,0x32,0xfa,0x16,0xb4,0x77,0x49,0x53,0x9f,
};

#define MAX_FILE 65536
// hekate reads both files with f_gets(lbuf, 512): 511 bytes with the '\n' (FatFs drops '\r').
// A longer line is read as two, so a file with one is not what hekate sees.
#define MAX_LINE 510
// hekate allocates 16 patch sets per KIP and writes a NULL terminator after the last; FS 23.0.x
// has one built in (nogc). Every run of same-named lines in a matching section is one more.
#define MAX_SETS 15
#define BUILTIN_SETS 1

// Supported FS KIPs: hekate KIP ID (first 8 bytes of SHA-256) and .rodata offset of the retail
// KeySeedPackage signing modulus (four 0x40-byte chunks: base + c * 0x40).
static const struct ksp_target ksp_targets[] = {
    {"34383ee799926340", 0x5550},   // 23.0.x FAT
    {"fdaf163288e10805", 0x5550},   // 23.0.x exFAT
    {"01ed6b874c1fef41", 0x5550},   // 23.5.0 FAT
    {"7b902837f2002749", 0x5550},   // 23.5.0 exFAT
    {"f4800749fa5f1188", 0x5550},   // 23.6.0 FAT
    {"18a5c20aca04ad0c", 0x5550},   // 23.6.0 exFAT
};
#define KSP_TARGET_COUNT ((int)(sizeof(ksp_targets) / sizeof(ksp_targets[0])))

static const char marker[] = "# OpenPak Save Data Cloud";
static const char patch_line[] = "." OPENPAK_KSP_PATCH "=";

bool openpak_ksp_firmware(const char *v) {
    return v && (!strcmp(v, "23.0.0") || !strcmp(v, "23.0.1") || !strcmp(v, "23.5.0") || !strcmp(v, "23.6.0"));
}

typedef struct { size_t at, end, next; } line_t;   // [at,end): the text, no "\r\n"; next: the line after

static int split(const uint8_t *s, size_t n, line_t **out) {
    size_t count = 1;
    for (size_t i = 0; i < n; ++i) count += s[i] == '\n';
    line_t *l = malloc(count * sizeof(*l));
    if (!l) return -1;
    size_t k = 0;
    for (size_t i = 0; i < n;) {
        size_t e = i;
        while (e < n && s[e] != '\n') ++e;
        size_t next = e < n ? e + 1 : e, end = e;
        if (end > i && s[end - 1] == '\r') --end;
        l[k++] = (line_t){i, end, next};
        i = next;
    }
    *out = l;
    return (int)k;
}

static bool text(const uint8_t *s, size_t n) { return n <= MAX_FILE && (!n || !memchr(s, 0, n)); }
static size_t lead(const uint8_t *s, line_t l) {
    size_t i = l.at;
    while (i < l.end && (s[i] == ' ' || s[i] == '\t')) ++i;
    return i;
}
static bool begins(const uint8_t *s, size_t at, size_t end, const char *p) {
    size_t pl = strlen(p);
    return end - at >= pl && !memcmp(s + at, p, pl);
}
static const char *eol_of(const uint8_t *s, size_t n) {
    const uint8_t *nl = n ? memchr(s, '\n', n) : NULL;
    return nl && nl > s && nl[-1] == '\r' ? "\r\n" : "\n";
}

// A section header as hekate's parsers see one: '[' in column 0.
static bool header(const uint8_t *s, line_t l) { return l.end - l.at >= 2 && s[l.at] == '['; }
// [FS:<one of our hashes>] — index into targets, or -1 for anything else.
static int fs_header(const uint8_t *s, line_t l, const struct ksp_target *targets, int target_count) {
    if (l.end - l.at != 21 || memcmp(s + l.at, "[FS:", 4) || s[l.at + 20] != ']') return -1;
    for (int h = 0; h < target_count; ++h)
        if (!strncasecmp((const char *)s + l.at + 4, targets[h].hash, 16)) return h;
    return -1;
}
static bool ours(const uint8_t *s, line_t l) {
    size_t a = lead(s, l);
    return begins(s, a, l.end, patch_line) || begins(s, a, l.end, marker);
}

typedef struct { uint8_t *b; size_t n, cap; bool bad; } buf_t;
static void put(buf_t *o, const void *p, size_t n) {
    if (o->bad) return;
    if (o->n + n > o->cap) {
        size_t cap = (o->n + n) * 2 + 256;
        uint8_t *b = realloc(o->b, cap);
        if (!b) { o->bad = true; return; }
        o->b = b; o->cap = cap;
    }
    memcpy(o->b + o->n, p, n); o->n += n;
}
static void puts_(buf_t *o, const char *p) { put(o, p, strlen(p)); }
static void hex(buf_t *o, const uint8_t *p, size_t n) {
    char h[3];
    for (size_t i = 0; i < n; ++i) { snprintf(h, sizeof(h), "%02X", p[i]); put(o, h, 2); }
}
static int finish(buf_t *o, const uint8_t *s, size_t n, uint8_t **out, size_t *out_size) {
    if (o->bad) { free(o->b); return -2; }
    if (o->n == n && (!n || !memcmp(o->b, s, n))) { free(o->b); return 0; }
    *out = o->b ? o->b : malloc(1);
    if (!*out) return -2;
    *out_size = o->n;
    return 1;
}

int openpak_ksp_patches_build_for(const uint8_t *s, size_t n, bool enable,
                                  const uint8_t *retail_modulus,
                                  const struct ksp_target *targets, int target_count,
                                  uint8_t **out, size_t *out_size) {
    if (!targets || target_count <= 0) return -1;
    if (enable && !retail_modulus) return -3;
    for (int f = 0; f < target_count; ++f)
        if (!targets[f].hash || strlen(targets[f].hash) != 16) return -1;
    if (!s) n = 0;
    if (!text(s, n)) return -1;
    line_t *l = NULL;
    int count = split(s, n, &l);
    if (count < 0) return -2;
    bool *drop = calloc((size_t)count + 1, sizeof(bool));
    if (!drop) { free(l); return -2; }
    int result = -1;
    for (int i = 0; i < count; ++i) {
        if (l[i].end - l[i].at > MAX_LINE) goto done;
        drop[i] = ours(s, l[i]);
    }
    // A header of ours goes with our lines, unless something else still patches under it.
    for (int i = 0; i < count; ++i) {
        if (fs_header(s, l[i], targets, target_count) < 0) continue;
        bool had = false, other = false;
        for (int j = i + 1; j < count && !header(s, l[j]); ++j) {
            if (drop[j]) had |= begins(s, lead(s, l[j]), l[j].end, patch_line);
            else other |= l[j].end > l[j].at && s[l[j].at] == '.';
        }
        drop[i] = had && !other;
    }
    buf_t o = {0};
    for (int i = 0; i < count; ++i)
        if (!drop[i]) put(&o, s + l[i].at, l[i].next - l[i].at);
    if (enable) {
        // What hekate will build for each FS: one set per run of same-named lines, per section.
        int *runs = calloc((size_t)target_count, sizeof(int));
        if (!runs) { free(o.b); result = -2; goto done; }
        int h = -1;
        size_t name = 0, name_len = 0;
        bool named = false;
        for (int i = 0; i < count; ++i) {
            if (drop[i]) continue;
            if (header(s, l[i])) { h = fs_header(s, l[i], targets, target_count); named = false; continue; }
            if (h < 0 || l[i].end == l[i].at || s[l[i].at] != '.') continue;
            size_t e = l[i].at + 1;
            while (e < l[i].end && s[e] != '=') ++e;
            size_t len = e - l[i].at - 1;
            if (!named || len != name_len || memcmp(s + name, s + l[i].at + 1, len)) ++runs[h];
            name = l[i].at + 1; name_len = len; named = true;
        }
        bool overflow = false;
        for (int f = 0; f < target_count; ++f)
            if (BUILTIN_SETS + runs[f] + 1 > MAX_SETS) overflow = true;
        free(runs);
        if (overflow) { free(o.b); goto done; }
        const char *eol = eol_of(s, n);
        if (o.n && o.b[o.n - 1] != '\n') puts_(&o, eol);
        puts_(&o, marker); puts_(&o, " (openpak.nro): firmware 23.0.x/23.5.0/23.6.0 FS trusts OpenPak's save transfer key."); puts_(&o, eol);
        puts_(&o, marker); puts_(&o, ": undo by selecting Nintendo in OpenPak, or delete these lines and every "
                              "kip1patch=" OPENPAK_KSP_PATCH " in bootloader/hekate_ipl.ini."); puts_(&o, eol);
        for (int f = 0; f < target_count; ++f) {
            puts_(&o, "[FS:"); puts_(&o, targets[f].hash); puts_(&o, "]"); puts_(&o, eol);
            for (int c = 0; c < 4; ++c) {
                char head[40];
                snprintf(head, sizeof(head), "%s1:0x%04X:0x40:", patch_line, (unsigned)(targets[f].base + (uint32_t)c * 0x40u));
                puts_(&o, head);
                hex(&o, retail_modulus + c * 0x40, 0x40); puts_(&o, ",");
                hex(&o, openpak_ksp_openpak + c * 0x40, 0x40); puts_(&o, eol);
            }
        }
        puts_(&o, marker); puts_(&o, " ends here."); puts_(&o, eol);
    }
    result = finish(&o, s, n, out, out_size);
done:
    free(l); free(drop);
    return result;
}

int openpak_ksp_patches_build(const uint8_t *s, size_t n, bool enable, const uint8_t *retail_modulus, uint8_t **out, size_t *out_size) {
    return openpak_ksp_patches_build_for(s, n, enable, retail_modulus, ksp_targets, KSP_TARGET_COUNT, out, out_size);
}

// key=value in column 0, as hekate's ini_parse splits it: the key is everything before '='.
static bool key_is(const uint8_t *s, line_t l, const char *key, size_t *value) {
    size_t kl = strlen(key);
    if (l.end - l.at <= kl || memcmp(s + l.at, key, kl) || s[l.at + kl] != '=') return false;
    *value = l.at + kl + 1;
    return true;
}
static long number(const uint8_t *s, size_t at, size_t end) {   // atoi
    char v[24];
    size_t n = end - at < sizeof(v) - 1 ? end - at : sizeof(v) - 1;
    memcpy(v, s + at, n); v[n] = 0;
    return atol(v);
}
// hekate's kip1patch list: comma separated, case-insensitive, blanks trimmed.
static bool token(const uint8_t *s, size_t at, size_t end, size_t *t, size_t *te) {
    while (at < end && (s[at] == ' ' || s[at] == '\t')) ++at;
    size_t e = end;
    while (e > at && (s[e - 1] == ' ' || s[e - 1] == '\t')) --e;
    *t = at; *te = e;
    return e - at == strlen(OPENPAK_KSP_PATCH) && !strncasecmp((const char *)s + at, OPENPAK_KSP_PATCH, e - at);
}
static bool requests(const uint8_t *s, line_t l) {
    size_t v, t, te;
    if (!key_is(s, l, "kip1patch", &v)) return false;
    for (size_t a = v; a <= l.end;) {
        size_t e = a;
        while (e < l.end && s[e] != ',') ++e;
        if (token(s, a, e, &t, &te)) return true;
        a = e + 1;
    }
    return false;
}
// What ends a launch entry's keys for hekate: a blank line, a comment, a caption or a section.
static bool ends_entry(const uint8_t *s, line_t l) {
    return l.end == l.at || s[l.at] == '#' || s[l.at] == '{' || s[l.at] == '[';
}

static int boot_edit(const uint8_t *s, size_t n, bool enable, bool emummc, bool emummc_enabled, bool hoc,
                           uint8_t **out, size_t *out_size) {
    if (!s) n = 0;
    if (!text(s, n)) return -1;
    line_t *l = NULL;
    int count = split(s, n, &l);
    if (count < 0) return -2;
    char *after = calloc((size_t)count + 1, 1);      // enable: kip1patch goes after this line
    if (!after) { free(l); return -2; }
    bool found = false;
    // Do not leave an explicit user reference dangling when hoc.kip is parked.
    if (hoc) for (int i = 0; i < count; ++i) {
        size_t v;
        if (!key_is(s, l[i], "kip1", &v)) continue;
        if (v < l[i].end && s[v] == '/') ++v;
        const char *path = "atmosphere/kips/hoc.kip";
        if (l[i].end-v >= strlen(path) && !strncasecmp((const char *)s+v, path, strlen(path))) {
            free(l); free(after); return -1;
        }
    }
    if (enable) {
        for (int i = 0; i < count; ++i) {
            if (!header(s, l[i]) || (l[i].end - l[i].at == 8 && !memcmp(s + l[i].at, "[config]", 8))) continue;
            int pkg3 = -1;
            bool sysmmc = false, force_emu = false, stock = false, asked = false;
            for (int j = i + 1; j < count && !ends_entry(s, l[j]); ++j) {
                size_t v;
                if ((key_is(s, l[j], "pkg3", &v) || key_is(s, l[j], "fss0", &v)) &&
                    (boot_package_path(s + v, l[j].end - v, false) || boot_package_path(s + v, l[j].end - v, true)))
                    pkg3 = j;
                else if (key_is(s, l[j], "emummc_force_disable", &v)) sysmmc = number(s, v, l[j].end) != 0;
                else if (key_is(s, l[j], "emummcforce", &v)) force_emu = number(s, v, l[j].end) != 0;
                else if (key_is(s, l[j], "stock", &v)) stock = number(s, v, l[j].end) != 0;
                if (!hoc) asked |= requests(s, l[j]);
            }
            // A stock entry is the way back to Nintendo: its FS stays as Nintendo shipped it.
            // emummc_force_disable=1 always boots sysMMC; emummcforce=1 only boots emuMMC
            // (and never falls back to sysMMC); an entry with neither follows emummc.ini.
            if (pkg3 < 0 || stock) continue;
            if (emummc ? (sysmmc || !emummc_enabled) : (force_emu || (!sysmmc && emummc_enabled))) continue;
            found = true;
            if (!asked) after[pkg3] = 1;
        }
        if (!found) { free(l); free(after); return -1; }
    }
    buf_t o = {0};
    const char *eol = eol_of(s, n);
    for (int i = 0; i < count; ++i) {
        if (!enable && requests(s, l[i])) {
            // Keep any other patch on the line; drop the line if ours was all it asked for.
            size_t v = l[i].end, t, te;
            key_is(s, l[i], "kip1patch", &v);
            buf_t keep = {0};
            for (size_t a = v; a <= l[i].end;) {
                size_t e = a;
                while (e < l[i].end && s[e] != ',') ++e;
                if (!token(s, a, e, &t, &te) && te > t) { if (keep.n) puts_(&keep, ","); put(&keep, s + t, te - t); }
                a = e + 1;
            }
            if (keep.bad) { free(keep.b); free(o.b); free(l); free(after); return -2; }
            if (keep.n) {
                put(&o, s + l[i].at, v - l[i].at); put(&o, keep.b, keep.n); put(&o, s + l[i].end, l[i].next - l[i].end);
            }
            free(keep.b);
            continue;
        }
        put(&o, s + l[i].at, l[i].next - l[i].at);
        if (after[i]) {
            bool last = l[i].next == l[i].end;      // no newline after the pkg3 line
            const char *le = l[i].next - l[i].end == 2 ? "\r\n" : eol;
            if (last) puts_(&o, le);
            // Hekate merges KIPs in order. An empty private wildcard also
            // permits boot after manual recovery removes the Loader.
            puts_(&o, hoc ? "kip1=switch/openpak/system/hoc/boot/*" : "kip1patch=" OPENPAK_KSP_PATCH);
            if (!last) puts_(&o, le);
        }
    }
    free(l); free(after);
    return finish(&o, s, n, out, out_size);
}

int openpak_ksp_boot_build(const uint8_t *s, size_t n, bool enable, bool emummc, bool emummc_enabled,
                           uint8_t **out, size_t *out_size) {
    return boot_edit(s, n, enable, emummc, emummc_enabled, false, out, out_size);
}

int openpak_hoc_boot_build(const uint8_t *s, size_t n, bool emummc, bool emummc_enabled,
                           uint8_t **out, size_t *out_size) {
    return boot_edit(s, n, true, emummc, emummc_enabled, true, out, out_size);
}

bool openpak_ksp_emummc_enabled(const uint8_t *s, size_t n) {
    if (!s || !text(s, n)) return false;
    line_t *l = NULL;
    int count = split(s, n, &l);
    if (count < 0) return false;
    bool in = false, enabled = false;
    for (int i = 0; i < count; ++i) {
        size_t v;
        if (header(s, l[i])) in = l[i].end - l[i].at >= 8 && !memcmp(s + l[i].at, "[emummc]", 8);
        else if (in && key_is(s, l[i], "enabled", &v)) enabled = number(s, v, l[i].end) != 0;
    }
    free(l);
    return enabled;
}

size_t openpak_ksp_describe(const uint8_t *a, size_t an, const uint8_t *b, size_t bn, char *out, size_t len) {
    if (!len) return 0;
    out[0] = 0;
    line_t *la = NULL, *lb = NULL;
    int ca = a ? split(a, an, &la) : 0, cb = b ? split(b, bn, &lb) : 0;
    bool *used = cb > 0 ? calloc((size_t)cb, sizeof(bool)) : NULL;
    size_t w = 0;
    if (ca < 0 || cb < 0 || (cb > 0 && !used)) goto done;
    for (int pass = 0; pass < 2; ++pass) {
        int lines = pass ? cb : ca;
        for (int i = 0; i < lines; ++i) {
            line_t x = pass ? lb[i] : la[i];
            const uint8_t *s = pass ? b : a;
            if (!pass) {
                bool matched = false;
                for (int j = 0; j < cb && !matched; ++j)
                    if (!used[j] && lb[j].end - lb[j].at == x.end - x.at && !memcmp(b + lb[j].at, s + x.at, x.end - x.at))
                        used[j] = matched = true;
                if (matched) continue;
            } else if (used[i]) continue;
            if (x.end == x.at && x.next == x.end) continue;      // the empty tail after a final newline
            int k = snprintf(out + w, len - w, "%c %.*s\n", pass ? '+' : '-', (int)(x.end - x.at), (const char *)s + x.at);
            if (k < 0 || (size_t)k >= len - w) { w = len - 1; goto done; }
            w += (size_t)k;
        }
    }
done:
    free(la); free(lb); free(used);
    return w;
}

static uint32_t u32le(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static int ksp_hex_nibble(uint8_t c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static int parse_package2_keys(const uint8_t *buf, size_t len, uint8_t keys[][16], int max_keys) {
    if (!buf || !len || max_keys <= 0) return 0;
    int n = 0;
    for (size_t i = 0; i < len && n < max_keys;) {
        size_t e = i;
        while (e < len && buf[e] != '\n') ++e;
        size_t end = (e > i && buf[e - 1] == '\r') ? e - 1 : e;
        size_t a = i;
        while (a < end && (buf[a] == ' ' || buf[a] == '\t')) ++a;
        while (end > a && (buf[end - 1] == ' ' || buf[end - 1] == '\t')) --end;
        i = (e < len) ? e + 1 : len;
        if (a == end || buf[a] == '#' || buf[a] == ';') continue;
        const uint8_t *eq = memchr(buf + a, '=', end - a);
        if (!eq) continue;
        size_t ke = (size_t)(eq - buf);
        while (ke > a && (buf[ke - 1] == ' ' || buf[ke - 1] == '\t')) --ke;
        size_t v = (size_t)(eq - buf) + 1;
        while (v < end && (buf[v] == ' ' || buf[v] == '\t')) ++v;
        if (ke - a <= 13 || strncasecmp((const char *)buf + a, "package2_key_", 13) != 0) continue;
        bool hex_suffix = true;
        for (size_t p = a + 13; p < ke; ++p)
            if (ksp_hex_nibble(buf[p]) < 0) { hex_suffix = false; break; }
        if (!hex_suffix || end - v != 32) continue;
        bool valid = true;
        uint8_t kbytes[16];
        for (int b = 0; b < 16; ++b) {
            int hi = ksp_hex_nibble(buf[v + (size_t)b * 2]);
            int lo = ksp_hex_nibble(buf[v + (size_t)b * 2 + 1]);
            if (hi < 0 || lo < 0) { valid = false; break; }
            kbytes[b] = (uint8_t)((hi << 4) | lo);
        }
        if (valid) memcpy(keys[n++], kbytes, 16);
    }
    return n;
}

static int blz_decompress(const uint8_t *comp, size_t comp_len, uint8_t **out, size_t *out_len) {
    if (!comp || comp_len < 12) return -4;
    uint32_t comp_size = u32le(comp + comp_len - 12);
    uint32_t init_index = u32le(comp + comp_len - 8);
    uint32_t add_size = u32le(comp + comp_len - 4);
    if (comp_size < 12 || comp_size > comp_len || init_index > comp_size) return -4;
    if (comp_len > 8u * 1024u * 1024u || add_size > 8u * 1024u * 1024u - comp_len) return -4;
    size_t start_off = comp_len - comp_size;
    size_t total = comp_len + add_size;
    uint8_t *ro = malloc(total ? total : 1);
    if (!ro) return -2;
    memcpy(ro, comp, comp_len);
    size_t index = (size_t)comp_size - (size_t)init_index;
    size_t out_index = (size_t)comp_size + (size_t)add_size;
    while (out_index > 0) {
        if (index < 1) { free(ro); return -4; }
        uint8_t control = ro[start_off + (--index)];
        for (int bit = 0; bit < 8 && out_index > 0; ++bit) {
            if (control & (0x80u >> bit)) {
                if (index < 2) { free(ro); return -4; }
                index -= 2;
                uint16_t raw = (uint16_t)ro[start_off + index] |
                               ((uint16_t)ro[start_off + index + 1] << 8);
                size_t seg_off = (size_t)(raw & 0x0FFFu) + 3;
                size_t seg_len = (size_t)((raw >> 12) & 0x0Fu) + 3;
                if (seg_len > out_index) seg_len = out_index;
                for (size_t j = 0; j < seg_len; ++j) {
                    --out_index;
                    if (start_off + out_index + seg_off >= total) { free(ro); return -4; }
                    ro[start_off + out_index] = ro[start_off + out_index + seg_off];
                }
            } else {
                if (index < 1) { free(ro); return -4; }
                ro[start_off + (--out_index)] = ro[start_off + (--index)];
            }
        }
    }
    *out = ro;
    *out_len = total;
    return 0;
}

static int extract_from_ini1(const uint8_t *ini, size_t ini_len,
                             const struct ksp_target *targets, int target_count,
                             uint8_t out_modulus[256]) {
    if (!ini || ini_len < 16 || memcmp(ini, "INI1", 4) != 0) return -3;
    uint32_t declared_size = u32le(ini + 4);
    uint32_t kip_count = u32le(ini + 8);
    if (declared_size <= 16 || declared_size > ini_len ||
        kip_count == 0 || kip_count > 80 || u32le(ini + 12) != 0)
        return -3;

    size_t off = 16;
    for (uint32_t i = 0; i < kip_count; ++i) {
        if (off + 0x100 > declared_size) return -3;
        const uint8_t *kip = ini + off;
        if (memcmp(kip, "KIP1", 4) != 0) return -3;
        uint32_t text_csz = u32le(kip + 0x28);
        uint32_t ro_dsz = u32le(kip + 0x34);
        uint32_t ro_csz = u32le(kip + 0x38);
        uint32_t data_csz = u32le(kip + 0x48);
        if ((uint64_t)text_csz + (uint64_t)ro_csz + (uint64_t)data_csz > declared_size - off - 0x100)
            return -3;
        size_t klen = 0x100 + (size_t)text_csz + (size_t)ro_csz + (size_t)data_csz;

        if (memcmp(kip + 4, "FS\0\0\0\0\0\0\0\0\0\0", 12) == 0) {
            uint8_t digest[32];
            char kip_hex[17];
            ksp_sha256(digest, kip, klen);
            for (int h = 0; h < 8; ++h) snprintf(kip_hex + h * 2, 3, "%02x", digest[h]);

            int match = -1;
            for (int t = 0; t < target_count; ++t) {
                if (targets[t].hash && !strncasecmp(kip_hex, targets[t].hash, 16)) {
                    match = t;
                    break;
                }
            }
            if (match < 0) return -4;

            uint32_t base = targets[match].base;
            if (ro_dsz > 8u * 1024u * 1024u || (uint64_t)base + 256u > ro_dsz) return -4;

            const uint8_t *ro = NULL;
            uint8_t *ro_alloc = NULL;
            size_t ro_len = 0;
            if (kip[0x1F] & 0x02u) {
                int br = blz_decompress(kip + 0x100 + text_csz, ro_csz, &ro_alloc, &ro_len);
                if (br != 0) return br;
                if (ro_len != ro_dsz || ro_len < (size_t)base + 256u) {
                    free(ro_alloc);
                    return -4;
                }
                ro = ro_alloc;
            } else {
                if (ro_csz != ro_dsz || ro_csz < (size_t)base + 256u) return -4;
                ro = kip + 0x100 + text_csz;
            }

            uint8_t cand[256];
            memcpy(cand, ro + base, 256);
            free(ro_alloc);
            if ((cand[0] & 0x80u) == 0 || (cand[255] & 1u) == 0 ||
                memcmp(cand, openpak_ksp_openpak, 256) == 0)
                return -4;
            memcpy(out_modulus, cand, 256);
            return 0;
        }
        off += klen;
    }
    return -3;
}

static int try_extract_pkg2_at(const uint8_t *p, size_t rem,
                               const uint8_t keys[][16], int key_count,
                               const struct ksp_target *targets, int target_count,
                               uint8_t out_modulus[256]) {
    if (!p || rem < 0x200) return -3;
    bool saw_magic = false;
    for (int k = 0; k < key_count; ++k) {
        uint8_t hdr[0x100];
        if (!ksp_aes128_ctr(keys[k], p + 0x100, hdr, p + 0x100, sizeof(hdr))) continue;
        if (memcmp(hdr + 0x50, "PK21", 4) != 0) continue;
        saw_magic = true;

        uint32_t sec0_sz = u32le(hdr + 0x60);
        uint32_t sec1_sz = u32le(hdr + 0x64);
        if (sec0_sz == 0 || sec0_sz > 16u * 1024u * 1024u || sec1_sz > 16u * 1024u * 1024u ||
            (uint64_t)sec0_sz + (uint64_t)sec1_sz > rem - 0x200)
            continue;

        uint8_t hash0[32];
        ksp_sha256(hash0, p + 0x200, sec0_sz);
        if (memcmp(hash0, hdr + 0x80, 32) != 0) continue;

        if (sec1_sz > 0) {
            uint8_t hash1[32];
            ksp_sha256(hash1, p + 0x200 + sec0_sz, sec1_sz);
            if (memcmp(hash1, hdr + 0xA0, 32) != 0) return -3;
            uint8_t *sec1 = malloc(sec1_sz);
            if (!sec1) return -2;
            bool dec1 = ksp_aes128_ctr(keys[k], hdr + 0x20, sec1, p + 0x200 + sec0_sz, sec1_sz);
            int r = dec1 ? extract_from_ini1(sec1, sec1_sz, targets, target_count, out_modulus) : -3;
            free(sec1);
            if (r == 0 || r == -2 || r == -4) return r;
        }

        uint8_t *sec0 = malloc(sec0_sz);
        if (!sec0) return -2;
        if (!ksp_aes128_ctr(keys[k], hdr + 0x10, sec0, p + 0x200, sec0_sz)) {
            free(sec0);
            return -3;
        }
        int found = -3;
        for (size_t at = 0; at + 16 <= sec0_sz; at += 4) {
            if (memcmp(sec0 + at, "INI1", 4) != 0) continue;
            uint32_t declared = u32le(sec0 + at + 4);
            uint32_t kcnt = u32le(sec0 + at + 8);
            if (declared <= 16 || declared > sec0_sz - at || kcnt == 0 || kcnt > 80 ||
                u32le(sec0 + at + 12) != 0)
                continue;
            int r = extract_from_ini1(sec0 + at, sec0_sz - at, targets, target_count, out_modulus);
            if (r == 0 || r == -2 || r == -4) {
                found = r;
                break;
            }
        }
        free(sec0);
        return found;
    }
    return saw_magic ? -3 : -1;
}

int openpak_ksp_extract_modulus_for(const uint8_t *pkg2, size_t pkg2_size,
                                    const uint8_t *prod_keys, size_t keys_size,
                                    const struct ksp_target *targets, int target_count,
                                    uint8_t out_modulus[256]) {
    if (!pkg2 || !prod_keys || !targets || target_count <= 0 || !out_modulus) return -3;
    for (int t = 0; t < target_count; ++t)
        if (!targets[t].hash || strlen(targets[t].hash) != 16) return -3;
    uint8_t keys[64][16];
    int key_count = parse_package2_keys(prod_keys, keys_size, keys, 64);
    if (key_count == 0) return -1;
    int r = try_extract_pkg2_at(pkg2, pkg2_size, keys, key_count, targets, target_count, out_modulus);
    if (r == -1 && pkg2_size >= 0x4200)
        r = try_extract_pkg2_at(pkg2 + 0x4000, pkg2_size - 0x4000, keys, key_count,
                                targets, target_count, out_modulus);
    return r;
}

int openpak_ksp_extract_modulus(const uint8_t *pkg2, size_t pkg2_size,
                                const uint8_t *prod_keys, size_t keys_size,
                                uint8_t out_modulus[256]) {
#ifdef OPENPAK_HOST_TEST
    if (strlen(openpak_test_ksp_hash) == 16) {
        struct ksp_target extra[KSP_TARGET_COUNT + 1];
        for (int i = 0; i < KSP_TARGET_COUNT; ++i) extra[i] = ksp_targets[i];
        extra[KSP_TARGET_COUNT].hash = openpak_test_ksp_hash;
        extra[KSP_TARGET_COUNT].base = 0x5550;
        return openpak_ksp_extract_modulus_for(pkg2, pkg2_size, prod_keys, keys_size,
                                               extra, KSP_TARGET_COUNT + 1, out_modulus);
    }
#endif
    return openpak_ksp_extract_modulus_for(pkg2, pkg2_size, prod_keys, keys_size,
                                           ksp_targets, KSP_TARGET_COUNT, out_modulus);
}
