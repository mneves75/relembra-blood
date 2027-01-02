# relembra-blood

Clean-room MIT Blood (`0.0.25`) port of `relembra` core, formal models, MCP session, and CLI with native storage for SQLite schema 6 and PostgreSQL schema 4.

Site and interactive exhibits: [mneves75.github.io/relembra-blood](https://mneves75.github.io/relembra-blood/).

## Install

Prebuilt binaries for `v0.5.1` are published on GitHub Releases. Verify the SHA-256 checksum before running:

```sh
# macOS (Apple Silicon)
curl -fLO https://github.com/mneves75/relembra-blood/releases/download/v0.5.1/relembra-darwin-arm64 &&
  curl -fLO https://github.com/mneves75/relembra-blood/releases/download/v0.5.1/SHA256SUMS &&
  grep '  relembra-darwin-arm64$' SHA256SUMS | shasum -a 256 -c - &&
  mkdir -p ~/.local/bin &&
  install -m 755 relembra-darwin-arm64 ~/.local/bin/relembra

# Linux (x86-64, glibc 2.38+ and system libsqlite3)
curl -fLO https://github.com/mneves75/relembra-blood/releases/download/v0.5.1/relembra-linux-x64 &&
  curl -fLO https://github.com/mneves75/relembra-blood/releases/download/v0.5.1/SHA256SUMS &&
  grep '  relembra-linux-x64$' SHA256SUMS | sha256sum -c - &&
  mkdir -p ~/.local/bin &&
  install -m 755 relembra-linux-x64 ~/.local/bin/relembra

# Initialize inside a Git repository (prints hook and MCP snippets without editing host configs)
relembra init
relembra mcp-config
```

## Use from Node or Bun

The optional [Relembra package](https://github.com/mneves75/relembra/tree/v1.0.0-beta.23)
exposes `relembra/blood` in 1.0.0-beta.23. Supply an absolute path to the verified
0.5.1 executable. The package does not install or locate a binary for you.

```ts
import { createRelembra } from "relembra";
import { openBloodStore } from "relembra/blood";

const store = await openBloodStore({ executable, backend: "sqlite", home });
try {
  const memory = createRelembra({ store, policy });
  await memory.note(context, { scope: "project-a", text: "Tests need TZ=UTC.", provenance });
} finally {
  await store.close();
}
```

The host supplies `policy`, authenticated context and provenance. Use an absolute
`home` directory. The database file is `relembra.db`. For an existing safe SQLite
snapshot, `readOnly: true` prohibits writes and creation. A writable SQLite handle
supports `dataVersion()`, `walScrubPending()` and no-clobber `backup(path)`.
For PostgreSQL, pass `{ executable, backend: "postgres", url, schema }`.
The child owns its libpq connection. Applications passing a pool or custom SQL
client to `relembra/postgres` can keep that adapter.

The application can use the package's normal policy, IDs, fencing, promotion,
retention, export, import, audit, erasure and pi-durable APIs with this store.
The JavaScript host runs callbacks and ranking choices. The native executable
persists each transaction, including the term index, in the selected database.
See [host integration](docs/STORE.md) for failure handling and trust boundaries.

## Native PostgreSQL

SQLite remains the default. Set `RELEMBRA_BACKEND=postgres` and a
`RELEMBRA_POSTGRES_URL` in the trusted launcher environment to use PostgreSQL
for CLI and MCP memories. The binary uses the standard [libpq client](https://www.postgresql.org/docs/current/libpq.html)
directly. There is no Node, Bun, TypeScript, psql subprocess, SQLite mirror or
JSONL transfer in this path. A URL by itself leaves SQLite selected.

Build from this checkout with Blood 0.0.25 and the system SQLite development
files. A PostgreSQL client library is needed at runtime only for this backend
(`libpq.so.5` on Linux, Homebrew libpq or PostgreSQL on macOS).

```sh
mkdir -p bin
blood build relembra_cli.main --release -o bin/relembra

# Local example with an existing database and a dedicated, non-superuser role.
export RELEMBRA_BACKEND=postgres
export RELEMBRA_POSTGRES_URL='postgresql:///memory_demo'
export RELEMBRA_SCOPE=demo
bin/relembra init --json
bin/relembra note 'Café em Recife' --json
bin/relembra find cafe --json
bin/relembra check --json
```

- The default schema is `relembra`. Set `RELEMBRA_POSTGRES_SCHEMA` to use
  another. Names use 1–63 lowercase ASCII letters, digits or underscores,
  starting with a letter or underscore. The prefix `pg_` is reserved.
- The role must own the schema and relations or be a member of their owning
  role. Initial creation needs permission to create the schema. Use a
  dedicated schema with no untrusted writers. The store supports PostgreSQL
  schema versions 1–4, including migration to version 4. Back up existing
  stores before upgrading. The CLI and the TypeScript adapter can share
  version 4. Stop older clients during migrations.
- `init` creates a missing store. Missing configuration, a connection failure,
  a newer schema or a missing client library stops the operation. No command
  switches to a local memory database after a PostgreSQL failure.
- Start `bin/relembra mcp` with the same environment. The generated hook and
  `mcp-config` preserve backend and schema without emitting the connection URL.
  Supply the URL separately when starting the process. Git and bot handoff
  records remain machine-local under `RELEMBRA_HOME`. The evaluation harness
  also requires its own isolated SQLite store.
- Writes use READ COMMITTED, the shared store lock and the PostgreSQL clock.
  Read-only multi-query commands use a consistent snapshot. Retry a busy
  operation when the competing transaction finishes. If a commit outcome is
  unknown, verify the result and reuse the original `--op-id` for a retryable
  write. PostgreSQL manages WAL, dead tuples, backups and replicas. Redaction
  removes application-visible content and records pending erasures.

`check` compares live rows with the search index, the totals for each scope
and the list of erased IDs. It validates application data. PostgreSQL operators
remain responsible for physical integrity checks and recovery.

Run `python3 scripts/postgres-e2e.py` as a non-root user with `pg_config`
and PostgreSQL server tools installed. The test creates and stops its own
private, socket-only cluster, uses an ordinary database role for the CLI
and runs the binary with an empty executable search path. It never takes a
database URL from the caller.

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

## Packages and native capabilities

- `packages/core`: `caps: []` — pure guard, pt-BR/en accent-folded tokenizer/stemmer, BM25 constants, CaMeL XML escaping, UTF-8 byte-safe slicing, `AGENT_INSTRUCTIONS_TEXT`, overlap/one-time audit helpers. Zero `.Net`, zero `.Fs`, zero `.Process`, zero FFI.
- `packages/verify_models`: `caps: []`, `test_caps: []` — exhaustive BFS models using Blood `pkg/verify` (`MemoryLifecycle`, `ErasureOutbox`, `AuthorityFence`, `OpIdIdempotency`) plus 4 fail-first `verify.breaks` mutation gates.
- `packages/mcp`: `caps: []` — Blood `pkg/mcp` (`jsonrpc 0.1.0`, `mcp 0.1.0`) 10-tool catalog, session, and line framer.
- `apps/relembra`: `caps: [.Clock, .Env, .Fs, .Net, .Process, .Stdio]` — declares network access for PostgreSQL and builds a native CLI (`bin/relembra`).
- `packages/store_sqlite3`: `caps: [.Clock, .Env, .Fs, .Net, .Process, .Stdio]`, granted `allow_ffi: true` for its native layer (`c/db.c`, `c/postgres.c`, the `c/sdk*.c` binding, `c/shim.c`, `c/sys_workspace.c`, `c/transfer.c` and local headers) linked against SQLite 3 with `-DSQLITE_OMIT_LOAD_EXTENSION`, `-DSQLITE_DQS=0`, `SQLITE_DBCONFIG_DEFENSIVE=1`, load-extension disabled, and DQS disabled at runtime. Native C code runs outside Blood's memory and capability checker.

Why not `pkg/bsqlite`? Blood `0.0.25` `pkg/bsqlite` refuses writes on expression indexes (`memories_by_origin`), lacks `PRAGMA secure_delete = ON`, `PRAGMA data_version`, and `VACUUM INTO`, and defaults new files to `0644`.

## Historical results (Phases B0–B2)

- **B0 kill-gate (`scripts/b0-cross-runtime-check.sh`):** PASS (bidirectional Schema 6 interop Blood <-> TS, `memories_by_origin` intact, mode `0600`, symlink refusal, concurrent writers, `kill -9` crash recovery, `PRAGMA integrity_check = ok`, 0 canary bytes in raw `.db`/`-wal`/`-shm`, `walScrubPending = false`).
- **B1 differential conformance (`scripts/diff-conformance.ts`):** PASS (10/10 guard cases, 6/6 pt-BR/en queries, byte-identical `wake`, 5/5 JSONL export records).
- **B1 formal verification (`blood test`):** 7/7 tests pass, including 4 exhaustive BFS proofs and 4 `verify.breaks` mutation gates.
- **B2 real TS eval harness (`../relembra` `bun run eval -- ../relembra-blood/bin/relembra --eval-candidate`):** **gate: PASS** (40/40 en + pt-BR: `hit@5 = 1`, `MRR = 1`, `abstention = 1`, `scope denial = 1`, `wake coverage = 1`, `leaks = 0`, `superseded served = 0`, `label violations = 0`, `failed = 0`, `restarts = 0`).
- **Benchmarks (`BENCHMARK-B0.md`, `BENCHMARK-B2.md`):**
  - Cold 1,000-memory `wake`: **4.99 ms** median vs Bun AOT **16.19 ms**.
  - Cold 1,000-memory `find`: **6.09 ms** median vs Bun AOT **14.13 ms**.
  - Warm 20,000-memory `find` (posting-list index, 100 runs): **1.292 ms** median, **1.857 ms** p95 (target `<= 50 ms`).
  - Cold 20,000-memory `find` (25 runs): **10.01 ms** median (**23.06 ms** p95) vs Bun AOT **30.31 ms** median (**79.75 ms** p95).

## CLI, MCP and library compatibility

The reference is the TypeScript 1.0.0-beta.23 source. Build both binaries from
their checkouts. Set `TS_ROOT` to the reference checkout and `TS_BIN` to its
`bin/relembra`. Run the following with disposable synthetic data only. Install
the reference dependencies with its `scripts/init.sh` first. In this checkout,
`scripts/init.sh` checks the version declarations, runs Blood checks and tests,
then builds `bin/relembra` and its installer sidecar `bin/relembra.sha256`.
The optional launcher
check also needs the local agy, sim and sync launchers and `RELEMBRA_SYNC_BIN`.

```sh
scripts/init.sh
bun scripts/mcp-contract.ts
bun scripts/audit-parity.ts
bun scripts/diff-conformance.ts
TS_REPO="$TS_ROOT" bash scripts/b0-cross-runtime-check.sh
bun scripts/handoff-bot-e2e.ts
node scripts/cli-parity.ts
bun scripts/b3-dropin-e2e.ts
python3 scripts/postgres-e2e.py
bun scripts/upstream.ts
native="$PWD/bin/relembra"
(cd "$TS_ROOT" && bun eval/main.ts -- "$native" --eval-candidate)
```

The upstream runner checks the executable's own version, the reference help URL
and the native storage profile. It then exercises the same durable Store cases
with independent SQLite file and PostgreSQL table readers. The PostgreSQL suite
uses a disposable Docker container. The standalone integration script uses an
isolated local cluster. Recheck the ten MCP tool definitions after every reference
change. Regenerate the catalog with `bun scripts/mcp-contract.ts --write`.

The two products have separate release numbers. Native PostgreSQL for CLI and
MCP and explicitly bound non-Git bot handoffs are Blood extensions. The TypeScript
CLI remains SQLite-only. Running JavaScript integrations requires a JavaScript
host. Neither JavaScript nor an npm installation is needed by the standalone
Blood binary. See [the changelog](CHANGELOG.md) for release-specific changes.

## Release verification

Build the macOS arm64 binary with the workspace toolchain as shown above.
On Apple Silicon, `scripts/build-linux.sh` cross-compiles the same source for
x86-64 Linux using LLVM and LLD 22. It verifies seven Debian 13 packages
against pinned SHA-256 values, then extracts the C headers, startup objects
and libraries into a temporary sysroot. No system installation is required.
The executable loads the target's `libsqlite3.so.0` at runtime.
Set `LLVM_BIN` to the LLVM bin directory, `LLD` to the path of `ld.lld`
and `LINUX_CACHE` to reuse verified downloads. For a clean checkout run
`blood pkg fetch` first and check that `package.lock` is unchanged.
Check the resulting binary on Linux before release, including its local
SQLite path and the optional PostgreSQL connection.

For a release, keep the reviewed SHA256SUMS in the ignored directory
`.scratch/security-gate/<commit>/`. Stage the same manifest, `relembra-darwin-arm64`
and `relembra-linux-x64` together in its `assets/` subdirectory. Run
`scripts/verify-live.sh staging` before publishing. After publication run
`scripts/verify-live.sh production` to confirm the remote annotated tag points to
HEAD and the two freshly downloaded binaries match the reviewed hashes. Supply
a reviewed Git revision as the second argument to check a rollback candidate.
