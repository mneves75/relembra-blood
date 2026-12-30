# Runtime compatibility

- Updated the checkout to the current remote main before branching.
- Reproduced the missing storage binding with Blood 0.4.0. The reference is the
  published Store contract, including rollback, redaction and reopening.
- Implemented the native Store binding and documented the integration contract.
- Native syntax checks and the MCP contract passed.
- Rechecked the schema under the SQLite writer lock and preserved the connection
  after rollback. Both regression cases passed through the native binding.
- Verified 7 native cases, 11 standalone PostgreSQL groups, 69 shared SQLite cases
  and 68 PostgreSQL cases. Tested the handoff smoke check with a disposable store.
- Reproduced a SQLite build refusing an existing zero-length VACUUM target.
  The private staging directory now contains a fresh output, shared only after
  verification. The installed package passed the two-runtime backup and
  no-overwrite checks.
- Corrected the expiry expectation against both real CLIs. Verified 282 CLI
  cases, the differential harness, cross-runtime migration, 11 launcher groups,
  40 bilingual retrieval scenarios and the updated bot and audit checks.
- Reviewed the new regression coverage with cccc. The scenarios cover the
  transaction dispatcher, writer lock, snapshot publication and frame parsing.
  Independent observers and intentional failure controls remain.
- Both installed host consumers identified the macOS executable after a
  successful reopen. Both failed against the prior version without a Store.
- Zig's linker driver rejected Blood's LLD flags. The Linux build now uses
  Clang and LLD with a temporary Debian sysroot. The executable passed real
  CLI, MCP, revision, scope and bot checks on four x86-64 Linux systems.
- The 11 standalone PostgreSQL groups passed again on 18.7. The shared suite
  passed on PostgreSQL 17.11 and SQLite with the reviewed macOS executable.
  See `tests.json` for the artifact identities and verification commands.
