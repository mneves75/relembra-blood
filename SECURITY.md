# Security policy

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

## Lost device or compromised account

Disconnect the affected host and stop its automation. Revoke its sessions,
repository credentials and any external integration tokens through their
providers. Review provider access logs and changes to the launcher, installed
binary, database and backups. Rotate affected credentials, including secrets
accidentally captured in stored content. Restore from a known good copy on a
trusted host, check release digests, and run `relembra check` before reconnecting
agents. Review other copies separately, including exports and agent histories.
