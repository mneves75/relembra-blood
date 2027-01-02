# The website

One page in two languages: `/` in Portuguese and `/en/` in English. The pages, the exhibits and
their motion are written in Blood with [blood-web](https://github.com/anomalyco/blood-web). The
exhibits run the product's own `core` and `verify_models` packages, compiled to WebAssembly.
Search and guard are browser demonstrations. The CLI uses native Unicode tables.
The 30 recorded searches compare ordering and scores on the sample corpus.
Production builds use full LTO and `--opt z`. The app prepares the static search
corpus once and computes graph layer widths during traversal.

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
- `data/` holds what was recorded from the released v0.6.1 binary, and in `bench.json` also from the
  TypeScript release and the Rust build. The tests compare the exhibits with it.
- `tools/record.py` and `tools/bench.mjs` make those files. Both check each binary's SHA-256 first
  and use synthetic data only.
- `tools/rust/` is a Rust build of the measured commands (`note`, `find`, `wake`, `check`, `mcp`),
  made only for the benchmark. It links the system SQLite, as the released binary does, and neither
  creates nor migrates a store. `tools/parity.mjs` checks that it gives the released binary's answers.
- `vendor/` has the canvas adapter from blood-web and its licence. `public/fonts/` has the
  typefaces and theirs.

## Recording again

Set the site version in `builder/main.blood`, match the reviewed macOS binary
digest in `tools/record.py`, and use that same digest for the Blood benchmark.
The store generator in `../scripts/benchmark-store.mjs` is shared by all three
measurements. The Rust implementation covers only the measured workload.

```sh
python3 -I site/tools/record.py /path/to/relembra-darwin-arm64 site/data

cargo build --locked --release --manifest-path site/tools/rust/Cargo.toml
node site/tools/parity.mjs /path/to/blood/relembra-darwin-arm64 site/tools/rust/target/release/relembra-rust-bench
node site/tools/bench.mjs --out site/data/bench.json \
  --impl blood=/path/to/blood/relembra-darwin-arm64,<sha256> \
  --impl ts=/path/to/ts/relembra-darwin-arm64,<sha256> \
  --impl rust=site/tools/rust/target/release/relembra-rust-bench,<sha256>
```

`record.py` needs `pg_config` and the PostgreSQL server tools for its last file. Every `--impl`
becomes a bar and a column on the page, compared with the first one. The page has room for three.
The text beside the table in `builder/home.blood` describes the results, so read it again after
measuring. Measure on a quiet machine: the page prints the load it was measured under.

## Credits

The palette, the stamps' rough edges and the shape of the page follow
[blood-lang.org](https://blood-lang.org) (`anomalyco/blood`, MIT). The mark and the artwork are this
project's own. OpenMono and Anton are under the SIL Open Font License.
