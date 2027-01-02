#ifndef RB_CONTEXT_H
#define RB_CONTEXT_H

/* A summary covers a source only at the recorded revision and at least the
   source's trust. Compute this set once, using the unique memory id index. */
#define CTX_SQLITE_TIER(row) "CASE json_extract(" row ".provenance,'$.trust') WHEN 'owner' THEN 2 WHEN 'agent' THEN 1 ELSE 0 END"
#define CTX_PG_TIER(row) "CASE " row ".provenance::jsonb->>'trust' WHEN 'owner' THEN 2 WHEN 'agent' THEN 1 ELSE 0 END"
#define CTX_COVERAGE(tier, sources, id, rev) \
    "WITH covered AS (SELECT src.id FROM memories sm CROSS JOIN " sources \
    " CROSS JOIN memories src WHERE src.id=" id " AND src.revision_number=" rev \
    " AND sm.scope=?1 AND sm.status='live' AND sm.sources IS NOT NULL AND src.scope=?1 " \
    "AND " tier("sm") ">=" tier("src") "), " \
    "live AS (SELECT m.*," tier("m") " AS tier FROM memories m WHERE m.scope=?1 AND m.status='live') "
#define CTX_SQLITE_COVERAGE CTX_COVERAGE(CTX_SQLITE_TIER, "json_each(sm.sources) j", \
    "json_extract(j.value,'$.memoryId')", "json_extract(j.value,'$.revision')")
#define CTX_PG_COVERAGE CTX_COVERAGE(CTX_PG_TIER, "jsonb_array_elements(sm.sources::jsonb) j", \
    "j->>'memoryId'", "(j->>'revision')::bigint")
#define CTX_SQLITE_ID "m.id COLLATE rb_id"
#define CTX_PG_ID PG_ID_ORDER("m.id")
#define CTX_PENDING(id_order) \
    "SELECT m.id,m.scope,m.seq,m.pinned,m.noted_at,m.revision_number,m.text,m.revised_at," \
    "m.provenance,m.status,m.superseded_by,m.sources,m.origin FROM live m " \
    "WHERE m.pinned<>TRUE AND m.sources IS NULL AND m.id NOT IN (SELECT id FROM covered) " \
    "ORDER BY m.seq," id_order " DESC LIMIT ?2"

static int prepare_pending(RbDb *db, RbStmt **stmt) {
    const char *sql = db->pg ? CTX_PG_COVERAGE CTX_PENDING(CTX_PG_ID)
                             : CTX_SQLITE_COVERAGE CTX_PENDING(CTX_SQLITE_ID);
    return rb_prepare(db, sql, stmt);
}

/* A frame can hold at most ?2 entries. With at least that many trusted
   pins or uncovered notes in a recent window, only older pins can precede
   them. Keep all ties and invalid metadata. No bound means a full scan.
   The window, coverage and output share one database snapshot. */
#define CTX_INVALID(bytes) \
    bytes " NOT BETWEEN 1 AND 128 OR m.revision_number NOT BETWEEN 1 AND 9007199254740991 " \
    "OR m.revised_at NOT BETWEEN -8640000000000000 AND 8640000000000000"
#define CTX_OVERFLOW(col) col " NOT BETWEEN -9007199254740991 AND 9007199254740991"
#define CTX_REV_OVERFLOW CTX_OVERFLOW("m.revision_number") " OR " CTX_OVERFLOW("m.revised_at")
#define CTX_ROW_OVERFLOW CTX_OVERFLOW("m.seq") " OR " CTX_OVERFLOW("m.noted_at") " OR " CTX_OVERFLOW("m.pinned")
#define CTX_SQLITE_BYTES "length(CAST(m.id AS BLOB))"
/* An older unsafe row is read on fallback if metadata is invalid or
   trusted pins and recent uncovered notes cannot fill the frame. Count
   older pins and sequence ties too, even when the recent window is full. */
#define CTX_WAKE_INSUFFICIENT \
    "NOT EXISTS (SELECT 1 FROM memories w WHERE w.scope=?1 AND w.status='live' AND " \
    CTX_SQLITE_TIER("w") ">0 AND (w.pinned=1 OR (w.seq >= (SELECT min(seq) FROM recent) " \
    "AND w.sources IS NULL AND w.id NOT IN (SELECT id FROM covered))) LIMIT 1 OFFSET (?2-1))"
/* Invalid recent metadata sends SQLite straight to the fallback. Only the
   recent query and the optional tail scan read the position column. */
#define CTX_WAKE_RECENT "m.position >= (SELECT min(position) FROM recent)"
#define CTX_WAKE_TAIL "m.pinned=1 OR m.sources IS NOT NULL OR m.seq >= (SELECT min(seq) FROM recent)"
#define CTX_WAKE_POSITION CTX_WAKE_RECENT " OR ((" CTX_WAKE_TAIL " OR " CTX_INVALID(CTX_SQLITE_BYTES) ") " \
    "AND NOT EXISTS (SELECT 1 FROM recent m WHERE " CTX_INVALID(CTX_SQLITE_BYTES) "))"
#define CTX_WAKE_OVERFLOW CTX_REV_OVERFLOW \
    " OR (" CTX_OVERFLOW("m.position") " AND (" CTX_WAKE_POSITION "))" \
    " OR ((" CTX_ROW_OVERFLOW ") AND (" CTX_WAKE_RECENT " OR " CTX_WAKE_TAIL " OR EXISTS (SELECT 1 FROM memories sm,json_each(sm.sources) j " \
    "WHERE sm.scope=?1 AND sm.status='live' AND json_extract(j.value,'$.memoryId')=m.id) " \
    "OR EXISTS (SELECT 1 FROM memories m WHERE m.scope=?1 AND m.status='live' AND (" CTX_INVALID(CTX_SQLITE_BYTES) ")) " \
    "OR " CTX_WAKE_INSUFFICIENT "))"
#define CTX_WAKE(tier_of, bytes, id_order, overflow, extra) \
    ", recent AS (SELECT m.id,m.position,m.seq,m.sources,m.pinned,m.revision_number,m.revised_at," tier_of("m") " AS tier FROM memories m " \
    "WHERE m.scope=?1 AND m.status='live' ORDER BY m.position DESC LIMIT (?2+32)), " \
    "cutoff AS (SELECT min(seq) AS oldest FROM recent WHERE tier>0 AND " \
    "(pinned=TRUE OR (sources IS NULL AND id NOT IN (SELECT id FROM covered))) HAVING count(*)>=?2) " \
    "SELECT m.id,m.scope,m.revision_number,m.revised_at,m.tier,m.text,m.pinned=TRUE," \
    "CASE WHEN " overflow " THEN 1 ELSE 0 END AS range_error FROM live m " \
    "WHERE m.pinned=TRUE OR m.seq>=coalesce((SELECT oldest FROM cutoff),-9223372036854775808) OR " CTX_INVALID(bytes) " OR " extra " " \
    "ORDER BY range_error DESC,CASE WHEN " CTX_INVALID(bytes) " THEN -1 ELSE " \
    "CASE WHEN m.tier=0 THEN 4 ELSE 0 END + CASE WHEN m.pinned=TRUE AND m.tier>0 THEN 0 " \
    "WHEN m.id IN (SELECT id FROM covered) THEN 4 WHEN m.sources IS NULL THEN 1 WHEN m.tier=2 THEN 2 ELSE 3 END END," \
    "m.seq DESC," id_order " ASC LIMIT ?2"

/* With no summaries, every trusted note is uncovered. Rank keys only,
   keeping older pins and every tie at the cutoff. A summary or suspect
   integer anywhere in the scope sorts ahead of all keys and sends the
   whole read through the coverage and conversion rules above. */
#define CTX_EXCEPTION "m.sources IS NOT NULL OR " CTX_INVALID(CTX_SQLITE_BYTES) \
    " OR " CTX_ROW_OVERFLOW " OR " CTX_OVERFLOW("m.position")
static const char *sqlite_wake_keys =
    "WITH recent AS (SELECT m.seq," CTX_SQLITE_TIER("m") " AS tier FROM memories m "
    "WHERE m.scope=?1 AND m.status='live' ORDER BY m.position DESC LIMIT (?2+32)), "
    "cutoff AS (SELECT min(seq) AS oldest FROM recent WHERE tier>0 HAVING count(*)>=?2), "
    "keys AS (SELECT m.position,m.seq,m.id,CASE WHEN " CTX_EXCEPTION " THEN 2 "
    "WHEN " CTX_SQLITE_TIER("m") "=0 THEN -1 ELSE m.pinned=1 END AS priority FROM memories m "
    "WHERE m.scope=?1 AND m.status='live' AND (m.pinned=1 OR m.seq>=coalesce((SELECT oldest FROM cutoff),"
    "-9223372036854775808) OR " CTX_EXCEPTION ") ORDER BY priority DESC,seq DESC,id COLLATE rb_id LIMIT ?2) "
    "SELECT m.id,m.scope,m.revision_number,m.revised_at,CASE WHEN k.priority=2 THEN 0 ELSE "
    CTX_SQLITE_TIER("m") " END,m.text,m.pinned=1,k.priority=2 FROM keys k CROSS JOIN memories m "
    "ON m.position=k.position ORDER BY k.priority DESC,k.seq DESC,k.id COLLATE rb_id";

static int start_wake(RbDb *db, const char *scope, int64_t entries, RbStmt **s) {
    const char *sql = db->pg
        ? CTX_PG_COVERAGE CTX_WAKE(CTX_PG_TIER, "octet_length(m.id)", CTX_PG_ID, "false", "false")
        : CTX_SQLITE_COVERAGE CTX_WAKE(CTX_SQLITE_TIER, CTX_SQLITE_BYTES, CTX_SQLITE_ID,
                                      CTX_WAKE_OVERFLOW, CTX_ROW_OVERFLOW " OR " CTX_OVERFLOW("m.position"));
    if (!db->pg) {
        if (rb_prepare(db, sqlite_wake_keys, s)) return SQLITE_ERROR;
        rb_bind_text(*s, 1, scope);
        rb_bind_int(*s, 2, entries);
        int step = rb_step(*s);
        if (step != SQLITE_ROW || !rb_int(*s, 7)) return step;
        rb_finalize(*s);
    }
    if (rb_prepare(db, sql, s)) return SQLITE_ERROR;
    rb_bind_text(*s, 1, scope);
    rb_bind_int(*s, 2, entries);
    return rb_step(*s);
}

static const char *context_tier(int64_t tier) {
    return tier == 2 ? "owner" : tier == 1 ? "agent" : "untrusted";
}

/* Only a whole, visible memory carries an exposure. Write directly into the
   frame, restoring its prior end on overflow. */
static int context_append(SBuf *xml, size_t end, IdList *ids, const char *id, const char *scope,
                          int64_t rev, int64_t at, const char *trust, const char *text) {
    size_t start = xml->len;
    rb_append_xml_memory(xml, id, scope, rev, at, trust, text, NULL);
    rb_sb_putc(xml, '\n');
    if (xml->oom) return RB_ERR_IO;
    if (xml->len <= end) return ids ? rb_id_list_push(ids, id) : RB_OK;
    xml->data[xml->len = start] = '\0';
    return RB_ERR_BUDGET;
}

int rb_build_wake_xml(RbDb *db, const char *scope, int64_t budget_bytes,
                      SBuf *xml, IdList *out_ids, SBuf *pinned_json) {
    rb_sb_init(xml);
    if (pinned_json) { rb_sb_init(pinned_json); rb_sb_putc(pinned_json, '['); }
    const int64_t frame = sizeof("<wake>\n</wake>") - 1;
    /* The reference validates candidates before deciding if the frame fits. */
    const int64_t room = budget_bytes > frame ? budget_bytes - frame : 0;
    RbStmt *s = NULL;
    /* The shortest index line is 16 bytes including its newline. */
    int step = start_wake(db, scope, room / 16 + 1, &s);
    size_t end = strlen("<wake>\n") + (size_t)room;
    int index_only = 0, rc = RB_OK;
    rb_sb_puts(xml, "<wake>\n");
    for (; step == SQLITE_ROW; step = rb_step(s)) {
        if (rb_int(s, 7)) { rc = RB_ERR_ARG; break; }
        const char *id = rb_text(s, 0), *sc = rb_text(s, 1);
        int64_t rev = rb_int(s, 2), at = rb_int(s, 3), tier = rb_int(s, 4);
        rc = context_metadata(id, sc, rev, at);
        if (rc != RB_OK) break;
        if (!index_only) {
            rc = context_append(xml, end, out_ids, id, sc, rev, at, context_tier(tier), rb_text(s, 5));
            if (rc == RB_OK) {
                if (pinned_json && tier && rb_int(s, 6)) {
                    if (pinned_json->len > 1) rb_sb_putc(pinned_json, ',');
                    rb_sb_json_str(pinned_json, id);
                }
                continue;
            }
            if (rc != RB_ERR_BUDGET) break;
            index_only = 1;
            rc = RB_OK;
        }
        size_t start = xml->len;
        rb_sb_puts(xml, "<index id=\""); rb_sb_xml_esc(xml, id); rb_sb_puts(xml, "\"/>\n");
        if (xml->oom) { rc = RB_ERR_IO; break; }
        if (xml->len > end) { xml->data[xml->len = start] = '\0'; break; }
    }
    rb_finalize(s);
    rb_sb_puts(xml, "</wake>");
    if (pinned_json) rb_sb_putc(pinned_json, ']');
    if (xml->oom || (pinned_json && pinned_json->oom)) return RB_ERR_IO;
    if (rc == RB_OK && budget_bytes < frame) rc = RB_ERR_BUDGET;
    return db->error ? db->error : rc;
}

/* Test invalid rows against the entire posting set before selecting the visible
   prefix. Expand sources only for invalid summaries, at the recorded revision. */
#define CTX_BAD_BRIEF(bytes, source, id, rev, overflow, extra) \
    "WITH bad AS MATERIALIZED (SELECT m.position,m.sources,(" overflow ") AS unsafe,(" CTX_INVALID(bytes) ") AS invalid " \
    "FROM memories m WHERE m.scope IN (?1,?2) AND m.status='live' AND (" CTX_INVALID(bytes) " OR " extra ")) " \
    "SELECT bad.position,bad.unsafe,bad.sources IS NOT NULL,src.position,bad.invalid FROM bad " \
    "LEFT JOIN " source " ON true LEFT JOIN memories src ON src.id=" id " AND src.revision_number=" rev \
    " AND src.status='live' AND src.scope IN (?1,?2)"

static int validate_brief(RbDb *db, char **scopes, size_t ns, const Positions *matched, int full) {
    const char *sql = db->pg
        ? CTX_BAD_BRIEF("octet_length(m.id)", "jsonb_array_elements(bad.sources::jsonb) j",
                        "j->>'memoryId'", "(j->>'revision')::bigint", "false", "false")
        : CTX_BAD_BRIEF(CTX_SQLITE_BYTES, "json_each(bad.sources) j",
                        "json_extract(j.value,'$.memoryId')", "json_extract(j.value,'$.revision')",
                        CTX_REV_OVERFLOW " OR " CTX_ROW_OVERFLOW, CTX_ROW_OVERFLOW);
    RbStmt *s = NULL;
    if (rb_prepare(db, sql, &s) != SQLITE_OK) return RB_ERR_SQLITE;
    rb_bind_text(s, 1, scopes[0]); rb_bind_text(s, 2, scopes[ns-1]);
    int invalid = 0, fallback = 0, unsafe = 0;
    while (rb_step(s) == SQLITE_ROW) {
        int hit = matched->slots[pos_hash_idx(matched, rb_int(s, 0))] != 0;
        int summary = rb_int(s, 2);
        int covers = !rb_is_null(s, 3) && matched->slots[pos_hash_idx(matched, rb_int(s, 3))] != 0;
        /* The TS driver converts every summary on a short result. A bad
           match or a bad summary at the limit makes it read all live rows. */
        if (rb_int(s, 4)) {
            if (hit || covers) invalid = 1;
            if (hit || (full && summary)) fallback = 1;
        }
        if (rb_int(s, 1)) {
            unsafe = 1;
            if (!full && (hit || summary)) { rb_finalize(s); return RB_ERR_ARG; }
        }
    }
    rb_finalize(s);
    if (db->error) return db->error;
    if (fallback && unsafe) return RB_ERR_ARG;
    return invalid ? RB_ERR_INTERNAL : RB_OK;
}

/* A brief also includes unranked summaries that mention a ranked revision.
   Bind one JSON list to stay below both engines' statement parameter limits. */
#define CTX_SUMMARIES(tier, source, id, rev, id_order) \
    " SELECT m.id,m.scope,m.revision_number,m.revised_at," tier("m") " AS tier,m.text " \
    "FROM memories m WHERE m.scope IN (?1,?2) AND m.status='live' AND m.sources IS NOT NULL " \
    "AND m.id NOT IN (SELECT id FROM ranked) AND EXISTS (SELECT 1 FROM " source \
    " JOIN ranked r ON r.id=" id " AND r.rev=" rev ") " \
    "ORDER BY CASE WHEN " tier("m") "=0 THEN 1 ELSE 0 END,m.seq DESC," id_order " ASC"

static int brief_summaries(RbDb *db, char **scopes, size_t ns, Hit *hits, size_t n,
                           SBuf *xml, size_t end, IdList *ids) {
    const char *sql = db->pg ?
        "WITH ranked(id,rev) AS (SELECT j->>0,(j->>1)::bigint FROM jsonb_array_elements(?3::jsonb) j)"
        CTX_SUMMARIES(CTX_PG_TIER, "jsonb_array_elements(m.sources::jsonb) j", "j->>'memoryId'", "(j->>'revision')::bigint", CTX_PG_ID)
      : "WITH ranked(id,rev) AS MATERIALIZED (SELECT json_extract(value,'$[0]'),json_extract(value,'$[1]') FROM json_each(?3))"
        CTX_SUMMARIES(CTX_SQLITE_TIER, "json_each(m.sources) j", "json_extract(j.value,'$.memoryId')", "json_extract(j.value,'$.revision')", CTX_SQLITE_ID);
    RbStmt *s = NULL;
    if (rb_prepare(db, sql, &s) != SQLITE_OK) return RB_ERR_SQLITE;
    SBuf ranked; rb_sb_init(&ranked);
    rb_sb_putc(&ranked, '[');
    for (size_t i = 0; i < n; i++) {
        if (i) rb_sb_putc(&ranked, ',');
        rb_sb_putc(&ranked, '['); rb_sb_json_str(&ranked, hits[i].id);
        rb_sb_putc(&ranked, ','); rb_sb_i64(&ranked, hits[i].rev); rb_sb_putc(&ranked, ']');
    }
    rb_sb_putc(&ranked, ']');
    if (ranked.oom) { rb_finalize(s); rb_sb_free(&ranked); return RB_ERR_IO; }
    rb_bind_text(s, 1, scopes[0]); rb_bind_text(s, 2, scopes[ns-1]); rb_bind_text(s, 3, ranked.data);
    rb_sb_free(&ranked);
    int rc = RB_OK;
    while (rb_step(s) == SQLITE_ROW) {
        const char *id = rb_text(s, 0), *scope = rb_text(s, 1);
        int64_t rev = rb_int(s, 2), at = rb_int(s, 3);
        int check = context_metadata(id, scope, rev, at);
        if (check != RB_OK) { rc = check; break; }
        if (rc == RB_OK) rc = context_append(xml, end, ids, id, scope, rev, at, context_tier(rb_int(s, 4)), rb_text(s, 5));
        if (rc != RB_OK && rc != RB_ERR_BUDGET) break;
    }
    rb_finalize(s);
    if (db->error) return db->error;
    return rc == RB_ERR_BUDGET ? RB_OK : rc;
}

int rb_build_ranked_xml(RbDb *db, char **scopes, size_t ns, const char *query, int is_find,
                        int64_t limit, int64_t budget, SBuf *xml, IdList *ids, int *empty) {
    const char *open = is_find ? "<find>\n" : "<brief>\n";
    const char *close = is_find ? "</find>" : "</brief>";
    int64_t frame = (int64_t)(strlen(open) + strlen(close));
    const int64_t room = budget > frame ? budget - frame : 0;
    /* 87 bytes is the minimum full memory line including its newline. */
    if (!is_find) limit = room / 87 + 1;
    Hit *hits = NULL; size_t n = 0;
    int rc = is_find ? rb_find_ranked(db, scopes, ns, query, limit, &hits, &n, empty)
                     : rank_postings(db, scopes, ns, query, limit, &hits, &n, empty, 1);
    if (rc != RB_OK) { free(hits); return rc; }
    size_t end = strlen(open) + (size_t)room;
    rb_sb_puts(xml, open);
    for (size_t i = 0; i < n; i++) {
        const Hit *h = &hits[i];
        int check = context_metadata(h->id, h->scope, h->rev, h->at);
        if (check != RB_OK) { rc = check; break; }
        if (rc == RB_OK) rc = context_append(xml, end, ids, h->id, h->scope, h->rev, h->at, h->trust, h->text);
        if (rc != RB_OK && rc != RB_ERR_BUDGET) break;
    }
    if (rc == RB_OK && !is_find && n && n < (size_t)limit)
        rc = brief_summaries(db, scopes, ns, hits, n, xml, end, ids);
    free(hits);
    rb_sb_puts(xml, close);
    if (xml->oom) return RB_ERR_IO;
    if (rc != RB_OK && rc != RB_ERR_BUDGET) return rc;
    return budget < frame ? RB_ERR_BUDGET : RB_OK;
}

#endif
