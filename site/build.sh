#!/usr/bin/env bash
# Builds the website into site/dist from a clean checkout: checks, tests, WebAssembly, pages.
#
#   site/build.sh                                       served from the root of a domain
#   BASE_PATH=/relembra-blood site/build.sh             served from a folder (GitHub Pages)
#   SITE_FAST=1 site/build.sh                           skips checks, tests and link-time optimisation
#
# Needs git, clang, wasm-ld (LLVM 22's lld) and network access on the first run.
set -euo pipefail
cd "$(dirname "$0")"

export BLOOD_TOOLCHAIN=0.0.29
export BLOOD_CALLS=off
BLOOD="${BLOOD_BIN:-blood}"

for dir in /opt/homebrew/opt/lld@22/bin /opt/homebrew/opt/llvm@22/bin /usr/lib/llvm-22/bin; do
  [ -d "$dir" ] && PATH="$dir:$PATH"
done
command -v wasm-ld >/dev/null || { echo "site: wasm-ld not found. Install LLVM 22's lld (brew install lld@22)." >&2; exit 1; }
if [ -n "${BASE_PATH:-}" ]; then
  case "$BASE_PATH" in /*[!/]) ;; *) echo "site: BASE_PATH must start with / and not end with one" >&2; exit 1 ;; esac
fi

# The exhibits run the product's own packages. A workspace cannot reach outside its folder, so
# they are copied in. Only the model package's manifest changes: `verify` moves from test_deps to
# deps, because the page runs the checker and not only the tests.
stage() {
  mkdir -p ".product/$1"
  cp "../packages/$1/"*.blood ".product/$1/"
}
stage core
stage verify_models
cat > .product/verify_models/package.blood <<'MANIFEST'
Package {
    name: "verify_models"
    version: "0.1.0"
    caps: []
    test_caps: []
    deps: [
        Dep { name: "core", source: .Path { path: "../core" }, caps: [] }
        Dep { name: "verify", source: .Blood, caps: [] }
    ]
}
MANIFEST

mkdir -p target
"$BLOOD" pkg fetch
if [ -z "${SITE_FAST:-}" ]; then
  "$BLOOD" check --all-errors
  # Only the site's own packages: lint fails on warnings, and the product is linted on its own pin.
  "$BLOOD" lint app builder
  "$BLOOD" test --engine native
fi

lto=(--lto full)
[ -n "${SITE_FAST:-}" ] && lto=()
"$BLOOD" build ra.bw_call -o target/exhibits.wasm --emit cdylib --target wasm32-unknown-unknown --opt z ${lto[@]+"${lto[@]}"}
"$BLOOD" build site.main -o target/site-build
./target/site-build dist
echo "site: built $(pwd)/dist. Preview with: python3 -m http.server -d site/dist 4173"
