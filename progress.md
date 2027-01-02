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

# v0.5.1 performance and parity release

- Restored accidentally staged `site/` deletions in the primary checkout (`main` `7a69563`).
- Kept 100% parity with TypeScript `1.0.0-beta.23` (left `-ns` -> `-m` stemmer and credential guard rules unchanged).
- Reused a persistent `RbDb` handle in the MCP stdio server with cached tool input schemas, SQLite `PRAGMA data_version` / inode / mode / schema / `wal_scrub` sync, explicit `rb_db_end_snapshot` between PostgreSQL calls, and read-before-write exposure check with tombstone verification (`rb_has_tombstoned_id`).
- Switched `rb_build_wake_xml` to a two-pass key-first query with portable `length(id)`, atomic SQLite `BEGIN DEFERRED` snapshot, and strict `id ASC` tie-breaking on equal `(bucket, seq)` runs; reduced initial `PosAcc` hash table from 1024 to 64 slots; removed duplicate `"do"` stop-word in `packages/core/lib.blood` and `packages/store_sqlite3/c/shim.c`.
- Added persistent MCP reuse, WAL-scrub, external write/redaction, and `wake` tie-break/UTF-8/XML parity tests in `scripts/b3-dropin-e2e.ts` (12/12) and `scripts/postgres-e2e.py` (12/12).
- Verified `blood check`, `blood test` (7/7), `mcp-contract`, `audit-parity`, `diff-conformance`, `b0-cross-runtime-check`, `handoff-bot-e2e`, `cli-parity`, `test/blood.test.ts` (137/137 SQLite + PostgreSQL), `eval-candidate` (40/40 PASS), and `site/tools/parity.mjs` against Rust bench (2543 notes, 28973 index rows, 800 searches, 240 wake-ups, 600 MCP reads).
- In `test/cli`: 271 passed, 0 behavioral failures; 6 assertions matched only the hardcoded `"0.5.0"` constant in the read-only reference repo (`test/cli/support.ts:41`), and `test/cli/mcp-sdk.test.ts` lacked optional `@modelcontextprotocol/client` in that checkout.
- Re-recorded `site/data/*` and ran 3-way interleaved `bench.mjs` (`60` cold / `300` warm, load 7.83–8.71): `wake-20000` dropped 27.16 → 9.982 ms (tied with Rust 9.906 ms, 2.08× faster than TS 20.776 ms); `mcp-note-1000` 1.577 → 0.245 ms and `mcp-note-20000` 1.720 → 0.406 ms (now faster than TS 0.282 / 0.471 ms); `mcp-find-1000` 0.441 → 0.185 ms and `mcp-find-20000` 0.557 → 0.302 ms.
- Added macOS/Linux download + SHA-256 verification + install steps to `README.md`, bumped versions across code/docs/site to `0.5.1`.
- Cross-compiled `bin/relembra-linux-x64` (`980c3375...`), confirming only `libm.so.6`, `libsqlite3.so.0`, and `libc.so.6` (`DT_NEEDED`), max `GLIBC_2.38`, no eager `libpq`.
- Round 1 independent review (`gpt-6.3-astra` `high`) blocked `27031d98` with 4 High and 3 Medium findings. Fixed all 7: unconditional dir/sidecar/inode revalidation in `mcp_sync_external`; schema revalidation inside write locks (SQLite & PG) and PG read snapshots; `g_mcp_scrub_needed` initialized from persisted `wal_scrub` state with `data_version` step-failure reopen; exact TS `wakeOrder`/`coveredIds` summary ordering and irreversible `full -> index -> stop` phases (mirrored in Rust bench); tightened non-error post-redaction checks + live `chmod` refusal/recovery + budget `84` + summary `wake` parity tests; `&&`-chained targeted checksum install commands in `README.md`.
- Rebuilt `bin/relembra` (`56adb220...`) and `bin/relembra-linux-x64` (`980c3375...`), re-passed the full parity/storage matrix (`b3-dropin-e2e` 12/12, `postgres-e2e` 12/12, `test/blood.test.ts` 137/137, `eval-candidate` 40/40, Rust `parity.mjs`), re-recorded `site/data/*`, re-ran `bench.mjs` (`load 8.47-12.92`: `wake-20000` 10.961 ms vs TS 19.496 ms / Rust 9.152 ms; `mcp-note-1000` 0.231 ms vs TS 0.249 ms; `mcp-note-20000` 0.296 ms vs TS 0.328 ms; `mcp-find-1000` 0.172 ms; `mcp-find-20000` 0.234 ms), cleaned Rust `target`, and rebuilt `site/dist` (18/18 tests).
- Round 2 independent review (`gpt-6.3-astra` `high`) cleared all Critical/High findings on `973c462e` and returned BLOCK on 5 Medium items. Fixed all 5: `mcp_release_or_discard` in `transfer.c` covering `wake`, `find`/`brief` ranking & exposure, and write commits; finalize/NULL `g_mcp_dv_stmt` on initial `PRAGMA data_version` step failure and reopen if unset; exact TS `validate` metadata bounds (`id` 1..128 UTF-8 B, `scope` 1..256 UTF-8 B, `revision_number` 1..9007199254740991, `|revised_at| <= 8640000000000000`) in Pass 1 SQL of `rb_build_wake_xml` and Rust bench `store.rs`; UTF-16 code-unit tie-breaker (`cmp_utf16`) in `cmp_wake_tie`; strict post-redaction `content[0].text` checks in `b3-dropin-e2e.ts` and `postgres-e2e.py` plus UTF-16 tie-break and corrupt trailing-row validation tests.
- Rebuilt `bin/relembra` (`67132858...`, `679973` B) and `bin/relembra-linux-x64` (`04f7f0e5...`, `685912` B, max `GLIBC_2.38`, no eager `libpq`), re-passed the full matrix (`blood test` 7/7, `b3-dropin-e2e` 12/12, `postgres-e2e` 12/12, `test/blood.test.ts` 137/137 in 4.78s, `eval-candidate` 40/40, Rust `parity.mjs`), refreshed `site/data/*` and 3-way `bench.mjs` (`load 6.87-7.59`: `start` 1.542 ms vs TS 9.999 / Rust 1.579, `wake-20000` 13.881 ms vs TS 18.555 / Rust 12.059, `mcp-note-1000` 0.218 ms vs TS 0.235, `mcp-note-20000` 0.223 ms vs TS 0.241, `mcp-find-1000` 0.161 ms, `mcp-find-20000` 0.218 ms), ran `cargo-audit` (42 crates, 0 vulns) and `cargo clean` (82.8 MiB), rebuilt `site/dist` (18/18 tests), and verified rendered output in `agent-browser`.

## 0.6.0 • Search, context and persistent sessions

- Verified that 0.5.0 lost Unicode postings on a shared synthetic store.
  Rechecked the same fixture after replacing the tokenizer, preserving
  term lengths and using round-trip scores.
- Measured 0.5.1 and 0.6.0 against the same 20,000 notes. Dense find used
  26.001 MB at peak, down from 95.060 MB. Median wake fell from 13.549 to
  10.860 ms. The macOS executable grew by 82,800 bytes. With a 1,024-byte
  budget, selective briefs took 3.123 ms longer and dense briefs took
  12.320 ms less at the median.
- Ran TypeScript 1.0.0-beta.23's CLI suite against both executables. Each
  passed 282 cases on macOS. Linux passed all 283 CLI cases with Git 2.98.
  Blood also passed all 137 shared Store cases. Only the
  expected native release identifier is supplied by the version adapter.
- Confirmed that the XML check fails even if both executables return
  the same incorrectly unescaped markup. The genuine outputs passed.
- Verified the brief at and beyond the entry limit with a malformed covering
  summary. Reproduced a carrier ordering difference and verified UTF-16 order
  in SQLite and PostgreSQL erasure records.
- Replayed 16 MCP replies against TypeScript. Six differed on invalid metadata
  before the fix. All 16 matched after routing ranked errors through the shared
  mapper. Another 48 replies matched across four integer columns, including
  rows skipped by the bounded read. PostgreSQL recovered in the same session.
- Fixed two error paths that could mask invalid metadata. A one-byte
  budget now gives the same error as TypeScript for all 16 replies. An
  untrusted recent window now triggers a full read unless older trusted pins
  suffice. Both cases failed on the previous binary.
- Compared synthetic SQLite stores before damage, with unsafe integers and
  after repair. Exact IDs, tombstones and positions differed on 6 of 35
  replies. Index fields and pins differed on 29 of 84. A weak match changed
  2 of 16 replies. All three comparisons matched after the fixes.
- Compared 25 SQLite replies covering recent metadata, older pins and
  two-scope order. Five differences became zero. Another 20 replies around
  the first ranking batch matched after preserving missing positions.
  PostgreSQL and TypeScript agreed on the surviving document's score.
- Rechecked both Linux storage backends, the published Node and Bun package
  and the bilingual site. See [verification evidence](tests.json) and
  [measurement and upgrade notes](docs/PERFORMANCE.md).

# v0.6.1 performance and parity

- Compare the released macOS 0.6.0 executable with this candidate on the same
  synthetic stores. Require matching TypeScript 1.0.0-beta.23 scores, rendered
  contexts, refusals and transactional effects on SQLite 6 and PostgreSQL 4.
- The compact posting table keeps first-seen order, including missing documents.
  SQLite ranks wake keys before fetching text. PostgreSQL accepts the complete
  posting list as a single parameter within the document transaction.
- Replayed 840 synthetic wake key orders against the original SQL. Detected
  973 cases requiring full validation, including summaries, revision damage,
  overlong IDs and integers outside the JavaScript safe range.
- Both Blood test engines passed 7/7. PostgreSQL passed 15 groups including
  rollback on a rejected stem. Context checks matched 18 CLI renderings,
  5 metadata refusals and 30 MCP calls. The site passed 18 tests and four
  bilingual browser checks, including recovery after invalid input.
- The first paired run reduced the peak resident size for `find memory`
  from 26.001 to 7.684 MB. The local PostgreSQL comparison produced the
  same 8,580 postings in both schemas. See [the measurements](docs/PERFORMANCE.md).
- A second paired run confirmed the dense result at 26.051 to 7.733 MB.
  SQLite MCP selective search varied between runs. The TypeScript contract
  passed 282 CLI and 137 Store cases against the macOS binary. The reference
  checkout lacked dependencies, so the runner used 247 byte-verified files
  with the frozen beta.23 lockfile in a disposable directory.
