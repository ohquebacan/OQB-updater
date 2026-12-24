/*
 * Pantalla de reinicio de OQB Updater.
 * Copyright (c) 2026 OH! QUE BACAN
 *
 * This program is free software; you can redistribute it and/or modify it
 * under the terms and conditions of the GNU General Public License,
 * version 2, as published by the Free Software Foundation.
 */
#ifndef _OQB_PANTALLA_H_
#define _OQB_PANTALLA_H_

#include <utils/types.h>

// En el orden de los textos de payload/arte/generar.py.
enum
{
	OQB_APLICANDO = 0,
	OQB_LISTO,
	OQB_FALLA_SD,
	OQB_FALLA_CAMBIO,
	OQB_FALLA_ARRANQUE,
	OQB_FALLA_OTRA,
	OQB_N_TEXTOS
};

#define OQB_OJO_FILAS 40
#define OQB_OJO_COLS  89

typedef struct
{
	u16 off, w, h;
	s16 x, y;
	u16 avance; // en 1/64 de pixel
} oqb_pieza_t;

extern const u8 oqb_datos[], oqb_letras[], oqb_ojo[OQB_OJO_FILAS * OQB_OJO_COLS];
extern const oqb_pieza_t oqb_piezas[];
extern const u32 oqb_n_piezas, oqb_n_datos;
extern const u8 oqb_i_logo, oqb_i_tri, oqb_i_barra, oqb_i_mono;
extern const u16 oqb_textos[OQB_N_TEXTOS][2][4];

// Lo que escribe la app antes de reiniciar: "CCFF00 es". Lo que no se entienda se ignora.
void oqb_configurar(const char *txt, u32 largo);
// El fondo entero: el ojo y el logo. La pantalla tiene que estar en negro.
void oqb_fondo();
// El texto de un estado y, si no es una falla, cuantas barras (de 3) van encendidas.
void oqb_estado(u32 estado, u32 barras);

#endif
