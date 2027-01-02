# Changelog

## 0.6.1 — 2027-01-02

- Store document positions in encounter order and size BM25 frequencies
  to the query. Damaged-index checks can replay that order directly.
- Rank SQLite wake keys before reading note bodies. Scopes with summaries
  or exceptional metadata still run the full coverage and conversion checks.
- Send a note's exact and stem postings to PostgreSQL in one parameterized
  statement. SQLite binds scope and position once per document.
- Search the sorted stop-word list and copy runs of plain UTF-8 when
  rendering JSON. Keep SQLite 6, PostgreSQL 4, CLI, JSONL and MCP contracts.
- Optimize the benchmark-only Rust program (`site/tools/rust`): borrow SQLite
  wake columns instead of repeating SQL metadata expressions, suppress
  redundant stem joins on full exact matches, check warm MCP exposures in one
  read transaction while rechecking every tombstone, insert notes via rowid,
  and refresh `site/data/bench.json` against TypeScript `1.0.0-beta.24`.

## 0.6.0 — 2027-01-02

- Reduce search allocations, preserve full-length terms, reuse result lookups
  and return full-precision BM25 scores. Search uses Unicode 17 decomposition,
  case context, marks and word categories compatible with the TypeScript host.
- Align note validation, identifier limits, summary coverage, trust ordering,
  context budgets, erasure ordering and MCP responses with TypeScript
  1.0.0-beta.23. Validate summary metadata even when a brief is full.
- Preserve the error reported by MCP `brief` and `find`. Invalid render
  metadata produces an internal error. Check SQLite integer conversions for
  exact IDs, tombstones, index reads and wake candidates, even when the
  budget cannot fit an empty frame. SQLite skips stem lookups when every
  document already contains the exact term.
- Read tied SQLite candidates in session-first order. Keep missing document
  positions in the first batch. PostgreSQL counts only joined documents.
  Treat only a stored 1 as pinned in SQLite. Skip the wake tail scan if
  recent metadata already requires a full read.
- Keep an MCP connection between calls, revalidate schema and access, release
  snapshots promptly and check existing exposures in one read.
- Bound wake candidates using trusted rows, preserving ties, older pins,
  revised notes, malformed metadata checks and an unbounded fallback.
- Share the synthetic benchmark corpus and verify result equality before timing.
  Refresh both locales and recordings, reuse search data in the browser and
  reduce the WebAssembly payload from 494,333 to 338,561 bytes.
- Retain SQLite schema 6, PostgreSQL schema 4 and the JSONL format. Opening a
  store preserves older index entries. See [upgrade notes](docs/PERFORMANCE.md).

## 0.5.1 — 2027-01-01

- Keep the MCP stdio server's database connection open across tool calls on
  SQLite and PostgreSQL, cache parsed tool input schemas, sync external SQLite
  changes via `PRAGMA data_version` / inode / mode / schema / `wal_scrub` checks,
  end PostgreSQL read snapshots between calls, and skip redundant exposure write
  transactions after verifying no rendered ID was tombstoned.
- Switch `wake` (`rb_build_wake_xml`) to a two-pass key-first query that fetches
  full memory rows only for entries that can fit the byte budget, with strict
  `id ASC` tie-breaking on equal `(bucket, seq)` runs and portable `length(id)`.
- Shrink the initial `PosAcc` ranking hash table from 1024 to 64 slots and
  remove the duplicate `"do"` stop-word entry in `packages/core/lib.blood` and
  `packages/store_sqlite3/c/shim.c`.
- Add binary download, SHA-256 verification, and install steps to `README.md`,
  refresh `site/data/*` and the 3-way Blood/TypeScript/Rust benchmark results,
  and preserve 100% parity with TypeScript `1.0.0-beta.23` (including existing
  stemmer and credential-guard behavior).

## 0.5.0 — 2026-12-30

- Add a native transactional Store for the optional `relembra/blood` host
  binding. SQLite and PostgreSQL share the existing on-disk and event formats.
  Keep the JavaScript package and native executable independently versioned.
- Support write fencing, import checkpoints, indexed search snapshots, promotion
  links, carrier recording and erasure delivery through the host interface.
- Expose SQLite read-only handles, change detection, scrub status and private
  backups with no overwrite. Existing CLI and MCP users need no JavaScript.
- Validate handoff flags before mutation, reject malformed expiry values and
  keep revisions intact after invalid requests. Retain explicit non-Git bot slots.
- Align recall and pending defaults, empty arguments, duplicate summary sources,
  setup and export validation with the TypeScript reference.

## 0.4.0

- Introduce opt-in PostgreSQL for the standalone CLI and MCP server through
  libpq. SQLite remains the default.
