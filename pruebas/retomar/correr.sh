#!/bin/bash
# Uso: correr.sh [vueltas]   Los cuatro zips a la vez.
set -e
cd "$(dirname "$0")"; T="${TMPDIR:-/tmp}/oqb-retomar"; mkdir -p "$T"
[ -f "$T/mezcla.zip" ] || python3 zips.py "$T"
g++ -std=c++17 -g -O1 -Wall -fsanitize=address,undefined -DZIPVIVO_CADA_MS=2 -Ifalso -idirafter ../../include prueba.cpp ../../source/zip_vivo.cpp -lz -o "$T/prueba"
for z in gigante-tal-cual gigante-comprimido muchos mezcla; do
  for s in 1 2; do ( mkdir -p "$T/c-$z-$s"; cd "$T/c-$z-$s"; "$T/prueba" "$T/$z.zip" "$T/$z" $s "${1:-12}" > "$T/$z-$s.txt" 2>&1 || true ) & done
done
wait
tail -qn1 "$T"/*-[12].txt; ! grep -hE "MAL|ERROR|runtime error" "$T"/*-[12].txt | head -20 | grep .
