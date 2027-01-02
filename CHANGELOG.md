# Changelog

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
