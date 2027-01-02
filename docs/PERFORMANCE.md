# Relembra Blood 0.6.0 performance and compatibility

## Reproducing the comparison

These are process timings on an Apple M5 Pro with macOS 27.4. The old and new
macOS arm64 executables read the same 20,000 synthetic notes under SQLite
schema 6. `memory` matches every row. `harbor` is selective. Numbers include
process launch and JSON output. Filesystem caches were warm.

| Command | 0.5.1 median / p95 (ms) | 0.6.0 median / p95 (ms) | Peak resident MB, old → new |
| --- | ---: | ---: | ---: |
| `find harbor` | 3.166 / 3.632 | 3.155 / 3.373 | 3.817 → 3.686 |
| `find memory` | 24.950 / 27.249 | 9.096 / 9.924 | 95.060 → 26.001 |
| `find "memory entry harbor"` | 33.624 / 35.121 | 12.591 / 14.939 | 95.158 → 25.969 |
| `wake` | 13.549 / 15.165 | 10.860 / 14.129 | 8.995 → 9.617 |
| `brief harbor --budget 1024` | 3.561 / 3.788 | 6.684 / 7.054 | 3.752 → 8.733 |
| `brief memory --budget 1024` | 25.189 / 28.506 | 12.869 / 14.675 | 94.994 → 29.704 |

[The comparison script](../scripts/compare-versions.mjs) alternates the two
binaries, discards two warm-ups per command and records 30 samples per binary.
It reports the median of five additional peak RSS readings from macOS
`/usr/bin/time -l`. It checks the new responses against the TypeScript binary
before timing. For 0.5.1 it checks wake, briefs and the ordered search IDs
because the old serializer rounded scores. This run shared the machine with
other builds. The 0.5.1 dense search reached 27.249 ms at p95. Use the
paired figures for this run and repeat locally to estimate latency on an
idle machine. The narrow search medians were within 0.011 ms of each other.

The 1,024-byte budget keeps both briefs below the old 50-entry ceiling. The
selective brief costs 3.123 ms more at the median. Checking metadata across
the scope can dominate a short list of matches. Skipping validation would let
an invalid covering summary silently pass. The dense brief still benefits
from the lower cost of ranking. Peak memory for wake rose by 0.622 MB.

```sh
export TS_ROOT=/absolute/path/to/relembra
export TS_BIN="$TS_ROOT/bin/relembra"
scripts/init.sh
BASELINE_BIN=/absolute/path/to/v0.5.1/relembra-darwin-arm64 node scripts/compare-versions.mjs
node scripts/b0-bench.mjs
node scripts/b2-bench-20k.mjs
```

The [1,000-note](../BENCHMARK-B0.md) and [20,000-note](../BENCHMARK-B2.md)
tables are separate runs. All scripts use the [same generator](../scripts/benchmark-store.mjs)
and derive both term lengths and postings from all five words. See
[site recording](../site/README.md) and [raw samples](../site/data/bench.json)
for the interleaved comparison with TypeScript and the benchmark-only Rust
implementation. That run used 60 cold starts and 300 timed warm calls per
command and size. At 20,000 notes, median warm MCP find took 0.161 ms in
Blood and 0.153 ms in TypeScript. Median warm note took 0.237 and 0.265 ms,
respectively. Host load and executable digests accompany the raw samples.

## What changed

- The ranker counts each position once per term, prefers exact matches over
  stems and stores IDs in one buffer. Heap ordering retains the existing tie
  rules, including UTF-16 order for equal scores and sequence numbers. The top
  results share a prepared row lookup. Serialized scores use the shortest
  decimal precision that round-trips and follow JavaScript exponent rules.
- SQLite skips a stem when all documents match the exact term. It reads
  both scope lengths, the selected posting count and the posting position.
  A joined query can see more document rows than TypeScript's batched index
  reader. If a document contains an unsafe integer, Blood uses the same
  score thresholds to determine whether TypeScript would read that row.
  A healthy index skips this calculation. The first batch retains earlier
  positions on a tie, so the session scope precedes the global scope.
  SQLite counts a posting before looking up its document. A missing document
  can still occupy a batch slot. PostgreSQL joins the rows first and counts
  only postings with a matching document.
- Wake uses the byte budget to bound the number of possible entries. It can
  discard older unpinned candidates only when enough trusted pins or uncovered
  notes already fill the bound. It keeps ties and falls back to a full scan
  when there are too few trusted candidates. Invalid recent metadata also
  triggers a full read in SQLite. That read omits the older positions that
  the normal tail scan would convert. Whole memory entries form a prefix,
  followed by index lines.
- Brief validates matching revisions and covering summaries before limiting
  the rendered entries. It checks invalid rows against the complete set of
  matched positions without fetching every note body. Redaction orders the
  recorded carriers by UTF-16 on both storage engines.
- MCP reuses connections and parsed tool schemas. It checks the store and ends
  read transactions between calls. The exposure check batches IDs and looks for
  redactions before returning already-seen content. Ranked reads use the same
  error mapping as wake. SQLite can refuse an unsafe integer while loading a
  row, before rendering. Errors in selected rows take priority over a
  budget too small for an empty frame. The PostgreSQL driver converts big integers from
  text, so that SQLite-specific refusal does not apply.
- The macOS executable grew from 679,973 to 762,773 bytes, including Unicode 17
  data. The website caches tokenized notes and graph layer widths. The site
  uses full LTO and `--opt z`. The WebAssembly payload decreased from
  494,333 to 338,561 bytes.

## Reference and upgrade limits

The behavioral reference is [TypeScript v1.0.0-beta.23](https://github.com/mneves75/relembra/tree/v1.0.0-beta.23).
Use the [compatibility commands](../README.md#cli-mcp-and-library-compatibility)
with synthetic data. Compare the full numeric results, XML, IDs, stored terms,
errors, MCP content and transactional effects. Version numbers are independent.
The launcher-bound non-Git handoff and native PostgreSQL CLI are extensions.
The Rust timing program and the browser demonstrations each cover a subset.

Repository discovery depends on the installed Git version. With a named pipe
in place of `.git`, both CLIs refused scope discovery. Git 2.47.3 and 2.53.0
produced `no-scope` alone. Git 2.98.0 also produced the `git-failed` rule that
the upstream Linux test expects. Use identical Git versions when comparing
the two CLIs.

The release preserves existing SQLite 6 and PostgreSQL 4 stores. Opening a
database never reindexes old notes automatically. Newly indexed text uses
Unicode normalization, including non-Latin words, combining marks and long
tokens. A missing posting from a previous writer remains missing until the
note is indexed again. For such stores, back up first and verify export/import
on a separate destination. A scope export is not a full database backup.

Version 0.5.0 allowed imports with IDs of 129 to 256 UTF-8 bytes. The
TypeScript reference and this release limit IDs to 128 bytes. An overlong
ID can block `wake` in its scope and prevent `retract` by ID. On a SQLite
backup, check the count without reading any note text.

```sql
SELECT count(*) FROM memories WHERE length(CAST(id AS BLOB)) > 128;
```

If the count is nonzero, retain the previous executable and the original
backup. Review references, revisions and events together in an isolated
copy before upgrading. Changing a memory ID alone can break its history.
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
