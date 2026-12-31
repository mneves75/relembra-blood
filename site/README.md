# The website

One page in two languages: `/` in Portuguese and `/en/` in English. The pages, the exhibits and
their motion are written in Blood with [blood-web](https://github.com/anomalyco/blood-web). The
exhibits run the product's own `core` and `verify_models` packages, compiled to WebAssembly.

```sh
site/build.sh                                       # checks, tests and builds site/dist
python3 -m http.server -d site/dist 4173            # preview at http://127.0.0.1:4173

BASE_PATH=/relembra-blood site/build.sh             # for a host that serves it from a folder
SITE_FAST=1 site/build.sh                           # while editing: no checks, tests or LTO
```

It needs `git`, `clang`, LLVM 22's `lld` (`brew install lld@22`) and Blood 0.0.29, which the
script selects by itself. This folder is its own workspace, so the product stays on its own pin.
`SITE_ORIGIN` sets the origin used in canonical links.

## What is where

- `app/` has one file per exhibit, plus `raster.blood` (the halftone rings) and `motion.blood`
  (time: an exhibit at rest asks for no frames).
- `builder/` writes the HTML. `home.blood` and `closing.blood` hold the text of the page.
- `data/` holds what was recorded from the released v0.5.0 binary. The tests compare the exhibits
  with it.
- `tools/record.py` and `tools/bench.mjs` make those files. Both check the binaries' published
  SHA-256 first and use synthetic data only.
- `vendor/` has the canvas adapter from blood-web and its licence. `public/fonts/` has the
  typefaces and theirs.

## Recording again

```sh
python3 -I site/tools/record.py /path/to/relembra-darwin-arm64 site/data
node site/tools/bench.mjs --out site/data/bench.json \
  --impl blood=/path/to/blood/relembra-darwin-arm64,<sha256> \
  --impl ts=/path/to/ts/relembra-darwin-arm64,<sha256>
```

`record.py` needs `pg_config` and the PostgreSQL server tools for its last file. Every `--impl`
becomes a bar and a column on the page, so another implementation needs no change to the page.
Measure on a quiet machine: the page prints the load it was measured under.

## Credits

The palette, the stamps' rough edges and the shape of the page follow
[blood-lang.org](https://blood-lang.org) (`anomalyco/blood`, MIT). The mark and the artwork are this
project's own. OpenMono and Anton are under the SIL Open Font License.
