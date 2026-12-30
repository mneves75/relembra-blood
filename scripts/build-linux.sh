#!/usr/bin/env bash
# Cross-compile on Apple Silicon with Blood 0.0.25, LLVM and LLD 22.
#   agent-test-lock -- scripts/build-linux.sh
set -euo pipefail
cd "$(dirname "$0")/.."
export BLOOD_TOOLCHAIN=0.0.25 BLOOD_CPU=generic
export LLVM_BIN=${LLVM_BIN:-/opt/homebrew/opt/llvm@22/bin}
export LLD=${LLD:-/opt/homebrew/opt/lld@22/bin/ld.lld}
LINUX_CACHE=${LINUX_CACHE:-"$PWD/.scratch/linux"}
mkdir -p "$LINUX_CACHE" bin
LINUX_CACHE=$(cd "$LINUX_CACHE" && pwd)
[[ -x $LLVM_BIN/clang && -x $LLD ]] || { echo "Set LLVM_BIN and LLD to LLVM 22" >&2; exit 1; }

# Extract the pinned Debian headers, startup objects and libraries into a
# fresh sysroot. Only the verified downloads can be reused between builds.
LINUX_SYSROOT=$(mktemp -d "$LINUX_CACHE/sysroot.XXXXXXXX")
export LINUX_SYSROOT
trap 'rm -rf -- "$LINUX_SYSROOT"' EXIT
while read -r path sha; do
    deb="$LINUX_CACHE/${path##*/}"
    if [[ ! -f $deb ]]; then
        curl -fsSL --retry 2 --remove-on-error "https://deb.debian.org/$path" -o "$deb"
    fi
    printf '%s  %s\n' "$sha" "$deb" | shasum -a 256 -c -
    tar xOf "$deb" data.tar.xz | tar xJf - -C "$LINUX_SYSROOT" ./usr
done <<'PACKAGES'
debian-security/pool/updates/main/g/glibc/libc6_2.41-12+deb13u6_amd64.deb e9bb3497fa0def62266ef6300d07ce830ef52d52922352723417d3719ef87f0e
debian-security/pool/updates/main/g/glibc/libc6-dev_2.41-12+deb13u6_amd64.deb 42cd121817d11f30cf61dde1c7697a7e011264f41f349aef184b221e73190dd1
debian/pool/main/g/gcc-14/libgcc-14-dev_14.2.0-19_amd64.deb ca6f2d36d96b19b3eb71405b0b80134d8c89380b02204a2512e5c58ceb090628
debian/pool/main/g/gcc-14/libgcc-s1_14.2.0-19_amd64.deb 3c71917b490d1a17aed43196a2787a256ecf060526cdb20216a74bedc061b150
debian-security/pool/updates/main/l/linux/linux-libc-dev_6.12.122-1_all.deb 28d7001731d5b2401fa88ec2010691db8a86b3194f13e6905e7b7afd82bf19b3
debian/pool/main/s/sqlite3/libsqlite3-dev_3.46.1-7+deb13u2_amd64.deb 56e1945d52292b506c1f0bcb77543fea289ccee857c478dcddded40226e1594d
debian/pool/main/s/sqlite3/libsqlite3-0_3.46.1-7+deb13u2_amd64.deb 0a459adaffd901109f7811ab65f58e7a957b4907d05539cf3d1184efdcde0468
PACKAGES
# Debian uses a merged /usr. The libc linker script names both aliases.
ln -s usr/lib "$LINUX_SYSROOT/lib"
ln -s usr/lib64 "$LINUX_SYSROOT/lib64"
test -f "$LINUX_SYSROOT/lib64/ld-linux-x86-64.so.2"

BLOOD_CC="$PWD/scripts/build-linux-clang" blood build relembra_cli.main --release \
    --target x86_64-unknown-linux-gnu -o bin/relembra-linux-x64
