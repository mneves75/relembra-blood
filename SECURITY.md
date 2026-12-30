# Security policy

The optional application binding runs an absolute executable as the local OS
user. Verify its release digest and keep both pipes private. The Store protocol
provides database-owner access. Only the trusted host should open it. Do not
log raw requests, connection strings, environment dumps or memory bodies.
Keep the binary outside directories controlled by an untrusted workspace.
See [host integration](docs/STORE.md) for transaction and retry semantics.

Use the latest published Blood release. Fixes land on the main branch and ship
in a subsequent release. To report a security problem, contact the repository
maintainer through [GitHub private reporting](https://github.com/mneves75/relembra-blood/security/advisories/new).
Include the affected version, platform and a minimal synthetic example. Keep
private reports, memory files, transcripts and credentials out of public issues.

## Local trust model

The system account controls the SQLite directory, environment, executables and
agent launcher. Scope names and handoff keys group records within that account.
Use separate OS accounts and private storage for mutually untrusted agents.
Review saved content as untrusted input. Keep private backups on encrypted
storage and restrict access to the database directory and exported files.

## PostgreSQL trust model

Only a trusted launcher may select the backend, client environment, database,
schema and scope. Scopes are application filters inside a shared store. Any
role with direct access to its tables can bypass those filters. Give mutually
untrusted callers separate roles and stores. Keep CREATE permission on the
schema restricted to its owner. Run the client without superuser privileges.

Use a private local socket or [verified TLS](https://www.postgresql.org/docs/current/libpq-ssl.html)
with `sslmode=verify-full` and a trusted CA for remote connections. The client
uses libpq connection settings. Keep credentials in protected host configuration,
such as a libpq password file. Avoid credentials in shell history, URLs in
configuration snippets, hooks, prompts or tool input. Access to server logs,
WAL, replicas and backups and their retention are database operator duties.

## Lost device or compromised account

Disconnect the affected host and stop its automation. Revoke its sessions,
repository credentials and any external integration tokens through their
providers. Review provider access logs and changes to the launcher, installed
binary, database and backups. Rotate affected credentials, including secrets
accidentally captured in stored content. Restore from a known good copy on a
trusted host, check release digests, and run `relembra check` before reconnecting
agents. Review other copies separately, including exports and agent histories.
