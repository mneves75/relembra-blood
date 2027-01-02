# Relembra Blood 0.6.0 performance and compatibility

## Reproducing the comparison

These are process timings on an Apple M5 Pro with macOS 27.4. The old and new
macOS arm64 executables read the same 20,000 synthetic notes under SQLite
schema 6. `memory` matches every row. `harbor` is selective. Numbers include
process launch and JSON output. Filesystem caches were warm.

| Command | 0.5.0 median / p95 (ms) | 0.6.0 median / p95 (ms) | Peak resident MB, old → new |
| --- | ---: | ---: | ---: |
| `find harbor` | 3.873 / 5.105 | 3.768 / 4.521 | 4.178 → 3.637 |
| `find memory` | 29.738 / 40.992 | 15.168 / 18.740 | 94.503 → 26.034 |
| `find "memory entry harbor"` | 37.697 / 43.427 | 20.136 / 26.145 | 94.568 → 26.116 |
| `wake` | 30.204 / 34.521 | 11.623 / 14.173 | 14.828 → 9.060 |

[The comparison script](../scripts/compare-versions.mjs) alternates the two
binaries, discards two warm-ups per command and records 30 samples per binary.
It reports the median of five additional peak RSS readings from macOS
`/usr/bin/time -l`. It checks the new responses against the TypeScript binary
before timing. For 0.5.0 it checks wake and the ordered IDs because the old
serializer rounded scores. The small difference for the selective query is
within ordinary host variation.

```sh
export TS_ROOT=/absolute/path/to/relembra
export TS_BIN="$TS_ROOT/bin/relembra"
scripts/init.sh
BASELINE_BIN=/absolute/path/to/v0.5.0/relembra-darwin-arm64 node scripts/compare-versions.mjs
node scripts/b0-bench.mjs
node scripts/b2-bench-20k.mjs
```

The [1,000-note](../BENCHMARK-B0.md) and [20,000-note](../BENCHMARK-B2.md)
tables are separate runs. All scripts use the [same generator](../scripts/benchmark-store.mjs)
and derive both term lengths and postings from all five words. See
[site recording](../site/README.md) and [raw samples](../site/data/bench.json)
for the interleaved comparison with TypeScript and the benchmark-only Rust
implementation. That run used 60 cold starts and 300 timed warm calls per
command and size. At 20,000 notes, median warm MCP find was 0.153 ms in
Blood and 0.145 ms in TypeScript. Median warm note was 0.261 and 0.277 ms,
respectively. Host load and executable digests accompany the raw samples.

## What changed

- The ranker counts each position once per term, prefers exact matches over
  stems and stores IDs in one buffer. Heap ordering retains the existing tie
  rules. The top results share a prepared row lookup. The score is serialized
  with enough digits to round-trip as a double.
- Wake uses the byte budget to bound the number of possible entries. It can
  discard older unpinned candidates only when enough trusted pins or uncovered
  notes already fill the bound. It keeps ties and falls back to a full scan
  when necessary. Whole memory entries form a prefix, followed by index lines.
- MCP reuses connections and parsed tool schemas. It checks the store and ends
  read transactions between calls. The exposure check batches IDs and looks for
  redactions before returning already-seen content.
- The macOS executable grew from 679,605 to 762,565 bytes, including Unicode 17
  data. The website caches tokenized notes and graph layer widths. With the
  same sources and full LTO, WebAssembly was 493,733 bytes at `--opt 2`,
  413,090 at `--opt s` and 338,516 at `--opt z`. The site ships the last build.

## Reference and upgrade limits

The behavioral reference is [TypeScript v1.0.0-beta.23](https://github.com/mneves75/relembra/tree/v1.0.0-beta.23).
Use the [compatibility commands](../README.md#cli-mcp-and-library-compatibility)
with synthetic data. Compare the full numeric results, XML, IDs, stored terms,
errors, MCP content and transactional effects. Version numbers are independent.
The launcher-bound non-Git handoff and native PostgreSQL CLI are extensions.
The Rust timing program and the browser demonstrations each cover a subset.

The release preserves existing SQLite 6 and PostgreSQL 4 stores. Opening a
database never reindexes old notes automatically. Newly indexed text uses
Unicode normalization, including non-Latin words, combining marks and long
tokens. A missing posting from a previous writer remains missing until the
note is indexed again. For such stores, back up first and verify export/import
on a separate destination. A scope export is not a full database backup.
Keep the source and compare counts, search and erasure state before switching.

## Research scope

[Blood's guide](https://blood-lang.org/llms.txt), its local `blood guide perf`,
[release notes](https://blood-lang.org/changelog) and
[benchmark examples](https://github.com/anomalyco/blood-benchmarks) informed
the fixed inputs and compiler comparisons. The CLI stays on 0.0.25 and the
website on 0.0.29.

The [blood.so directory](https://blood.so/api/) snapshot at 2027-01-02
00:20 UTC contained 11,261 browse entries. The API also listed 11,188
repositories and 4,974 projects. These sets overlap. The directory-wide
review covered metadata, with targeted source and documentation review of
relevant implementations. The overlapping filters found 27 search/index,
258 SQLite, 509 MCP/agent-memory and 961 performance-related entries.
[Blood BM25](https://github.com/adonm/blood-bm25) and
[blood-fts](https://github.com/ygxio/blood-fts) were useful comparisons for
top results, postings and SQLite. This release keeps the on-disk format and
scoring contract of the TypeScript reference.
