#!/usr/bin/env python3
"""Dibuja las piezas de la pantalla de reinicio y las guarda en source/oqb_arte.c.
Cada pieza es una mascara de 16 grises comprimida: un byte por tramo, el gris en
los 4 bits altos y el largo menos uno en los bajos.   python3 payload/arte/generar.py"""
import os
from PIL import Image, ImageDraw, ImageFont
A = os.path.dirname(os.path.abspath(__file__)); FU = f'{A}/../../resources/fonts/'
K = 8
piezas, datos = [], bytearray()

def pieza(im, x, y, w, h, avance=0):
    """im: mascara a K aumentos; (x, y) es su esquina respecto al punto de escritura."""
    a = [(p * 15 + 127) // 255 for p in im.resize((w, h), Image.BOX).getdata()]
    off = len(datos); i = 0
    while i < len(a):
        n = 1
        while n < 16 and i + n < len(a) and a[i + n] == a[i]: n += 1
        datos.append(a[i] << 4 | n - 1); i += n
    piezas.append((off, w, h, x, y, avance)); return len(piezas) - 1

def letra(f, c, base):
    x0, y0, x1, y1 = f.getbbox(c, anchor='ls'); x0 = x0 // K; y0 = y0 // K; x1 = -(-x1 // K); y1 = -(-y1 // K)
    w, h = max(1, x1 - x0), max(1, y1 - y0); im = Image.new('L', (w * K, h * K), 0)
    ImageDraw.Draw(im).text((-x0 * K, -y0 * K), c, font=f, fill=255, anchor='ls')
    return pieza(im, x0, y0, w, h, round(f.getlength(c) * 64 / K))

# --- logo, trifuerza y barra
f = ImageFont.truetype(FU + 'BebasNeue-Regular.ttf', 112 * K)
bu, bo = f.getbbox('UPDATER'), f.getbbox('OQB'); alto = bo[3] - bo[1]; ancho = bu[2] - bu[0]; sep = int(112 * .13 * K)
W, H = -(-ancho // K), -(-(2 * alto + sep) // K); im = Image.new('L', (W * K, H * K), 0); d = ImageDraw.Draw(im)
d.text((-bo[0], -bo[1]), 'OQB', font=f, fill=255); d.text((-bu[0], alto + sep - bu[1]), 'UPDATER', font=f, fill=255)
LOGO = pieza(im, 0, 0, W, H)
wo = (bo[2] - bo[0]) / K; tw = min(W - wo - 112 * .13 * 1.6, alto / K / .866); tx = round(wo + (W - wo) / 2 + 3 - tw / 2); ty = round((alto / K - tw * .866) / 2)
TW, TH = int(tw), int(tw * .866) + 1; im = Image.new('L', (TW * K, TH * K), 0); d = ImageDraw.Draw(im); w, h = TW * K, TW * K * .866
for ox, oy in ((0, 0), (-w / 4, h / 2), (w / 4, h / 2)): d.polygon([(w / 2 + ox, oy), (w / 2 + ox - w / 4, oy + h / 2), (w / 2 + ox + w / 4, oy + h / 2)], fill=255)
TRI = pieza(im, tx, ty, TW, TH)
im = Image.new('L', (64 * K, 7 * K), 0); ImageDraw.Draw(im).rounded_rectangle([0, 0, 64 * K - 1, 7 * K - 1], 3.5 * K, fill=255); BARRA = pieza(im, 0, 0, 64, 7)

# --- textos: [titulo, linea, linea, linea] por estado e idioma
T = {
 'APLICANDO': (['Aplicando los cambios', 'No apagues la consola.'], ['Applying the changes', "Don't turn off the console."]),
 'LISTO': (['Todo listo', 'Reiniciando la consola…'], ['All done', 'Restarting the console…']),
 'FALLA_SD': (['No se pudo terminar', 'No se pudo leer la tarjeta SD.', 'Apaga la consola, vuelve a poner', 'la tarjeta y enciende otra vez.'],
              ["Couldn't finish", "The SD card couldn't be read.", 'Turn off the console, put the card', 'back in and turn it on again.']),
 'FALLA_CAMBIO': (['No se pudo terminar', 'Un archivo no se pudo cambiar.', 'Si la consola no arranca, copia', 'el pack a la SD desde la PC.'],
                  ["Couldn't finish", "One file couldn't be replaced.", "If the console doesn't start, copy", 'the pack to the SD card from a PC.']),
 'FALLA_ARRANQUE': (['No se pudo terminar', 'No se encontró cómo arrancar.', 'Apaga la consola y enciéndela', 'con tu payload de siempre.'],
                    ["Couldn't finish", 'No payload was found to start.', 'Turn off the console and start it', 'with your usual payload.']),
 'FALLA_OTRA': (['No se pudo terminar', 'Los cambios no se aplicaron.', 'Mantén pulsado POWER 12 segundos', 'y enciende otra vez.'],
                ["Couldn't finish", 'The changes were not applied.', 'Hold POWER for 12 seconds', 'and turn it on again.']),
}
fuentes = [ImageFont.truetype(FU + 'InstrumentSans-Medium.ttf', t * K) for t in (34, 21)]; indice = [{}, {}]
cadenas = []
for est, idiomas in T.items():
    for ls in idiomas:
        for n in range(4):
            t = ls[n] if n < len(ls) else ''; k = 0 if n == 0 else 1; b = []
            assert fuentes[k].getlength(t) / K < 398, t
            for c in t:
                if c not in indice[k]: indice[k][c] = letra(fuentes[k], c, 0)
                b.append(indice[k][c])
            cadenas.append(b + [0xFF])
assert len(piezas) < 0xFF

# --- el ojo
filas = open(f'{A}/ojo.txt').read().split('\n')[:40]; assert len(filas) == 40 and max(map(len, filas)) <= 89
mono = ImageFont.truetype(f'{A}/JetBrainsMono-Medium.ttf', 15 * K); mono_i = {}
def nivel(f, c, ch):
    """0 azul ... 3 celeste, como en el dibujo elegido."""
    if c < 20 or (f < 6 and not 45 < c < 60): return 1 if f in (18, 19, 20) and 2 < c < 9 or f in (36, 37, 38) and 16 < c < 21 else 0
    if f <= 13: return 3
    if f == 14: return 0 if 43 <= c <= 62 else 3
    if f <= 23 and 40 <= c <= 65: return 2 if ch in '\\/|`' and not 45 <= c <= 61 else 0
    if f <= 16: return 3
    if f == 17: return 2
    if f == 18: return 1
    if 45 <= c <= 61 and f >= 28: return 3 if f <= 31 else 2 if f <= 33 else 1 if f == 34 else 0
    if 31 <= f <= 33 and 76 <= c <= 81: return 2
    return 0
ojo = []
for y in range(40):
    for x in range(89):
        c = filas[y][x] if x < len(filas[y]) else ' '
        if c == ' ': ojo.append(0xFF); continue
        if c not in mono_i:
            im = Image.new('L', (9 * K, 18 * K), 0); dr = ImageDraw.Draw(im); dr.text((4.5 * K, 14 * K), c, font=mono, fill=255, anchor='ms')
            mono_i[c] = (len(mono_i), im)
        ojo.append(mono_i[c][0] | nivel(y, x, c) << 6)
assert len(mono_i) < 63
MONO = len(piezas)
for _, im in mono_i.values(): pieza(im, 0, 0, 9, 18)

def nums(v, por=24): return ',\n\t'.join(', '.join(str(x) for x in v[i:i + por]) for i in range(0, len(v), por))
with open(f'{A}/../source/oqb_arte.c', 'w') as o:
    o.write('// Generado por payload/arte/generar.py: no editar a mano.\n#include "oqb_pantalla.h"\n\n')
    o.write(f'const u8 oqb_datos[] = {{\n\t{nums(list(datos))}\n}};\n\nconst oqb_pieza_t oqb_piezas[] = {{\n')
    o.write(''.join('\t{%d, %d, %d, %d, %d, %d},\n' % p for p in piezas) + f'}};\nconst u32 oqb_n_piezas = {len(piezas)};\nconst u32 oqb_n_datos = {len(datos)};\n')
    o.write(f'const u8 oqb_i_logo = {LOGO}, oqb_i_tri = {TRI}, oqb_i_barra = {BARRA}, oqb_i_mono = {MONO};\n\n// [estado][idioma][linea]\n')
    plano = [x for c in cadenas for x in c]; ini = []; n = 0
    for c in cadenas: ini.append(n); n += len(c)
    o.write(f'const u8 oqb_letras[] = {{\n\t{nums(plano)}\n}};\nconst u16 oqb_textos[OQB_N_TEXTOS][2][4] = {{\n')
    for e in range(len(T)): o.write('\t{' + ', '.join('{' + ', '.join(str(v) for v in ini[e * 8 + l * 4:e * 8 + l * 4 + 4]) + '}' for l in (0, 1)) + '},\n')
    o.write(f'}};\n\nconst u8 oqb_ojo[OQB_OJO_FILAS * OQB_OJO_COLS] = {{\n\t{nums(ojo, 30)}\n}};\n')
print(f'{len(piezas)} piezas, {len(datos)} bytes de dibujo, {len(plano)} de texto, {len(ojo)} del ojo; total ~{len(datos) + len(piezas) * 14 + len(plano) + len(ojo)}')
