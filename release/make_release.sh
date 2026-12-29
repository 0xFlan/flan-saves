# Builds a Flan Saves release: the Flan Saves payload (the save service, its web UI, and the app it installs), its
# SHA-256 sum, and the Payload Manager (pldmgr) source that lists it.
#
#   release/make_release.sh VERSION [DOWNLOAD_BASE_URL]
#
# VERSION: major.minor.patch ("1.4.0"); it goes into the payload and the source entry.
# DOWNLOAD_BASE_URL: where flan-saves.elf will be downloadable, default the GitHub release of that version:
#   https://github.com/0xFlan/flan-saves/releases/download/v<VERSION>
#
# Out (release/out/<VERSION>/): flan-saves.elf, SHA256SUMS, payloads.json, icons.json.
# Toolchain: as backend/build.sh and save-editor/build.sh (PS5_PAYLOAD_SDK, PS5_NATIVE_TOOLCHAIN, PS5_CLANG,
# LLVM_CONFIG); defaults to ~/Developer/ps5-native-toolchain.
set -euo pipefail

here=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
root=$(cd -- "$here/.." && pwd)
version=${1:?usage: make_release.sh VERSION [DOWNLOAD_BASE_URL]}
base=${2:-https://github.com/0xFlan/flan-saves/releases/download/v$version}
[[ $version =~ ^[0-9]+\.[0-9]+\.[0-9]+$ ]] || { echo "VERSION must be major.minor.patch" >&2; exit 2; }

tc=${PS5_TOOLCHAIN_ROOT:-$HOME/Developer/ps5-native-toolchain}
export PS5_PAYLOAD_SDK=${PS5_PAYLOAD_SDK:-$tc/ps5-sdk-1442}
export PS5_NATIVE_TOOLCHAIN=${PS5_NATIVE_TOOLCHAIN:-$tc/drakmor-boilerplate}
export PS5_CLANG=${PS5_CLANG:-$tc/llvm20/bin/clang++}
export LLVM_CONFIG=${LLVM_CONFIG:-$tc/llvm20/bin/llvm-config}

out="$here/out/$version"
mkdir -p "$out"
work=$(mktemp -d "${TMPDIR:-/tmp}/flan-release.XXXXXX")

echo "== the Flan Saves app"
# the app builds into its own dist/: build a copy so the repo's tree stays as it is
rsync -a --exclude build --exclude dist "$root/save-editor/" "$work/app/save-editor/"
rsync -a "$root/ui/" "$work/app/ui/"
(cd "$work/app/save-editor" && ./build.sh) >"$work/app.log" 2>&1 || { tail -30 "$work/app.log"; exit 1; }

echo "== the Flan Saves payload $version"
GARLIC_VERSION="$version" GARLIC_OUT="$out/flan-saves.elf" GARLIC_BUILD_DIR="$work/payload" \
    FLAN_APP_TAR="$work/app/save-editor/dist/PPSA99801.tar" "$root/backend/build.sh" >"$work/payload.log" 2>&1 \
    || { tail -30 "$work/payload.log"; exit 1; }

echo "== sum and the pldmgr source"
(cd "$out" && shasum -a 256 flan-saves.elf > SHA256SUMS)
python3 "$here/make_source_json.py" --version "$version" --base "$base" --out "$out" \
    --icon "$root/save-editor/icon0.png" "$out/flan-saves.elf"
rm -rf "$work"
echo "release $version in $out"
ls -l "$out"
