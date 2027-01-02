This is a Blood workspace (`workspace.blood` lists member packages).
Run `blood guide` for syntax/laws, `blood guide std` for typed stdlib signatures, and `blood guide list` for all topics.
Run `blood check` and `blood test` after edits (both auto-sync disk).

Use the workspace toolchain pin (`BLOOD_TOOLCHAIN=0.0.25`). Verify the release
binary directly. A binary already installed on PATH may be a different version.
Run `scripts/init.sh` to build it with the checksum used by the installer suite.
For storage changes run both `python3 scripts/postgres-e2e.py` and
`TS_ROOT=/path/to/relembra bun scripts/upstream.ts` with synthetic data.
Use TypeScript `v1.0.0-beta.23` for parity. Set `TS_ROOT` and `TS_BIN` as
described in the README. Run `bun scripts/diff-conformance.ts` and
`bun scripts/context-parity.ts` for indexing, guard or rendering changes.
Compare complete MCP replies on success, refusal and JSON-RPC errors.
Keep the session scope first in SQLite ranking checks. Compare PostgreSQL
scores with the TypeScript PostgreSQL adapter on the same synthetic rows.
Check generated Unicode tables with `bun scripts/unicode.ts` on Unicode 17.
Use `BASE_PATH=/relembra-blood site/build.sh` for the separate Blood 0.0.29
website. Refresh its release checksum, recordings and benchmarks together.
Keep the native protocol private to trusted hosts. Scope and bot identity belong
to the launcher. See [the integration contract](docs/STORE.md).
