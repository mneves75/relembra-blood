#include "rb_internal.h"
#include "postgres_schema.h"
#include <dlfcn.h>

/* libpq's stable ABI. Resolve it only on PostgreSQL opens, so the same release
   still works on SQLite-only machines without PostgreSQL headers or libraries. */
typedef struct pg_conn PGconn;
typedef void (*NoticeProcessor)(void *, const char *);
typedef struct {
    PGconn *(*connectdbParams)(const char *const *, const char *const *, int);
    int (*status)(const PGconn *);
    void (*finish)(PGconn *);
    NoticeProcessor (*setNoticeProcessor)(PGconn *, NoticeProcessor, void *);
    PGresult *(*exec)(PGconn *, const char *);
    PGresult *(*execParams)(PGconn *, const char *, int, const unsigned *, const char *const *,
                           const int *, const int *, int);
    int (*resultStatus)(const PGresult *);
    char *(*resultErrorField)(const PGresult *, int);
    int (*ntuples)(const PGresult *);
    char *(*getvalue)(const PGresult *, int, int);
    int (*getisnull)(const PGresult *, int, int);
    char *(*cmdStatus)(PGresult *);
    void (*clear)(PGresult *);
} Libpq;

struct RbPg {
    Libpq pq;
    void *library;
    PGconn *conn;
    char schema[64];
};

static void *load_libpq(void) {
#ifdef __APPLE__
    const char *prefix[] = {"/opt/homebrew/opt", "/usr/local/opt"};
    char path[128];
    for (size_t i = 0; i < sizeof(prefix)/sizeof(*prefix); ++i) {
        snprintf(path, sizeof(path), "%s/libpq/lib/libpq.5.dylib", prefix[i]);
        void *h = dlopen(path, RTLD_NOW | RTLD_LOCAL);
        if (h) return h;
        for (int v = 19; v >= 14; --v) {
            snprintf(path, sizeof(path), "%s/postgresql@%d/lib/postgresql/libpq.5.dylib", prefix[i], v);
            h = dlopen(path, RTLD_NOW | RTLD_LOCAL);
            if (h) return h;
        }
    }
    return dlopen("libpq.5.dylib", RTLD_NOW | RTLD_LOCAL);
#else
    return dlopen("libpq.so.5", RTLD_NOW | RTLD_LOCAL);
#endif
}

static int bind_libpq(RbPg *pg) {
    pg->library = load_libpq();
    if (!pg->library) return 0;
#define BIND(name) do { pg->pq.name = dlsym(pg->library, "PQ" #name); if (!pg->pq.name) return 0; } while (0)
    BIND(connectdbParams); BIND(status); BIND(finish); BIND(setNoticeProcessor);
    BIND(exec); BIND(execParams); BIND(resultStatus); BIND(resultErrorField);
    BIND(ntuples); BIND(getvalue); BIND(getisnull); BIND(cmdStatus); BIND(clear);
#undef BIND
    return 1;
}

void rb_pg_close(RbPg *pg) {
    if (pg->conn) pg->pq.finish(pg->conn);
    if (pg->library) dlclose(pg->library);
    free(pg);
}

const char *rb_pg_schema(void) {
    const char *s = getenv("RELEMBRA_POSTGRES_SCHEMA");
    if (!s) return "relembra";
    if (!*s || strlen(s) > 63 || !strncmp(s, "pg_", 3) || isdigit((unsigned char)*s)) return NULL;
    for (const char *p = s; *p; ++p)
        if (*p != '_' && !(*p >= 'a' && *p <= 'z') && !(*p >= '0' && *p <= '9')) return NULL;
    return s;
}

const char *rb_pg_message(int rc) {
    switch (rc) {
        case RB_ERR_ARG: return "invalid PostgreSQL URL or schema";
        case RB_ERR_PG_DRIVER: return "PostgreSQL requires the libpq 5 client library";
        case RB_ERR_PG_CONNECT: return "could not connect to PostgreSQL";
        case RB_ERR_PG_OWNER: return "PostgreSQL schema ownership check failed";
        case RB_ERR_SCHEMA_NEW: return "PostgreSQL schema is newer than this executable";
        case RB_ERR_NO_STORE: return "PostgreSQL store is not initialized";
        case RB_ERR_BUSY: return "PostgreSQL store is busy";
        case RB_ERR_COMMIT_UNKNOWN: return "PostgreSQL commit outcome unknown, check before retrying";
        default: return "PostgreSQL store operation failed";
    }
}

/* Server diagnostics can contain row values and connection details. */
static void discard_notice(void *arg, const char *text) { (void)arg; (void)text; }

static PGresult *checked(RbDb *db, PGresult *r, int commit) {
    Libpq *pq = &db->pg->pq;
    int status = r ? pq->resultStatus(r) : -1;
    if (status == 1 || status == 2) return r; /* PGRES_COMMAND_OK, PGRES_TUPLES_OK */
    const char *state = r ? pq->resultErrorField(r, 'C') : NULL;
    if (!db->error) {
        if (commit && (!state || !strncmp(state, "08", 2) || !strcmp(state, "40003") ||
                       !strcmp(state, "57P01") || !strcmp(state, "57P02") || !strcmp(state, "57P03")))
            db->error = RB_ERR_COMMIT_UNKNOWN;
        else if (state && (!strcmp(state, "55P03") || !strcmp(state, "40P01") || !strcmp(state, "40001")))
            db->error = RB_ERR_BUSY;
        else db->error = RB_ERR_SQLITE;
    }
    if (r) pq->clear(r);
    return NULL;
}

PGresult *rb_pg_query(RbDb *db, const char *sql, int count, const char *const *params) {
    if (db->error) return NULL;
    RbPg *pg = db->pg;
    return checked(db, pg->pq.execParams(pg->conn, sql, count, NULL, params, NULL, NULL, 0), 0);
}

void rb_pg_clear(RbDb *db, PGresult *r) { db->pg->pq.clear(r); }
int rb_pg_rows(RbDb *db, PGresult *r) { return db->pg->pq.ntuples(r); }
const char *rb_pg_value(RbDb *db, PGresult *r, int row, int col) {
    Libpq *pq = &db->pg->pq;
    return pq->getisnull(r, row, col) ? NULL : pq->getvalue(r, row, col);
}

int rb_pg_exec(RbDb *db, const char *sql) {
    RbPg *pg = db->pg;
    int commit = !strcmp(sql, "COMMIT");
    if (db->error && strcmp(sql, "ROLLBACK")) return SQLITE_ERROR;
    PGresult *r = checked(db, pg->pq.exec(pg->conn, sql), commit);
    if (!r) {
        if (commit && pg->pq.status(pg->conn) != 0) db->error = RB_ERR_COMMIT_UNKNOWN;
        return SQLITE_ERROR;
    }
    if (commit && strcmp(pg->pq.cmdStatus(r), "COMMIT")) db->error = RB_ERR_SQLITE;
    pg->pq.clear(r);
    return db->error ? SQLITE_ERROR : SQLITE_OK;
}

/* One integer result, including lock/ownership controls. Never turn a missing
   lock row or an aborted statement into success. */
static int scalar(RbDb *db, const char *sql, const char *arg, int64_t *value) {
    PGresult *r = rb_pg_query(db, sql, arg ? 1 : 0, arg ? &arg : NULL);
    if (!r) return db->error;
    const char *s = rb_pg_rows(db, r) == 1 ? rb_pg_value(db, r, 0, 0) : NULL;
    if (s) *value = strtoll(s, NULL, 10);
    else db->error = RB_ERR_INTEGRITY;
    rb_pg_clear(db, r);
    return db->error;
}

static int advisory(RbDb *db, const char *purpose, int shared) {
    char name[128];
    snprintf(name, sizeof(name), "relembra %s %s", purpose, db->pg->schema);
    const char *param = name;
    const char *sql = shared ? "SELECT pg_advisory_xact_lock_shared(hashtextextended($1::text, 0))"
                             : "SELECT pg_advisory_xact_lock(hashtextextended($1::text, 0))";
    PGresult *r = rb_pg_query(db, sql, 1, &param);
    if (!r) return db->error;
    rb_pg_clear(db, r);
    return RB_OK;
}

int rb_pg_erase_lock(RbDb *db) {
    return advisory(db, "exposures", 0);
}

int rb_pg_begin_exposure(RbDb *db) {
    if (rb_pg_exec(db, "BEGIN ISOLATION LEVEL READ COMMITTED")) return db->error;
    int rc = rb_pg_current_schema(db);
    if (!rc) rc = advisory(db, "exposures", 1);
    if (rc) rb_pg_exec(db, "ROLLBACK");
    return rc;
}

static int lock_store(RbDb *db) {
    int64_t id;
    return scalar(db, "SELECT id FROM store_lock WHERE id=1 FOR UPDATE", NULL, &id);
}

int rb_pg_begin(RbDb *db) {
    if (rb_pg_exec(db, "BEGIN ISOLATION LEVEL READ COMMITTED")) return db->error;
    int rc = rb_pg_current_schema(db);
    if (!rc) rc = lock_store(db);
    if (!rc) rc = scalar(db, "SELECT " PG_NOW_MS, NULL, &db->accepted_ms);
    if (rc) rb_pg_exec(db, "ROLLBACK");
    return rc;
}

int rb_pg_check(RbDb *db) {
    int64_t valid = 0;
    int rc = scalar(db, "SELECT (EXISTS (SELECT FROM store_lock WHERE id=1) AND NOT EXISTS ("
        "SELECT FROM memories m FULL JOIN term_docs d USING(position)"
        " WHERE (m.status='live') IS DISTINCT FROM (d.position IS NOT NULL)"
        " OR d.memory_id<>m.id OR d.scope<>m.scope OR d.seq<>m.seq"
        " OR m.revision_number NOT BETWEEN 1 AND 9007199254740991) AND NOT EXISTS ("
        "SELECT FROM term_scopes s FULL JOIN (SELECT scope, count(*) AS memories,"
        " sum(length_all) AS length_all, sum(length_kept) AS length_kept FROM term_docs GROUP BY scope) d"
        " USING(scope) WHERE (s.memories,s.length_all,s.length_kept)"
        " IS DISTINCT FROM (d.memories,d.length_all,d.length_kept)) AND NOT EXISTS ("
        "SELECT FROM term_postings p LEFT JOIN term_docs d USING(position,scope)"
        " WHERE d.position IS NULL) AND NOT EXISTS ("
        "SELECT FROM memories m JOIN tombstones t USING(id)))::int", NULL, &valid);
    return rc ? rc : valid ? RB_OK : RB_ERR_INTEGRITY;
}

/* No queries against user relations until ownership of the namespace and its
   relations has been checked. Never treat a view as the version table. */
static int schema_meta(RbDb *db, int *exists) {
    int64_t meta = 0;
    int rc = scalar(db,
        "SELECT coalesce((SELECT CASE WHEN NOT pg_has_role(current_user,n.nspowner,'MEMBER')"
        " OR EXISTS (SELECT FROM pg_class c WHERE c.relnamespace=n.oid AND c.relkind IN ('r','p','S','v','m','f')"
        " AND NOT pg_has_role(current_user,c.relowner,'MEMBER')) THEN -1"
        " WHEN EXISTS (SELECT FROM pg_class c WHERE c.relnamespace=n.oid AND c.relname='schema_version'"
        " AND c.relkind <> 'r') THEN -1"
        " WHEN EXISTS (SELECT FROM pg_class c WHERE c.relnamespace=n.oid AND c.relname='schema_version') THEN 1"
        " ELSE 0 END FROM pg_namespace n WHERE n.nspname=$1),0)", db->pg->schema, &meta);
    if (rc) return rc;
    if (meta < 0) return RB_ERR_PG_OWNER;
    *exists = meta != 0;
    return RB_OK;
}

static int inspect_schema(RbDb *db, int *version, int locked) {
    *version = 0;
    int exists = 0;
    int rc = schema_meta(db, &exists);
    if (rc || !exists) return rc;
    /* Only validated, quoted identifiers enter SQL. Stay on the catalog-only
       search path until the namespace and version table have been checked. */
    char sql[160];
    if (locked) {
        snprintf(sql, sizeof(sql), "LOCK TABLE \"%s\".schema_version IN ACCESS SHARE MODE", db->pg->schema);
        if (rb_pg_exec(db, sql)) return db->error;
        rc = schema_meta(db, &exists);
        if (rc || !exists) return rc ? rc : RB_ERR_INTEGRITY;
    }
    int64_t v = 0;
    snprintf(sql, sizeof(sql), "SELECT coalesce(max(version),0) FROM \"%s\".schema_version", db->pg->schema);
    rc = scalar(db, sql, NULL, &v);
    if (rc) return rc;
    if (v > PG_STORE_VERSION) return RB_ERR_SCHEMA_NEW;
    if (v < 0) return RB_ERR_INTEGRITY;
    *version = (int)v;
    return RB_OK;
}

/* Recheck ownership and version inside the transaction that uses the
   store. A long-running MCP or SDK session can outlive a peer upgrade. */
int rb_pg_current_schema(RbDb *db) {
    int version = 0;
    int rc = inspect_schema(db, &version, 1);
    if (rc != RB_OK) return rc;
    return version == PG_STORE_VERSION ? RB_OK : RB_ERR_INTEGRITY;
}

/* Expand only the validated identifier in our fixed DDL. Values always go
   through PQexecParams, never through this path. */
static int ddl(RbDb *db, const char *sql) {
    SBuf b; rb_sb_init(&b);
    const char *p;
    while ((p = strstr(sql, "%s"))) {
        rb_sb_putn(&b, sql, (size_t)(p-sql));
        rb_sb_putc(&b, '"'); rb_sb_puts(&b, db->pg->schema); rb_sb_putc(&b, '"');
        sql = p + 2;
    }
    rb_sb_puts(&b, sql);
    int rc = b.oom ? RB_ERR_IO : rb_pg_exec(db, b.data) ? db->error : RB_OK;
    rb_sb_free(&b);
    return rc;
}

static int migrate(RbDb *db, int init, int diagnostic) {
    int v = 0;
    int rc = inspect_schema(db, &v, 0);
    if (rc) return rc;
    if (v == PG_STORE_VERSION) return ddl(db, "SET search_path = pg_catalog, %s, pg_temp");
    if (v == 0 && !init) return RB_ERR_NO_STORE;
    if (diagnostic) return RB_ERR_INTEGRITY;
    if (rb_pg_exec(db, "BEGIN ISOLATION LEVEL READ COMMITTED") || advisory(db, "migrate", 0) ||
        rb_pg_exec(db, "LOCK TABLE pg_catalog.pg_namespace IN ACCESS SHARE MODE")) return db->error;
    if ((rc = ddl(db, "CREATE SCHEMA IF NOT EXISTS %s"))) return rc;
    if ((rc = inspect_schema(db, &v, 1))) return rc;
    if ((rc = ddl(db, "SET search_path = pg_catalog, %s, pg_temp"))) return rc;
    db->created = v == 0;
    if (v && lock_store(db)) return db->error;
    if ((rc = ddl(db, "CREATE TABLE IF NOT EXISTS %s.schema_version (version integer PRIMARY KEY, applied_at bigint NOT NULL)"))) return rc;
    for (; v < PG_STORE_VERSION; ++v) {
        if ((rc = ddl(db, pg_migrations[v]))) return rc;
        char statement[144];
        snprintf(statement, sizeof(statement), "INSERT INTO schema_version VALUES (%d," PG_NOW_MS ")", v+1);
        if (rb_pg_exec(db, statement)) return db->error;
    }
    return rb_pg_exec(db, "COMMIT") ? db->error : RB_OK;
}

int rb_pg_open(RbDb *db, int init, int diagnostic) {
    const char *schema = rb_pg_schema(), *url = getenv("RELEMBRA_POSTGRES_URL");
    if (!schema || !url || !((!strncmp(url, "postgresql://", 13) && url[13]) ||
                              (!strncmp(url, "postgres://", 11) && url[11]))) return RB_ERR_ARG;
    RbPg *pg = db->pg = calloc(1, sizeof(*pg));
    if (!pg) return RB_ERR_IO;
    int rc = RB_ERR_PG_DRIVER;
    if (!bind_libpq(pg)) goto failed;
    strcpy(pg->schema, schema);
    const char *keys[] = {"dbname","connect_timeout","client_encoding","options","application_name",NULL};
    const char *values[] = {url,"5","UTF8","-csearch_path=pg_catalog,pg_temp -clock_timeout=5000 "
        "-cstatement_timeout=30000 -cclient_min_messages=error","relembra-blood",NULL};
    pg->conn = pg->pq.connectdbParams(keys, values, 1);
    rc = RB_ERR_PG_CONNECT;
    if (!pg->conn || pg->pq.status(pg->conn) != 0) goto failed;
    pg->pq.setNoticeProcessor(pg->conn, discard_notice, NULL);
    rc = migrate(db, init, diagnostic);
    if (!rc) return RB_OK;
failed:
    rb_pg_close(pg);
    db->pg = NULL;
    return rc;
}
