# relembra-blood

Clean-room MIT Blood (`0.0.25`) port of `relembra` core, formal models, MCP session, and CLI sharing Schema 6 SQLite interoperability with TypeScript `relembra`.

## Packages & Capability / FFI Boundary (Honest Disclosure)

- `packages/core`: `caps: []` — pure guard, pt-BR/en accent-folded tokenizer/stemmer, BM25 constants, CaMeL XML escaping, UTF-8 byte-safe slicing, `AGENT_INSTRUCTIONS_TEXT`, overlap/one-time audit helpers. Zero `.Net`, zero `.Fs`, zero `.Process`, zero FFI.
- `packages/verify_models`: `caps: []`, `test_caps: []` — exhaustive BFS models using Blood `pkg/verify` (`MemoryLifecycle`, `ErasureOutbox`, `AuthorityFence`, `OpIdIdempotency`) plus 4 fail-first `verify.breaks` mutation gates.
- `packages/mcp`: `caps: []` — Blood `pkg/mcp` (`jsonrpc 0.1.0`, `mcp 0.1.0`) 9-tool catalog, session, and line framer.
- `apps/relembra`: `caps: [.Clock, .Env, .Fs, .Process, .Stdio]` — compiler-enforced zero `.Net`; builds to a `670 KB` macOS arm64 release binary (`bin/relembra`).
- `packages/store_sqlite3`: `caps: [.Clock, .Fs, .Stdio]`, granted `allow_ffi: true` solely for its narrow audited C shim (`c/shim.c`, `c/json_mini.h`, `rb_sqlite_*`) linked against SQLite 3 with `-DSQLITE_OMIT_LOAD_EXTENSION`, `-DSQLITE_DQS=0`, `SQLITE_DBCONFIG_DEFENSIVE=1`, load-extension disabled, and DQS disabled at runtime. Native C code runs outside Blood's memory and capability checker.

Why not `pkg/bsqlite`? Blood `0.0.25` `pkg/bsqlite` refuses writes on expression indexes (`memories_by_origin`), lacks `PRAGMA secure_delete = ON`, `PRAGMA data_version`, and `VACUUM INTO`, and defaults new files to `0644`.

## Verified Results (Phases B0–B2)

- **B0 kill-gate (`scripts/b0-cross-runtime-check.sh`):** PASS (bidirectional Schema 6 interop Blood <-> TS, `memories_by_origin` intact, mode `0600`, symlink refusal, concurrent writers, `kill -9` crash recovery, `PRAGMA integrity_check = ok`, 0 canary bytes in raw `.db`/`-wal`/`-shm`, `walScrubPending = false`).
- **B1 differential conformance (`scripts/diff-conformance.ts`):** PASS (10/10 guard cases, 6/6 pt-BR/en queries, byte-identical `wake`, 5/5 JSONL export records).
- **B1 formal verification (`blood test`):** 7/7 tests pass, including 4 exhaustive BFS proofs and 4 `verify.breaks` mutation gates.
- **B2 real TS eval harness (`../relembra` `bun run eval -- ../relembra-blood/bin/relembra --eval-candidate`):** **gate: PASS** (40/40 en + pt-BR: `hit@5 = 1`, `MRR = 1`, `abstention = 1`, `scope denial = 1`, `wake coverage = 1`, `leaks = 0`, `superseded served = 0`, `label violations = 0`, `failed = 0`, `restarts = 0`).
- **Benchmarks (`BENCHMARK-B0.md`, `BENCHMARK-B2.md`):**
  - Cold 1,000-memory `wake`: **4.99 ms** median vs Bun AOT **16.19 ms**.
  - Cold 1,000-memory `find`: **6.09 ms** median vs Bun AOT **14.13 ms**.
  - Warm 20,000-memory `find` (posting-list index, 100 runs): **1.292 ms** median, **1.857 ms** p95 (target `<= 50 ms`).
  - Cold 20,000-memory `find` (25 runs): **10.01 ms** median (**23.06 ms** p95) vs Bun AOT **30.31 ms** median (**79.75 ms** p95).

## Scope Note

No remote GitHub repository has been created; this repository is local-only on `main`.
