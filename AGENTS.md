This is a Blood workspace (`workspace.blood` lists member packages).
Run `blood guide` for syntax/laws, `blood guide std` for typed stdlib signatures, and `blood guide list` for all topics.
Run `blood check` and `blood test` after edits (both auto-sync disk).

Use the workspace toolchain pin (`BLOOD_TOOLCHAIN=0.0.25`). Verify the release
binary directly. A binary already installed on PATH may be a different version.
Run `scripts/init.sh` to build it with the checksum used by the installer suite.
For storage changes run both `python3 scripts/postgres-e2e.py` and
`TS_ROOT=/path/to/relembra bun scripts/upstream.ts` with synthetic data.
Keep the native protocol private to trusted hosts. Scope and bot identity belong
to the launcher. See [the integration contract](docs/STORE.md).
The website under `site/` is a separate Blood `0.0.29` workspace built with
`site/build.sh`; leave the product workspace pinned to `0.0.25`.
