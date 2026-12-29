#!/bin/sh
# Builds the GTA VI engine natively for golden tests: ./build_host.sh [OUT]
set -e
here=$(cd "$(dirname "$0")" && pwd)
out=${1:-$here/g6tool}
cc -std=gnu11 -O2 -Wall -I"$here/../src" -I"$here/../src/CMP" -o "$out" "$here/g6tool.c" \
   "$here"/../src/CMP/gta6_*.c "$here/../src/CMP/second_layer.c" "$here/../src/miniz_tinfl.c"
echo "built $out"
