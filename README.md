# relembra-blood

Clean-room MIT Blood (`0.0.25`) port of `relembra` core, formal models, MCP session, and CLI with native storage for SQLite schema 6 and PostgreSQL schema 4.

[Try the interactive examples](https://mneves75.github.io/relembra-blood/) or
[download v0.6.1](https://github.com/mneves75/relembra-blood/releases/tag/v0.6.1).

## Install the CLI

Run this in an empty directory on Apple Silicon macOS or x86-64 Linux with glibc
2.38+ and system SQLite. It checks the selected binary before installing it.

```sh
(
  set -eu
  case "$(uname -s)-$(uname -m)" in
    Darwin-arm64) asset=relembra-darwin-arm64 ;;
    Linux-x86_64) asset=relembra-linux-x64 ;;
    *) echo "Build from source on this platform" >&2; exit 1 ;;
  esac
  release=https://github.com/mneves75/relembra-blood/releases/download/v0.6.1
  curl -fsSLO "$release/$asset"
  curl -fsSLO "$release/SHA256SUMS"
  grep "  $asset$" SHA256SUMS > "$asset.sha256"
  if command -v sha256sum >/dev/null; then
    sha256sum -c "$asset.sha256"
  else
    shasum -a 256 -c "$asset.sha256"
  fi
  mkdir -p "$HOME/.local/bin"
  install -m 755 "$asset" "$HOME/.local/bin/relembra"
  "$HOME/.local/bin/relembra" --version
)
```

From a Git checkout run `relembra init` and `relembra mcp-config` to print
the integration snippets. Keep private backups of important stores.

## Use from Node or Bun

The optional [Relembra package](https://github.com/mneves75/relembra/tree/v1.0.0-beta.24)
exposes `relembra/blood` (tested against `1.0.0-beta.24`). Supply an absolute path to the verified
0.6.1 executable. The package does not install or locate a binary for you.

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

## Performance and data compatibility

On a shared M5 Pro, a search matching all 20,000 SQLite notes took
9.647 ms at the median in 0.6.1, down from 12.203 ms in the same run with
0.6.0. Peak resident memory fell from 26.001 to 7.684 MB. Version 0.6.1
sizes ranking memory to the query, fetches wake content after ordering
keys, and sends each document's PostgreSQL postings in one round trip.
See the
[paired measurements and reproduction steps](docs/PERFORMANCE.md).

The native indexer and guard now share Unicode 17 tables. New and revised
notes use the updated tokenizer. Opening an existing store preserves its
postings and uses the same SQLite 6 and PostgreSQL 4 schemas. For an older
index that missed Unicode terms, verify a JSONL export in a separate fresh
store before switching. Keep the original store and its backup.

Check older imports for identifiers longer than 128 UTF-8 bytes. Version
0.5.0 could accept up to 256 bytes. Like the TypeScript reference, 0.6.1
can refuse `wake` or `retract` on those records. See the
[upgrade guidance](docs/PERFORMANCE.md#reference-and-upgrade-limits).

## CLI, MCP and library compatibility

The reference is the TypeScript 1.0.0-beta.23 source. Build both binaries from
their checkouts. Set `TS_ROOT` to the reference checkout and `TS_BIN` to its
`bin/relembra`. Run the following with disposable synthetic data only. Install
the reference dependencies with its `scripts/init.sh` first. In this checkout,
`scripts/init.sh` checks the version declarations, runs Blood checks and tests,
then builds `bin/relembra` and its installer sidecar `bin/relembra.sha256`.
The optional launcher check also needs the local agy, sim and sync launchers and `RELEMBRA_SYNC_BIN`.

```sh
scripts/init.sh
bun scripts/mcp-contract.ts
bun scripts/audit-parity.ts
bun scripts/diff-conformance.ts
bun scripts/context-parity.ts
bun scripts/unicode.ts
TS_REPO="$TS_ROOT" bash scripts/b0-cross-runtime-check.sh
bun scripts/handoff-bot-e2e.ts
node scripts/cli-parity.ts
bun scripts/b3-dropin-e2e.ts
python3 scripts/postgres-e2e.py
bun scripts/upstream.ts
native="$PWD/bin/relembra"
(cd "$TS_ROOT" && bun eval/main.ts -- "$native" --eval-candidate)
```

The beta.23 CLI tests hardcode the previous native version. The runner
preloads [a fail-closed version adapter](scripts/upstream-version.ts) that
substitutes only the expected Blood version in memory, using the native
manifest. Changes to the upstream pin require review. The reference executable,
test files, behavioral assertions and expected TypeScript version stay intact.
Each CLI test file runs in an isolated Bun environment so help flags recorded
by one file cannot change the command coverage check in another.

The context comparison checks complete MCP replies, including failures. If
SQLite returns an integer outside the JavaScript safe range, the tool refuses
the request with `invalid-argument`. If rendering finds invalid revision
metadata, the JSON-RPC response carries error `-32603` with code `internal`.
Both cases leave the session available for subsequent requests. An exact ID
lookup checks stored integers before filtering the row by scope and status.
It does not read the search index when a visible, live note matches.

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
