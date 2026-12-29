#ifndef RB_POSTGRES_SCHEMA_H
#define RB_POSTGRES_SCHEMA_H

/* PostgreSQL store contract, revisions 1 through 4. The identifier is checked
   and quoted by the migration runner. Keep old stores upgradeable in place. */
#define PG_NOW_MS "floor(extract(epoch FROM clock_timestamp()) * 1000)::bigint"
static const char *const pg_migrations[PG_STORE_VERSION] = {
    "CREATE TABLE %s.store_lock (id integer PRIMARY KEY CHECK (id=1));"
    "INSERT INTO %s.store_lock VALUES (1);"
    "CREATE TABLE %s.events (seq bigint PRIMARY KEY, kind text NOT NULL, memory_id text NOT NULL,"
    " scope text NOT NULL, body text NOT NULL);"
    "CREATE INDEX events_by_memory ON %s.events (memory_id);"
    "CREATE INDEX events_by_scope ON %s.events (scope, seq);"
    "CREATE TABLE %s.memories (position bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,"
    " id text UNIQUE NOT NULL, scope text NOT NULL, seq bigint NOT NULL, pinned boolean NOT NULL,"
    " noted_at bigint NOT NULL, revision_number integer NOT NULL, text text NOT NULL, revised_at bigint NOT NULL,"
    " provenance text NOT NULL, status text NOT NULL CHECK (status IN ('live','retracted','superseded')),"
    " superseded_by text, sources text);"
    "CREATE INDEX memories_by_scope ON %s.memories (scope, position);"
    "CREATE TABLE %s.tombstones (id text PRIMARY KEY, scope text NOT NULL, seq bigint NOT NULL);"
    "CREATE TABLE %s.ops (principal_id text NOT NULL, op_id text NOT NULL, fingerprint text,"
    " memory_id text NOT NULL, at bigint NOT NULL, seq bigint NOT NULL, PRIMARY KEY(principal_id,op_id));"
    "CREATE INDEX ops_by_memory ON %s.ops (memory_id);"
    "CREATE TABLE %s.fences (key text PRIMARY KEY, epoch bigint NOT NULL);"
    "CREATE TABLE %s.erasure_outbox (seq bigint PRIMARY KEY, memory_id text NOT NULL, carriers text NOT NULL);"
    "CREATE TABLE %s.import_checkpoints (source text PRIMARY KEY, bytes bigint NOT NULL, width integer NOT NULL);"
    "CREATE TABLE %s.term_scopes (scope text PRIMARY KEY, memories bigint NOT NULL, length_all bigint NOT NULL,"
    " length_kept bigint NOT NULL);"
    "CREATE TABLE %s.term_docs (position bigint PRIMARY KEY, memory_id text NOT NULL, scope text NOT NULL,"
    " seq bigint NOT NULL, length_all integer NOT NULL, length_kept integer NOT NULL);"
    "CREATE TABLE %s.term_postings (scope text NOT NULL, form smallint NOT NULL, term text NOT NULL,"
    " position bigint NOT NULL, count_all integer NOT NULL, count_kept integer NOT NULL,"
    " PRIMARY KEY(scope,form,term,position));"
    "CREATE INDEX term_postings_by_position ON %s.term_postings (position);",

    "ALTER TABLE %s.memories ADD COLUMN origin text;"
    "CREATE INDEX memories_by_origin ON %s.memories (((origin::jsonb)->>'memoryId')) WHERE origin IS NOT NULL;"
    "CREATE INDEX memories_by_sources ON %s.memories USING gin ((sources::jsonb) jsonb_path_ops) WHERE sources IS NOT NULL;",

    "CREATE TABLE %s.exposures (carrier_id text NOT NULL, memory_id text NOT NULL, carrier_kind text NOT NULL,"
    " first_seen bigint NOT NULL, PRIMARY KEY(carrier_id,memory_id));"
    "CREATE INDEX exposures_by_memory ON %s.exposures (memory_id);"
    "CREATE TABLE %s.erasure_deliveries (seq bigint NOT NULL, carrier_id text NOT NULL,"
    " status text NOT NULL CHECK (status IN ('acknowledged','unsupported')), settled_at bigint NOT NULL,"
    " PRIMARY KEY(seq,carrier_id));"
    "CREATE TABLE %s.erasure_pending (seq bigint NOT NULL, carrier_id text NOT NULL,"
    " carrier_kind text NOT NULL, PRIMARY KEY(seq,carrier_id));"
    "INSERT INTO %s.erasure_pending (seq,carrier_id,carrier_kind)"
    " SELECT o.seq,c.value->>'id',c.value->>'kind' FROM %s.erasure_outbox o,"
    " jsonb_array_elements(o.carriers::jsonb) AS c(value);",

    "ALTER TABLE %s.memories ALTER COLUMN revision_number TYPE bigint;"
};
#endif
