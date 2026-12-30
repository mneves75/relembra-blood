#include "rb_internal.h"

/* Each trusted host handle owns a pair of pipes. The child owns its connection
   and never accepts paths, credentials, SQL or backend changes in requests. */
typedef enum { IDLE, READ, WRITE, EXPOSURE } Mode;
typedef struct {
    char path[PATH_MAX];
    RbDb *db;
    Mode mode;
    int scrub;
    int read_only;
} Session;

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
            rb_sb_putc(out, v->kind == J_OBJ ? '{' : '[');
            for (size_t i = 0; i < v->len; i++) {
                if (i) rb_sb_putc(out, ',');
                if (v->kind == J_OBJ) {
                    rb_sb_json_str(out, v->pairs[i].key);
                    rb_sb_putc(out, ':');
                }
                int rc = rb_sdk_encode(out, v->kind == J_OBJ ? v->pairs[i].val : v->items[i]);
                if (rc) return rc;
            }
            rb_sb_putc(out, v->kind == J_OBJ ? '}' : ']');
            break;
    }
    return out->oom ? RB_ERR_IO : RB_OK;
}

static int connect_store(Session *s, int create) {
    if (s->read_only) {
        int fallback = 0;
        int rc = rb_db_read(s->path, RB_BUSY_TIMEOUT_MS, &s->db, &fallback, 0);
        return fallback ? RB_ERR_NO_STORE : rc;
    }
    const char *rule = NULL, *message = NULL;
    return rb_db_open(s->path, create, &s->db, &rule, &message);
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
    return connect_store(s, 1);
}

static void discard(Session *s) {
    /* Closing an uncommitted connection rolls back even on EOF, an aborted PG
       statement or a failed write to the response pipe. Never retry a commit. */
    rb_db_close(s->db);
    s->db = NULL;
    s->mode = IDLE;
    s->scrub = 0;
}

static int begin(Session *s, const JVal *args, SBuf *out) {
    const char *mode = j_str(args, "mode");
    if (!mode || s->mode != IDLE) return RB_ERR_ARG;
    if (s->read_only && strcmp(mode, "read")) return RB_ERR_STATE;
    if (!s->db) {
        int rc = connect_store(s, 0);
        if (rc) return rc;
    }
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
    if (!rc && db->pg) rb_sb_i64(out, db->accepted_ms);
    return rc;
}

static int commit(Session *s) {
    Mode mode = s->mode;
    int rc = rb_db_commit(s->db, RB_OK);
    if (rc) return rc;
    s->db->reading = 0;
    s->mode = IDLE;
    if (s->db->local && mode != READ && s->scrub) {
        /* A pinned reader can delay physical removal after the logical commit.
           The persistent marker is retried on later writes, close and open. */
        s->scrub = rb_sdk_sqlite(s->db, "scrub", NULL, NULL) != RB_OK;
    }
    return rc;
}

static int is_write(const char *op) {
    return !strcmp(op, "append") || !strcmp(op, "putMemory") || !strcmp(op, "redact") ||
           !strcmp(op, "putErasure") || !strcmp(op, "settle") || !strcmp(op, "putOp") ||
           !strcmp(op, "putFence") || !strcmp(op, "putCheckpoint");
}

static int dispatch(Session *s, const JVal *req, SBuf *out) {
    const char *op = j_str(req, "op");
    JVal *a = j_get(req, "args");
    if (!op || !a || a->kind != J_OBJ) return RB_ERR_ARG;
    if (!strcmp(op, "rollback")) { discard(s); return RB_OK; }
    if (!strcmp(op, "begin")) return begin(s, a, out);
    if (s->mode == IDLE) {
        if (!s->db) {
            int rc = connect_store(s, 0);
            if (rc) return rc;
        }
        return rb_sdk_sqlite(s->db, op, a, out);
    }
    if (!strcmp(op, "commit")) return commit(s);
    if (s->mode == EXPOSURE || !strcmp(op, "recordExposure")) {
        if (s->mode != EXPOSURE || strcmp(op, "recordExposure")) return RB_ERR_STATE;
        return rb_sdk_write(s->db, op, a, out);
    }
    if (is_write(op)) {
        if (s->mode != WRITE) return RB_ERR_STATE;
        if (!strcmp(op, "redact") && !s->db->pg) s->scrub = 1;
        return rb_sdk_write(s->db, op, a, out);
    }
    if (s->mode != WRITE && !strcmp(op, "exposures")) return RB_ERR_STATE;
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
    if (rc && (s->mode != IDLE || (s->db && s->db->error))) discard(s);
    int failed = reply(rc, &out);
    rb_sb_free(&out);
    return failed;
}

int64_t rb_sqlite_store_stdio_loop(void) {
    Session s = {0};
    int rc = open_session(&s);
    SBuf line;
    rb_sb_init(&line);
    if (!rc) rb_sb_puts(&line, "{\"protocol\":1,\"runtime\":\"" RB_VERSION "\"}");
    if (line.oom || reply(rc, &line)) rc = RB_ERR_IO;
    line.len = 0;
    while (!rc) {
        int c = fgetc(stdin);
        if (c == EOF) {
            if (line.len || ferror(stdin)) rc = RB_ERR_IO;
            break;
        }
        if (c == '\n') {
            if (handle_line(&s, &line)) rc = RB_ERR_IO;
            line.len = 0;
        } else if (!c || line.len >= RB_MAX_IMPORT_BYTES) {
            rc = RB_ERR_ARG;
        } else {
            rb_sb_putc(&line, (char)c);
            if (line.oom) rc = RB_ERR_IO;
        }
    }
    discard(&s);
    rb_sb_free(&line);
    return rc ? 1 : 0;
}
