#!/usr/bin/env bash
# Compila y corre tests/limpieza_ports_test.cpp en un chroot dentro de Docker.
#   tests/limpieza_ports_test.sh                 la SD de mentira de la prueba
#   tests/limpieza_ports_test.sh --plan CARPETA  el plan para esa copia de SD (solo la lee)
set -euo pipefail
REPO="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
MONTAR=(-v "${REPO}:/repo:ro")
[ "${1:-}" = "--plan" ] && MONTAR+=(-v "$(cd "$2" && pwd):/copia:ro")
docker run --rm "${MONTAR[@]}" devkitpro/devkita64 bash -c '
    set -e
    g++ -std=gnu++20 -O1 -static -DAPP_VERSION=\"prueba\" -I/repo/tests/limpia_stubs -I/repo/include -I/repo/lib/borealis/library/include/borealis/extern/nlohmann \
        -o /prueba /repo/tests/limpieza_ports_test.cpp /repo/source/deep_clean.cpp
    mkdir /sd
    if [ "$1" = "--plan" ]; then cp -a --sparse=always /copia/. /sd/; fi
    cp /prueba /sd/prueba
    chroot /sd /prueba $1' _ "${1:-}"
