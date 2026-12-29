#!/bin/sh
# Builds g6tool from the engine files wired into the dispatcher only (in-progress files left out):
#   ./build_lead.sh [OUT]
set -e
here=$(cd "$(dirname "$0")" && pwd)
src="$here/../src/CMP"
out=${1:-$here/g6tool}
cc -std=gnu11 -O2 -Wall -I"$here/../src" -I"$src" -o "$out" "$here/g6tool.c" \
   "$src/gta6_cheats.c" "$src/gta6_common.c" "$src/gta6_fields.c" "$src/gta6_inventory.c" "$src/gta6_jsav.c" \
   "$src/gta6_json.c" "$src/gta6_looks.c" "$src/gta6_map.c" "$src/gta6_rows.c" "$src/gta6_save.c" \
   "$src/gta6_stats.c" "$src/gta6_weapons.c" "$src/gta6_world.c" "$src/gta6_attrs.c" "$src/gta6_sw.c" "$src/gta6_wardrobe.c" "$src"/gta6_garage*.c "$src"/gta6_cmp_*.c "$src/gta6_completion.c" "$src/gta6_worldx.c" "$src/gta6_raw.c" "$src/second_layer.c" "$here/../src/miniz_tinfl.c"
echo "built $out"
