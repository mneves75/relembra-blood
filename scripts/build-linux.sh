#!/usr/bin/env bash
# On Apple Silicon with Blood 0.0.25, LLVM 22 and Zig 0.17.1:
#   agent-test-lock -- scripts/build-linux.sh
# Set LINUX_CACHE to reuse the verified Debian packages across checkouts.
set -euo pipefail
cd "$(dirname "$0")/.."

export BLOOD_TOOLCHAIN=0.0.25 BLOOD_CPU=generic
export LLVM_BIN=${LLVM_BIN:-/opt/homebrew/opt/llvm@22/bin}
LINUX_CACHE=${LINUX_CACHE:-"$PWD/.scratch/linux"}
mkdir -p "$LINUX_CACHE" bin
LINUX_CACHE=$(cd "$LINUX_CACHE" && pwd)
export LINUX_CACHE ZIG_GLOBAL_CACHE_DIR="$LINUX_CACHE/zig-cache"

# At runtime the ELF loader resolves libsqlite3.so.0 on the destination host.
sqlite_package() {
    local deb="${1}_3.46.1-7+deb13u2_amd64.deb"
    if [[ ! -f "$deb" ]]; then
        curl -fsSL "https://deb.debian.org/debian/pool/main/s/sqlite3/$deb" -o "$deb"
    fi
    printf '%s  %s\n' "$2" "$deb" | shasum -a 256 -c -
}

(
    cd "$LINUX_CACHE"
    sqlite_package libsqlite3-dev 56e1945d52292b506c1f0bcb77543fea289ccee857c478dcddded40226e1594d
    sqlite_package libsqlite3-0 0a459adaffd901109f7811ab65f58e7a957b4907d05539cf3d1184efdcde0468
    tar xOf libsqlite3-dev_3.46.1-7+deb13u2_amd64.deb data.tar.xz |
        tar xJOf - ./usr/include/sqlite3.h > sqlite3.h
    tar xOf libsqlite3-0_3.46.1-7+deb13u2_amd64.deb data.tar.xz |
        tar xJOf - ./usr/lib/x86_64-linux-gnu/libsqlite3.so.0.8.6 > libsqlite3.so
)

BLOOD_CC="$PWD/scripts/build-linux-clang" blood build relembra_cli.main --release \
    --target x86_64-unknown-linux-gnu -o bin/relembra-linux-x64
