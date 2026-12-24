#pragma once
#include <utils/types.h>
typedef struct { u32 *fb; u32 width, height, stride; } gfx_ctxt_t;
extern gfx_ctxt_t gfx_ctxt;
void gfx_clear_color(u32 color);
