- Rechecked the schema under the SQLite writer lock and preserved the connection
  after rollback. Both regression cases passed through the native binding.
- Verified 7 native cases, 11 standalone PostgreSQL groups, 69 shared SQLite cases
  and 68 PostgreSQL cases. Tested the handoff smoke check with a disposable store.
