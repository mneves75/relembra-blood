# Native storage for applications

Use `openBloodStore` from `relembra/blood` with Blood 0.6.1 and
[the TypeScript 1.0.0-beta.23 host](https://github.com/mneves75/relembra/tree/v1.0.0-beta.23).
The binding is the supported JavaScript API. Its private pipe protocol can change
with the two packages. The npm package does not ship a copy of the executable.

## Boundaries

The owner of the application supplies the absolute executable, one database and
the policy that maps authenticated callers to scopes. Give unrelated principals
separate databases or OS users when they must not trust each other. The native
store port is a privileged database handle. Never expose it as an MCP tool or
construct its configuration from tool input. A bot key selects a handoff slot
only. It does not replace application authorization.

The child inherits only the selected storage configuration from the binding.
PostgreSQL credentials belong in the trusted host's configuration. The pipe
contains memory text and must stay private. No network listener is opened.
The process does not interpret host-provided SQL or launch a JavaScript engine.
The existing MCP and command entry points do not cross this pipe.

## Transaction lifetime

1. Open a handle for one database. In SQLite `home` is an absolute directory
   and the file is `relembra.db`. PostgreSQL needs a URL and the optional schema
   name. A missing libpq installation fails the open.
2. Pass the store to the usual memory service. For direct transactions use
   only the supplied transaction object inside its callback. One handle queues
   concurrent operations. Independent handles coordinate through database locks.
3. A successful callback commits after all its accepted operations finish.
   A thrown exception rolls back. Requests made on an expired transaction fail.
   A broken pipe before commit closes the transaction. A lost commit reply can
   mean the write already succeeded. Use the original operation ID and inputs to
   reconcile it. Never retry with a fresh ID solely because a reply was lost.
4. Await `close()` in a `finally` block. SQLite checkpoints after redaction.
   Release stale readers if `walScrubPending()` reports outstanding work.
   Backup refuses occupied destinations and unresolved redactions. PostgreSQL
   removes application-visible copies. Physical page cleanup, logs, backups
   and replicas follow the database operator's retention policy.

For each indexed document, the PostgreSQL writer binds both posting lists
to one statement inside the same transaction as the event, the document
and the scope totals. A rejected posting rolls back the whole write.
SQLite reuses the document's scope and position bindings for every term.
The persisted term rows and schema versions stay the same.

A handle uses one process and a single outstanding pipe request. An individual
request can be at most 64 MiB. The host stops a child that does not reply within
60 seconds, except during backup so that SQLite can finish its private copy and
remove temporary files. Long-running callbacks hold their database locks until
they finish. Read-only SQLite access refuses writes and does not migrate a file.
If the last writer has closed and SQLite removed its WAL sidecars, a live
read-only snapshot can be unavailable. The adapter reports `snapshot-unavailable`
without retrying a writable open. A read-only open also reports this code if
the schema version differs from the supported one. A newer peer schema forbids writes, exposure
recording and backup on an already-open handle.

## MCP sessions and shared data

The stdio server reuses its connection while the store remains valid. It
checks SQLite directory, database and sidecar permissions, file replacement,
schema and pending WAL cleanup on subsequent calls. PostgreSQL transactions
recheck namespace ownership and schema. Each call releases its read snapshot.
A repeated read can skip a write only after checking every visible ID for
existing exposure and redaction. Unavailable storage fails closed.

Search and context compare against the TypeScript executable on the same
SQLite data. The native tokenizer uses generated Unicode 17 tables. Schema
versions and the JSONL format are unchanged. Existing indexes remain intact
on open. See [performance and upgrade notes](PERFORMANCE.md).

An SQLite exact-ID lookup reads the memory or its tombstone before checking
visibility. A conversion failure can therefore refuse the request, even for
a superseded note. Only a live note in the requested scopes can be returned.
Indexed lookups and wake also check the positions they read. The driver can
reject an integer outside the JavaScript safe range before XML rendering.
If recent metadata is invalid, wake falls back to reading the memory
columns directly. It skips the older position lookups. A stored pin must
equal 1 to affect ordering or appear as true in the Store API.

The two adapters handle a posting with a missing document differently.
SQLite counts its position when selecting candidate batches, in session
then global order. PostgreSQL excludes it from document frequency. Neither
returns the missing document.

## Verification

Run `bun scripts/upstream.ts` with `TS_ROOT` set to the reference checkout. The
same conformance cases exercise both durable adapters. The observers inspect
committed event rows, SQLite files and PostgreSQL table contents independently
of the binding. Use the retained package archive for the Node and Bun smoke
checks in the [host release procedure](https://github.com/mneves75/relembra/blob/v1.0.0-beta.23/docs/RELEASE.md#native-compatibility).
