#!/usr/bin/env bash
# Host test pipeline for the GTA VI JSAV editor backend. No console needed.
set -euo pipefail
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
cd "$HERE"
FIX=/tmp/gta6-fixture
OUT=/tmp/gta6-out
CFLAGS="-O1 -g -Wall -I../src -I../src/CMP"
rm -rf "$FIX" "$OUT"
mkdir -p "$FIX" "$OUT"

python3 make_fixture.py "$FIX"
clang -O2 -I../src/CMP -o /tmp/make_asav make_asav.c
clang -O2 -I../src/CMP -o /tmp/extract_jsav extract_jsav.c
/tmp/make_asav "$FIX/SARC0000.jsav" "$FIX/SARC0000" SARC0000 1795000000
/tmp/make_asav "$FIX/SARC0001.jsav" "$FIX/SARC0001" SARC0001 1795000100
clang $CFLAGS -o /tmp/gta6_test gta6_test.c \
  ../src/CMP/gta6_json.c ../src/CMP/gta6_jsav.c ../src/CMP/gta6_common.c \
  ../src/CMP/gta6_cheats.c ../src/CMP/gta6_stats.c ../src/CMP/gta6_inventory.c \
  ../src/CMP/gta6_world.c ../src/CMP/gta6_fields.c ../src/CMP/gta6_save.c ../src/CMP/second_layer.c
/tmp/gta6_test "$FIX" "$OUT"
python3 verify_fixture.py "$OUT"
