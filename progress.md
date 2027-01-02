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

## 0.6.0 • Search, context and persistent sessions

- Verified that 0.5.0 lost Unicode postings on a shared synthetic store.
  Rechecked the same fixture after replacing the tokenizer, preserving
  term lengths and using round-trip scores.
- Measured both releases against the same 20,000 notes. Dense find used
  26.034 MB at peak, down from 94.503 MB. Median wake fell from 30.204 to
  11.623 ms. The macOS executable grew by 82,960 bytes.
- Ran TypeScript 1.0.0-beta.23's CLI suite against both executables. Each
  passed 282 cases. Blood also passed all 137 shared Store cases. Only the
  expected native release identifier is supplied by the version adapter.
- Confirmed that the XML check fails even if both executables return
  the same incorrectly unescaped markup. The genuine outputs passed.
- Rechecked both Linux storage backends, the published Node and Bun package
  and the bilingual site. See [verification evidence](tests.json) and
  [measurement and upgrade notes](docs/PERFORMANCE.md).
