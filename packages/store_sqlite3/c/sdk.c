#include "rb_internal.h"

/* Each trusted host handle owns a pair of pipes. The child owns its connection
   and never accepts store locations, credentials, SQL or backend changes in requests. */
typedef enum { IDLE, READ, WRITE, EXPOSURE } Mode;
typedef struct {
    char path[PATH_MAX];
    RbDb *db;
    Mode mode;
    int read_only;
} Session;

static int encode_container(SBuf *out, const JVal *v) {
    int object = v->kind == J_OBJ;
    rb_sb_putc(out, object ? '{' : '[');
    for (size_t i = 0; i < v->len; i++) {
        if (i) rb_sb_putc(out, ',');
        if (object) {
            rb_sb_json_str(out, v->pairs[i].key);
            rb_sb_putc(out, ':');
        }
        int rc = rb_sdk_encode(out, object ? v->pairs[i].val : v->items[i]);
        if (rc) return rc;
    }
    rb_sb_putc(out, object ? '}' : ']');
    return out->oom ? RB_ERR_IO : RB_OK;
}

int rb_sdk_encode(SBuf *out, const JVal *v) {
    if (!v) return RB_ERR_ARG;
    switch (v->kind) {
        case J_NULL: rb_sb_puts(out, "null"); break;
        case J_BOOL: rb_sb_puts(out, v->b ? "true" : "false"); break;
        case J_NUM:
            if (!v->is_int || v->num > 9007199254740991LL || v->num < -9007199254740991LL)
                return RB_ERR_ARG;
            rb_sb_i64(out, v->num);
            break;
        case J_STR: rb_sb_json_str(out, v->str); break;
        case J_ARR: case J_OBJ:
            return encode_container(out, v);
    }
    return out->oom ? RB_ERR_IO : RB_OK;
}

static int connect_store(Session *s) {
    if (s->read_only) {
        int fallback = 0;
        int rc = rb_db_read(s->path, RB_BUSY_TIMEOUT_MS, &s->db, &fallback, 0);
        return fallback && rc == RB_ERR_IO ? RB_ERR_SNAPSHOT : rc;
    }
    const char *rule = NULL, *message = NULL;
    return rb_db_open(s->path, 1, &s->db, &rule, &message);
}

static int open_session(Session *s) {
    const char *backend = getenv("RELEMBRA_BACKEND");
    if (!backend || rb_backend() == RB_INVALID_BACKEND) return RB_ERR_ARG;
    if (rb_backend() == RB_LOCAL) {
        const char *home = getenv("RELEMBRA_HOME");
        const char *access = getenv("RELEMBRA_SQLITE_ACCESS");
        if (access && strcmp(access, "read-only")) return RB_ERR_ARG;
        s->read_only = access != NULL;
        if (!home || home[0] != '/' || strlen(home) + sizeof("/relembra.db") > sizeof(s->path))
            return RB_ERR_ARG;
        int rc = rb_resolve_store_path(NULL, s->path, sizeof(s->path));
        if (rc) return rc;
    }
    return connect_store(s);
}

static int rollback(Session *s) {
    /* SQLite data_version is connection-local. Never reopen a handle across
       callbacks. A connection that cannot roll back must not accept more work. */
    RbDb *db = s->db;
    db->error = 0;
    int active = db->local ? !sqlite3_get_autocommit(db->local) : s->mode != IDLE;
    if (active && rb_db_exec(db, "ROLLBACK") != SQLITE_OK) return RB_ERR_SQLITE;
    db->reading = 0;
    s->mode = IDLE;
    return RB_OK;
}

static int begin(Session *s, const JVal *args, SBuf *out) {
    const char *mode = j_str(args, "mode");
    if (!mode || s->mode != IDLE) return RB_ERR_ARG;
    if (s->read_only && strcmp(mode, "read")) return RB_ERR_READ_ONLY;
    RbDb *db = s->db;
    if (!strcmp(mode, "read")) {
        s->mode = READ;
        return rb_db_exec(db, "BEGIN") == SQLITE_OK ? RB_OK : RB_ERR_SQLITE;
    }
    if (!strcmp(mode, "exposure")) s->mode = EXPOSURE;
    else if (!strcmp(mode, "write")) s->mode = WRITE;
    else return RB_ERR_ARG;
    if (s->mode == EXPOSURE && db->pg) return rb_pg_begin_exposure(db);
    int rc = rb_db_begin(db, RB_BUSY_TIMEOUT_MS);
    if (rc) return rc;
    if (db->local) return rb_current_schema(db->local);
    rb_sb_i64(out, db->accepted_ms);
    return RB_OK;
}

static int commit(Session *s) {
    Mode mode = s->mode;
    int rc = rb_db_commit(s->db, RB_OK);
    if (rc) return rc;
    s->db->reading = 0;
    s->mode = IDLE;
    if (s->db->local && mode != READ) {
        /* A pinned reader can delay physical removal after the logical commit.
           The persistent marker is retried on later writes, close and open. */
        (void)rb_sdk_sqlite(s->db, "scrub", NULL, NULL);
    }
    return rc;
}

static int dispatch(Session *s, const JVal *req, SBuf *out) {
    const char *op = j_str(req, "op");
    JVal *a = j_get(req, "args");
    if (!op || !a || a->kind != J_OBJ) return RB_ERR_ARG;
    if (!strcmp(op, "rollback")) return rollback(s);
    if (!strcmp(op, "begin")) return begin(s, a, out);
    if (s->mode == IDLE) return rb_sdk_sqlite(s->db, op, a, out);
    if (!strcmp(op, "commit")) return commit(s);
    if (s->mode == EXPOSURE || !strcmp(op, "recordExposure")) {
        if (s->mode != EXPOSURE || strcmp(op, "recordExposure")) return RB_ERR_STATE;
        return rb_sdk_write(s->db, op, a, out);
    }
    if (s->mode == WRITE) return rb_sdk_write(s->db, op, a, out);
    if (!strcmp(op, "exposures")) return RB_ERR_STATE;
    return rb_sdk_read(s->db, op, a, out);
}

static int reply(int rc, const SBuf *out) {
    if (rc) {
        if (fprintf(stdout, "{\"ok\":false,\"code\":\"%s\"}\n", rb_rc_to_code(rc)) < 0) return -1;
    } else {
        if (fputs("{\"ok\":true,\"data\":", stdout) == EOF ||
            rb_write_stdout_all(out->len ? out->data : "null", out->len ? out->len : 4) ||
            fputs("}\n", stdout) == EOF) return -1;
    }
    return fflush(stdout);
}

static int handle_line(Session *s, const SBuf *line) {
    JVal *req = NULL;
    SBuf out;
    rb_sb_init(&out);
    int rc = RB_ERR_ARG;
    if (line->len && rb_utf8_valid(line->data, line->len) &&
        !rb_parse_strict_json(line->data, &req) && req->kind == J_OBJ) {
        rc = dispatch(s, req, &out);
    }
    j_free(req);
    if (out.oom) rc = RB_ERR_IO;
    if (s->db && s->db->error) rc = s->db->error;
    int poisoned = rc && rollback(s);
    int failed = reply(rc, &out);
    rb_sb_free(&out);
    return failed || poisoned;
}

static int serve(Session *s, SBuf *line) {
    line->len = 0;
    for (;;) {
        int c = fgetc(stdin);
        if (c == EOF) return line->len || ferror(stdin) ? RB_ERR_IO : RB_OK;
        if (c == '\n') {
            if (handle_line(s, line)) return RB_ERR_IO;
            line->len = 0;
            continue;
        }
        if (!c || line->len >= RB_MAX_IMPORT_BYTES) return RB_ERR_ARG;
        rb_sb_putc(line, (char)c);
        if (line->oom) return RB_ERR_IO;
    }
}

int64_t rb_sqlite_store_stdio_loop(void) {
    Session s = {0};
    int rc = open_session(&s);
    SBuf line;
    rb_sb_init(&line);
    if (!rc) rb_sb_puts(&line, "{\"protocol\":1,\"runtime\":\"" RB_VERSION "\"}");
    if (line.oom || reply(rc, &line)) rc = RB_ERR_IO;
    if (!rc) rc = serve(&s, &line);
    rb_db_close(s.db);
    rb_sb_free(&line);
    return rc ? 1 : 0;
}
