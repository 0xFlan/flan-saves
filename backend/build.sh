#!/usr/bin/env bash
# Builds the Flan Saves payload (the save service, its web UI, and the Flan Saves app it installs) with the PS5 payload
# SDK. FLAN_APP_TAR: the app folder's tar (save-editor/build.sh makes dist/PPSA99801.tar) to carry inside the payload;
# without it the payload carries no app.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
SDK="${PS5_PAYLOAD_SDK:-/tmp/ps5-sdk-1440}"
BUILD="${GARLIC_BUILD_DIR:-/tmp/flan-saves-build}"
VERSION="${GARLIC_VERSION:-0.0.0-dev}"
OUT="${GARLIC_OUT:-$ROOT/flan-saves.elf}"
APP_TAR="${FLAN_APP_TAR:-}"
LLVM_CONFIG="${LLVM_CONFIG:-/opt/homebrew/opt/llvm/bin/llvm-config}"

[ -d "$ROOT/src" ] || { echo "missing source: $ROOT/src" >&2; exit 1; }
[ -x "$SDK/bin/prospero-clang" ] || { echo "missing SDK clang: $SDK" >&2; exit 1; }
rm -rf "$BUILD"
mkdir -p "$BUILD"
rsync -a --exclude .git --exclude node_modules --exclude '*.elf' --exclude build.sh --exclude 'tests' "$ROOT"/ "$BUILD"/
cd "$BUILD"

# src/ui.html + src/i18n/*.js -> src/ui.h (equivalent to the Makefile rule on macOS).
python3 - "$VERSION" <<'PY'
import glob, sys
from pathlib import Path
version = sys.argv[1]
html = Path('src/ui.html').read_text().replace('__VERSION__', 'v' + version)
out = []
for line in html.splitlines(keepends=True):
    if line.strip() == '"__I18N_DICTIONARIES__";':
        for f in sorted(glob.glob('src/i18n/*.js')):
            text = Path(f).read_text()
            out.append(text if text.endswith('\n') else text + '\n')
    else:
        out.append(line)
Path('src/ui.built.html').write_text(''.join(out))
PY
xxd -i -n src_ui_html src/ui.built.html > src/ui.h
# src/pc.html (the page a computer opens for Back Up Everything to a Computer) -> src/pc.h
sed "s/__VERSION__/v$VERSION/g" src/pc.html > src/pc.built.html
xxd -i -n src_pc_html src/pc.built.html > src/pc.h

export PS5_PAYLOAD_SDK="$SDK" LLVM_CONFIG
CC="$SDK/bin/prospero-clang"
"$CC" -O2 -D_BSD_SOURCE -std=gnu11 -I"$SDK/target/include" \
  -DSQLITE_OMIT_LOAD_EXTENSION -DSQLITE_THREADSAFE=0 -DSQLITE_OMIT_WAL -w \
  -c -o src/sqlite3.o src/sqlite3.c
"$CC" -O2 -D_BSD_SOURCE -std=gnu11 -Isrc -I"$SDK/target/include" -w \
  -c -o src/miniz_tinfl.o src/miniz_tinfl.c
# the app, carried as data
{
  printf '    .section .rodata\n    .global flan_app_tar\n    .global flan_app_tar_end\n    .p2align 4\nflan_app_tar:\n'
  if [ -n "$APP_TAR" ]; then cp "$APP_TAR" src/app.tar; printf '    .incbin "src/app.tar"\n'; fi
  printf 'flan_app_tar_end:\n'
} > src/app_tar.S
"$CC" -c -o src/app_tar.o src/app_tar.S
"$CC" -O2 -Wall -D_BSD_SOURCE -std=gnu11 -DGARLIC_VERSION="\"v$VERSION\"" \
  -Isrc -I"$SDK/target/include" -L"$SDK/target/lib" \
  -o flan-saves.elf src/main.c src/app_install.c src/app_tar.o src/miniz_tinfl.o src/sqlite3.o src/CMP/*.c \
  -lkernel_sys -lkernel -lSceSystemService -lSceUserService \
  -lSceFsInternalForVsh -lSceRegMgr -lSceNet
cp flan-saves.elf "$OUT"
ls -l "$OUT"
shasum -a 256 "$OUT"
