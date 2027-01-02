#ifndef RB_DB_H
#define RB_DB_H
#define PG_STORE_VERSION 4
#include <stdint.h>
#include <sqlite3.h>

typedef struct RbPg RbPg;
typedef struct {
    sqlite3 *local;
    RbPg *pg;
    int created, error, reading;
    int64_t accepted_ms;
} RbDb;
typedef struct RbStmt RbStmt;

/* Only the trusted process environment selects a backend. A path is always local
   and is still needed for the independent, machine-local handoff store. */
int rb_backend(void);
enum { RB_LOCAL, RB_POSTGRES, RB_INVALID_BACKEND };
const char *rb_store_label(const char *path);
const char *rb_pg_schema(void);
int rb_db_open(const char *path, int init, RbDb **out, const char **rule, const char **message);
int rb_db_read(const char *path, int timeout, RbDb **out, int *fallback, int diagnostic);
int rb_db_close(RbDb *db);
int rb_db_snapshot(RbDb *db);
int rb_db_end_snapshot(RbDb *db);
int rb_db_commit(RbDb *db, int rc);
int rb_db_begin(RbDb *db, int timeout);
int rb_db_exec(RbDb *db, const char *sql);
int rb_db_after_erase(RbDb *db, const char *path, int *swapped);
int64_t rb_db_clock(RbDb *db, int64_t local);
typedef struct pg_result PGresult;
PGresult *rb_pg_query(RbDb *db, const char *sql, int count, const char *const *params);
void rb_pg_clear(RbDb *db, PGresult *r);
int rb_pg_rows(RbDb *db, PGresult *r);
const char *rb_pg_value(RbDb *db, PGresult *r, int row, int col);
const char *rb_pg_message(int rc);
int rb_pg_open(RbDb *db, int init, int diagnostic);
void rb_pg_close(RbPg *pg);
int rb_pg_begin(RbDb *db);
int rb_pg_current_schema(RbDb *db);
int rb_pg_exec(RbDb *db, const char *sql);
int rb_pg_erase_lock(RbDb *db);
int rb_pg_begin_exposure(RbDb *db);
int rb_pg_check(RbDb *db);

/* Shared statements return SQLITE_OK/ROW/DONE/ERROR. Values are bound separately.
   SQL literals use ? or ?N only for parameters. Text is copied at bind time. */
int rb_prepare(RbDb *db, const char *sql, RbStmt **out);
void rb_finalize(RbStmt *s);
void rb_reset(RbStmt *s);
void rb_bind_text(RbStmt *s, int n, const char *value);
void rb_bind_int(RbStmt *s, int n, int64_t value);
void rb_bind_null(RbStmt *s, int n);
int rb_step(RbStmt *s);
const char *rb_text(RbStmt *s, int col);
int64_t rb_int(RbStmt *s, int col);
int rb_is_null(RbStmt *s, int col);
int rb_event_seq(RbDb *db, const char *kind, const char *id, const char *scope, int64_t *seq);

#endif
