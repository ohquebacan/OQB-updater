#!/usr/bin/env python3
"""Prueba la pantalla de reinicio y el orden del arranque en el PC, con el codigo real.
   python3 payload/prueba/prueba.py [carpeta para las imagenes]"""
import os, re, subprocess, sys, tempfile
P = os.path.dirname(os.path.dirname(os.path.abspath(__file__))); T = tempfile.mkdtemp(); SAL = sys.argv[1] if len(sys.argv) > 1 else T
m = open(f'{P}/source/main.c').read()
def func(firma):
    i = m.index(firma); j = m.index('{', i); n = 0
    for k in range(j, len(m)):
        n += {'{': 1, '}': -1}.get(m[k], 0)
        if n == 0: return m[i:k + 1] + '\n'
ipl = func('void ipl_main()'); ipl = 'void arranque()\n{\n\tu32 t[5] = {1, 2, 3, 4, 5};\n' + ipl[ipl.index('	/* Primero los archivos'):ipl.index('	sd_end();')] + '	parada = 1; fin();\n}\n'
c = r'''
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <setjmp.h>
#include <stdarg.h>
#include "oqb_pantalla.h"
#include "gfx.h"
gfx_ctxt_t gfx_ctxt; static u32 *fb;
void gfx_clear_color(u32 c) { for (u32 i = 0; i < 1280 * 720; i++) gfx_ctxt.fb[i] = c; }
typedef int FRESULT; typedef unsigned UINT; enum { FR_OK = 0, FR_NO_FILE = 4, FR_MAL = 1 };
#define FA_READ 1
#define ERR_SD_BOOT_EN 8
#define POWER_OFF_REBOOT 1
typedef struct { int i; } FIL;
struct { u32 errors; bool t210b01, rcm_patched; } h_cfg;
static char nom[16][64], con[16][32]; static int nn, dibujado, reinicio, parada, lanzado, tarde, estados[16], ne; static const char *falla; static jmp_buf salida;
static void fin() { longjmp(salida, 1); }
static int busca(const char *p) { for (int i = 0; i < nn; i++) if (!strcmp(nom[i], p)) return i; return -1; }
static void pon(const char *p, const char *t) { strcpy(nom[nn], p); strcpy(con[nn++], t); }
FRESULT f_stat(const char *p, void *x) { return busca(p) < 0 ? FR_NO_FILE : FR_OK; }
FRESULT f_unlink(const char *p) { tarde += dibujado; nom[busca(p)][0] = 0; return FR_OK; }
FRESULT f_rename(const char *a, const char *b) { tarde += dibujado; if (falla && !strcmp(falla, a)) return FR_MAL; strcpy(nom[busca(a)], b); return FR_OK; }
FRESULT f_open(FIL *f, const char *p, int m) { f->i = busca(p); return f->i < 0 ? FR_NO_FILE : FR_OK; }
FRESULT f_read(FIL *f, void *b, UINT n, UINT *l) { UINT t = strlen(con[f->i]); *l = t < n ? t : n; memcpy(b, con[f->i], *l); return FR_OK; }
#define FA_WRITE 2
#define FA_OPEN_EXISTING 0
static int escrito; static u32 reloj; u32 get_tmr_ms() { return reloj += 1000000000; }
FRESULT f_write(FIL *f, const void *b, UINT n, UINT *l) { escrito++; if (strncmp(nom[f->i], "config/aio-switch-updater/reinicio-tiempos", 42)) tarde++; *l = n; return FR_OK; }
void s_printf(char *b, const char *f, ...) { va_list a; va_start(a, f); vsprintf(b, f, a); va_end(a); }
FRESULT f_close(FIL *f) { return FR_OK; }
void usleep(u32 x) {}
void power_set_state(int x) { reinicio = 1; fin(); }
int launch_payload(const char *p) { lanzado = busca(p) + 1; fin(); return 1; }
static void fondo_() { dibujado = 1; oqb_fondo(); } static void estado_(u32 e, u32 b) { dibujado = 1; estados[ne++] = e * 10 + b; oqb_estado(e, b); }
#define oqb_fondo fondo_
#define oqb_estado estado_
''' + func('FRESULT easy_rename(') + func('static void leer_apariencia()') + func('static void anotar_tiempos(') + ipl + r'''
#undef oqb_fondo
#undef oqb_estado
static int bien, mal; static void ok(int v, const char *q, int n) { if (v) bien++; else { mal++; printf("  MAL %s (%d)\n", q, n); } }
static void guarda(const char *d, const char *n) { char r[512]; snprintf(r, 512, "%s/%s.ppm", d, n); FILE *f = fopen(r, "wb"); fprintf(f, "P6 1280 720 255\n");
	for (int y = 0; y < 720; y++) for (int x = 0; x < 1280; x++) { u32 c = fb[(1279 - x) * 720 + y]; fputc(c >> 16, f); fputc(c >> 8, f); fputc(c, f); } fclose(f); }
static const char *de(const char *p) { int i = busca(p); return i < 0 ? "-" : con[i]; }
int main(int n, char **v) {
	fb = malloc(1280 * 720 * 4); gfx_ctxt = (gfx_ctxt_t){fb, 720, 1280, 720};
	// Las piezas: cada una trae exactamente sus puntos y no se sale de los datos.
	for (u32 i = 0; i < oqb_n_piezas; i++) { u32 t = 0, o = oqb_piezas[i].off, q = (u32)oqb_piezas[i].w * oqb_piezas[i].h; while (t < q && o < oqb_n_datos) t += (oqb_datos[o++] & 15) + 1;
		ok(t == q && o == (i + 1 < oqb_n_piezas ? oqb_piezas[i + 1].off : oqb_n_datos), "pieza", i); }
	// Lo que dice la app: valido, cortado, basura.
	const char *cfg[] = {"", "CCFF0", "FF48B0 es", "FF48B0", "zzzzzz es", "000000 es", "\xff\xff\xff\xff\xff\xff\xff\xff\xff\xff\xff\xff\xff\xff\xff\xff", "ff48b0 es", "00E0D0 en"};
	for (int i = 0; i < 9; i++) { char *b = malloc(strlen(cfg[i]) + 1); memcpy(b, cfg[i], strlen(cfg[i])); oqb_configurar(b, strlen(cfg[i])); free(b); oqb_fondo(); for (int e = 0; e < OQB_N_TEXTOS + 1; e++) oqb_estado(e, 9); ok(1, "", 0); }
	const char *nm[] = {"aplicando", "listo", "falla_sd", "falla_cambio", "falla_arranque", "falla_otra"};
	for (int l = 0; l < 2; l++) { const char *t = l ? "FF48B0 en" : "CCFF00 es"; oqb_configurar(t, 9); for (int e = 0; e < OQB_N_TEXTOS; e++) { char r[64]; sprintf(r, "%s_%s", nm[e], l ? "en" : "es"); gfx_clear_color(0); oqb_fondo(); oqb_estado(e, e ? 3 : 2); guarda(v[1], r); } }
	// El arranque: consola con chip o sin el, con y sin cada archivo, y con fallos.
	const char *ar[] = {"atmosphere/stratosphere.romfs", "atmosphere/package3", "payload.bin"}; char aio[3][64]; for (int i = 0; i < 3; i++) sprintf(aio[i], "%s.aio", ar[i]);
	for (int chip = 0; chip < 3; chip++) for (int hay = 0; hay < 8; hay++) for (int f = -1; f < 3; f++) for (int err = 0; err < 3; err++) for (int pay = 0; pay < 3; pay++) {
		nn = dibujado = reinicio = parada = lanzado = tarde = ne = escrito = 0; const int mide = (hay + pay) & 1; for (u32 i = 0; i < 1280 * 720; i++) fb[i] = 0; memset(&h_cfg, 0, sizeof(h_cfg)); h_cfg.t210b01 = chip == 1; h_cfg.rcm_patched = chip == 2; h_cfg.errors = err == 1 ? 8 : err == 2 ? 4 : 0;
		for (int i = 0; i < 3; i++) { pon(ar[i], "viejo"); if (hay >> i & 1) pon(aio[i], "nuevo"); }
		if (pay & 1) pon("bootloader/update.bin", "hekate"); if (pay & 2) pon("atmosphere/reboot_payload.bin", "otro"); pon("config/aio-switch-updater/reinicio.txt", "CCFF00 es\n"); if (mide) pon("config/aio-switch-updater/reinicio-tiempos.txt", "x");
		falla = f < 0 ? 0 : aio[f]; const int id = chip * 1000 + hay * 100 + (f + 1) * 10 + err;
		if (!setjmp(salida)) arranque();
		const int roto = !err && f >= 0 && (hay >> f & 1) && (f < 2 || chip);
		ok(!tarde, "archivos despues de dibujar", id); ok(escrito == (mide && !err && !roto), "medicion", id);
		for (int i = 0; i < 3; i++) { const int toca = !err && (hay >> i & 1) && i != f && (i < 2 || chip); if (i == f && roto) continue; ok(!strcmp(de(ar[i]), toca ? "nuevo" : "viejo"), ar[i], id); ok((busca(aio[i]) >= 0) == ((hay >> i & 1) && !toca), "sobra .aio", id); }
		ok(err ? parada && !reinicio && !lanzado : chip ? reinicio : pay ? lanzado : parada, "como termina", id);
		if (chip == 1 && !hay && f < 0 && !pay && !err) { u32 *limpio = malloc(1280 * 720 * 4); memcpy(limpio, fb, 1280 * 720 * 4); for (u32 i = 0; i < 1280 * 720; i++) fb[i] = 0; oqb_fondo(); oqb_estado(1, 3); int dif = 0; for (u32 i = 0; i < 1280 * 720; i++) dif += (limpio[i] & 0xFFFFFF) != (fb[i] & 0xFFFFFF); free(limpio); ok(!dif, "queda resto del texto anterior", id); }
		if (err) ok(ne == 1 && estados[0] == (err == 1 ? 20 : 50), "aviso de error", id);
		else ok(estados[0] == (roto ? 30 : 1) && estados[ne - 1] == (!chip && !pay ? 40 : roto ? 30 : 13), "lo que se dice", id);
	}
	printf("%d bien, %d mal\n", bien, mal); return mal != 0;
}
'''
open(f'{T}/p.c', 'w').write(c)
subprocess.run(['clang', '-std=gnu11', '-O1', '-w', '-fsanitize=address,undefined', '-fno-sanitize-recover=all', f'-I{P}/prueba/falso', f'-I{P}/source', f'{T}/p.c', f'{P}/source/oqb_pantalla.c', f'{P}/source/oqb_arte.c', '-o', f'{T}/p'], check=True)
sys.exit(subprocess.run([f'{T}/p', SAL]).returncode)
