#!/bin/sh
# Pone nuestra pantalla de reinicio encima del submodulo TegraExplorer. Si algo
# cambio se copian todos: su Makefile no sigue los .h.
set -e
cd "$(dirname "$0")/source"
te=../../TegraExplorer/source
igual=si
cmp -s main.c "$te/main.c" || igual=no
for f in oqb_pantalla.h oqb_pantalla.c oqb_arte.c; do
    cmp -s "$f" "$te/gfx/$f" || igual=no
done
if [ "$igual" = no ]; then
    cp main.c "$te/main.c"
    cp oqb_pantalla.h oqb_pantalla.c oqb_arte.c "$te/gfx/"
fi
