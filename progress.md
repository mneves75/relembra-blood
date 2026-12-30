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
