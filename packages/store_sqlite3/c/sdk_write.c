#include "rb_internal.h"

/* The SDK session owns the transaction. Any failure aborts it, including a
   failed statement after a previous statement in the same operation. */
static int integer(const JVal *a, const char *key) {
    const JVal *v = j_get(a, key);
    return v && v->kind == J_NUM && v->is_int;
}

static int identifier(const JVal *a, const char *key, size_t max) {
    return !rb_check_identifier(j_str(a, key), max);
}

static int finish(RbStmt *s) {
    int step = rb_step(s);
    rb_finalize(s);
    return step == SQLITE_DONE ? RB_OK : RB_ERR_SQLITE;
}

static int returning(RbStmt *s, int64_t *result) {
    if (rb_step(s) != SQLITE_ROW) {
        rb_finalize(s);
        return RB_ERR_SQLITE;
    }
    *result = rb_int(s, 0);
    return finish(s);
}

static int bind_json(RbStmt *s, int n, const JVal *v) {
    if (!v) {
        rb_bind_null(s, n);
        return RB_OK;
    }
    SBuf json = {0};
    int rc = rb_sdk_encode(&json, v);
    if (!rc) rb_bind_text(s, n, json.data);
    rb_sb_free(&json);
    return rc;
}

static int valid_revision(const JVal *r) {
    const JVal *p = j_get(r, "provenance");
    return integer(r, "number") && integer(r, "at") && j_str(r, "text") && p && p->kind == J_OBJ;
}

static int valid_source(const JVal *v) {
    return identifier(v, "memoryId", RB_MAX_ID_BYTES) && integer(v, "revision");
}

static int valid_sources(const JVal *v) {
    if (!v || v->kind != J_ARR) return 0;
    for (size_t i = 0; i < v->len; i++)
        if (!valid_source(v->items[i])) return 0;
    return 1;
}

static int valid_event_body(const JVal *a, const char *kind) {
    const JVal *revision = j_get(a, "revision");
    if (!strcmp(kind, "supersede")) return !revision && identifier(a, "by", RB_MAX_ID_BYTES);
    if (!strcmp(kind, "retract")) return !revision;
    if (!strcmp(kind, "redact")) {
        const char *cause = j_str(a, "cause");
        return !revision && cause && (!strcmp(cause, "request") || !strcmp(cause, "retention") ||
                                     !strcmp(cause, "source"));
    }
    if (j_bool(a, "redacted", 0) ? revision != NULL : !valid_revision(revision)) return 0;
    if (!strcmp(kind, "promote")) return valid_source(j_get(a, "origin"));
    if (!strcmp(kind, "summarize")) return valid_sources(j_get(a, "sources"));
    return !strcmp(kind, "note") && j_bool(a, "pinned", -1) >= 0;
}

static int valid_event(const JVal *a, const char *kind) {
    if (!kind || j_get(a, "seq") || !integer(a, "format")) return 0;
    if (!identifier(a, "memoryId", RB_MAX_ID_BYTES) || !identifier(a, "scope", RB_MAX_SCOPE_BYTES)) return 0;
    int format = !strcmp(kind, "promote") ? RB_PROMOTE_FORMAT : RB_EVENT_FORMAT;
    if (j_num(a, "format", 0) != format) return 0;
    const JVal *principal = j_get(a, "principalId");
    int sweep = !strcmp(kind, "redact") && principal && principal->kind == J_NULL;
    if (!sweep && !identifier(a, "principalId", RB_MAX_PRINCIPAL_ID_BYTES)) return 0;
    return valid_event_body(a, kind);
}

static int append_event(RbDb *db, const JVal *a, SBuf *out) {
    const char *kind = j_str(a, "kind");
    if (!valid_event(a, kind)) return RB_ERR_ARG;
    int rc = rb_sdk_encode(out, a);
    if (rc) return rc;
    RbStmt *s;
    if (rb_prepare(db, "INSERT INTO events (seq,kind,memory_id,scope,body) "
                       "VALUES ((SELECT coalesce(max(seq),0)+1 FROM events),?,?,?,?) RETURNING seq", &s))
        return RB_ERR_SQLITE;
    rb_bind_text(s, 1, kind);
    rb_bind_text(s, 2, j_str(a, "memoryId"));
    rb_bind_text(s, 3, j_str(a, "scope"));
    rb_bind_text(s, 4, out->data);
    int64_t seq;
    rc = returning(s, &seq);
    if (rc) return rc;
    /* The stored body is a NewEvent. Add seq only to the returned Event. */
    out->len--;
    rb_sb_puts(out, ",\"seq\":");
    rb_sb_i64(out, seq);
    rb_sb_putc(out, '}');
    return out->oom ? RB_ERR_IO : RB_OK;
}

static int unindex(RbDb *db, const char *id) {
    RbStmt *s;
    if (rb_prepare(db, "SELECT position FROM memories WHERE id=?", &s)) return RB_ERR_SQLITE;
    rb_bind_text(s, 1, id);
    int step = rb_step(s);
    int64_t position = step == SQLITE_ROW ? rb_int(s, 0) : 0;
    rb_finalize(s);
    if (step == SQLITE_DONE) return RB_OK;
    return step == SQLITE_ROW ? rb_remove_memory_terms(db, position) : RB_ERR_SQLITE;
}

static int bind_origin(RbStmt *s, int n, const JVal *origin) {
    JPair fields[] = {{"memoryId", j_get(origin, "memoryId")}, {"revision", j_get(origin, "revision")}};
    JVal source = {.kind = J_OBJ, .pairs = fields, .len = 2};
    return bind_json(s, n, origin ? &source : NULL);
}

static int valid_status(const char *status) {
    return status && (!strcmp(status, "live") || !strcmp(status, "retracted") || !strcmp(status, "superseded"));
}

static int valid_memory(const JVal *a) {
    if (!identifier(a, "id", RB_MAX_ID_BYTES) || !identifier(a, "scope", RB_MAX_SCOPE_BYTES)) return 0;
    if (!integer(a, "seq") || !integer(a, "notedAt") || j_bool(a, "pinned", -1) < 0) return 0;
    if (j_get(a, "sources") && !valid_sources(j_get(a, "sources"))) return 0;
    if (j_get(a, "origin") && !valid_source(j_get(a, "origin"))) return 0;
    if (j_get(a, "supersededBy") && !identifier(a, "supersededBy", RB_MAX_ID_BYTES)) return 0;
    return valid_status(j_str(a, "status")) && valid_revision(j_get(a, "revision"));
}

static int put_memory(RbDb *db, const JVal *a) {
    if (!valid_memory(a)) return RB_ERR_ARG;
    const char *id = j_str(a, "id"), *scope = j_str(a, "scope"), *status = j_str(a, "status");
    const JVal *r = j_get(a, "revision");
    int64_t seq = j_num(a, "seq", 0);
    int rc = unindex(db, id);
    if (rc) return rc;
    RbStmt *s;
    if (rb_prepare(db,
        "INSERT INTO memories (id,scope,seq,pinned,noted_at,revision_number,text,revised_at,"
        "provenance,status,superseded_by,sources,origin) VALUES (?,?,?,?,?,?,?,?,?,?,?,?,?) "
        "ON CONFLICT (id) DO UPDATE SET scope=excluded.scope,seq=excluded.seq,pinned=excluded.pinned,"
        "noted_at=excluded.noted_at,revision_number=excluded.revision_number,text=excluded.text,"
        "revised_at=excluded.revised_at,provenance=excluded.provenance,status=excluded.status,"
        "superseded_by=excluded.superseded_by,sources=excluded.sources,origin=excluded.origin "
        "RETURNING position", &s)) return RB_ERR_SQLITE;
    rb_bind_text(s, 1, id);
    rb_bind_text(s, 2, scope);
    rb_bind_int(s, 3, seq);
    rb_bind_int(s, 4, j_bool(a, "pinned", 0));
    rb_bind_int(s, 5, j_num(a, "notedAt", 0));
    rb_bind_int(s, 6, j_num(r, "number", 0));
    rb_bind_text(s, 7, j_str(r, "text"));
    rb_bind_int(s, 8, j_num(r, "at", 0));
    rb_bind_text(s, 10, status);
    rb_bind_text(s, 11, j_str(a, "supersededBy"));
    rc = bind_json(s, 9, j_get(r, "provenance"));
    if (!rc) rc = bind_json(s, 12, j_get(a, "sources"));
    if (!rc) rc = bind_origin(s, 13, j_get(a, "origin"));
    if (rc) { rb_finalize(s); return rc; }
    int64_t position;
    rc = returning(s, &position);
    if (rc || strcmp(status, "live")) return rc;
    return rb_index_memory_terms(db, position, id, scope, seq, j_str(r, "text"));
}

static int run_by_id(RbDb *db, const char *sql, const char *id) {
    RbStmt *s;
    if (rb_prepare(db, sql, &s)) return RB_ERR_SQLITE;
    rb_bind_text(s, 1, id);
    return finish(s);
}

static int redact(RbDb *db, const JVal *a) {
    if (!identifier(a, "id", RB_MAX_ID_BYTES) || !identifier(a, "scope", RB_MAX_SCOPE_BYTES) ||
        !integer(a, "seq")) return RB_ERR_ARG;
    const char *id = j_str(a, "id");
    int rc = unindex(db, id);
    if (!rc) rc = run_by_id(db, "DELETE FROM memories WHERE id=?", id);
    if (rc) return rc;
    RbStmt *s;
    if (rb_prepare(db, "INSERT INTO tombstones (id,scope,seq) VALUES (?,?,?)", &s)) return RB_ERR_SQLITE;
    rb_bind_text(s, 1, id);
    rb_bind_text(s, 2, j_str(a, "scope"));
    rb_bind_int(s, 3, j_num(a, "seq", 0));
    rc = finish(s);
    if (rc) return rc;
    rc = run_by_id(db, db->pg ?
        "UPDATE events SET body=((body::jsonb - 'revision' - 'seq') || '{\"redacted\":true}'::jsonb)::text "
        "WHERE memory_id=? AND kind IN ('note','summarize','promote') AND body::jsonb->'revision' IS NOT NULL" :
        "UPDATE events SET body=json_set(json_remove(body,'$.revision','$.seq'),'$.redacted',json('true')) "
        "WHERE memory_id=? AND kind IN ('note','summarize','promote') AND json_type(body,'$.revision') IS NOT NULL", id);
    if (rc) return rc;
    rc = run_by_id(db, "UPDATE ops SET fingerprint=NULL WHERE memory_id=?", id);
    if (rc || db->pg) return rc;
    return rb_db_exec(db, "UPDATE wal_scrub SET redacted=redacted+1 WHERE id=1") == SQLITE_OK
        ? RB_OK : RB_ERR_SQLITE;
}

static int valid_carrier(const JVal *c) {
    return identifier(c, "id", RB_MAX_CARRIER_ID_BYTES) && identifier(c, "kind", RB_MAX_CARRIER_KIND_BYTES);
}

/* Carriers are host objects. Only id and kind belong in durable erasure work. */
static int encode_carriers(SBuf *out, const JVal *carriers) {
    rb_sb_putc(out, '[');
    for (size_t i = 0; i < carriers->len; i++) {
        const JVal *c = carriers->items[i];
        if (!valid_carrier(c)) return RB_ERR_ARG;
        if (i) rb_sb_putc(out, ',');
        rb_sb_puts(out, "{\"id\":");
        rb_sb_json_str(out, j_str(c, "id"));
        rb_sb_puts(out, ",\"kind\":");
        rb_sb_json_str(out, j_str(c, "kind"));
        rb_sb_putc(out, '}');
    }
    rb_sb_putc(out, ']');
    return out->oom ? RB_ERR_IO : RB_OK;
}

static int put_erasure(RbDb *db, const JVal *a) {
    const JVal *carriers = j_get(a, "carriers");
    if (!carriers || carriers->kind != J_ARR || !integer(a, "seq") ||
        !identifier(a, "memoryId", RB_MAX_ID_BYTES)) return RB_ERR_ARG;
    RbStmt *s;
    if (rb_prepare(db, "INSERT INTO erasure_outbox (seq,memory_id,carriers) VALUES (?,?,?)", &s))
        return RB_ERR_SQLITE;
    SBuf json = {0};
    int rc = encode_carriers(&json, carriers);
    if (!rc) {
        rb_bind_int(s, 1, j_num(a, "seq", 0));
        rb_bind_text(s, 2, j_str(a, "memoryId"));
        rb_bind_text(s, 3, json.data);
        rc = finish(s);
    } else rb_finalize(s);
    rb_sb_free(&json);
    if (rc || !carriers->len) return rc;
    if (rb_prepare(db, "INSERT INTO erasure_pending (seq,carrier_id,carrier_kind) VALUES (?,?,?)", &s))
        return RB_ERR_SQLITE;
    rb_bind_int(s, 1, j_num(a, "seq", 0));
    for (size_t i = 0; i < carriers->len; i++) {
        rb_bind_text(s, 2, j_str(carriers->items[i], "id"));
        rb_bind_text(s, 3, j_str(carriers->items[i], "kind"));
        if (rb_step(s) != SQLITE_DONE) { rc = RB_ERR_SQLITE; break; }
        rb_reset(s);
    }
    rb_finalize(s);
    return rc;
}

static int settle(RbDb *db, const JVal *a) {
    const char *status = j_str(a, "status");
    if (!status || (strcmp(status, "acknowledged") && strcmp(status, "unsupported"))) return RB_ERR_ARG;
    if (!integer(a, "seq") || !integer(a, "at") || !identifier(a, "carrierId", RB_MAX_CARRIER_ID_BYTES))
        return RB_ERR_ARG;
    RbStmt *s;
    if (rb_prepare(db, "INSERT INTO erasure_deliveries (seq,carrier_id,status,settled_at) "
                       "VALUES (?,?,?,?) ON CONFLICT (seq,carrier_id) DO NOTHING", &s)) return RB_ERR_SQLITE;
    rb_bind_int(s, 1, j_num(a, "seq", 0));
    rb_bind_text(s, 2, j_str(a, "carrierId"));
    rb_bind_text(s, 3, status);
    rb_bind_int(s, 4, j_num(a, "at", 0));
    int rc = finish(s);
    if (rc) return rc;
    if (rb_prepare(db, "DELETE FROM erasure_pending WHERE seq=? AND carrier_id=?", &s)) return RB_ERR_SQLITE;
    rb_bind_int(s, 1, j_num(a, "seq", 0));
    rb_bind_text(s, 2, j_str(a, "carrierId"));
    return finish(s);
}

static int put_op(RbDb *db, const JVal *a) {
    if (!identifier(a, "principalId", RB_MAX_PRINCIPAL_ID_BYTES) || !identifier(a, "opId", RB_MAX_OP_ID_BYTES) ||
        !identifier(a, "memoryId", RB_MAX_ID_BYTES) || !integer(a, "at") || !integer(a, "seq")) return RB_ERR_ARG;
    if (j_get(a, "fingerprint") && !j_str(a, "fingerprint")) return RB_ERR_ARG;
    RbStmt *s;
    if (rb_prepare(db, "INSERT INTO ops (principal_id,op_id,fingerprint,memory_id,at,seq) "
                       "VALUES (?,?,?,?,?,?)", &s)) return RB_ERR_SQLITE;
    rb_bind_text(s, 1, j_str(a, "principalId"));
    rb_bind_text(s, 2, j_str(a, "opId"));
    rb_bind_text(s, 3, j_str(a, "fingerprint"));
    rb_bind_text(s, 4, j_str(a, "memoryId"));
    rb_bind_int(s, 5, j_num(a, "at", 0));
    rb_bind_int(s, 6, j_num(a, "seq", 0));
    return finish(s);
}

static int put_fence(RbDb *db, const JVal *a) {
    if (!j_str(a, "key") || !integer(a, "epoch")) return RB_ERR_ARG;
    RbStmt *s;
    if (rb_prepare(db, "INSERT INTO fences (key,epoch) VALUES (?,?) "
                       "ON CONFLICT (key) DO UPDATE SET epoch=excluded.epoch", &s)) return RB_ERR_SQLITE;
    rb_bind_text(s, 1, j_str(a, "key"));
    rb_bind_int(s, 2, j_num(a, "epoch", 0));
    return finish(s);
}

static int put_checkpoint(RbDb *db, const JVal *a) {
    if (!j_str(a, "source") || !integer(a, "bytes") || !integer(a, "width")) return RB_ERR_ARG;
    RbStmt *s;
    if (rb_prepare(db, "INSERT INTO import_checkpoints (source,bytes,width) VALUES (?,?,?) "
                       "ON CONFLICT (source) DO UPDATE SET bytes=excluded.bytes,width=excluded.width", &s))
        return RB_ERR_SQLITE;
    rb_bind_text(s, 1, j_str(a, "source"));
    rb_bind_int(s, 2, j_num(a, "bytes", 0));
    rb_bind_int(s, 3, j_num(a, "width", 0));
    return finish(s);
}

static int expose_ids(RbStmt *insert, RbStmt *lookup, const JVal *ids, SBuf *out) {
    rb_sb_putc(out, '[');
    for (size_t i = 0; i < ids->len; i++) {
        const char *id = ids->items[i]->str;
        if (rb_check_identifier(id, RB_MAX_ID_BYTES)) return RB_ERR_ARG;
        rb_bind_text(insert, 2, id);
        if (rb_step(insert) != SQLITE_DONE) return RB_ERR_SQLITE;
        rb_reset(insert);
        rb_bind_text(lookup, 1, id);
        int step = rb_step(lookup);
        if (step == SQLITE_ROW) {
            if (out->len > 1) rb_sb_putc(out, ',');
            rb_sb_json_str(out, id);
            step = rb_step(lookup);
        }
        if (step != SQLITE_DONE) return RB_ERR_SQLITE;
        rb_reset(lookup);
    }
    rb_sb_putc(out, ']');
    return out->oom ? RB_ERR_IO : RB_OK;
}

static int record_exposure(RbDb *db, const JVal *a, SBuf *out) {
    const JVal *ids = j_get(a, "memoryIds"), *carrier = j_get(a, "carrier");
    if (!ids || ids->kind != J_ARR || !valid_carrier(carrier) || !integer(a, "at")) return RB_ERR_ARG;
    RbStmt *insert, *lookup;
    if (rb_prepare(db, "INSERT INTO exposures (carrier_id,memory_id,carrier_kind,first_seen) "
                       "VALUES (?,?,?,?) ON CONFLICT (carrier_id,memory_id) DO NOTHING", &insert))
        return RB_ERR_SQLITE;
    if (rb_prepare(db, "SELECT 1 FROM tombstones WHERE id=?", &lookup)) {
        rb_finalize(insert);
        return RB_ERR_SQLITE;
    }
    rb_bind_text(insert, 1, j_str(carrier, "id"));
    rb_bind_text(insert, 3, j_str(carrier, "kind"));
    rb_bind_int(insert, 4, j_num(a, "at", 0));
    int rc = expose_ids(insert, lookup, ids, out);
    rb_finalize(lookup);
    rb_finalize(insert);
    return rc;
}

int rb_sdk_write(RbDb *db, const char *op, const JVal *a, SBuf *out) {
    if (!op || !a || a->kind != J_OBJ) return RB_ERR_ARG;
    if (!strcmp(op, "append")) return append_event(db, a, out);
    if (!strcmp(op, "putMemory")) return put_memory(db, a);
    if (!strcmp(op, "redact")) return redact(db, a);
    if (!strcmp(op, "putErasure")) return put_erasure(db, a);
    if (!strcmp(op, "settle")) return settle(db, a);
    if (!strcmp(op, "putOp")) return put_op(db, a);
    if (!strcmp(op, "putFence")) return put_fence(db, a);
    if (!strcmp(op, "putCheckpoint")) return put_checkpoint(db, a);
    if (!strcmp(op, "recordExposure")) return record_exposure(db, a, out);
    return rb_sdk_read(db, op, a, out);
}
