/*
 * Pantalla de reinicio de OQB Updater.
 * Copyright (c) 2026 OH! QUE BACAN
 *
 * This program is free software; you can redistribute it and/or modify it
 * under the terms and conditions of the GNU General Public License,
 * version 2, as published by the Free Software Foundation.
 */
#include "oqb_pantalla.h"
#include "gfx.h"

#define ANCHO 1280
#define ALTO  720
// Negro puro: la pantalla ya llega asi y no hay que pintar un millon de puntos.
#define FONDO 0xFF000000
#define X_TEXTO 67

static u32 acento = 0xFFCCFF00;
static u32 idioma = 0;
static bool hay_texto = false;

static u32 mezcla(u32 c, u32 a)
{
	u32 r = 0xFF000000;
	for (u32 i = 0; i < 24; i += 8)
		r |= ((((c >> i) & 0xFF) * a + ((FONDO >> i) & 0xFF) * (15 - a) + 7) / 15) << i;
	return r;
}

// La pantalla es un panel vertical: la fila de memoria es la columna que se ve.
static void punto(int x, int y, u32 color)
{
	if (x >= 0 && y >= 0 && x < ANCHO && y < ALTO)
		gfx_ctxt.fb[(ANCHO - 1 - x) * gfx_ctxt.stride + y] = color;
}

static void pieza(u32 i, int x, int y, u32 color)
{
	if (i >= oqb_n_piezas)
		return;
	const oqb_pieza_t *p = &oqb_piezas[i];
	static u32 tonos[16], de_color = 0;
	if (de_color != color)
	{
		for (u32 a = 0; a < 16; a++)
			tonos[a] = mezcla(color, a);
		de_color = color;
	}

	u32 n = 0, total = (u32)p->w * p->h, cx = 0, cy = 0;
	for (u32 o = p->off; n < total && o < oqb_n_datos; o++)
	{
		u32 a = oqb_datos[o] >> 4;
		for (u32 k = (oqb_datos[o] & 0xF) + 1; k && n < total; k--, n++)
		{
			if (a)
				punto(x + p->x + cx, y + p->y + cy, tonos[a]);
			if (++cx == p->w)
			{
				cx = 0;
				cy++;
			}
		}
	}
}

static void texto(u32 desde, int x, int y, u32 color)
{
	u32 pos = x * 64;
	for (const u8 *c = oqb_letras + desde; *c != 0xFF && *c < oqb_n_piezas; c++)
	{
		pieza(*c, (pos + 32) / 64, y, color);
		pos += oqb_piezas[*c].avance;
	}
}

static int hex(char c)
{
	if (c >= '0' && c <= '9')
		return c - '0';
	if (c >= 'A' && c <= 'F')
		return c - 'A' + 10;
	return -1;
}

void oqb_configurar(const char *txt, u32 largo)
{
	if (largo < 9 || txt[6] != ' ')
		return;
	u32 c = 0;
	for (u32 i = 0; i < 6; i++)
	{
		int v = hex(txt[i]);
		if (v < 0)
			return;
		c = c << 4 | v;
	}
	// Un color casi negro no se veria sobre el fondo.
	if (((c >> 16) & 0xFF) + ((c >> 8) & 0xFF) + (c & 0xFF) >= 150)
		acento = 0xFF000000 | c;
	idioma = !(txt[7] == 'e' && txt[8] == 's');
}

void oqb_fondo()
{
	static const u32 azules[4] = {0xFF2A7DBE, 0xFF35A0D2, 0xFF3BBEDC, 0xFF42E0E8};
	hay_texto = false;
	for (u32 f = 0; f < OQB_OJO_FILAS; f++)
		for (u32 c = 0; c < OQB_OJO_COLS; c++)
		{
			u8 v = oqb_ojo[f * OQB_OJO_COLS + c];
			if (v != 0xFF)
				pieza(oqb_i_mono + (v & 0x3F), 474 + c * 9, f * 18, azules[v >> 6]);
		}
	pieza(oqb_i_logo, X_TEXTO, 206, 0xFFFFFFFF);
	pieza(oqb_i_tri, X_TEXTO, 206, acento);
}

void oqb_estado(u32 estado, u32 barras)
{
	if (estado >= OQB_N_TEXTOS)
		return;
	const u16 *t = oqb_textos[estado][idioma];
	const bool falla = estado >= OQB_FALLA_SD;

	for (int x = X_TEXTO - 4; hay_texto && x < 474; x++)
		for (int y = 415; y < 585; y++)
			punto(x, y, FONDO);
	hay_texto = true;

	texto(t[0], X_TEXTO, 461, falla ? 0xFFFF9E66 : 0xFFFFFFFF);
	for (u32 i = 1; i < 4; i++)
		texto(t[i], X_TEXTO, 498 + (i - 1) * 29, 0xFFAFAFAF);
	for (u32 i = 0; !falla && i < 3; i++)
		pieza(oqb_i_barra, X_TEXTO + i * 76, 531, i < barras ? acento : 0xFF3C3C42);
}
