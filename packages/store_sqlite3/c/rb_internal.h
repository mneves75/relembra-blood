#ifndef RB_INTERNAL_H
#define RB_INTERNAL_H

#ifdef __APPLE__
#ifndef _DARWIN_C_SOURCE
#define _DARWIN_C_SOURCE
#endif
#else
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#endif

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>
#include "db.h"
#include "json_mini.h"

#define RB_VERSION "0.5.1"
#define RB_BLOOD_RUNTIME "blood 0.0.25"
#define RB_MCP_PROTOCOL "2026-07-28"
#define RB_LATEST_SCHEMA 6
#define RB_EVENT_FORMAT 1
#define RB_PROMOTE_FORMAT 2
#define RB_BUSY_TIMEOUT_MS 5000
#define RB_MAX_MEMORY_BYTES 280
#define RB_MAX_SCOPE_BYTES 256
#define RB_MAX_ID_BYTES 256
#define RB_MAX_PRINCIPAL_ID_BYTES 256
#define RB_MAX_PROV_FIELD_BYTES 128
#define RB_MAX_OP_ID_BYTES 256
#define RB_MAX_CARRIER_ID_BYTES 512
#define RB_MAX_CARRIER_KIND_BYTES 64
#define RB_MAX_QUERY_TERMS 32
#define RB_MAX_QUERY_LEN 1000
#define RB_MAX_FIND_LIMIT 100
#define RB_MAX_RECALL_LIMIT 100000
#define RB_MAX_SUMMARY_SOURCES 100
#define RB_DEFAULT_BUDGET_BYTES 9500
#define RB_MAX_BUDGET_BYTES 1000000
#define RB_MAX_AGE_DAYS 36500
#define RB_MAX_EPOCH_MS 8640000000000000LL
#define RB_MAX_EXPORT_PAGE_LIMIT 100000
#define RB_MAX_IMPORT_BYTES (64 * 1024 * 1024)
#define RB_MAX_IMPORT_LINE_BYTES (256 * 1024)
#define RB_MAX_IMPORT_EVENTS 100000
#define RB_MAX_IMPORT_SKEW_MS (5 * 60 * 1000LL)
#define RB_MAX_HANDOFF_BYTES 8192
#define RB_HANDOFF_MIN_TTL_MS 60000LL
#define RB_HANDOFF_MAX_TTL_MS (30LL * 24LL * 60LL * 60LL * 1000LL)
#define RB_BM25_K1 1.2
#define RB_BM25_B 0.75
#define RB_BM25_STEM_W 0.5

/* Error codes returned by C helpers. Positive values >= 0 mean bytes written / ok. */
#define RB_OK 0
#define RB_ERR_ARG -1
#define RB_ERR_SECURITY -2
#define RB_ERR_IO -3
#define RB_ERR_SQLITE -4
#define RB_ERR_SCHEMA_NEW -5
#define RB_ERR_NOT_FOUND -6
#define RB_ERR_BUSY -7
#define RB_ERR_BUF -8
#define RB_ERR_GUARD -9
#define RB_ERR_CONFLICT -10
#define RB_ERR_NO_SCOPE -11
#define RB_ERR_BAD_SCOPE -12
#define RB_ERR_PROVENANCE -13
#define RB_ERR_STATE -14
#define RB_ERR_SUMMARY_SUP -15
#define RB_ERR_BUDGET -16
#define RB_ERR_PLAN_CHANGED -17
#define RB_ERR_REDACTED -18
#define RB_ERR_IMPORT -19
#define RB_ERR_CONFIRM -20
#define RB_ERR_NO_STORE -21
#define RB_ERR_INTEGRITY -22
#define RB_ERR_WAL_SCRUB -23
#define RB_ERR_SCOPE_DENIED -24
#define RB_ERR_SOURCE_CHANGED -25
#define RB_ERR_INTERNAL -26
#define RB_ERR_PG_DRIVER -27
#define RB_ERR_PG_CONNECT -28
#define RB_ERR_PG_OWNER -29
#define RB_ERR_COMMIT_UNKNOWN -30
#define RB_ERR_READ_ONLY -31
#define RB_ERR_SNAPSHOT -32

typedef struct {
    char *data;
    size_t len;
    size_t cap;
    int oom;
} SBuf;

typedef struct {
    char **items;
    size_t len;
    size_t cap;
} IdList;

typedef struct {
    char memory_id[260];
    int64_t revision;
} SourceRev;

typedef struct {
    int64_t pos;
    int64_t seq;
    char id[260];
    char scope[264];
    int64_t rev;
    int64_t noted_at;
    int64_t at;
    int pinned;
    char trust[16];
    char status[20];
    char text[320];
    double score;
} Hit;

typedef struct {
    char term[128];
    int all;
    int kept;
} TermCount;

typedef struct {
    int64_t seq;
    char *kind;
    char *body;
} BufferedEvent;

typedef struct {
    char agent[140];
    char harness[140];
    char model[140];
    char host[140];
    char source[140];
    int has_source;
    char trust[20];
    int has_trust;
    char op_id[264];
    int has_op_id;
} ProvInput;

/* String buffer helpers (shim.c) */
void rb_sb_init(SBuf *b);
void rb_sb_free(SBuf *b);
void rb_sb_reserve(SBuf *b, size_t add);
void rb_sb_putn(SBuf *b, const char *s, size_t n);
void rb_sb_puts(SBuf *b, const char *s);
void rb_sb_putc(SBuf *b, char c);
void rb_sb_i64(SBuf *b, int64_t v);
void rb_sb_json_esc(SBuf *b, const char *s);
void rb_sb_json_str(SBuf *b, const char *s);
void rb_sb_xml_esc(SBuf *b, const char *s);
int rb_write_stdout_all(const char *data, size_t len);
int64_t rb_write_out(char *out, size_t cap, const char *src, size_t len);
int64_t rb_write_cli_err(char *out, size_t cap, int rc, const char *code, const char *rule, const char *msg);
int rb_rc_to_exit(int rc);
const char *rb_rc_to_code(int rc);

/* Local Store protocol for trusted hosts. */
int rb_sdk_encode(SBuf *out, const JVal *v);
int rb_sdk_read(RbDb *db, const char *op, const JVal *a, SBuf *out);
int rb_sdk_write(RbDb *db, const char *op, const JVal *a, SBuf *out);
int rb_sdk_sqlite(RbDb *db, const char *op, const JVal *a, SBuf *out);

/* Time / UTF-8 / Crypto / Validation (shim.c) */
int64_t rb_now_epoch_ms(void);
void rb_format_iso_ms(int64_t ms, char *out, size_t cap);
int rb_parse_iso_ms(const char *iso, int64_t *out_ms);
uint32_t rb_utf8_decode(const unsigned char *s, size_t len, size_t *pos);
/* JS string.length uses UTF-16 units. JSON Schema counts Unicode scalars. */
static inline size_t rb_string_length(const char *s, int utf16) {
    size_t n = 0;
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        if ((*p & 0xc0) != 0x80) n += 1 + (utf16 && *p >= 0xf0);
    }
    return n;
}
int rb_utf8_valid(const char *s, size_t len);
void rb_sha256_bytes(const unsigned char *data, size_t len, char out_hex[65]);
void rb_sha256_str(const char *s, char out_hex[65]);
void rb_integration_op_id(const char *ns, const char *scope, const char *op, const char *key, char out_id[80]);
void rb_compute_op_fingerprint(const char *kind, const char *scope_or_target,
                               const char *principal_id, const char *text,
                               int pinned, const char *trust, const char *agent,
                               const char *harness, const char *model,
                               const char *host, const char *source,
                               char out_hex[65]);
void rb_compute_summary_fingerprint(const char *scope, const char *principal_id,
                                    const char *text, const SourceRev *sources, size_t nsources,
                                    const char *requested_trust, const char *agent,
                                    const char *harness, const char *model,
                                    const char *host, const char *source,
                                    char out_hex[65]);
const char *rb_find_guard_violation(const char *s, size_t max_bytes);
const char *rb_check_identifier(const char *s, size_t max_bytes);
const char *rb_check_provenance(const ProvInput *p, char *out_field, size_t field_cap);
int rb_trust_rank(const char *t);
void rb_extract_trust(const char *prov_json, char *out, size_t cap);
int rb_is_valid_uuid_v4(const char *s);
int rb_parse_strict_json(const char *text, JVal **out_val);
int rb_json_obj_has_dup_keys(const char *text);

/* IdList helpers (shim.c) */
void rb_id_list_free(IdList *l);
int rb_id_list_has(const IdList *l, const char *id);
int rb_id_list_push(IdList *l, const char *id);
void rb_id_list_remove(IdList *l, const char *id);

/* Filesystem & DB lifecycle (shim.c) */
int rb_check_single_owner_file(const char *path, int required, const char **out_rule);
int rb_check_owner_only(const char *path, int required, const char **out_rule);
int rb_check_store_home_dir(const char *db_path, const char **out_rule, const char **out_msg);
int rb_mkdir_p_0700(const char *dir);
int rb_create_owner_only(const char *path, const char **out_rule);
int rb_exec_sql(sqlite3 *db, const char *sql);
int rb_schema_version_of(sqlite3 *db, int *out_ver);
int rb_current_schema(sqlite3 *db);
int rb_acknowledge_scrub(sqlite3 *db, int64_t before);
int rb_begin_immediate_retry(sqlite3 *db, int timeout_ms);
int rb_open_hardened_db(const char *path, int create_if_missing, sqlite3 **out_db, const char **out_rule, const char **out_msg);
int rb_local_read(const char *path, int timeout_ms, sqlite3 **out_db, int *out_fallback, int diagnostic);
int rb_run_wal_checkpoint_truncate(sqlite3 *db);
int rb_run_wal_scrub_and_vacuum(sqlite3 *db, const char *path, int *out_swapped);

/* Tokenizer & ranking (shim.c) */
int rb_is_stop_word(const char *tok);
int rb_fold_cp(uint32_t cp, char *out);
void rb_stem_token(const char *tok, char *out, size_t cap);
void rb_tokenize_counts(const char *text, TermCount **exact, size_t *n_exact,
                        TermCount **stems, size_t *n_stems, int *len_all, int *len_kept);
int rb_index_memory_terms(RbDb *db, int64_t position, const char *memory_id,
                          const char *scope, int64_t seq, const char *text);
int rb_remove_memory_terms(RbDb *db, int64_t position);
int rb_split_scopes(const char *scopes_nl, char ***out_arr, size_t *out_n);
void rb_free_scopes(char **arr, size_t n);
int rb_find_ranked(RbDb *db, char **scopes, size_t ns,
                            const char *query, int64_t limit,
                            Hit **out_hits, size_t *out_n, int *out_empty_terms);
int rb_rank_posting_indexed(RbDb *db, char **scopes, size_t nscopes,
                            const char *query, int64_t limit,
                            Hit **out_hits, size_t *out_n, int *out_empty_terms);

/* Core DB operations & serializers (shim.c) */
void rb_append_memory_json(RbDb *db, const char *id, SBuf *out, int *out_found);
void rb_append_memory_row_json(RbStmt *s, int col_id, SBuf *out);
void rb_append_xml_memory(SBuf *out, const char *id, const char *scope, int64_t rev,
                          int64_t at_ms, const char *trust, const char *text,
                          const char *status_prefix);
int rb_build_wake_xml(RbDb *db, const char *scope, int64_t budget_bytes,
                      SBuf *xml, IdList *out_ids, SBuf *pinned_json);
int rb_record_exposures_in_tx(RbDb *db, const char *carrier_id, const char *carrier_kind,
                              const IdList *ids, int64_t now_ms, int *out_hit_redacted);
int rb_needs_exposure_write(RbDb *db, const char *carrier_id, const IdList *ids);
int rb_has_tombstoned_id(RbDb *db, const IdList *ids);
void rb_sqlite_mcp_close(void);
int rb_compose_wake_db(RbDb *db, const char *session_scope, const char *global_scope,
                       int64_t budget_bytes, const char *carrier_id, const char *carrier_kind,
                       SBuf *out_text, IdList *out_ids, char *err_buf, size_t err_cap);
int rb_db_note_in_tx(RbDb *db, const char *scope, const char *text, const char *id,
                     const char *op_id, const char *principal_id, const ProvInput *prov,
                     const char *trust, int pinned, int64_t now_ms,
                     const char *fp_override, int skip_op_check,
                     char *out_actual_id, size_t out_actual_cap,
                     int64_t *out_at, int64_t *out_seq, int *out_replayed);
int rb_retract_derived_summaries_in_tx(RbDb *db, const char *root_id, const char *pid, const char *caller_trust);
int rb_db_retract_one_in_tx(RbDb *db, int64_t pos, const char *memory_id,
                            const char *scope, const char *principal_id);
int rb_db_retract_in_tx(RbDb *db, const char *scope, const char *memory_id,
                        const char *principal_id, const char *caller_trust);
int rb_db_supersede_in_tx(RbDb *db, const char *scope, const char *target_id, const char *new_id,
                          const char *text, const char *op_id, const char *principal_id,
                          const ProvInput *prov, const char *trust, const char *caller_trust,
                          int pinned, int64_t now_ms,
                          char *out_actual_id, size_t out_actual_cap,
                          int64_t *out_at, int64_t *out_seq, int *out_replayed);
int rb_db_redact_single_in_tx(RbDb *db, const char *memory_id,
                              const char *principal_id, const char *cause,
                              int64_t *out_rseq);
int rb_db_redact_in_tx(RbDb *db, const char *scope, const char *memory_id,
                       const char *principal_id, const char *caller_trust, const char *cause,
                       IdList *out_redacted, IdList *out_derived, int64_t *out_rseq);
int rb_collect_redaction_plan(RbDb *db, const char *scope, const char *memory_id,
                              IdList *out_ids, int *out_owner_count,
                              char *out_status, size_t st_cap, int *out_is_summary);
int rb_db_summarize_in_tx(RbDb *db, const char *scope, const char *text,
                          const SourceRev *sources, size_t nsources,
                          const char *id, const char *op_id, const char *principal_id,
                          const ProvInput *prov, const char *requested_trust,
                          int64_t now_ms, char *out_actual_id, size_t out_actual_cap,
                          int64_t *out_at, int64_t *out_seq, int *out_replayed,
                          char *err_buf, size_t err_cap);
int rb_read_store_snapshot(RbDb *db, int64_t *out_ver, int64_t *out_events,
                           int64_t *out_memories, int *out_wal_pending,
                           int64_t *out_erase_work, int64_t *out_erase_carriers,
                           const char **out_rule, const char **out_msg);

/* Workspace & OS helpers (sys_workspace.c) */
void rb_gen_uuid_v4(char out[37]);
int rb_resolve_store_path(const char *cwd, char *out, size_t cap);
int rb_resolve_scopes_internal(const char *cwd, char *out_session, size_t ses_cap,
                               char *out_global, size_t glo_cap,
                               char *out_store, size_t st_cap,
                               const char **out_err_code, const char **out_err_rule,
                               const char **out_err_msg);
int rb_handoff_hint_internal(const char *store_path, const char *cwd, const char *scope,
                             char *out_hint, size_t cap);
int rb_handoff_exec_internal(const char *store_path, const char *cwd, const char *scope,
                             const char *action, const char *text, const char *rev,
                             const char *agent, int64_t ttl_ms,
                             SBuf *out_json, char *err_buf, size_t err_cap);
int rb_confirm_owner_prompt(const char *lines_nl, char *err_buf, size_t err_cap);
int rb_self_exe_path(char *out, size_t cap);
int64_t rb_sqlite_probe_git(const char *cwd, char *out, size_t out_cap);

/* Transfer & cursor helpers (transfer.c) */
int rb_cursor_encode(int64_t seq, char **scopes, size_t nscopes, char *out, size_t cap);
int rb_cursor_decode(const char *cursor, char **scopes, size_t nscopes, int64_t *out_seq, const char **out_rule);

#endif
