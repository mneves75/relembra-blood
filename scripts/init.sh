#!/usr/bin/env bash
# Build the executable and the adjacent checksum required by the shared installer tests.
set -euo pipefail
cd "$(dirname "$0")/.."
export BLOOD_TOOLCHAIN=0.0.25
version=$(awk -F '"' '/^ *version:/ {print $2; exit}' apps/relembra/package.blood)
[[ $version =~ ^[0-9]+\.[0-9]+\.[0-9]+$ ]] || exit 1
require_version() {
    grep -Fq "$2" "$1" || { echo "$1 disagrees with version $version" >&2; exit 1; }
}
require_version site/builder/main.blood "pub const VERSION: str = \"$version\""
require_version apps/relembra/main.blood "CLI_VERSION: str = \"$version\""
require_version packages/store_sqlite3/package.blood "version: \"$version\""
require_version packages/store_sqlite3/c/rb_internal.h "#define RB_VERSION \"$version\""
require_version packages/mcp/lib.blood "Config.new(\"relembra\", \"$version\")"

blood check
blood test
mkdir -p bin
blood build relembra_cli.main --release -o bin/relembra
cd bin
[[ $(./relembra --version) == "relembra $version" ]] || exit 1
if command -v sha256sum >/dev/null 2>&1; then
    sha256sum relembra > relembra.sha256
else
    shasum -a 256 relembra > relembra.sha256
fi
cat relembra.sha256
