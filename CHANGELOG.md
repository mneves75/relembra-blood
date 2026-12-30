# Changelog

## 0.5.0 — 2026-12-30

- Add a native transactional Store for the optional `relembra/blood` host
  binding. SQLite and PostgreSQL share the existing on-disk and event formats.
  Keep the JavaScript package and native executable independently versioned.
- Support write fencing, import checkpoints, indexed search snapshots, promotion
  links, carrier recording and erasure delivery through the host interface.
- Expose SQLite read-only handles, change detection, scrub status and private
  backups with no overwrite. Existing CLI and MCP users need no JavaScript.
- Validate handoff flags before mutation, reject malformed expiry values and
  keep revisions intact after invalid requests. Retain explicit non-Git bot slots.
- Align recall and pending defaults, empty arguments, duplicate summary sources,
  setup and export validation with the TypeScript reference.

## 0.4.0

- Introduce opt-in PostgreSQL for the standalone CLI and MCP server through
  libpq. SQLite remains the default.
