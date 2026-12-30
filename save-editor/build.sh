#!/usr/bin/env bash
# Save Editor native PS5 title (PPSA99801), PS5 Settings-style UI (ps5ui).
#
#   ./native-apps/save-editor/build.sh
#
# Produces:
#   native-apps/save-editor/dist/PPSA99801/      the home-row title folder
#   native-apps/save-editor/dist/PPSA99801.tar   the same folder, uncompressed
#   native-apps/save-editor/dist/install.elf     one-shot elfldr installer
#
# Uses the native-app toolchain from Prospero Vault (not vendored):
#   PS5_NATIVE_TOOLCHAIN (default $HOME/ps5-harness/.deps/native/drakmor-boilerplate)
#   PS5_PAYLOAD_SDK      (default /tmp/ps5-sdk-1440, then $HOME/ps5-harness/.deps/ps5-payload-sdk)
set -euo pipefail

root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
toolchain=${PS5_NATIVE_TOOLCHAIN:-$HOME/ps5-harness/.deps/native/drakmor-boilerplate}
if [[ -n ${PS5_PAYLOAD_SDK:-} ]]; then
    sdk=$PS5_PAYLOAD_SDK
elif [[ -x /tmp/ps5-sdk-1440/bin/prospero-clang++ ]]; then
    sdk=/tmp/ps5-sdk-1440
else
    sdk=$HOME/ps5-harness/.deps/ps5-payload-sdk
fi

find_cxx() {
    if [[ -n ${PS5_CLANG:-} ]]; then
        printf '%s\n' "$PS5_CLANG"
        return
    fi
    local candidate
    for candidate in \
        /opt/homebrew/opt/llvm@20/bin/clang++ \
        /opt/homebrew/opt/llvm/bin/clang++ \
        /usr/bin/clang++-18 \
        /usr/bin/clang++; do
        if [[ -x $candidate ]]; then
            printf '%s\n' "$candidate"
            return
        fi
    done
    return 1
}

cxx=$(find_cxx) || {
    echo "build: no Clang with the PS5 target support found; set PS5_CLANG" >&2
    exit 2
}
if [[ -z ${LLVM_CONFIG:-} ]]; then
    llvm_bin=$(dirname -- "$cxx")
    if [[ -x $llvm_bin/llvm-config ]]; then
        export LLVM_CONFIG=$llvm_bin/llvm-config
    fi
fi

for required in \
    "$toolchain/tooling/prospero-clang18" \
    "$toolchain/tooling/native/app_crt.cpp" \
    "$toolchain/tooling/native/app_cpp_runtime.cpp" \
    "$toolchain/tooling/native/ps5-pie.ld" \
    "$toolchain/tooling/native/app-symbols.map" \
    "$toolchain/build/host/ps5-native-tool" \
    "$toolchain/build/host/libc.prx" \
    "$sdk/bin/prospero-clang" \
    "$sdk/bin/prospero-clang++" \
    "$sdk/bin/prospero-lld"; do
    if [[ ! -e $required ]]; then
        echo "build: missing $required" >&2
        echo "build: set PS5_NATIVE_TOOLCHAIN to the PS5 native app toolchain (see the README)" >&2
        exit 2
    fi
done

out="$root/build"
app="$root/dist/PPSA99801"
mkdir -p "$out/obj" "$app/sce_sys" "$app/sce_module" "$app/assets"

if [[ ! -f "$root/icon0.png" ]]; then
    python3 "$root/tools/make_icon.py" "$root/icon0.png"
fi

compile_target() {
    local source=$1
    local object=$2
    PS5_CLANG="$cxx" PS5_PAYLOAD_SDK="$sdk" \
        sh "$toolchain/tooling/prospero-clang18" \
        -std=c++17 -O2 -Wall -Wextra -fno-exceptions -fno-rtti \
        -ffunction-sections -fdata-sections -c "$source" -o "$object"
}

app_objects=()
for source in "$root"/src/*.cpp "$root/../ui/ps5ui.cpp" "$root/../ui/ps5ui_image.cpp" "$root/../ui/ps5ui_keyboard.cpp"; do
    name=$(basename "$source" .cpp)
    compile_target "$source" "$out/obj/$name.o"
    app_objects+=("$out/obj/$name.o")
done
compile_target "$toolchain/tooling/native/app_crt.cpp" "$out/obj/app_crt.o"
compile_target "$toolchain/tooling/native/app_cpp_runtime.cpp" "$out/obj/app_cpp_runtime.o"

# Link against the title-safe stubs only. libkernel_web/libkernel_sys export
# the same names as libkernel, and the shell's glob order is locale-dependent:
# if a web/sys stub sorts first, kernel imports bind to a module a game title
# does not get, resolve to NULL, and the title crashes at its first call
# (SIGSEGV, RIP 0). Keep libkernel.so ahead of everything else.
stub_libs=("$sdk/target/lib/libkernel.so")
for stub in "$sdk"/target/lib/*.so; do
    case $(basename "$stub") in
        libkernel.so|libkernel_web.so|libkernel_sys.so) ;;
        *) stub_libs+=("$stub") ;;
    esac
done

"$sdk/bin/prospero-lld" -T "$toolchain/tooling/native/ps5-pie.ld" --eh-frame-hdr \
    --version-script "$toolchain/tooling/native/app-symbols.map" \
    --version-script "$root/tools/local-symbols.map" -e _start \
    -o "$out/llvm-pie.elf" \
    "$out/obj/app_crt.o" "$out/obj/app_cpp_runtime.o" \
    "${app_objects[@]}" \
    --as-needed "${stub_libs[@]}"

"$toolchain/build/host/ps5-native-tool" link \
    --in "$out/llvm-pie.elf" --out "$out/eboot.elf" \
    --stub-dir "$sdk/target/lib" \
    --module-sdk 0x02000009 --companion-sdk 0x08050001 \
    --file-name eboot.elf

# ps5-native-tool link uses .got's file offset for the RELRO LOAD p_offset.
# With a non-empty .data.rel.ro, that offset is not page-congruent with the
# RELRO vaddr and the PS5 rtld rejects the eboot (0x80aa001a, errno 8).
python3 "$root/tools/fix_relro_offset.py" \
    --pie "$out/llvm-pie.elf" --in "$out/eboot.elf"

"$toolchain/build/host/ps5-native-tool" self --sign \
    --in "$out/eboot.elf" --out "$app/eboot.bin" --magic 0x1D3D154F

cp "$toolchain/build/host/libc.prx" "$app/sce_module/libc.prx"
cp "$root/icon0.png" "$app/sce_sys/icon0.png"
# picture packs (packs/*.pak: the car photos) go next to eboot.bin, where the app reads them
for pack in "$root"/packs/*.pak; do
    [ -f "$pack" ] && cp "$pack" "$app/"
done

cat > "$app/sce_sys/param.json" <<'JSON'
{
  "ageLevel": { "default": 0 },
  "applicationCategoryType": 0,
  "applicationDrmType": "free",
  "attribute": 0,
  "attribute2": 0,
  "attribute3": 524352,
  "conceptId": "99801",
  "contentBadgeType": 1,
  "contentId": "UP9000-PPSA99801_00-SAVEEDITOR000000",
  "contentVersion": "01.000.000",
  "downloadDataSize": 256,
  "gameIntent": { "permittedIntents": [ { "intentType": "launchActivity" } ] },
  "localizedParameters": { "defaultLanguage": "en-US", "en-US": { "titleName": "Flan Saves" } },
  "masterVersion": "01.00",
  "pubtools": { "creationDate": "2026-12-25 00:00:00", "loudnessSnd0": "-28.00", "toolVersion": "2.00" },
  "requiredSystemSoftwareVersion": "0x0000000000000000",
  "sdkVersion": "0x0000000000000000",
  "titleId": "PPSA99801",
  "versionFileUri": ""
}
JSON

{
    printf 'Flan Saves native title\n'
    printf 'build %s\n' "$(git -C "$root" rev-parse --short HEAD 2>/dev/null || echo local)"
    printf 'target firmware 14.42 (native FSELF title)\n'
} > "$app/assets/build.txt"

chmod -R 0777 "$app"
COPYFILE_DISABLE=1 tar --format=ustar --uid 0 --gid 0 --uname root --gname wheel -C "$root/dist" -cf "$root/dist/PPSA99801.tar" PPSA99801
cp "$root/dist/PPSA99801.tar" "$root/installer/PPSA99801.tar"

cat > "$out/obj/title_tar.S" <<'ASM'
    .section .rodata
    .global title_tar
    .global title_tar_end
    .p2align 4
title_tar:
    .incbin "PPSA99801.tar"
title_tar_end:
ASM
(
    cd "$root/installer"
    "$sdk/bin/prospero-clang" -c "$out/obj/title_tar.S" -o "$out/obj/title_tar.o"
)
"$sdk/bin/prospero-clang++" -std=c++17 -O2 -Wall -Wextra \
    -o "$root/dist/install.elf" "$root/installer/main.cpp" \
    "$out/obj/title_tar.o" -lSceSystemService

"$toolchain/build/host/ps5-native-tool" self --inspect --file "$app/eboot.bin"
ls -l "$app/eboot.bin" "$app/sce_module/libc.prx" "$root/dist/PPSA99801.tar" \
    "$root/dist/install.elf"
printf '\nTarget: PS5 14.42, ShadowMountPlus folder tile at /data/homebrew/PPSA99801\n'
printf 'Install: upload dist/install.elf in PLDMGR and launch it, or stream it to elfldr port 9021.\n'
