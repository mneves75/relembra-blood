# Relembra Blood performance and compatibility

## 0.6.1 against 0.6.0

The macOS arm64 executables ran on an 18-core Apple M5 Pro with 64 GiB
of RAM. The [artifact hashes](../tests.json) identify the published
0.6.0 binary, the 0.6.1 build and the TypeScript 1.0.0-beta.23 reference.
The [paired comparison](../scripts/compare-versions.mjs) checks both
versions' complete JSON against TypeScript on the same 20,000 SQLite
notes before timing. It alternates executables, discards two warm-ups
per version and measures 30 new processes per command and version.
RSS is the median of five separate peak readings from `/usr/bin/time -l`.

### First paired run

| Command | 0.6.0 median / p95 (ms) | 0.6.1 median / p95 (ms) | Peak resident MB, old → new |
| --- | ---: | ---: | ---: |
| `find harbor` | 4.430 / 4.774 | 4.274 / 4.633 | 3.654 → 3.555 |
| `find memory` | 12.203 / 15.010 | 9.647 / 10.753 | 26.001 → 7.684 |
| `find "memory entry harbor"` | 19.570 / 21.107 | 14.759 / 16.297 | 26.526 → 8.552 |
| `wake` | 43.936 / 102.491 | 29.838 / 82.879 | 9.667 → 8.897 |
| `brief harbor --budget 1024` | 13.705 / 19.073 | 13.478 / 18.013 | 8.716 → 8.602 |
| `brief memory --budget 1024` | 17.435 / 18.401 | 14.840 / 15.538 | 29.721 → 11.354 |

The host was shared. Load averages during the subsequent interleaved
CLI and MCP comparison ranged from 31 to 82, reaching 140 by the end
of the PostgreSQL measurements. Both builds paid for scheduling delays.
Compare within a row. Absolute times from older releases on a quieter
machine are poor controls. In particular, separate B2 invocations gave
0.079 → 0.106 ms for warm selective search. A 300-call MCP comparison on
the same workload gave 1.270 → 1.259 ms, including the pipe and client.
Neither establishes a general speedup for selective queries.

PostgreSQL 18.7 ran on a private Unix socket. Two persistent MCP processes
wrote identical text in separate schemas, alternating first writer per pair.
After ten warm-ups, 100 writes per case gave the following round trips.
Both stores had 8,580 posting rows with identical counts by form, term
and frequency. No remote network delay is included.

| Words in a note | 0.6.0 median / p95 (ms) | 0.6.1 median / p95 (ms) |
| ---: | ---: | ---: |
| 1 | 15.083 / 93.119 | 14.931 / 102.830 |
| 6 | 23.306 / 138.810 | 14.899 / 90.111 |
| 32 | 36.999 / 147.881 | 16.754 / 64.024 |

### Repeat under a different load

The same binaries and inputs ran again under the same exclusive benchmark
lock. The one-minute load average ranged from 37 to 63 during this run.

| Command | 0.6.0 median / p95 (ms) | 0.6.1 median / p95 (ms) | Peak resident MB, old → new |
| --- | ---: | ---: | ---: |
| `find harbor` | 11.395 / 14.374 | 10.719 / 13.631 | 3.703 → 3.621 |
| `find memory` | 20.348 / 25.636 | 15.788 / 18.981 | 26.051 → 7.733 |
| `find "memory entry harbor"` | 23.018 / 27.023 | 17.755 / 21.114 | 26.083 → 8.176 |
| `wake` | 20.308 / 24.236 | 15.246 / 16.880 | 9.716 → 8.897 |
| `brief harbor --budget 1024` | 14.338 / 16.873 | 14.417 / 16.630 | 8.815 → 8.684 |
| `brief memory --budget 1024` | 28.225 / 31.916 | 23.492 / 26.249 | 29.786 → 11.698 |

To separate CPU work from scheduling delays, an additional 24 alternating
pairs measured each child's user plus system time with `getrusage` after
two warm-ups, checking identical output. Median CPU time fell from 20.379
to 13.739 ms for dense search and from 24.930 to 18.900 ms for wake.
The arithmetic, sorting and lookups use one thread per request.

| Median time (ms), 0.6.0 → 0.6.1 | First run | Repeat |
| --- | ---: | ---: |
| [B0](../BENCHMARK-B0.md) wake, 1,000 notes | 7.37 → 3.88 | 11.15 → 7.88 |
| B0 find | 3.92 → 2.92 | 6.52 → 5.86 |
| [B2](../BENCHMARK-B2.md) cold find, 20,000 notes | 3.31 → 4.13 | 7.59 → 6.70 |
| B2 warm find | 0.079 → 0.106 | 0.161 → 0.163 |
| Interleaved wake, 1,000 notes | 4.814 → 4.032 | 9.338 → 7.882 |
| Interleaved SQLite MCP find, 20,000 notes | 1.270 → 1.259 | 2.093 → 2.360 |
| Interleaved SQLite MCP note, 20,000 notes | 1.898 → 1.789 | 5.260 → 4.980 |
| PostgreSQL MCP note, 1 word | 15.083 → 14.931 | 2.822 → 2.787 |
| PostgreSQL MCP note, 6 words | 23.306 → 14.899 | 2.192 → 1.842 |
| PostgreSQL MCP note, 32 words | 36.999 → 16.754 | 3.834 → 1.898 |

The B0 and B2 reports contain the repeat. Those scripts run the versions
sequentially. The [interleaved harness](../site/tools/bench.mjs) alternates
which process goes first for 60 cold or 300 warm pairs. Wake and dense
search improved in both runs. Selective MCP find was slower in the repeat.
The PostgreSQL write benefit increased with the number of distinct terms.

### Integrated 3-way comparison (`site/data/bench.json`)

Blood `0.6.1` (`6861f91f`, 779,237 B), TypeScript `1.0.0-beta.24` (`3e66cf7b`,
40,876,930 B) and the benchmark-only Rust build (`e92e0062`, 719,136 B) ran
interleaved via [site/tools/bench.mjs](../site/tools/bench.mjs) on the 18-core
Apple M5 Pro (64 GiB, macOS 27.4) with 60 cold starts and 300 warm MCP calls
per workload. One-minute load stayed between 6.71 and 7.10. Search, wake and
final store checks matched before and after timing.

| Workload (unit) | Blood `0.6.1` median / p95 | TS `1.0.0-beta.24` median / p95 | Rust `0.1.0` median / p95 |
| --- | ---: | ---: | ---: |
| `start` (ms) | 1.677 / 1.986 | 10.381 / 11.638 | 1.632 / 1.980 |
| `wake-1000` (ms) | 4.321 / 4.827 | 14.348 / 15.778 | 3.428 / 4.041 |
| `find-1000` (ms) | 3.472 / 3.885 | 13.853 / 15.156 | 3.297 / 3.788 |
| `note-1000` (ms) | 5.614 / 7.158 | 16.132 / 18.182 | 5.769 / 6.704 |
| `rss-find-1000` (MB) | 3.097 / 3.113 | 30.999 / 31.015 | 2.933 / 2.966 |
| `mcp-start-1000` (ms) | 3.274 / 4.416 | 12.682 / 14.658 | 3.184 / 4.150 |
| `mcp-find-1000` (ms) | 0.107 / 0.132 | 0.084 / 0.112 | 0.063 / 0.078 |
| `mcp-note-1000` (ms) | 0.216 / 0.923 | 0.239 / 1.027 | 0.162 / 0.910 |
| `rss-mcp-1000` (MB) | 5.095 / 5.095 | 45.515 / 45.515 | 4.817 / 4.817 |
| `wake-20000` (ms) | 8.598 / 9.681 | 18.010 / 20.858 | 7.613 / 8.710 |
| `find-20000` (ms) | 3.694 / 4.218 | 13.820 / 14.778 | 3.449 / 3.953 |
| `note-20000` (ms) | 5.851 / 8.492 | 15.666 / 20.716 | 5.735 / 7.613 |
| `rss-find-20000` (MB) | 3.555 / 3.572 | 31.441 / 31.457 | 3.359 / 3.375 |
| `mcp-start-20000` (ms) | 3.313 / 4.210 | 12.657 / 14.206 | 3.164 / 3.971 |
| `mcp-find-20000` (ms) | 0.183 / 0.379 | 0.151 / 0.344 | 0.105 / 0.216 |
| `mcp-note-20000` (ms) | 0.293 / 1.175 | 0.311 / 1.203 | 0.203 / 1.483 |
| `rss-mcp-20000` (MB) | 5.800 / 5.800 | 46.186 / 46.186 | 5.292 / 5.292 |

The Rust benchmark build (`site/tools/rust`) covers only the measured subset.
Its changes cut 20K wake SQLite VM steps from 940,023 to 260,008 (warm CPU
cycles from 31.76M to 12.20M), warm MCP `find` BSD syscalls from 24 to 6, and
memory insert VM steps from 63 to 53 while preserving full tombstone rechecks
on repeated MCP reads (`repeated_exposure_rechecks_every_tombstone`).

### Reproduce the comparison

Run from a clean checkout with the reference and the two versions of Blood
available locally. The B0 and B2 scripts rewrite their respective reports.

```sh
export BLOOD_TOOLCHAIN=0.0.25
export TS_ROOT=/absolute/path/to/relembra
export TS_BIN="$TS_ROOT/bin/relembra"
export BASELINE_BIN=/absolute/path/to/v0.6.0/relembra-darwin-arm64
scripts/init.sh
for binary in "$BASELINE_BIN" "$PWD/bin/relembra"; do
  RELEMBRA_BINARY="$binary" node scripts/b0-bench.mjs
  RELEMBRA_BINARY="$binary" node scripts/b2-bench-20k.mjs
done
node scripts/compare-versions.mjs
```

### Work removed

- Positions now have one row per distinct document, in first-posting
  order. The hash table stores indices. Frequencies have one column per
  query term, and grow with the document array. The unsafe-integer check
  replays that same order directly, including missing documents and ties.
- A one-term query over 20,000 matching positions used to reserve 65,536
  slots of 160 bytes each on arm64. The new arrays reserve 65,536 indices
  of 8 bytes plus 32,768 documents of 32 bytes and 32,768 frequencies of
  4 bytes. That changes the final capacity from 10,485,760 to 1,703,936
  bytes. Process RSS also includes the ID buffer, heap, SQLite and runtime.
- SQLite first sorts wake keys by trust, pin, sequence and UTF-16 ID. The
  scan retains older pins and ties and checks all live rows for summaries
  and invalid metadata. Either condition sends the whole read through
  coverage and range validation before rendering. A scope with summaries
  can therefore pay for both queries.
- PostgreSQL sends all exact and stem postings for one document in a
  single parameterized insert. SQLite binds scope and position once.
  The sorted stop-word list needs at most seven string comparisons per
  token. Plain JSON spans are copied in runs between escape characters.

### What the machine can do

These are local calibration measurements from the first comparison.
The fastest of six single-threaded probes copied eight 32 MB buffers
at 47.80 GB/s and retired 32 million dependent ARM64 adds at 2.58 billion
per second. The cycle estimates below assume one cycle per dependent add.
They express the time budget at that rate. No hardware counters were used.

| Operation | Measurement and scale |
| --- | --- |
| Process launch | New process, `--version` and pipe collection took 1.636 → 1.617 ms median over 60 samples. At the measured rate the latter is 4.17 million cycles before any database work. |
| SQLite pages | Copying 4 KiB at 47.80 GB/s takes 86 ns. The best 10,000-call warm `pread` loop took 712 ns per 4 KiB and 954 ns per 8 KiB. The 20,000-note fixture used 1,057 pages for memories and 234 for term documents. Even copying those tables once takes about 91 and 20 µs, respectively. Page counts describe the file, not actual disk reads. |
| PostgreSQL | A server block is 8 KiB. Its raw copy takes 171 ns. Over 300 local `PQexec` calls, `SELECT 1` took 39.75 µs median and returning 8 KiB of generated text took 160.29 µs. With six distinct exact and six stem postings, 12 requests become one. Eleven avoided replies at the trivial query rate represent 437 µs before planning or writes. |
| Allocation | The best 100,000-pair `malloc(128)` and `free` loop took 13.8 ns per pair. The dense ranking arrays saved 8,781,824 bytes in final capacity, equivalent to 184 µs for just one copy at the measured bandwidth. |
| Tokenization | Median of three 40,000-call loops on `synthetic mcp note 20000 run 111`, including exact and stem arrays and their disposal, fell from 1,779 to 578 ns, about 1,492 cycles in 0.6.1. |
| BM25 | The single-term arithmetic loop with varying length and fixed frequency reached 0.89 ns per score in both builds. That is 17.8 µs per 20,000 terms. SQLite joins, rank ordering, ID conversion and loading the winners account for work outside this loop. |
| JSON-RPC | Escaping a 1,700-byte string with one quote every 16 bytes in a reused output buffer took 5,446 → 2,259 ns, or about 5,828 cycles in 0.6.1. This isolates one string. Full MCP timings include request decoding, storage, framing, pipes and client work. |
| Distribution | The executable grew from 762,773 to 779,237 bytes. The Blood 0.0.29 web build produced 338,561 bytes of WASM, 129,376 gzipped. One raw memory copy takes about 7.1 µs. Instantiating an already compiled module in Node took 100.834 µs median over 50 runs, about 260,000 cycles or 0.60% of a 60 Hz frame. Download, compilation and browser rendering are separate. |

## Historical comparison of 0.6.0 against 0.5.1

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

### Changes in 0.6.0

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
