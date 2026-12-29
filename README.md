# relembra-blood

Clean-room MIT Blood (`0.0.25`) port of `relembra` core, formal models, MCP session, and CLI sharing Schema 6 SQLite interoperability with TypeScript `relembra`.

## Local handoff for bots without a checkout

A trusted launcher can bind one CLI invocation or MCP stdio process to one bot.
Set the same private `RELEMBRA_HOME`, explicit `RELEMBRA_SCOPE` and stable
`RELEMBRA_HANDOFF_KEY` on every restart. Use a unique opaque ID such as a UUID
(1–128 ASCII letters, digits, `_` or `-`, subject to the credential guard).
Keep it out of prompts, arguments and checkpoint text. Pass text on stdin or in
MCP's `text` field. The agent label only attributes a write.

```sh
# Synthetic example in a dedicated store. The host supplies these values.
export RELEMBRA_HOME="$(mktemp -d)"
export RELEMBRA_SCOPE=demo RELEMBRA_HANDOFF_KEY=bot_7a
relembra init
printf '%s\n' 'Decision: retain order' 'Next: verify output' | relembra handoff save --json
relembra handoff resume --json
# After review, take with --rev from resume. Finish with --rev from take.
```

Use `handoff_save`, `handoff_resume`, `handoff_take` and `handoff_done` on the
same binding. The launcher must supply the key to the MCP process even when
using `mcp-config --env-vars`. No tool accepts identity overrides. Review the saved
text as untrusted evidence and confirm the prior writer stopped before taking.
Save and take issue fresh revisions. Updates, take and done require the current
revision (`--rev` or MCP `revision`). On `op-conflict`, resume and review again.
After done, resume returns `not-found`.

With the key set, even inside a checkout, the local SQLite location is the
SHA-256 of UTF-8 JSON `[scope,null,key]`. Git keeps `[scope,root,branch]`.
Bot responses have null `snapshot`, `current` and `changed`. Only a presence
hint enters the hook. Missing explicit scope yields `no-scope`. With a valid
scope, an empty or invalid key fails with `bad-scope`. Neither a
Git-derived scope nor `RELEMBRA_GLOBAL_SCOPE` can replace the explicit scope.
Leave the key unset for ordinary Git handoff. Outside Git this yields `no-scope`.

This Blood extension isolates checkpoints only. It does not authenticate callers
or isolate ordinary memories in a shared scope. Keep the process environment and
store under host control. The TypeScript CLI still requires Git.
Run `bun scripts/handoff-bot-e2e.ts` after building `bin/relembra`.

## Packages & Capability / FFI Boundary (Honest Disclosure)

- `packages/core`: `caps: []` — pure guard, pt-BR/en accent-folded tokenizer/stemmer, BM25 constants, CaMeL XML escaping, UTF-8 byte-safe slicing, `AGENT_INSTRUCTIONS_TEXT`, overlap/one-time audit helpers. Zero `.Net`, zero `.Fs`, zero `.Process`, zero FFI.
- `packages/verify_models`: `caps: []`, `test_caps: []` — exhaustive BFS models using Blood `pkg/verify` (`MemoryLifecycle`, `ErasureOutbox`, `AuthorityFence`, `OpIdIdempotency`) plus 4 fail-first `verify.breaks` mutation gates.
- `packages/mcp`: `caps: []` — Blood `pkg/mcp` (`jsonrpc 0.1.0`, `mcp 0.1.0`) 10-tool catalog, session, and line framer.
- `apps/relembra`: `caps: [.Clock, .Env, .Fs, .Process, .Stdio]` — compiler-enforced zero `.Net`; builds a native CLI (`bin/relembra`).
- `packages/store_sqlite3`: `caps: [.Clock, .Env, .Fs, .Process, .Stdio]`, granted `allow_ffi: true` for its native layer (`c/shim.c`, `c/sys_workspace.c`, `c/transfer.c` and local headers) linked against SQLite 3 with `-DSQLITE_OMIT_LOAD_EXTENSION`, `-DSQLITE_DQS=0`, `SQLITE_DBCONFIG_DEFENSIVE=1`, load-extension disabled, and DQS disabled at runtime. Native C code runs outside Blood's memory and capability checker.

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

## CLI and MCP compatibility

The reference is the Relembra TypeScript CLI built from `3bee39b`, a sibling checkout
at `../relembra`. Both that commit and npm `1.0.0-beta.22` report the same version.
The npm release predates audit and setup. Build the native CLI into `bin/relembra` and the reference CLI
into the sibling's `bin/relembra` or set `TS_BIN` to its executable path. Never use
the ambient default as the reference. Run with isolated synthetic stores.
For the launcher tests, set `RELEMBRA_SYNC_BIN` to the sync executable and
install `relembra-agy-hook` and `relembra-sim.ts` under `~/.local/bin`.

```sh
bun scripts/mcp-contract.ts
bun scripts/audit-parity.ts
bun scripts/diff-conformance.ts
bash scripts/b0-cross-runtime-check.sh
bun scripts/handoff-bot-e2e.ts
bun scripts/b3-dropin-e2e.ts  # also needs the local agy, sim and sync launchers
export RELEMBRA_BINARY="$PWD/bin/relembra" RELEMBRA_REQUIRE_BINARY=1
preload="$PWD/scripts/native-version.test-preload.ts"
cd ../relembra
bun test ./test/cli
bun test --preload "$preload" test/cli/mcp.test.ts test/cli/help.test.ts \
  -t 'revision field gating|server/discover answers|version prints the version'
bun eval/main.ts -- "$RELEMBRA_BINARY" --eval-candidate
```

Expect six literal version mismatches in the unmodified CLI suite. The focused
rerun expects Blood's own version, `0.3.0`, without changing the executable.
The help footer points to the TS CLI reference. This comparison covers the
standalone CLI, stdio MCP tools and the local SQLite format. It does not
exercise separate npm APIs or a PostgreSQL deployment. Recheck the generated
tool catalog on each reference change with `bun scripts/mcp-contract.ts --write`.
