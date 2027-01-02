#include "rb_internal.h"

#define MEMORIES "SELECT id,scope,seq,pinned,noted_at,revision_number,text,revised_at," \
                 "provenance,status,superseded_by,sources,origin FROM memories "
#define LOCAL_SET(n) "(SELECT value FROM json_each(?" #n "))"
#define PG_SET(n) "(SELECT jsonb_array_elements_text(?" #n "::jsonb))"

static JVal *stored_json(RbStmt *s, int col, JKind kind) {
    const char *p = rb_text(s, col);
    if (!p) return NULL;
    JVal *v = j_parse_val(&p, 0);
    j_skip_ws(&p);
    if (v && !*p && v->kind == kind) return v;
    j_free(v);
    return NULL;
}

static int json_column(RbStmt *s, int col, JKind kind, SBuf *out) {
    JVal *v = stored_json(s, col, kind);
    if (!v) return RB_ERR_INTEGRITY;
    int rc = rb_sdk_encode(out, v);
    j_free(v);
    return rc;
}

static void identity(RbStmt *s, SBuf *out) {
    rb_sb_puts(out, "{\"id\":"); rb_sb_json_str(out, rb_text(s, 0));
    rb_sb_puts(out, ",\"scope\":"); rb_sb_json_str(out, rb_text(s, 1));
    rb_sb_puts(out, ",\"seq\":"); rb_sb_i64(out, rb_int(s, 2));
}

static int memory_row(RbStmt *s, SBuf *out) {
    identity(s, out);
    rb_sb_puts(out, rb_int(s, 3) == 1 ? ",\"pinned\":true" : ",\"pinned\":false");
    rb_sb_puts(out, ",\"notedAt\":"); rb_sb_i64(out, rb_int(s, 4));
    rb_sb_puts(out, ",\"revision\":{\"number\":"); rb_sb_i64(out, rb_int(s, 5));
    rb_sb_puts(out, ",\"text\":"); rb_sb_json_str(out, rb_text(s, 6));
    rb_sb_puts(out, ",\"at\":"); rb_sb_i64(out, rb_int(s, 7));
    rb_sb_puts(out, ",\"provenance\":");
    int rc = json_column(s, 8, J_OBJ, out);
    if (rc) return rc;
    rb_sb_puts(out, "},\"status\":"); rb_sb_json_str(out, rb_text(s, 9));
    if (!rb_is_null(s, 10)) {
        rb_sb_puts(out, ",\"supersededBy\":"); rb_sb_json_str(out, rb_text(s, 10));
    }
    if (!rb_is_null(s, 11)) {
        rb_sb_puts(out, ",\"sources\":");
        rc = json_column(s, 11, J_ARR, out);
        if (rc) return rc;
    }
    if (!rb_is_null(s, 12)) {
        rb_sb_puts(out, ",\"origin\":");
        rc = json_column(s, 12, J_OBJ, out);
    }
    rb_sb_putc(out, '}');
    return rc;
}

static int tombstone(RbStmt *s, SBuf *out) {
    identity(s, out);
    rb_sb_puts(out, ",\"status\":\"redacted\"}");
    return RB_OK;
}

static int event_row(RbStmt *s, SBuf *out) {
    JVal *body = stored_json(s, 1, J_OBJ);
    if (!body) return RB_ERR_INTEGRITY;
    rb_sb_puts(out, "{\"seq\":"); rb_sb_i64(out, rb_int(s, 0));
    int rc = RB_OK;
    for (size_t i = 0; i < body->len && !rc; ++i) {
        const JPair *field = &body->pairs[i];
        if (!strcmp(field->key, "seq")) continue;
        rb_sb_putc(out, ','); rb_sb_json_str(out, field->key); rb_sb_putc(out, ':');
        rc = rb_sdk_encode(out, field->val);
    }
    j_free(body);
    rb_sb_putc(out, '}');
    return rc;
}

static int op_row(RbStmt *s, SBuf *out) {
    rb_sb_puts(out, "{\"principalId\":"); rb_sb_json_str(out, rb_text(s, 0));
    rb_sb_puts(out, ",\"opId\":"); rb_sb_json_str(out, rb_text(s, 1));
    if (!rb_is_null(s, 2)) {
        rb_sb_puts(out, ",\"fingerprint\":"); rb_sb_json_str(out, rb_text(s, 2));
    }
    rb_sb_puts(out, ",\"memoryId\":"); rb_sb_json_str(out, rb_text(s, 3));
    rb_sb_puts(out, ",\"at\":"); rb_sb_i64(out, rb_int(s, 4));
    rb_sb_puts(out, ",\"seq\":"); rb_sb_i64(out, rb_int(s, 5));
    rb_sb_putc(out, '}');
    return RB_OK;
}

static int checkpoint(RbStmt *s, SBuf *out) {
    rb_sb_puts(out, "{\"source\":"); rb_sb_json_str(out, rb_text(s, 0));
    rb_sb_puts(out, ",\"bytes\":"); rb_sb_i64(out, rb_int(s, 1));
    rb_sb_puts(out, ",\"width\":"); rb_sb_i64(out, rb_int(s, 2));
    rb_sb_putc(out, '}');
    return RB_OK;
}

static int derived_id(RbStmt *s, SBuf *out) {
    rb_sb_json_str(out, rb_text(s, 0));
    return RB_OK;
}

static int epoch(RbStmt *s, SBuf *out) {
    rb_sb_i64(out, rb_int(s, 0));
    return RB_OK;
}

static void append_carrier(RbStmt *s, int col, SBuf *out) {
    rb_sb_puts(out, "{\"id\":"); rb_sb_json_str(out, rb_text(s, col));
    rb_sb_puts(out, ",\"kind\":"); rb_sb_json_str(out, rb_text(s, col + 1));
    rb_sb_putc(out, '}');
}

static int exposure(RbStmt *s, SBuf *out) {
    append_carrier(s, 0, out);
    return RB_OK;
}

static void work_start(RbStmt *s, SBuf *out) {
    rb_sb_puts(out, "{\"seq\":"); rb_sb_i64(out, rb_int(s, 0));
    rb_sb_puts(out, ",\"memoryId\":"); rb_sb_json_str(out, rb_text(s, 1));
    rb_sb_puts(out, ",\"carriers\":");
}

static int erasure(RbStmt *s, SBuf *out) {
    work_start(s, out);
    int rc = json_column(s, 2, J_ARR, out);
    rb_sb_putc(out, '}');
    return rc;
}

static int pending_count(RbStmt *s, SBuf *out) {
    rb_sb_puts(out, "{\"work\":"); rb_sb_i64(out, rb_int(s, 0));
    rb_sb_puts(out, ",\"carriers\":"); rb_sb_i64(out, rb_int(s, 1));
    rb_sb_putc(out, '}');
    return RB_OK;
}

static int settlement(RbStmt *s, SBuf *out) {
    rb_sb_puts(out, "{\"seq\":"); rb_sb_i64(out, rb_int(s, 0));
    rb_sb_puts(out, ",\"carrierId\":"); rb_sb_json_str(out, rb_text(s, 1));
    rb_sb_puts(out, ",\"status\":"); rb_sb_json_str(out, rb_text(s, 2));
    rb_sb_puts(out, ",\"at\":"); rb_sb_i64(out, rb_int(s, 3));
    rb_sb_putc(out, '}');
    return RB_OK;
}

static int string_value(const JVal *v) {
    return v && v->kind == J_STR && strlen(v->str) == v->str_len;
}

static int bind_array(RbStmt *s, int n, const JVal *v, int terms) {
    if (!v || v->kind != J_ARR) return RB_ERR_ARG;
    for (size_t i = 0; i < v->len; ++i) {
        const JVal *item = v->items[i];
        if (terms) {
            if (!string_value(j_get(item, "exact")) || !string_value(j_get(item, "stem")))
                return RB_ERR_ARG;
        } else if (!string_value(item)) return RB_ERR_ARG;
    }
    SBuf buf;
    rb_sb_init(&buf);
    int rc = rb_sdk_encode(&buf, v);
    if (!rc) rb_bind_text(s, n, buf.data);
    rb_sb_free(&buf);
    return rc;
}

typedef enum {
    END, ID, SCOPE, BEFORE, PRINCIPAL, OP_ID, KEY, SOURCE,
    SCOPES, RETRACTED, TERMS, AFTER, AFTER_SEQ, LIMIT, OPTIONAL_LIMIT
} Arg;

static int bind_number(RbStmt *s, int n, Arg arg, const JVal *v) {
    if (!v) {
        if (arg == BEFORE || arg == LIMIT) return RB_ERR_ARG;
        rb_bind_int(s, n, arg == OPTIONAL_LIMIT ? INT64_MAX : 0);
        return RB_OK;
    }
    if (v->kind != J_NUM || !v->is_int) return RB_ERR_ARG;
    if ((arg == LIMIT || arg == OPTIONAL_LIMIT) && v->num < 0) return RB_ERR_ARG;
    rb_bind_int(s, n, v->num);
    return RB_OK;
}

static int bind_arg(RbStmt *s, int n, Arg arg, const JVal *a) {
    static const char *const keys[] = {
        NULL, "id", "scope", "before", "principalId", "opId", "key", "source",
        "scopes", "retracted", "terms", "after", "afterSeq", "limit", "limit"
    };
    const JVal *v = j_get(a, keys[arg]);
    switch (arg) {
        case RETRACTED:
            if (!v) { rb_bind_text(s, n, "[]"); break; }
            return bind_array(s, n, v, 0);
        case SCOPES: case TERMS:
            return bind_array(s, n, v, arg == TERMS);
        case BEFORE: case AFTER: case AFTER_SEQ: case LIMIT: case OPTIONAL_LIMIT:
            return bind_number(s, n, arg, v);
        default:
            if (!string_value(v)) return RB_ERR_ARG;
            rb_bind_text(s, n, v->str);
    }
    return RB_OK;
}

typedef int (*RowWriter)(RbStmt *, SBuf *);

typedef struct {
    const char *local, *pg;
    Arg args[3];
    RowWriter write;
} Query;

static int prepare_query(RbDb *db, const Query *q, const JVal *a, RbStmt **s) {
    const char *sql = db->pg && q->pg ? q->pg : q->local;
    if (rb_prepare(db, sql, s) != SQLITE_OK) return db->error;
    for (int i = 0; i < 3 && q->args[i]; ++i) {
        int rc = bind_arg(*s, i + 1, q->args[i], a);
        if (rc || db->error) {
            rb_finalize(*s);
            return rc ? rc : db->error;
        }
    }
    return RB_OK;
}

static int rows(RbDb *db, const Query *q, const JVal *a, SBuf *out, int *found) {
    RbStmt *s;
    int rc = prepare_query(db, q, a, &s);
    if (rc) return rc;
    int step;
    while ((step = rb_step(s)) == SQLITE_ROW) {
        if (*found) rb_sb_putc(out, ',');
        rc = q->write(s, out);
        if (rc || out->oom) break;
        *found = 1;
    }
    rb_finalize(s);
    if (rc) return rc;
    if (out->oom) return RB_ERR_BUF;
    return step == SQLITE_DONE ? RB_OK : RB_ERR_SQLITE;
}

#define PENDING "SELECT p.seq,o.memory_id,p.carrier_id,p.carrier_kind FROM erasure_pending p " \
                "JOIN erasure_outbox o ON o.seq=p.seq WHERE p.seq IN " \
                "(SELECT DISTINCT seq FROM erasure_pending WHERE seq>? ORDER BY seq LIMIT ?) " \
                "ORDER BY p.seq,p.carrier_id"

static int pending(RbDb *db, const JVal *a, SBuf *out) {
    static const Query page = {PENDING, PENDING " COLLATE \"C\"", {AFTER, LIMIT}, NULL};
    RbStmt *s;
    int rc = prepare_query(db, &page, a, &s);
    if (rc) return rc;
    int step, first = 1;
    int64_t seq = 0;
    rb_sb_putc(out, '[');
    while ((step = rb_step(s)) == SQLITE_ROW) {
        if (first || seq != rb_int(s, 0)) {
            if (!first) rb_sb_puts(out, "]},");
            seq = rb_int(s, 0);
            first = 0;
            work_start(s, out);
            rb_sb_putc(out, '[');
        } else rb_sb_putc(out, ',');
        append_carrier(s, 2, out);
        if (out->oom) break;
    }
    rb_finalize(s);
    if (!first) rb_sb_puts(out, "]}");
    rb_sb_putc(out, ']');
    if (out->oom) return RB_ERR_BUF;
    return step == SQLITE_DONE ? RB_OK : RB_ERR_SQLITE;
}

#define STATS(set) "SELECT coalesce(sum(memories),0),coalesce(sum(length_all),0)," \
                   "coalesce(sum(length_kept),0) FROM term_scopes WHERE scope IN " set(1)
#define POSTINGS(set) "SELECT p.position,p.form,p.term,p.count_all,p.count_kept," \
                      "d.memory_id,d.seq,d.length_all,d.length_kept " \
                      "FROM term_postings p JOIN term_docs d ON d.position=p.position " \
                      "WHERE p.scope IN " set(1) " AND "
#define LOCAL_POSTINGS POSTINGS(LOCAL_SET) \
    "((p.form=0 AND p.term IN (SELECT json_extract(value,'$.exact') FROM json_each(?2))) " \
    "OR (p.form=1 AND p.term IN (SELECT json_extract(value,'$.stem') FROM json_each(?2)))) " \
    "ORDER BY p.position"
#define PG_POSTINGS POSTINGS(PG_SET) \
    "((p.form=0 AND p.term IN (SELECT value->>'exact' FROM jsonb_array_elements(?2::jsonb))) " \
    "OR (p.form=1 AND p.term IN (SELECT value->>'stem' FROM jsonb_array_elements(?2::jsonb)))) " \
    "ORDER BY p.position"

static void lengths(RbStmt *s, int col, SBuf *out) {
    rb_sb_puts(out, ",\"lengthAll\":"); rb_sb_i64(out, rb_int(s, col));
    rb_sb_puts(out, ",\"lengthKept\":"); rb_sb_i64(out, rb_int(s, col + 1));
}

static int statistics(RbStmt *s, SBuf *out) {
    rb_sb_puts(out, "{\"memories\":"); rb_sb_i64(out, rb_int(s, 0));
    lengths(s, 1, out);
    rb_sb_puts(out, ",\"postings\":[");
    return RB_OK;
}

typedef struct { int64_t all, kept; } Counts;

static void counts_array(SBuf *out, const Counts *counts, size_t len) {
    rb_sb_putc(out, '[');
    for (size_t i = 0; i < len; ++i) {
        if (i) rb_sb_putc(out, ',');
        rb_sb_puts(out, "{\"all\":"); rb_sb_i64(out, counts[i].all);
        rb_sb_puts(out, ",\"kept\":"); rb_sb_i64(out, counts[i].kept);
        rb_sb_putc(out, '}');
    }
    rb_sb_putc(out, ']');
}

/* Rows are grouped by position. Populate every matching slot, including shared stems. */
static int posting(RbStmt *s, const JVal *terms, SBuf *out) {
    Counts counts[2][RB_MAX_QUERY_TERMS] = {0};
    int64_t position = rb_int(s, 0);
    rb_sb_puts(out, "{\"memoryId\":"); rb_sb_json_str(out, rb_text(s, 5));
    rb_sb_puts(out, ",\"seq\":"); rb_sb_i64(out, rb_int(s, 6));
    lengths(s, 7, out);
    int step;
    do {
        int stem = rb_int(s, 1) == 1;
        const char *term = rb_text(s, 2);
        if (!term) return SQLITE_ERROR;
        for (size_t i = 0; i < terms->len; ++i) {
            if (!strcmp(term, j_str(terms->items[i], stem ? "stem" : "exact")))
                counts[stem][i] = (Counts){rb_int(s, 3), rb_int(s, 4)};
        }
        step = rb_step(s);
    } while (step == SQLITE_ROW && rb_int(s, 0) == position);
    rb_sb_puts(out, ",\"exact\":"); counts_array(out, counts[0], terms->len);
    rb_sb_puts(out, ",\"stem\":"); counts_array(out, counts[1], terms->len);
    rb_sb_putc(out, '}');
    return step;
}

static int term_index(RbDb *db, const JVal *a, SBuf *out) {
    static const Query stats = {STATS(LOCAL_SET), STATS(PG_SET), {SCOPES}, statistics};
    static const Query hits = {LOCAL_POSTINGS, PG_POSTINGS, {SCOPES, TERMS}, NULL};
    const JVal *terms = j_get(a, "terms");
    if (!terms || terms->kind != J_ARR || terms->len > RB_MAX_QUERY_TERMS) return RB_ERR_ARG;
    int found = 0;
    int rc = rows(db, &stats, a, out, &found);
    if (rc) return rc;
    RbStmt *s;
    rc = prepare_query(db, &hits, a, &s);
    if (rc) return rc;
    int step = rb_step(s);
    while (step == SQLITE_ROW && !out->oom) {
        step = posting(s, terms, out);
        if (step == SQLITE_ROW) rb_sb_putc(out, ',');
    }
    rb_finalize(s);
    rb_sb_puts(out, "]}");
    if (out->oom) return RB_ERR_BUF;
    return step == SQLITE_DONE ? RB_OK : RB_ERR_SQLITE;
}

#define RECALL(set) MEMORIES "WHERE scope IN " set(1) " AND (status='live' OR " \
                    "(status='retracted' AND scope IN " set(2) ")) ORDER BY position DESC LIMIT ?3"
#define LIVE(set) MEMORIES "WHERE scope IN " set(1) " AND status='live' ORDER BY position"
#define AUDIT(set) MEMORIES "WHERE scope IN " set(1) " AND (status IN ('live','superseded') OR " \
                   "(status='retracted' AND scope IN " set(2) ")) ORDER BY position"
#define TOMBS(set) "SELECT id,scope,seq FROM tombstones WHERE scope IN " set(1) " ORDER BY seq,id"
#define EVENTS(set) "SELECT seq,body FROM events WHERE scope IN " set(1) " AND seq>?2 ORDER BY seq LIMIT ?3"

static const Query by_id = {"SELECT id,scope,seq FROM tombstones WHERE id=?", NULL, {ID}, tombstone};
static const Query tombs = {TOMBS(LOCAL_SET), TOMBS(PG_SET), {SCOPES}, tombstone};

typedef struct {
    const char *name;
    int list;
    Query query;
} Read;

static const Read reads[] = {
    {"memory", 0, {MEMORIES "WHERE id=?", NULL, {ID}, memory_row}},
    {"derived", 1, {
        "SELECT id FROM memories WHERE (sources IS NOT NULL AND EXISTS "
        "(SELECT 1 FROM json_each(sources) WHERE json_extract(value,'$.memoryId')=?1)) "
        "OR (origin IS NOT NULL AND json_extract(origin,'$.memoryId')=?1) ORDER BY position",
        "SELECT id FROM memories WHERE (sources IS NOT NULL AND sources::jsonb @> "
        "jsonb_build_array(jsonb_build_object('memoryId',?1::text))) "
        "OR (origin IS NOT NULL AND origin::jsonb->>'memoryId'=?1::text) ORDER BY position",
        {ID}, derived_id}},
    {"expiring", 1, {MEMORIES "WHERE scope=? AND noted_at<? ORDER BY position",
        NULL, {SCOPE, BEFORE}, memory_row}},
    {"exposures", 1, {"SELECT carrier_id,carrier_kind FROM exposures WHERE memory_id=?",
        NULL, {ID}, exposure}},
    {"op", 0, {"SELECT principal_id,op_id,fingerprint,memory_id,at,seq FROM ops "
        "WHERE principal_id=? AND op_id=?", NULL, {PRINCIPAL, OP_ID}, op_row}},
    {"fenceEpoch", 0, {"SELECT epoch FROM fences WHERE key=?", NULL, {KEY}, epoch}},
    {"checkpoint", 0, {"SELECT source,bytes,width FROM import_checkpoints WHERE source=?",
        NULL, {SOURCE}, checkpoint}},
    {"recall", 1, {RECALL(LOCAL_SET), RECALL(PG_SET), {SCOPES, RETRACTED, LIMIT}, memory_row}},
    {"liveMemories", 1, {LIVE(LOCAL_SET), LIVE(PG_SET), {SCOPES}, memory_row}},
    {"auditRecords", 1, {AUDIT(LOCAL_SET), AUDIT(PG_SET), {SCOPES, RETRACTED}, memory_row}},
    {"events", 1, {EVENTS(LOCAL_SET), EVENTS(PG_SET), {SCOPES, AFTER_SEQ, OPTIONAL_LIMIT}, event_row}},
    {"erasures", 1, {"SELECT seq,memory_id,carriers FROM erasure_outbox ORDER BY seq",
        NULL, {END}, erasure}},
    {"pendingErasureCount", 0, {"SELECT count(DISTINCT seq),count(*) FROM erasure_pending",
        NULL, {END}, pending_count}},
    {"settlements", 1, {"SELECT seq,carrier_id,status,settled_at FROM erasure_deliveries",
        NULL, {END}, settlement}}
};

static int read_rows(RbDb *db, const Read *read, const JVal *a, SBuf *out) {
    if (db->pg && !strcmp(read->name, "exposures")) {
        int rc = rb_pg_erase_lock(db);
        if (rc) return rc;
    }
    if (read->list) rb_sb_putc(out, '[');
    int found = 0;
    int rc = rows(db, &read->query, a, out, &found);
    if (rc) return rc;
    if (!found && !strcmp(read->name, "memory")) rc = rows(db, &by_id, a, out, &found);
    if (!strcmp(read->name, "auditRecords")) rc = rows(db, &tombs, a, out, &found);
    if (read->list) rb_sb_putc(out, ']');
    else if (!found) rb_sb_puts(out, "null");
    return out->oom ? RB_ERR_BUF : rc;
}

int rb_sdk_read(RbDb *db, const char *op, const JVal *a, SBuf *out) {
    if (!db || !op || !a || a->kind != J_OBJ || !out) return RB_ERR_ARG;
    if (!strcmp(op, "pendingErasures")) return pending(db, a, out);
    if (!strcmp(op, "termIndex")) return term_index(db, a, out);
    for (size_t i = 0; i < sizeof(reads) / sizeof(reads[0]); ++i)
        if (!strcmp(op, reads[i].name)) return read_rows(db, &reads[i], a, out);
    return RB_ERR_ARG;
}
