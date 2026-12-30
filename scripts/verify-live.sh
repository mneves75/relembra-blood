#!/usr/bin/env bash
# Verify the reviewed asset set locally (staging) or against a fresh public
# GitHub download. A successful HTTP response alone is insufficient.
set -euo pipefail
cd "$(dirname "$0")/.."
case ${1:-} in
  staging|production) target=$1 ;;
  *) echo "usage: scripts/verify-live.sh staging|production [reviewed-commit]" >&2; exit 2 ;;
esac
repo=mneves75/relembra-blood
commit=$(git rev-parse --verify --end-of-options "${2:-HEAD}^{commit}")
version=$(git show "$commit:apps/relembra/package.blood" | sed -n 's/^ *version: "\([0-9.]*\)"$/\1/p')
[[ $version =~ ^[0-9]+\.[0-9]+\.[0-9]+$ ]] || exit 1
tag=v$version
proof=".scratch/security-gate/$commit"
expected="$proof/SHA256SUMS"
[[ -f $expected ]] || { echo "Missing reviewed manifest for $commit" >&2; exit 1; }
files=(relembra-darwin-arm64 relembra-linux-x64)
if [[ $target == staging ]]; then
  assets="$proof/assets"
else
  remote=$(git ls-remote "https://github.com/$repo.git" "refs/tags/$tag" "refs/tags/$tag^{}")
  [[ $(awk -v ref="refs/tags/$tag^{}" '$2==ref {print $1}' <<<"$remote") == "$commit" ]] ||
    { echo "Remote annotated tag does not resolve to $commit" >&2; exit 1; }
  assets=$(mktemp -d "$proof/verify.XXXXXXXX")
  cleanup() {
    for name in "${files[@]}" SHA256SUMS; do rm -f "$assets/$name"; done
    rmdir "$assets"
  }
  trap cleanup EXIT
  gh release download "$tag" -R "$repo" --dir "$assets" \
    -p SHA256SUMS -p "${files[0]}" -p "${files[1]}"
fi
cmp "$expected" "$assets/SHA256SUMS"
actual=$(cd "$assets" && shasum -a 256 "${files[@]}")
[[ $actual == "$(cat "$expected")" ]] ||
  { echo "Release bytes differ from the reviewed pair" >&2; exit 1; }
printf '%s %s %s %s\n%s\n' "$repo" "$target" "$tag" "$commit" "$actual"
