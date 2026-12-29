#ifdef __APPLE__
#define _DARWIN_C_SOURCE
#else
#define _POSIX_C_SOURCE 200809L
#endif
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>
#include <sqlite3.h>
#include "json_mini.h"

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

#define RB_LATEST_SCHEMA 6
#define RB_BUSY_TIMEOUT_MS 5000
#define RB_MAX_QUERY_TERMS 32
#define RB_BM25_K1 1.2
#define RB_BM25_B 0.75
#define RB_BM25_STEM_W 0.5

typedef struct {
    char *data;
    size_t len;
    size_t cap;
} SBuf;

static void sb_init(SBuf *b) { b->data = NULL; b->len = 0; b->cap = 0; }
static void sb_free(SBuf *b) { free(b->data); b->data = NULL; b->len = 0; b->cap = 0; }
static void sb_reserve(SBuf *b, size_t add) {
    if (b->len + add + 1 <= b->cap) return;
    size_t ncap = (b->cap == 0 ? 256 : b->cap * 2) + add;
    char *nb = realloc(b->data, ncap);
    if (!nb) return;
    b->data = nb; b->cap = ncap;
}
static void sb_putn(SBuf *b, const char *s, size_t n) {
    sb_reserve(b, n);
    if (!b->data) return;
    memcpy(b->data + b->len, s, n);
    b->len += n;
    b->data[b->len] = '\0';
}
static void sb_puts(SBuf *b, const char *s) { if (s) sb_putn(b, s, strlen(s)); }
static void sb_putc(SBuf *b, char c) { sb_putn(b, &c, 1); }

static void sb_json_esc(SBuf *b, const char *s) {
    if (!s) return;
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        if (*p == '"') sb_puts(b, "\\\"");
        else if (*p == '\\') sb_puts(b, "\\\\");
        else if (*p == '\n') sb_puts(b, "\\n");
        else if (*p == '\r') sb_puts(b, "\\r");
        else if (*p == '\t') sb_puts(b, "\\t");
        else if (*p == '\b') sb_puts(b, "\\b");
        else if (*p == '\f') sb_puts(b, "\\f");
        else if (*p < 0x20) {
            char tmp[8];
            snprintf(tmp, sizeof(tmp), "\\u%04x", *p);
            sb_puts(b, tmp);
        } else {
            sb_putc(b, (char)*p);
        }
    }
}

static uint32_t utf8_decode(const unsigned char *s, size_t len, size_t *pos) {
    unsigned char b0 = s[*pos];
    if (b0 < 0x80) { (*pos)++; return b0; }
    if ((b0 & 0xe0) == 0xc0 && *pos + 1 < len) {
        uint32_t cp = ((uint32_t)(b0 & 0x1f) << 6) | (uint32_t)(s[*pos + 1] & 0x3f);
        *pos += 2; return cp;
    }
    if ((b0 & 0xf0) == 0xe0 && *pos + 2 < len) {
        uint32_t cp = ((uint32_t)(b0 & 0x0f) << 12) | ((uint32_t)(s[*pos + 1] & 0x3f) << 6) | (uint32_t)(s[*pos + 2] & 0x3f);
        *pos += 3; return cp;
    }
    if ((b0 & 0xf8) == 0xf0 && *pos + 3 < len) {
        uint32_t cp = ((uint32_t)(b0 & 0x07) << 18) | ((uint32_t)(s[*pos + 1] & 0x3f) << 12)
                    | ((uint32_t)(s[*pos + 2] & 0x3f) << 6) | (uint32_t)(s[*pos + 3] & 0x3f);
        *pos += 4; return cp;
    }
    (*pos)++;
    return b0;
}

static void sb_xml_esc(SBuf *b, const char *s) {
    if (!s) return;
    size_t slen = strlen(s), pos = 0;
    while (pos < slen) {
        size_t start = pos;
        uint32_t cp = utf8_decode((const unsigned char *)s, slen, &pos);
        if (cp == '&') sb_puts(b, "&amp;");
        else if (cp == '<') sb_puts(b, "&lt;");
        else if (cp == '>') sb_puts(b, "&gt;");
        else if (cp == '"') sb_puts(b, "&quot;");
        else if (cp < 0x20 || cp == 0x7f || (cp >= 0x80 && cp <= 0x9f)
                 || cp == 0x2028 || cp == 0x2029
                 || cp == 0x061c || cp == 0x200e || cp == 0x200f
                 || (cp >= 0x202a && cp <= 0x202e)
                 || (cp >= 0x2066 && cp <= 0x2069)
                 || cp == 0x180e || (cp >= 0x200b && cp <= 0x200d)
                 || cp == 0x2060 || cp == 0xfeff) {
            char tmp[24];
            snprintf(tmp, sizeof(tmp), "&#%u;", (unsigned)cp);
            sb_puts(b, tmp);
        } else {
            sb_putn(b, s + start, pos - start);
        }
    }
}

static int64_t write_out(char *out, size_t cap, const char *src, size_t len) {
    if (!out || cap == 0 || len + 1 > cap) return RB_ERR_BUF;
    memcpy(out, src, len);
    out[len] = '\0';
    return (int64_t)len;
}

static int64_t write_err(char *out, size_t cap, int code, const char *msg) {
    SBuf b; sb_init(&b);
    char cbuf[32]; snprintf(cbuf, sizeof(cbuf), "%d", code);
    sb_puts(&b, "{\"ok\":false,\"error\":{\"code\":");
    sb_puts(&b, cbuf);
    sb_puts(&b, ",\"message\":\"");
    sb_json_esc(&b, msg ? msg : "error");
    sb_puts(&b, "\"}}");
    if (out && cap > b.len) memcpy(out, b.data, b.len + 1);
    sb_free(&b);
    return code;
}

static void format_iso_ms(int64_t ms, char *out, size_t cap) {
    time_t sec = (time_t)(ms / 1000);
    int rem = (int)(ms % 1000);
    if (rem < 0) { sec -= 1; rem += 1000; }
    struct tm tm;
    gmtime_r(&sec, &tm);
    snprintf(out, cap, "%04d-%02d-%02dT%02d:%02d:%02d.%03dZ",
             tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday,
             tm.tm_hour, tm.tm_min, tm.tm_sec, rem);
}

static const uint32_t SHA256_K[64] = {
    0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
    0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
    0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
    0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
    0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
    0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
    0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
    0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u, 0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u
};

static uint32_t sha_rotr(uint32_t x, uint32_t n) { return (x >> n) | (x << (32u - n)); }

static void sha256_block(uint32_t h[8], const unsigned char blk[64]) {
    uint32_t w[64];
    for (int i = 0; i < 16; i++) {
        w[i] = ((uint32_t)blk[i * 4] << 24) | ((uint32_t)blk[i * 4 + 1] << 16)
             | ((uint32_t)blk[i * 4 + 2] << 8) | (uint32_t)blk[i * 4 + 3];
    }
    for (int i = 16; i < 64; i++) {
        uint32_t s0 = sha_rotr(w[i - 15], 7) ^ sha_rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = sha_rotr(w[i - 2], 17) ^ sha_rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t a = h[0], b = h[1], c = h[2], d = h[3];
    uint32_t e = h[4], f = h[5], g = h[6], hh = h[7];
    for (int i = 0; i < 64; i++) {
        uint32_t S1 = sha_rotr(e, 6) ^ sha_rotr(e, 11) ^ sha_rotr(e, 25);
        uint32_t ch = (e & f) ^ ((~e) & g);
        uint32_t temp1 = hh + S1 + ch + SHA256_K[i] + w[i];
        uint32_t S0 = sha_rotr(a, 2) ^ sha_rotr(a, 13) ^ sha_rotr(a, 22);
        uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        uint32_t temp2 = S0 + maj;
        hh = g; g = f; f = e; e = d + temp1;
        d = c; c = b; b = a; a = temp1 + temp2;
    }
    h[0] += a; h[1] += b; h[2] += c; h[3] += d;
    h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
}

static void sha256_hex(const unsigned char *data, size_t len, char out_hex[65]) {
    uint32_t h[8] = {
        0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
        0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u
    };
    size_t pos = 0;
    while (pos + 64 <= len) {
        sha256_block(h, data + pos);
        pos += 64;
    }
    unsigned char tail[128];
    memset(tail, 0, sizeof(tail));
    size_t rem = len - pos;
    if (rem > 0) memcpy(tail, data + pos, rem);
    tail[rem] = 0x80u;
    size_t total_blk = (rem < 56) ? 64 : 128;
    uint64_t bit_len = (uint64_t)len * 8ULL;
    for (int i = 0; i < 8; i++) {
        tail[total_blk - 1 - i] = (unsigned char)((bit_len >> (i * 8)) & 0xffu);
    }
    sha256_block(h, tail);
    if (total_blk == 128) sha256_block(h, tail + 64);
    for (int i = 0; i < 8; i++) {
        snprintf(out_hex + i * 8, 9, "%08x", h[i]);
    }
    out_hex[64] = '\0';
}

/* Matches relembra/src/ops.ts noteFingerprint / supersedeFingerprint exactly. */
static void compute_op_fingerprint(const char *kind, const char *scope_or_target,
                                   const char *principal_id, const char *text,
                                   int pinned, const char *trust, const char *agent,
                                   const char *harness, const char *model,
                                   const char *host, const char *source,
                                   char out_hex[65]) {
    SBuf b; sb_init(&b);
    sb_puts(&b, "[1,\""); sb_json_esc(&b, kind);
    sb_puts(&b, "\",\""); sb_json_esc(&b, scope_or_target ? scope_or_target : "");
    sb_puts(&b, "\",\""); sb_json_esc(&b, principal_id ? principal_id : "uid-0");
    sb_puts(&b, "\",\""); sb_json_esc(&b, text ? text : "");
    sb_puts(&b, pinned ? "\",true,\"" : "\",false,\"");
    sb_json_esc(&b, trust ? trust : "agent");
    sb_puts(&b, "\",\""); sb_json_esc(&b, agent ? agent : "unknown");
    sb_puts(&b, "\",\""); sb_json_esc(&b, harness ? harness : "cli");
    sb_puts(&b, "\",\""); sb_json_esc(&b, model ? model : "unknown");
    sb_puts(&b, "\",\""); sb_json_esc(&b, host ? host : "local");
    if (source) {
        sb_puts(&b, "\",\""); sb_json_esc(&b, source); sb_puts(&b, "\"]");
    } else {
        sb_puts(&b, "\",null]");
    }
    sha256_hex((const unsigned char *)(b.data ? b.data : ""), b.len, out_hex);
    sb_free(&b);
}

static int trust_rank(const char *t) {
    if (!t) return 0;
    if (strcmp(t, "owner") == 0) return 2;
    if (strcmp(t, "agent") == 0) return 1;
    return 0;
}

static int check_existing_op(sqlite3 *db, const char *principal_id, const char *op_id,
                             const char *expected_fp, char *out_mem_id, size_t out_mem_cap,
                             int64_t *out_at, int64_t *out_seq) {
    sqlite3_stmt *s = NULL;
    const char *pid = principal_id ? principal_id : "uid-0";
    if (sqlite3_prepare_v2(db, "SELECT fingerprint, memory_id, at, seq FROM ops WHERE principal_id = ? AND op_id = ?", -1, &s, NULL) != SQLITE_OK) {
        return RB_ERR_SQLITE;
    }
    sqlite3_bind_text(s, 1, pid, -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(s, 2, op_id, -1, SQLITE_TRANSIENT);
    int step = sqlite3_step(s);
    if (step == SQLITE_DONE) {
        sqlite3_finalize(s);
        return 0;
    }
    if (step != SQLITE_ROW) {
        sqlite3_finalize(s);
        return RB_ERR_SQLITE;
    }
    int fp_type = sqlite3_column_type(s, 0);
    const char *fp = (fp_type == SQLITE_NULL) ? NULL : (const char *)sqlite3_column_text(s, 0);
    const char *mid = (const char *)sqlite3_column_text(s, 1);
    int64_t at = sqlite3_column_int64(s, 2);
    int64_t seq = sqlite3_column_int64(s, 3);
    if (!fp || strcmp(fp, expected_fp) != 0) {
        sqlite3_finalize(s);
        return RB_ERR_CONFLICT;
    }
    if (out_mem_id && out_mem_cap > 0 && mid) snprintf(out_mem_id, out_mem_cap, "%s", mid);
    if (out_at) *out_at = at;
    if (out_seq) *out_seq = seq;
    sqlite3_finalize(s);
    return 1;
}

static int64_t now_epoch_ms(void) {
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return (int64_t)tv.tv_sec * 1000 + tv.tv_usec / 1000;
}

int64_t rb_sqlite_now_ms(void) { return now_epoch_ms(); }
void rb_sqlite_exit(int64_t code) { fflush(stdout); fflush(stderr); _exit((int)code); }

static int check_single_owner_file(const char *path, int required) {
    struct stat st;
    if (lstat(path, &st) != 0) {
        if (errno == ENOENT && !required) return RB_OK;
        return RB_ERR_IO;
    }
    if (!S_ISREG(st.st_mode)) return RB_ERR_SECURITY;
    if (st.st_uid != geteuid()) return RB_ERR_SECURITY;
    if ((st.st_mode & 0077) != 0) return RB_ERR_SECURITY;
    return RB_OK;
}

static int check_owner_only(const char *path, int required) {
    int rc = check_single_owner_file(path, required);
    if (rc != RB_OK) return rc;
    const char *suffixes[3] = {"-wal", "-shm", "-journal"};
    size_t plen = strlen(path);
    for (int i = 0; i < 3; i++) {
        char *side = malloc(plen + 16);
        if (!side) return RB_ERR_IO;
        snprintf(side, plen + 16, "%s%s", path, suffixes[i]);
        rc = check_single_owner_file(side, 0);
        free(side);
        if (rc != RB_OK) return rc;
    }
    return RB_OK;
}

static int mkdir_p_0700(const char *dir) {
    char *copy = strdup(dir);
    if (!copy) return RB_ERR_IO;
    size_t len = strlen(copy);
    if (len > 1 && copy[len - 1] == '/') copy[len - 1] = '\0';
    for (char *p = copy + 1; *p; p++) {
        if (*p == '/') {
            *p = '\0';
            if (mkdir(copy, 0700) != 0 && errno != EEXIST) { free(copy); return RB_ERR_IO; }
            *p = '/';
        }
    }
    int rc = (mkdir(copy, 0700) != 0 && errno != EEXIST) ? RB_ERR_IO : RB_OK;
    free(copy);
    return rc;
}

static int create_owner_only(const char *path) {
    if (!path || !path[0]) return RB_ERR_ARG;
    char *copy = strdup(path);
    if (!copy) return RB_ERR_IO;
    char *slash = strrchr(copy, '/');
    if (slash && slash != copy) {
        *slash = '\0';
        int drc = mkdir_p_0700(copy);
        if (drc != RB_OK) { free(copy); return drc; }
    }
    free(copy);

    struct stat st;
    if (lstat(path, &st) == 0 && S_ISLNK(st.st_mode)) return RB_ERR_SECURITY;
    int fd = open(path, O_RDWR | O_CREAT | O_EXCL | O_NOFOLLOW, 0600);
    if (fd >= 0) close(fd);
    else if (errno != EEXIST) return RB_ERR_IO;
    return check_owner_only(path, 1);
}

static int exec_sql(sqlite3 *db, const char *sql) {
    return sqlite3_exec(db, sql, NULL, NULL, NULL);
}

static int schema_version_of(sqlite3 *db, int *out_ver) {
    *out_ver = 0;
    sqlite3_stmt *st = NULL;
    int rc = sqlite3_prepare_v2(db, "SELECT 1 FROM sqlite_master WHERE type='table' AND name='schema_version'", -1, &st, NULL);
    if (rc != SQLITE_OK) return rc;
    int step = sqlite3_step(st);
    sqlite3_finalize(st);
    if (step != SQLITE_ROW) return SQLITE_OK;
    rc = sqlite3_prepare_v2(db, "SELECT coalesce(max(version), 0) FROM schema_version", -1, &st, NULL);
    if (rc != SQLITE_OK) return rc;
    if (sqlite3_step(st) == SQLITE_ROW) *out_ver = sqlite3_column_int(st, 0);
    sqlite3_finalize(st);
    return SQLITE_OK;
}

static const char *SCHEMA_V1 =
    "CREATE TABLE events (seq INTEGER PRIMARY KEY, kind TEXT NOT NULL, memory_id TEXT NOT NULL, scope TEXT NOT NULL, body TEXT NOT NULL) STRICT;"
    "CREATE INDEX events_by_memory ON events (memory_id);"
    "CREATE TABLE memories (position INTEGER PRIMARY KEY, id TEXT NOT NULL UNIQUE, scope TEXT NOT NULL, seq INTEGER NOT NULL, pinned INTEGER NOT NULL, noted_at INTEGER NOT NULL, revision_number INTEGER NOT NULL, text TEXT NOT NULL, revised_at INTEGER NOT NULL, provenance TEXT NOT NULL) STRICT;"
    "CREATE INDEX memories_by_scope ON memories (scope, position);"
    "CREATE TABLE ops (principal_id TEXT NOT NULL, op_id TEXT NOT NULL, fingerprint TEXT NOT NULL, memory_id TEXT NOT NULL, at INTEGER NOT NULL, seq INTEGER NOT NULL, PRIMARY KEY (principal_id, op_id)) STRICT;"
    "CREATE TABLE fences (key TEXT PRIMARY KEY, epoch INTEGER NOT NULL) STRICT;";
static const char *SCHEMA_V2 =
    "ALTER TABLE memories ADD COLUMN status TEXT NOT NULL DEFAULT 'live';"
    "ALTER TABLE memories ADD COLUMN superseded_by TEXT;"
    "ALTER TABLE memories ADD COLUMN sources TEXT;"
    "CREATE TABLE tombstones (id TEXT PRIMARY KEY, scope TEXT NOT NULL, seq INTEGER NOT NULL) STRICT;"
    "CREATE TABLE ops_v2 (principal_id TEXT NOT NULL, op_id TEXT NOT NULL, fingerprint TEXT, memory_id TEXT NOT NULL, at INTEGER NOT NULL, seq INTEGER NOT NULL, PRIMARY KEY (principal_id, op_id)) STRICT;"
    "INSERT INTO ops_v2 (principal_id, op_id, fingerprint, memory_id, at, seq) SELECT principal_id, op_id, fingerprint, memory_id, at, seq FROM ops;"
    "DROP TABLE ops; ALTER TABLE ops_v2 RENAME TO ops;"
    "CREATE INDEX ops_by_memory ON ops (memory_id);"
    "CREATE TABLE erasure_outbox (seq INTEGER PRIMARY KEY, memory_id TEXT NOT NULL, carriers TEXT NOT NULL) STRICT;"
    "CREATE TABLE wal_scrub (id INTEGER PRIMARY KEY CHECK (id = 1), redacted INTEGER NOT NULL, scrubbed INTEGER NOT NULL) STRICT;"
    "INSERT INTO wal_scrub (id, redacted, scrubbed) VALUES (1, 0, 0);";
static const char *SCHEMA_V3 =
    "CREATE TABLE import_checkpoints (source TEXT PRIMARY KEY, bytes INTEGER NOT NULL, width INTEGER NOT NULL) STRICT;"
    "CREATE INDEX events_by_scope ON events (scope, seq);";
static const char *SCHEMA_V4 =
    "CREATE TABLE term_scopes (scope TEXT PRIMARY KEY, memories INTEGER NOT NULL, length_all INTEGER NOT NULL, length_kept INTEGER NOT NULL) STRICT;"
    "CREATE TABLE term_docs (position INTEGER PRIMARY KEY, memory_id TEXT NOT NULL, scope TEXT NOT NULL, seq INTEGER NOT NULL, length_all INTEGER NOT NULL, length_kept INTEGER NOT NULL) STRICT;"
    "CREATE TABLE term_postings (scope TEXT NOT NULL, form INTEGER NOT NULL, term TEXT NOT NULL, position INTEGER NOT NULL, count_all INTEGER NOT NULL, count_kept INTEGER NOT NULL, PRIMARY KEY (scope, form, term, position)) STRICT, WITHOUT ROWID;"
    "CREATE INDEX term_postings_by_position ON term_postings (position);";
static const char *SCHEMA_V5 =
    "ALTER TABLE memories ADD COLUMN origin TEXT;"
    "CREATE INDEX memories_by_origin ON memories (json_extract(origin, '$.memoryId')) WHERE origin IS NOT NULL;";
static const char *SCHEMA_V6 =
    "CREATE TABLE exposures (carrier_id TEXT NOT NULL, memory_id TEXT NOT NULL, carrier_kind TEXT NOT NULL, first_seen INTEGER NOT NULL, PRIMARY KEY (carrier_id, memory_id)) STRICT, WITHOUT ROWID;"
    "CREATE INDEX exposures_by_memory ON exposures (memory_id);"
    "CREATE TABLE erasure_deliveries (seq INTEGER NOT NULL, carrier_id TEXT NOT NULL, status TEXT NOT NULL CHECK (status IN ('acknowledged', 'unsupported')), settled_at INTEGER NOT NULL, PRIMARY KEY (seq, carrier_id)) STRICT, WITHOUT ROWID;"
    "CREATE TABLE erasure_pending (seq INTEGER NOT NULL, carrier_id TEXT NOT NULL, carrier_kind TEXT NOT NULL, PRIMARY KEY (seq, carrier_id)) STRICT, WITHOUT ROWID;"
    "INSERT INTO erasure_pending (seq, carrier_id, carrier_kind) SELECT o.seq, json_extract(c.value, '$.id'), json_extract(c.value, '$.kind') FROM erasure_outbox AS o, json_each(o.carriers) AS c;";

static int index_memory_terms(sqlite3 *db, int64_t position, const char *memory_id,
                              const char *scope, int64_t seq, const char *text);

static int apply_migrations(sqlite3 *db) {
    int ver = 0;
    if (schema_version_of(db, &ver) != SQLITE_OK) return RB_ERR_SQLITE;
    if (ver > RB_LATEST_SCHEMA) return RB_ERR_SCHEMA_NEW;
    if (ver == RB_LATEST_SCHEMA) return RB_OK;
    const char *migs[6] = {SCHEMA_V1, SCHEMA_V2, SCHEMA_V3, SCHEMA_V4, SCHEMA_V5, SCHEMA_V6};
    int rc = exec_sql(db, "BEGIN IMMEDIATE");
    if (rc != SQLITE_OK) return (rc & 0xff) == SQLITE_BUSY ? RB_ERR_BUSY : RB_ERR_SQLITE;
    if (exec_sql(db, "CREATE TABLE IF NOT EXISTS schema_version (version INTEGER PRIMARY KEY, applied_at INTEGER NOT NULL) STRICT") != SQLITE_OK) {
        exec_sql(db, "ROLLBACK"); return RB_ERR_SQLITE;
    }
    schema_version_of(db, &ver);
    if (ver > RB_LATEST_SCHEMA) { exec_sql(db, "ROLLBACK"); return RB_ERR_SCHEMA_NEW; }
    sqlite3_stmt *rec = NULL;
    if (sqlite3_prepare_v2(db, "INSERT INTO schema_version (version, applied_at) VALUES (?, ?)", -1, &rec, NULL) != SQLITE_OK) {
        exec_sql(db, "ROLLBACK"); return RB_ERR_SQLITE;
    }
    for (int i = ver; i < RB_LATEST_SCHEMA; i++) {
        if (exec_sql(db, migs[i]) != SQLITE_OK) { sqlite3_finalize(rec); exec_sql(db, "ROLLBACK"); return RB_ERR_SQLITE; }
        if (i == 3) {
            /* Backfill Schema 4 term index for existing live memories inside the migration tx. */
            sqlite3_stmt *bf = NULL;
            if (sqlite3_prepare_v2(db, "SELECT position, id, scope, seq, text FROM memories WHERE status = 'live' ORDER BY position", -1, &bf, NULL) != SQLITE_OK) {
                sqlite3_finalize(rec); exec_sql(db, "ROLLBACK"); return RB_ERR_SQLITE;
            }
            int brc = RB_OK;
            int bstep;
            while ((bstep = sqlite3_step(bf)) == SQLITE_ROW) {
                int64_t pos = sqlite3_column_int64(bf, 0);
                const char *mid = (const char *)sqlite3_column_text(bf, 1);
                const char *sc = (const char *)sqlite3_column_text(bf, 2);
                int64_t seq = sqlite3_column_int64(bf, 3);
                const char *tx = (const char *)sqlite3_column_text(bf, 4);
                if (mid && sc && tx) {
                    brc = index_memory_terms(db, pos, mid, sc, seq, tx);
                    if (brc != RB_OK) break;
                }
            }
            sqlite3_finalize(bf);
            if (brc != RB_OK || bstep != SQLITE_DONE) {
                sqlite3_finalize(rec);
                exec_sql(db, "ROLLBACK");
                return brc != RB_OK ? brc : RB_ERR_SQLITE;
            }
        }
        sqlite3_reset(rec);
        sqlite3_bind_int(rec, 1, i + 1);
        sqlite3_bind_int64(rec, 2, now_epoch_ms());
        if (sqlite3_step(rec) != SQLITE_DONE) { sqlite3_finalize(rec); exec_sql(db, "ROLLBACK"); return RB_ERR_SQLITE; }
    }
    sqlite3_finalize(rec);
    return exec_sql(db, "COMMIT") == SQLITE_OK ? RB_OK : RB_ERR_SQLITE;
}

static int open_hardened_db(const char *path, int create_if_missing, sqlite3 **out_db) {
    *out_db = NULL;
    int rc = create_if_missing ? create_owner_only(path) : check_owner_only(path, 1);
    if (rc != RB_OK) return rc;
    sqlite3 *db = NULL;
    if (sqlite3_open_v2(path, &db, SQLITE_OPEN_READWRITE, NULL) != SQLITE_OK) {
        if (db) sqlite3_close(db);
        return RB_ERR_SQLITE;
    }
    sqlite3_db_config(db, SQLITE_DBCONFIG_DEFENSIVE, 1, NULL);
    sqlite3_db_config(db, SQLITE_DBCONFIG_ENABLE_LOAD_EXTENSION, 0, NULL);
    sqlite3_db_config(db, SQLITE_DBCONFIG_DQS_DML, 0, NULL);
    sqlite3_db_config(db, SQLITE_DBCONFIG_DQS_DDL, 0, NULL);
    sqlite3_busy_timeout(db, RB_BUSY_TIMEOUT_MS);

    int ver = 0;
    if (schema_version_of(db, &ver) != SQLITE_OK) { sqlite3_close(db); return RB_ERR_SQLITE; }
    if (ver > RB_LATEST_SCHEMA) { sqlite3_close(db); return RB_ERR_SCHEMA_NEW; }

    int wal_rc = SQLITE_OK;
    for (int attempt = 0; attempt < 25; attempt++) {
        wal_rc = exec_sql(db, "PRAGMA journal_mode = WAL");
        if (wal_rc == SQLITE_OK) break;
        if ((wal_rc & 0xff) != SQLITE_BUSY) break;
        usleep(10000);
    }
    if (wal_rc != SQLITE_OK) { sqlite3_close(db); return (wal_rc & 0xff) == SQLITE_BUSY ? RB_ERR_BUSY : RB_ERR_SQLITE; }

    if (exec_sql(db, "PRAGMA synchronous = FULL") != SQLITE_OK ||
        exec_sql(db, "PRAGMA foreign_keys = ON") != SQLITE_OK ||
        exec_sql(db, "PRAGMA secure_delete = ON") != SQLITE_OK) {
        sqlite3_close(db); return RB_ERR_SQLITE;
    }
    sqlite3_stmt *sd = NULL;
    int sd_val = 0;
    if (sqlite3_prepare_v2(db, "PRAGMA secure_delete", -1, &sd, NULL) == SQLITE_OK) {
        if (sqlite3_step(sd) == SQLITE_ROW) sd_val = sqlite3_column_int(sd, 0);
        sqlite3_finalize(sd);
    }
    if (sd_val != 1) { sqlite3_close(db); return RB_ERR_SECURITY; }
    rc = apply_migrations(db);
    if (rc != RB_OK) { sqlite3_close(db); return rc; }
    rc = check_owner_only(path, 1);
    if (rc != RB_OK) { sqlite3_close(db); return rc; }
    *out_db = db;
    return RB_OK;
}

static const char *STOP_WORDS[] = {
    "a", "o", "e", "de", "da", "do", "das", "dos", "em", "no", "na", "nos", "nas",
    "um", "uma", "uns", "umas", "para", "por", "com", "sem", "que", "se", "ao", "aos",
    "as", "os", "ou", "mas", "como", "mais", "muito", "ja", "nao", "sim", "seu", "sua",
    "seus", "suas", "ele", "ela", "eles", "elas", "isso", "esse", "essa", "este", "esta",
    "foi", "ser", "sao", "tem", "ter", "pra", "pro", "pela", "pelo", "pelas", "pelos",
    "the", "an", "and", "or", "of", "to", "in", "on", "at", "for", "with", "without",
    "is", "are", "was", "were", "be", "been", "it", "its", "this", "that", "these",
    "those", "by", "from", "not", "yes", "do", "does", "did", NULL
};

static int is_stop_word(const char *tok) {
    for (int i = 0; STOP_WORDS[i]; i++) {
        if (strcmp(tok, STOP_WORDS[i]) == 0) return 1;
    }
    return 0;
}

/* Matches relembra/src/ranking.ts §1–§4 for ASCII + Portuguese/Latin UTF-8. */
static int fold_cp(uint32_t cp, char *out) {
    if (cp >= 0x0300 && cp <= 0x036f) return 0; /* combining mark: skip */
    if (cp >= 'A' && cp <= 'Z') { *out = (char)(cp + 32); return 1; }
    if ((cp >= 'a' && cp <= 'z') || (cp >= '0' && cp <= '9')) { *out = (char)cp; return 1; }
    if ((cp >= 0xc0 && cp <= 0xc5) || (cp >= 0xe0 && cp <= 0xe5)) { *out = 'a'; return 1; }
    if ((cp >= 0xc8 && cp <= 0xcb) || (cp >= 0xe8 && cp <= 0xeb)) { *out = 'e'; return 1; }
    if ((cp >= 0xcc && cp <= 0xcf) || (cp >= 0xec && cp <= 0xef)) { *out = 'i'; return 1; }
    if ((cp >= 0xd2 && cp <= 0xd6) || (cp >= 0xf2 && cp <= 0xf6) || cp == 0xd8 || cp == 0xf8) { *out = 'o'; return 1; }
    if ((cp >= 0xd9 && cp <= 0xdc) || (cp >= 0xf9 && cp <= 0xfc)) { *out = 'u'; return 1; }
    if (cp == 0xc7 || cp == 0xe7) { *out = 'c'; return 1; }
    if (cp == 0xd1 || cp == 0xf1) { *out = 'n'; return 1; }
    if (cp == 0xdd || cp == 0xfd || cp == 0xff) { *out = 'y'; return 1; }
    return -1; /* separator */
}

static void stem_token(const char *tok, char *out, size_t cap) {
    size_t len = strlen(tok);
    if (len < 4 || len + 1 > cap) { snprintf(out, cap, "%s", tok); return; }
    if (len > 3 && strcmp(tok + len - 3, "ies") == 0) { snprintf(out, cap, "%.*sy", (int)(len - 3), tok); return; }
    if (len > 3 && (strcmp(tok + len - 3, "oes") == 0 || strcmp(tok + len - 3, "aes") == 0)) { snprintf(out, cap, "%.*sao", (int)(len - 3), tok); return; }
    if (len > 3 && strcmp(tok + len - 3, "ais") == 0) { snprintf(out, cap, "%.*sal", (int)(len - 3), tok); return; }
    if (len > 3 && strcmp(tok + len - 3, "eis") == 0) { snprintf(out, cap, "%.*sel", (int)(len - 3), tok); return; }
    if (len > 2 && strcmp(tok + len - 2, "ns") == 0) { snprintf(out, cap, "%.*sm", (int)(len - 2), tok); return; }
    if (len > 3 && (strcmp(tok + len - 3, "res") == 0 || strcmp(tok + len - 3, "ses") == 0 || strcmp(tok + len - 3, "zes") == 0)) { snprintf(out, cap, "%.*s", (int)(len - 2), tok); return; }
    if (tok[len - 1] == 's' && !(len >= 2 && (strcmp(tok + len - 2, "ss") == 0 || strcmp(tok + len - 2, "us") == 0 || strcmp(tok + len - 2, "is") == 0))) {
        snprintf(out, cap, "%.*s", (int)(len - 1), tok); return;
    }
    snprintf(out, cap, "%s", tok);
}

typedef struct { char term[128]; int all; int kept; } TermCount;

static void bump_term(TermCount **arr, size_t *n, size_t *cap, const char *tok, int stop) {
    for (size_t i = 0; i < *n; i++) {
        if (strcmp((*arr)[i].term, tok) == 0) {
            (*arr)[i].all += 1;
            if (!stop) (*arr)[i].kept += 1;
            return;
        }
    }
    if (*n == *cap) {
        size_t ncap = *cap == 0 ? 16 : *cap * 2;
        TermCount *na = realloc(*arr, ncap * sizeof(TermCount));
        if (!na) return;
        *arr = na; *cap = ncap;
    }
    snprintf((*arr)[*n].term, sizeof((*arr)[*n].term), "%s", tok);
    (*arr)[*n].all = 1;
    (*arr)[*n].kept = stop ? 0 : 1;
    (*n)++;
}

static void tokenize_counts(const char *text, TermCount **exact, size_t *n_exact,
                            TermCount **stems, size_t *n_stems, int *len_all, int *len_kept) {
    *exact = NULL; *n_exact = 0; size_t cap_e = 0;
    *stems = NULL; *n_stems = 0; size_t cap_s = 0;
    *len_all = 0; *len_kept = 0;
    size_t slen = strlen(text), pos = 0;
    char tok[128]; size_t tlen = 0;
    while (pos <= slen) {
        int kind = -1;
        char folded = 0;
        if (pos < slen) {
            uint32_t cp = utf8_decode((const unsigned char *)text, slen, &pos);
            kind = fold_cp(cp, &folded);
        } else {
            pos++;
        }
        if (kind == 0) continue; /* combining mark */
        if (kind == 1) {
            if (tlen < sizeof(tok) - 1) tok[tlen++] = folded;
        } else if (tlen > 0) {
            tok[tlen] = '\0';
            if (tlen > 1 || (tok[0] >= '0' && tok[0] <= '9')) {
                int stop = is_stop_word(tok);
                (*len_all)++;
                if (!stop) (*len_kept)++;
                bump_term(exact, n_exact, &cap_e, tok, stop);
                char st[128]; stem_token(tok, st, sizeof(st));
                bump_term(stems, n_stems, &cap_s, st, stop);
            }
            tlen = 0;
        }
    }
}

static int index_memory_terms(sqlite3 *db, int64_t position, const char *memory_id,
                              const char *scope, int64_t seq, const char *text) {
    TermCount *exact = NULL, *stems = NULL;
    size_t ne = 0, ns = 0;
    int la = 0, lk = 0;
    tokenize_counts(text, &exact, &ne, &stems, &ns, &la, &lk);

    sqlite3_stmt *s = NULL;
    if (sqlite3_prepare_v2(db, "INSERT INTO term_docs (position, memory_id, scope, seq, length_all, length_kept) VALUES (?, ?, ?, ?, ?, ?)", -1, &s, NULL) != SQLITE_OK) {
        free(exact); free(stems); return RB_ERR_SQLITE;
    }
    sqlite3_bind_int64(s, 1, position);
    sqlite3_bind_text(s, 2, memory_id, -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(s, 3, scope, -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(s, 4, seq);
    sqlite3_bind_int(s, 5, la);
    sqlite3_bind_int(s, 6, lk);
    int rc = sqlite3_step(s);
    sqlite3_finalize(s);
    if (rc != SQLITE_DONE) { free(exact); free(stems); return RB_ERR_SQLITE; }

    if (sqlite3_prepare_v2(db, "INSERT INTO term_scopes (scope, memories, length_all, length_kept) VALUES (?, 1, ?, ?) ON CONFLICT (scope) DO UPDATE SET memories = memories + 1, length_all = length_all + excluded.length_all, length_kept = length_kept + excluded.length_kept", -1, &s, NULL) != SQLITE_OK) {
        free(exact); free(stems); return RB_ERR_SQLITE;
    }
    sqlite3_bind_text(s, 1, scope, -1, SQLITE_TRANSIENT);
    sqlite3_bind_int(s, 2, la);
    sqlite3_bind_int(s, 3, lk);
    rc = sqlite3_step(s);
    sqlite3_finalize(s);
    if (rc != SQLITE_DONE) { free(exact); free(stems); return RB_ERR_SQLITE; }

    if (sqlite3_prepare_v2(db, "INSERT INTO term_postings (scope, form, term, position, count_all, count_kept) VALUES (?, ?, ?, ?, ?, ?)", -1, &s, NULL) != SQLITE_OK) {
        free(exact); free(stems); return RB_ERR_SQLITE;
    }
    for (size_t i = 0; i < ne; i++) {
        sqlite3_reset(s);
        sqlite3_bind_text(s, 1, scope, -1, SQLITE_TRANSIENT);
        sqlite3_bind_int(s, 2, 0);
        sqlite3_bind_text(s, 3, exact[i].term, -1, SQLITE_TRANSIENT);
        sqlite3_bind_int64(s, 4, position);
        sqlite3_bind_int(s, 5, exact[i].all);
        sqlite3_bind_int(s, 6, exact[i].kept);
        if (sqlite3_step(s) != SQLITE_DONE) { sqlite3_finalize(s); free(exact); free(stems); return RB_ERR_SQLITE; }
    }
    for (size_t i = 0; i < ns; i++) {
        sqlite3_reset(s);
        sqlite3_bind_text(s, 1, scope, -1, SQLITE_TRANSIENT);
        sqlite3_bind_int(s, 2, 1);
        sqlite3_bind_text(s, 3, stems[i].term, -1, SQLITE_TRANSIENT);
        sqlite3_bind_int64(s, 4, position);
        sqlite3_bind_int(s, 5, stems[i].all);
        sqlite3_bind_int(s, 6, stems[i].kept);
        if (sqlite3_step(s) != SQLITE_DONE) { sqlite3_finalize(s); free(exact); free(stems); return RB_ERR_SQLITE; }
    }
    sqlite3_finalize(s);
    free(exact); free(stems);
    return RB_OK;
}

static int remove_memory_terms(sqlite3 *db, int64_t position) {
    sqlite3_stmt *s = NULL;
    char scope[260] = {0};
    int la = 0, lk = 0, found = 0;
    if (sqlite3_prepare_v2(db, "SELECT scope, length_all, length_kept FROM term_docs WHERE position = ?", -1, &s, NULL) != SQLITE_OK) return RB_ERR_SQLITE;
    sqlite3_bind_int64(s, 1, position);
    if (sqlite3_step(s) == SQLITE_ROW) {
        const unsigned char *sc = sqlite3_column_text(s, 0);
        if (sc) snprintf(scope, sizeof(scope), "%s", (const char *)sc);
        la = sqlite3_column_int(s, 1); lk = sqlite3_column_int(s, 2); found = 1;
    }
    sqlite3_finalize(s);
    if (!found) return RB_OK;
    if (sqlite3_prepare_v2(db, "DELETE FROM term_postings WHERE position = ?", -1, &s, NULL) == SQLITE_OK) {
        sqlite3_bind_int64(s, 1, position); sqlite3_step(s); sqlite3_finalize(s);
    }
    if (sqlite3_prepare_v2(db, "DELETE FROM term_docs WHERE position = ?", -1, &s, NULL) == SQLITE_OK) {
        sqlite3_bind_int64(s, 1, position); sqlite3_step(s); sqlite3_finalize(s);
    }
    if (sqlite3_prepare_v2(db, "UPDATE term_scopes SET memories = memories - 1, length_all = length_all - ?, length_kept = length_kept - ? WHERE scope = ?", -1, &s, NULL) == SQLITE_OK) {
        sqlite3_bind_int(s, 1, la); sqlite3_bind_int(s, 2, lk);
        sqlite3_bind_text(s, 3, scope, -1, SQLITE_TRANSIENT);
        sqlite3_step(s); sqlite3_finalize(s);
    }
    if (sqlite3_prepare_v2(db, "DELETE FROM term_scopes WHERE scope = ? AND memories <= 0", -1, &s, NULL) == SQLITE_OK) {
        sqlite3_bind_text(s, 1, scope, -1, SQLITE_TRANSIENT);
        sqlite3_step(s); sqlite3_finalize(s);
    }
    return RB_OK;
}

static void extract_trust(const char *prov_json, char *out, size_t cap) {
    if (prov_json && strstr(prov_json, "\"trust\":\"owner\"")) snprintf(out, cap, "owner");
    else if (prov_json && strstr(prov_json, "\"trust\":\"agent\"")) snprintf(out, cap, "agent");
    else snprintf(out, cap, "untrusted");
}

static int validate_guard_c(const char *text) {
    if (!text) return RB_ERR_GUARD;
    size_t len = strlen(text);
    if (len == 0 || len > 280) return RB_ERR_GUARD;
    int has_nonspace = 0;
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)text[i];
        if (c == '\n' || c == '\r' || c == '\v' || c == '\f') return RB_ERR_GUARD;
        if ((c < 0x20 && c != '\t') || c == 0x7f) return RB_ERR_GUARD;
        if (c != ' ' && c != '\t') has_nonspace = 1;
    }
    return has_nonspace ? RB_OK : RB_ERR_GUARD;
}

/* ---- Core internal DB operations shared by CLI & eval-candidate ---- */

typedef struct {
    char **items;
    size_t len;
    size_t cap;
} IdList;

static void id_list_free(IdList *l) {
    for (size_t i = 0; i < l->len; i++) free(l->items[i]);
    free(l->items);
    l->items = NULL; l->len = 0; l->cap = 0;
}

static int id_list_has(const IdList *l, const char *id) {
    for (size_t i = 0; i < l->len; i++) {
        if (strcmp(l->items[i], id) == 0) return 1;
    }
    return 0;
}

static int id_list_push(IdList *l, const char *id) {
    if (l->len == l->cap) {
        size_t ncap = l->cap == 0 ? 16 : l->cap * 2;
        char **ni = realloc(l->items, ncap * sizeof(char *));
        if (!ni) return RB_ERR_IO;
        l->items = ni; l->cap = ncap;
    }
    char *cp = strdup(id);
    if (!cp) return RB_ERR_IO;
    l->items[l->len++] = cp;
    return RB_OK;
}

static int retract_one_in_tx(sqlite3 *db, int64_t pos, const char *memory_id,
                             const char *scope, const char *principal_id) {
    int rrc = remove_memory_terms(db, pos);
    if (rrc != RB_OK) return rrc;
    sqlite3_stmt *s = NULL;
    if (sqlite3_prepare_v2(db, "INSERT INTO events (kind, memory_id, scope, body) VALUES ('retract', ?, ?, '{}')", -1, &s, NULL) != SQLITE_OK) return RB_ERR_SQLITE;
    sqlite3_bind_text(s, 1, memory_id, -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(s, 2, scope, -1, SQLITE_TRANSIENT);
    if (sqlite3_step(s) != SQLITE_DONE) { sqlite3_finalize(s); return RB_ERR_SQLITE; }
    sqlite3_finalize(s);
    int64_t seq = sqlite3_last_insert_rowid(db);
    SBuf eb; sb_init(&eb);
    char sb[32]; snprintf(sb, sizeof(sb), "%lld", (long long)seq);
    sb_puts(&eb, "{\"format\":1,\"kind\":\"retract\",\"seq\":"); sb_puts(&eb, sb);
    sb_puts(&eb, ",\"memoryId\":\""); sb_json_esc(&eb, memory_id);
    sb_puts(&eb, "\",\"scope\":\""); sb_json_esc(&eb, scope);
    sb_puts(&eb, "\",\"principalId\":\""); sb_json_esc(&eb, principal_id ? principal_id : "uid-0");
    sb_puts(&eb, "\"}");
    if (sqlite3_prepare_v2(db, "UPDATE events SET body = ? WHERE seq = ?", -1, &s, NULL) != SQLITE_OK) { sb_free(&eb); return RB_ERR_SQLITE; }
    sqlite3_bind_text(s, 1, eb.data, -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(s, 2, seq);
    int step = sqlite3_step(s);
    sqlite3_finalize(s);
    sb_free(&eb);
    if (step != SQLITE_DONE) return RB_ERR_SQLITE;
    if (sqlite3_prepare_v2(db, "UPDATE memories SET status = 'retracted', seq = ? WHERE position = ?", -1, &s, NULL) != SQLITE_OK) return RB_ERR_SQLITE;
    sqlite3_bind_int64(s, 1, seq);
    sqlite3_bind_int64(s, 2, pos);
    step = sqlite3_step(s);
    sqlite3_finalize(s);
    return step == SQLITE_DONE ? RB_OK : RB_ERR_SQLITE;
}

typedef struct {
    int64_t pos;
    char *id;
    char *scope;
} DerivedRetract;

/* Transitively retracts live summaries derived from root_id (never promoted copies). */
static int retract_derived_summaries_in_tx(sqlite3 *db, const char *root_id,
                                           const char *principal_id, const char *caller_trust) {
    IdList seen = {0};
    DerivedRetract *to_retract = NULL;
    size_t nr = 0, capr = 0;
    int caller_rank = trust_rank(caller_trust);
    int rc = id_list_push(&seen, root_id);
    if (rc != RB_OK) return rc;
    for (size_t qi = 0; qi < seen.len; qi++) {
        const char *cur = seen.items[qi];
        sqlite3_stmt *s = NULL;
        if (sqlite3_prepare_v2(
                db,
                "SELECT position, id, scope, status, provenance FROM memories "
                "WHERE sources IS NOT NULL "
                "AND EXISTS (SELECT 1 FROM json_each(memories.sources) WHERE json_extract(value, '$.memoryId') = ?) "
                "ORDER BY position",
                -1, &s, NULL) != SQLITE_OK) {
            rc = RB_ERR_SQLITE;
            goto cleanup;
        }
        sqlite3_bind_text(s, 1, cur, -1, SQLITE_TRANSIENT);
        int step;
        while ((step = sqlite3_step(s)) == SQLITE_ROW) {
            int64_t dpos = sqlite3_column_int64(s, 0);
            const char *did = (const char *)sqlite3_column_text(s, 1);
            const char *dsc = (const char *)sqlite3_column_text(s, 2);
            const char *dst = (const char *)sqlite3_column_text(s, 3);
            const char *dprov = (const char *)sqlite3_column_text(s, 4);
            if (!did || !dsc || !dst) continue;
            if (!id_list_has(&seen, did)) {
                rc = id_list_push(&seen, did);
                if (rc != RB_OK) { sqlite3_finalize(s); goto cleanup; }
                if (strcmp(dst, "live") == 0) {
                    char dtrust[16];
                    extract_trust(dprov, dtrust, sizeof(dtrust));
                    if (caller_rank < trust_rank(dtrust)) {
                        sqlite3_finalize(s);
                        rc = RB_ERR_SECURITY;
                        goto cleanup;
                    }
                    if (nr == capr) {
                        size_t ncap = capr == 0 ? 16 : capr * 2;
                        DerivedRetract *nt = realloc(to_retract, ncap * sizeof(DerivedRetract));
                        if (!nt) { sqlite3_finalize(s); rc = RB_ERR_IO; goto cleanup; }
                        to_retract = nt; capr = ncap;
                    }
                    to_retract[nr].pos = dpos;
                    to_retract[nr].id = strdup(did);
                    to_retract[nr].scope = strdup(dsc);
                    if (!to_retract[nr].id || !to_retract[nr].scope) {
                        free(to_retract[nr].id); free(to_retract[nr].scope);
                        sqlite3_finalize(s); rc = RB_ERR_IO; goto cleanup;
                    }
                    nr++;
                }
            }
        }
        sqlite3_finalize(s);
        if (step != SQLITE_DONE) { rc = RB_ERR_SQLITE; goto cleanup; }
    }
    for (size_t i = 0; i < nr; i++) {
        rc = retract_one_in_tx(db, to_retract[i].pos, to_retract[i].id, to_retract[i].scope, principal_id);
        if (rc != RB_OK) goto cleanup;
    }
    rc = RB_OK;
cleanup:
    for (size_t i = 0; i < nr; i++) {
        free(to_retract[i].id);
        free(to_retract[i].scope);
    }
    free(to_retract);
    id_list_free(&seen);
    return rc;
}

static int db_note_in_tx(sqlite3 *db, const char *scope, const char *text, const char *id,
                         const char *op_id, const char *principal_id, const char *agent,
                         const char *harness, const char *model, const char *host,
                         const char *trust, int pinned, int64_t now_ms,
                         const char *fp_override, int skip_op_check,
                         char *out_actual_id, size_t out_actual_cap,
                         int64_t *out_at, int64_t *out_seq, int *out_replayed) {
    if (out_replayed) *out_replayed = 0;
    const char *pid = principal_id ? principal_id : "uid-0";
    char fp[65];
    if (fp_override) {
        snprintf(fp, sizeof(fp), "%s", fp_override);
    } else {
        compute_op_fingerprint("note", scope, pid, text, pinned, trust, agent, harness, model, host, NULL, fp);
    }
    if (!skip_op_check) {
        int existing = check_existing_op(db, pid, op_id, fp, out_actual_id, out_actual_cap, out_at, out_seq);
        if (existing < 0) return existing;
        if (existing == 1) {
            if (out_replayed) *out_replayed = 1;
            return RB_OK;
        }
    }

    SBuf prov; sb_init(&prov);
    sb_puts(&prov, "{\"agent\":\""); sb_json_esc(&prov, agent ? agent : "unknown");
    sb_puts(&prov, "\",\"harness\":\""); sb_json_esc(&prov, harness ? harness : "cli");
    sb_puts(&prov, "\",\"model\":\""); sb_json_esc(&prov, model ? model : "unknown");
    sb_puts(&prov, "\",\"host\":\""); sb_json_esc(&prov, host ? host : "local");
    sb_puts(&prov, "\",\"trust\":\""); sb_json_esc(&prov, trust ? trust : "agent");
    sb_puts(&prov, "\",\"opId\":\""); sb_json_esc(&prov, op_id);
    sb_puts(&prov, "\"}");

    sqlite3_stmt *s = NULL;
    if (sqlite3_prepare_v2(db, "INSERT INTO events (kind, memory_id, scope, body) VALUES ('note', ?, ?, '{}')", -1, &s, NULL) != SQLITE_OK) {
        sb_free(&prov); return RB_ERR_SQLITE;
    }
    sqlite3_bind_text(s, 1, id, -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(s, 2, scope, -1, SQLITE_TRANSIENT);
    if (sqlite3_step(s) != SQLITE_DONE) { sqlite3_finalize(s); sb_free(&prov); return RB_ERR_SQLITE; }
    sqlite3_finalize(s);
    int64_t seq = sqlite3_last_insert_rowid(db);

    char seq_buf[32], ms_buf[32];
    snprintf(seq_buf, sizeof(seq_buf), "%lld", (long long)seq);
    snprintf(ms_buf, sizeof(ms_buf), "%lld", (long long)now_ms);
    SBuf evt; sb_init(&evt);
    sb_puts(&evt, "{\"format\":1,\"kind\":\"note\",\"seq\":"); sb_puts(&evt, seq_buf);
    sb_puts(&evt, ",\"memoryId\":\""); sb_json_esc(&evt, id);
    sb_puts(&evt, "\",\"scope\":\""); sb_json_esc(&evt, scope);
    sb_puts(&evt, "\",\"principalId\":\""); sb_json_esc(&evt, pid);
    sb_puts(&evt, pinned ? "\",\"pinned\":true,\"revision\":{\"number\":1,\"text\":\"" : "\",\"pinned\":false,\"revision\":{\"number\":1,\"text\":\"");
    sb_json_esc(&evt, text);
    sb_puts(&evt, "\",\"at\":"); sb_puts(&evt, ms_buf);
    sb_puts(&evt, ",\"provenance\":"); sb_puts(&evt, prov.data);
    sb_puts(&evt, "}}");
    if (sqlite3_prepare_v2(db, "UPDATE events SET body = ? WHERE seq = ?", -1, &s, NULL) != SQLITE_OK) {
        sb_free(&evt); sb_free(&prov); return RB_ERR_SQLITE;
    }
    sqlite3_bind_text(s, 1, evt.data, -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(s, 2, seq);
    int u_rc = sqlite3_step(s);
    sqlite3_finalize(s);
    sb_free(&evt);
    if (u_rc != SQLITE_DONE) { sb_free(&prov); return RB_ERR_SQLITE; }

    int64_t pos = 0;
    if (sqlite3_prepare_v2(db, "INSERT INTO memories (id, scope, seq, pinned, noted_at, revision_number, text, revised_at, provenance, status, superseded_by, sources, origin) VALUES (?, ?, ?, ?, ?, 1, ?, ?, ?, 'live', NULL, NULL, NULL) RETURNING position", -1, &s, NULL) != SQLITE_OK) {
        sb_free(&prov); return RB_ERR_SQLITE;
    }
    sqlite3_bind_text(s, 1, id, -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(s, 2, scope, -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(s, 3, seq);
    sqlite3_bind_int(s, 4, pinned ? 1 : 0);
    sqlite3_bind_int64(s, 5, now_ms);
    sqlite3_bind_text(s, 6, text, -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(s, 7, now_ms);
    sqlite3_bind_text(s, 8, prov.data, -1, SQLITE_TRANSIENT);
    int src = sqlite3_step(s);
    if (src == SQLITE_ROW) pos = sqlite3_column_int64(s, 0);
    sqlite3_finalize(s);
    sb_free(&prov);
    if (src != SQLITE_ROW) return RB_ERR_SQLITE;

    int irc = index_memory_terms(db, pos, id, scope, seq, text);
    if (irc != RB_OK) return irc;

    if (sqlite3_prepare_v2(db, "INSERT INTO ops (principal_id, op_id, fingerprint, memory_id, at, seq) VALUES (?, ?, ?, ?, ?, ?)", -1, &s, NULL) != SQLITE_OK) {
        return RB_ERR_SQLITE;
    }
    sqlite3_bind_text(s, 1, pid, -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(s, 2, op_id, -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(s, 3, fp, -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(s, 4, id, -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(s, 5, now_ms);
    sqlite3_bind_int64(s, 6, seq);
    int op_rc = sqlite3_step(s);
    sqlite3_finalize(s);
    if (op_rc != SQLITE_DONE) return RB_ERR_SQLITE;

    if (out_actual_id && out_actual_cap > 0) snprintf(out_actual_id, out_actual_cap, "%s", id);
    if (out_at) *out_at = now_ms;
    if (out_seq) *out_seq = seq;
    return RB_OK;
}

static int db_retract_in_tx(sqlite3 *db, const char *scope, const char *memory_id,
                            const char *principal_id, const char *caller_trust) {
    sqlite3_stmt *s = NULL;
    int64_t pos = -1;
    char target_trust[16] = "untrusted";
    if (sqlite3_prepare_v2(db, "SELECT position, provenance FROM memories WHERE id = ? AND scope = ? AND status = 'live'", -1, &s, NULL) != SQLITE_OK) return RB_ERR_SQLITE;
    sqlite3_bind_text(s, 1, memory_id, -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(s, 2, scope, -1, SQLITE_TRANSIENT);
    if (sqlite3_step(s) == SQLITE_ROW) {
        pos = sqlite3_column_int64(s, 0);
        extract_trust((const char *)sqlite3_column_text(s, 1), target_trust, sizeof(target_trust));
    }
    sqlite3_finalize(s);
    if (pos < 0) return RB_ERR_NOT_FOUND;
    if (trust_rank(caller_trust) < trust_rank(target_trust)) return RB_ERR_SECURITY;
    int rc = retract_derived_summaries_in_tx(db, memory_id, principal_id, caller_trust);
    if (rc != RB_OK) return rc;
    return retract_one_in_tx(db, pos, memory_id, scope, principal_id);
}

static int db_supersede_in_tx(sqlite3 *db, const char *scope, const char *target_id, const char *new_id,
                              const char *text, const char *op_id, const char *principal_id,
                              const char *agent, const char *harness, const char *model,
                              const char *host, const char *trust, int pinned, int64_t now_ms,
                              char *out_actual_id, size_t out_actual_cap,
                              int64_t *out_at, int64_t *out_seq, int *out_replayed) {
    if (out_replayed) *out_replayed = 0;
    const char *pid = principal_id ? principal_id : "uid-0";
    char sup_fp[65];
    compute_op_fingerprint("supersede", target_id, pid, text, pinned, trust, agent, harness, model, host, NULL, sup_fp);
    int existing = check_existing_op(db, pid, op_id, sup_fp, out_actual_id, out_actual_cap, out_at, out_seq);
    if (existing < 0) return existing;
    if (existing == 1) {
        sqlite3_stmt *sc = NULL;
        int scope_ok = 0;
        if (sqlite3_prepare_v2(
                db,
                "SELECT scope FROM memories WHERE id = ?1 UNION ALL SELECT scope FROM tombstones WHERE id = ?1 LIMIT 1",
                -1, &sc, NULL) != SQLITE_OK) {
            return RB_ERR_SQLITE;
        }
        sqlite3_bind_text(sc, 1, out_actual_id, -1, SQLITE_TRANSIENT);
        if (sqlite3_step(sc) == SQLITE_ROW) {
            const char *rep_scope = (const char *)sqlite3_column_text(sc, 0);
            if (rep_scope && strcmp(rep_scope, scope) == 0) scope_ok = 1;
        }
        sqlite3_finalize(sc);
        if (!scope_ok) return RB_ERR_NOT_FOUND;
        if (out_replayed) *out_replayed = 1;
        return RB_OK;
    }

    sqlite3_stmt *s = NULL;
    int64_t pos = -1;
    int is_summary = 0;
    char target_trust[16] = "untrusted";
    if (sqlite3_prepare_v2(db, "SELECT position, provenance, sources FROM memories WHERE id = ? AND scope = ? AND status = 'live'", -1, &s, NULL) != SQLITE_OK) return RB_ERR_SQLITE;
    sqlite3_bind_text(s, 1, target_id, -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(s, 2, scope, -1, SQLITE_TRANSIENT);
    if (sqlite3_step(s) == SQLITE_ROW) {
        pos = sqlite3_column_int64(s, 0);
        extract_trust((const char *)sqlite3_column_text(s, 1), target_trust, sizeof(target_trust));
        is_summary = (sqlite3_column_type(s, 2) != SQLITE_NULL);
    }
    sqlite3_finalize(s);
    if (pos < 0) return RB_ERR_NOT_FOUND;
    if (is_summary) return RB_ERR_ARG;
    if (trust_rank(trust) < trust_rank(target_trust)) return RB_ERR_SECURITY;

    /* Check trust ceiling across derived live summaries BEFORE inserting replacement. */
    int rc = retract_derived_summaries_in_tx(db, target_id, pid, trust);
    if (rc != RB_OK) return rc;

    rc = db_note_in_tx(db, scope, text, new_id, op_id, pid, agent, harness, model, host, trust, pinned, now_ms,
                       sup_fp, 1, out_actual_id, out_actual_cap, out_at, out_seq, out_replayed);
    if (rc != RB_OK) return rc;

    rc = remove_memory_terms(db, pos);
    if (rc != RB_OK) return rc;
    if (sqlite3_prepare_v2(db, "INSERT INTO events (kind, memory_id, scope, body) VALUES ('supersede', ?, ?, '{}')", -1, &s, NULL) != SQLITE_OK) return RB_ERR_SQLITE;
    sqlite3_bind_text(s, 1, target_id, -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(s, 2, scope, -1, SQLITE_TRANSIENT);
    if (sqlite3_step(s) != SQLITE_DONE) { sqlite3_finalize(s); return RB_ERR_SQLITE; }
    sqlite3_finalize(s);
    int64_t sseq = sqlite3_last_insert_rowid(db);
    SBuf eb; sb_init(&eb);
    char sb[32]; snprintf(sb, sizeof(sb), "%lld", (long long)sseq);
    sb_puts(&eb, "{\"format\":1,\"kind\":\"supersede\",\"seq\":"); sb_puts(&eb, sb);
    sb_puts(&eb, ",\"memoryId\":\""); sb_json_esc(&eb, target_id);
    sb_puts(&eb, "\",\"scope\":\""); sb_json_esc(&eb, scope);
    sb_puts(&eb, "\",\"principalId\":\""); sb_json_esc(&eb, pid);
    sb_puts(&eb, "\",\"by\":\""); sb_json_esc(&eb, new_id);
    sb_puts(&eb, "\"}");
    if (sqlite3_prepare_v2(db, "UPDATE events SET body = ? WHERE seq = ?", -1, &s, NULL) != SQLITE_OK) { sb_free(&eb); return RB_ERR_SQLITE; }
    sqlite3_bind_text(s, 1, eb.data, -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(s, 2, sseq);
    int u_rc = sqlite3_step(s);
    sqlite3_finalize(s);
    sb_free(&eb);
    if (u_rc != SQLITE_DONE) return RB_ERR_SQLITE;

    if (sqlite3_prepare_v2(db, "UPDATE memories SET status = 'superseded', superseded_by = ?, seq = ? WHERE position = ?", -1, &s, NULL) != SQLITE_OK) return RB_ERR_SQLITE;
    sqlite3_bind_text(s, 1, new_id, -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(s, 2, sseq);
    sqlite3_bind_int64(s, 3, pos);
    u_rc = sqlite3_step(s);
    sqlite3_finalize(s);
    return u_rc == SQLITE_DONE ? RB_OK : RB_ERR_SQLITE;
}

typedef struct {
    int64_t seq;
    char *kind;
    char *body;
} BufferedEvent;

static int db_redact_single_in_tx(sqlite3 *db, const char *memory_id,
                                  const char *principal_id, int64_t *out_rseq) {
    sqlite3_stmt *s = NULL;
    int64_t pos = -1; int pinned = 0; char scope_buf[260] = {0};
    char *sources_json = NULL;
    char *origin_json = NULL;
    if (sqlite3_prepare_v2(db, "SELECT position, scope, pinned, sources, origin FROM memories WHERE id = ?", -1, &s, NULL) != SQLITE_OK) return RB_ERR_SQLITE;
    sqlite3_bind_text(s, 1, memory_id, -1, SQLITE_TRANSIENT);
    int mstep = sqlite3_step(s);
    if (mstep == SQLITE_ROW) {
        pos = sqlite3_column_int64(s, 0);
        const char *sc = (const char *)sqlite3_column_text(s, 1);
        if (sc) snprintf(scope_buf, sizeof(scope_buf), "%s", sc);
        pinned = sqlite3_column_int(s, 2);
        if (sqlite3_column_type(s, 3) != SQLITE_NULL) {
            const char *sj = (const char *)sqlite3_column_text(s, 3);
            if (sj) sources_json = strdup(sj);
        }
        if (sqlite3_column_type(s, 4) != SQLITE_NULL) {
            const char *oj = (const char *)sqlite3_column_text(s, 4);
            if (oj) origin_json = strdup(oj);
        }
    }
    sqlite3_finalize(s);
    if (mstep != SQLITE_ROW) {
        free(sources_json); free(origin_json);
        return (mstep == SQLITE_DONE) ? RB_ERR_NOT_FOUND : RB_ERR_SQLITE;
    }

    int rc = remove_memory_terms(db, pos);
    if (rc != RB_OK) { free(sources_json); free(origin_json); return rc; }

    BufferedEvent *evts = NULL;
    size_t ne = 0, cape = 0;
    if (sqlite3_prepare_v2(db, "SELECT seq, kind, body FROM events WHERE memory_id = ?", -1, &s, NULL) != SQLITE_OK) {
        free(sources_json); free(origin_json);
        return RB_ERR_SQLITE;
    }
    sqlite3_bind_text(s, 1, memory_id, -1, SQLITE_TRANSIENT);
    int estep;
    while ((estep = sqlite3_step(s)) == SQLITE_ROW) {
        const char *ekind = (const char *)sqlite3_column_text(s, 1);
        const char *ebody = (const char *)sqlite3_column_text(s, 2);
        if (!ekind) continue;
        if (strcmp(ekind, "note") == 0 || strcmp(ekind, "summarize") == 0 || strcmp(ekind, "promote") == 0) {
            if (ne == cape) {
                size_t ncap = cape == 0 ? 8 : cape * 2;
                BufferedEvent *na = realloc(evts, ncap * sizeof(BufferedEvent));
                if (!na) { sqlite3_finalize(s); rc = RB_ERR_IO; goto redact_cleanup; }
                evts = na; cape = ncap;
            }
            evts[ne].seq = sqlite3_column_int64(s, 0);
            evts[ne].kind = strdup(ekind);
            evts[ne].body = ebody ? strdup(ebody) : strdup("{}");
            if (!evts[ne].kind || !evts[ne].body) {
                free(evts[ne].kind); free(evts[ne].body);
                sqlite3_finalize(s); rc = RB_ERR_IO; goto redact_cleanup;
            }
            ne++;
        }
    }
    sqlite3_finalize(s);
    if (estep != SQLITE_DONE) { rc = RB_ERR_SQLITE; goto redact_cleanup; }

    for (size_t i = 0; i < ne; i++) {
        const char *ekind = evts[i].kind;
        const char *p = evts[i].body;
        JVal *parsed = j_parse_val(&p, 0);
        const char *orig_pid = j_str(parsed, "principalId");
        const char *pid_out = (orig_pid && orig_pid[0]) ? orig_pid : (principal_id ? principal_id : "uid-0");

        SBuf rb; sb_init(&rb);
        char sb[32]; snprintf(sb, sizeof(sb), "%lld", (long long)evts[i].seq);
        if (strcmp(ekind, "note") == 0) {
            sb_puts(&rb, "{\"format\":1,\"kind\":\"note\",\"seq\":"); sb_puts(&rb, sb);
            sb_puts(&rb, ",\"memoryId\":\""); sb_json_esc(&rb, memory_id);
            sb_puts(&rb, "\",\"scope\":\""); sb_json_esc(&rb, scope_buf);
            sb_puts(&rb, "\",\"principalId\":\""); sb_json_esc(&rb, pid_out);
            sb_puts(&rb, pinned ? "\",\"pinned\":true,\"redacted\":true}" : "\",\"pinned\":false,\"redacted\":true}");
        } else if (strcmp(ekind, "summarize") == 0) {
            sb_puts(&rb, "{\"format\":1,\"kind\":\"summarize\",\"seq\":"); sb_puts(&rb, sb);
            sb_puts(&rb, ",\"memoryId\":\""); sb_json_esc(&rb, memory_id);
            sb_puts(&rb, "\",\"scope\":\""); sb_json_esc(&rb, scope_buf);
            sb_puts(&rb, "\",\"principalId\":\""); sb_json_esc(&rb, pid_out);
            sb_puts(&rb, "\",\"sources\":");
            sb_puts(&rb, sources_json ? sources_json : "[]");
            sb_puts(&rb, ",\"redacted\":true}");
        } else {
            /* promote: format 2, preserves origin, omits revision & pinned. */
            sb_puts(&rb, "{\"format\":2,\"kind\":\"promote\",\"seq\":"); sb_puts(&rb, sb);
            sb_puts(&rb, ",\"memoryId\":\""); sb_json_esc(&rb, memory_id);
            sb_puts(&rb, "\",\"scope\":\""); sb_json_esc(&rb, scope_buf);
            sb_puts(&rb, "\",\"principalId\":\""); sb_json_esc(&rb, pid_out);
            sb_puts(&rb, "\",\"origin\":");
            sb_puts(&rb, origin_json ? origin_json : "null");
            sb_puts(&rb, ",\"redacted\":true}");
        }
        j_free(parsed);
        sqlite3_stmt *u = NULL;
        if (sqlite3_prepare_v2(db, "UPDATE events SET body = ? WHERE seq = ?", -1, &u, NULL) != SQLITE_OK) {
            sb_free(&rb); rc = RB_ERR_SQLITE; goto redact_cleanup;
        }
        sqlite3_bind_text(u, 1, rb.data, -1, SQLITE_TRANSIENT);
        sqlite3_bind_int64(u, 2, evts[i].seq);
        int u_rc = sqlite3_step(u);
        sqlite3_finalize(u);
        sb_free(&rb);
        if (u_rc != SQLITE_DONE) { rc = RB_ERR_SQLITE; goto redact_cleanup; }
    }

    if (sqlite3_prepare_v2(db, "INSERT INTO events (kind, memory_id, scope, body) VALUES ('redact', ?, ?, '{}')", -1, &s, NULL) != SQLITE_OK) { rc = RB_ERR_SQLITE; goto redact_cleanup; }
    sqlite3_bind_text(s, 1, memory_id, -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(s, 2, scope_buf, -1, SQLITE_TRANSIENT);
    if (sqlite3_step(s) != SQLITE_DONE) { sqlite3_finalize(s); rc = RB_ERR_SQLITE; goto redact_cleanup; }
    sqlite3_finalize(s);
    int64_t rseq = sqlite3_last_insert_rowid(db);

    SBuf re; sb_init(&re);
    char rs[32]; snprintf(rs, sizeof(rs), "%lld", (long long)rseq);
    sb_puts(&re, "{\"format\":1,\"kind\":\"redact\",\"seq\":"); sb_puts(&re, rs);
    sb_puts(&re, ",\"memoryId\":\""); sb_json_esc(&re, memory_id);
    sb_puts(&re, "\",\"scope\":\""); sb_json_esc(&re, scope_buf);
    sb_puts(&re, "\",\"cause\":\"request\",\"principalId\":\""); sb_json_esc(&re, principal_id ? principal_id : "uid-0");
    sb_puts(&re, "\"}");
    if (sqlite3_prepare_v2(db, "UPDATE events SET body = ? WHERE seq = ?", -1, &s, NULL) != SQLITE_OK) { sb_free(&re); rc = RB_ERR_SQLITE; goto redact_cleanup; }
    sqlite3_bind_text(s, 1, re.data, -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(s, 2, rseq);
    int u_rc = sqlite3_step(s);
    sqlite3_finalize(s);
    sb_free(&re);
    if (u_rc != SQLITE_DONE) { rc = RB_ERR_SQLITE; goto redact_cleanup; }

    if (sqlite3_prepare_v2(db, "DELETE FROM memories WHERE position = ?", -1, &s, NULL) != SQLITE_OK) { rc = RB_ERR_SQLITE; goto redact_cleanup; }
    sqlite3_bind_int64(s, 1, pos);
    u_rc = sqlite3_step(s);
    sqlite3_finalize(s);
    if (u_rc != SQLITE_DONE) { rc = RB_ERR_SQLITE; goto redact_cleanup; }

    if (sqlite3_prepare_v2(db, "INSERT OR REPLACE INTO tombstones (id, scope, seq) VALUES (?, ?, ?)", -1, &s, NULL) != SQLITE_OK) { rc = RB_ERR_SQLITE; goto redact_cleanup; }
    sqlite3_bind_text(s, 1, memory_id, -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(s, 2, scope_buf, -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(s, 3, rseq);
    u_rc = sqlite3_step(s);
    sqlite3_finalize(s);
    if (u_rc != SQLITE_DONE) { rc = RB_ERR_SQLITE; goto redact_cleanup; }

    if (sqlite3_prepare_v2(db, "UPDATE ops SET fingerprint = NULL WHERE memory_id = ?", -1, &s, NULL) != SQLITE_OK) { rc = RB_ERR_SQLITE; goto redact_cleanup; }
    sqlite3_bind_text(s, 1, memory_id, -1, SQLITE_TRANSIENT);
    u_rc = sqlite3_step(s);
    sqlite3_finalize(s);
    if (u_rc != SQLITE_DONE) { rc = RB_ERR_SQLITE; goto redact_cleanup; }

    if (exec_sql(db, "UPDATE wal_scrub SET redacted = redacted + 1 WHERE id = 1") != SQLITE_OK) { rc = RB_ERR_SQLITE; goto redact_cleanup; }
    if (out_rseq) *out_rseq = rseq;
    rc = RB_OK;
redact_cleanup:
    for (size_t i = 0; i < ne; i++) { free(evts[i].kind); free(evts[i].body); }
    free(evts);
    free(sources_json);
    free(origin_json);
    return rc;
}

static int db_redact_in_tx(sqlite3 *db, const char *scope, const char *memory_id,
                           const char *principal_id, int64_t *out_rseq) {
    sqlite3_stmt *s = NULL;
    int exists = 0;
    if (sqlite3_prepare_v2(db, "SELECT 1 FROM memories WHERE id = ? AND scope = ?", -1, &s, NULL) != SQLITE_OK) return RB_ERR_SQLITE;
    sqlite3_bind_text(s, 1, memory_id, -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(s, 2, scope, -1, SQLITE_TRANSIENT);
    int ex_step = sqlite3_step(s);
    exists = (ex_step == SQLITE_ROW);
    sqlite3_finalize(s);
    if (ex_step != SQLITE_ROW && ex_step != SQLITE_DONE) return RB_ERR_SQLITE;
    if (!exists) return RB_ERR_NOT_FOUND;

    IdList list = {0};
    int rc = id_list_push(&list, memory_id);
    if (rc != RB_OK) return rc;
    for (size_t qi = 0; qi < list.len; qi++) {
        if (sqlite3_prepare_v2(
                db,
                "SELECT id FROM memories WHERE "
                "(sources IS NOT NULL AND EXISTS (SELECT 1 FROM json_each(memories.sources) WHERE json_extract(value, '$.memoryId') = ?1)) "
                "OR (origin IS NOT NULL AND json_extract(origin, '$.memoryId') = ?1) "
                "ORDER BY position",
                -1, &s, NULL) != SQLITE_OK) {
            id_list_free(&list);
            return RB_ERR_SQLITE;
        }
        sqlite3_bind_text(s, 1, list.items[qi], -1, SQLITE_TRANSIENT);
        int bstep;
        while ((bstep = sqlite3_step(s)) == SQLITE_ROW) {
            const char *did = (const char *)sqlite3_column_text(s, 0);
            if (did && !id_list_has(&list, did)) {
                rc = id_list_push(&list, did);
                if (rc != RB_OK) { sqlite3_finalize(s); id_list_free(&list); return rc; }
            }
        }
        sqlite3_finalize(s);
        if (bstep != SQLITE_DONE) { id_list_free(&list); return RB_ERR_SQLITE; }
    }
    for (size_t i = 0; i < list.len; i++) {
        int64_t seq = 0;
        rc = db_redact_single_in_tx(db, list.items[i], principal_id, &seq);
        if (rc != RB_OK) { id_list_free(&list); return rc; }
        if (i == 0 && out_rseq) *out_rseq = seq;
    }
    id_list_free(&list);
    return RB_OK;
}

/* ---- Fast posting-list BM25 ranking (matches relembra/src/ranking.ts §5) ---- */

typedef struct {
    int64_t pos;
    int64_t seq;
    int len_all;
    int len_kept;
    int used;
    int ef[RB_MAX_QUERY_TERMS];
    int sf[RB_MAX_QUERY_TERMS];
} PosAcc;

typedef struct {
    int64_t pos;
    int64_t seq;
    char id[132];
    char scope[260];
    int rev;
    int64_t at;
    char trust[16];
    char text[320];
    double score;
} Hit;

static int cmp_hits(const void *a, const void *b) {
    const Hit *ha = (const Hit *)a;
    const Hit *hb = (const Hit *)b;
    if (ha->score != hb->score) return (ha->score < hb->score) ? 1 : -1;
    if (ha->seq != hb->seq) return (ha->seq < hb->seq) ? 1 : -1;
    return strcmp(ha->id, hb->id);
}

static size_t pos_hash_idx(PosAcc *tab, size_t cap, int64_t pos) {
    uint64_t h = (uint64_t)pos * 11400714819323198485ULL;
    size_t idx = (size_t)(h & (cap - 1));
    while (tab[idx].used && tab[idx].pos != pos) idx = (idx + 1) & (cap - 1);
    return idx;
}

static void pos_tab_grow(PosAcc **tab, size_t *cap, size_t *count) {
    if ((*count + 1) * 2 <= *cap) return;
    size_t ncap = (*cap == 0) ? 1024 : (*cap * 2);
    PosAcc *nt = calloc(ncap, sizeof(PosAcc));
    if (!nt) return;
    for (size_t i = 0; i < *cap; i++) {
        if ((*tab)[i].used) {
            size_t ni = pos_hash_idx(nt, ncap, (*tab)[i].pos);
            nt[ni] = (*tab)[i];
        }
    }
    free(*tab); *tab = nt; *cap = ncap;
}

static int split_scopes(const char *scopes_nl, const char ***out_arr, size_t *out_n) {
    *out_arr = NULL; *out_n = 0;
    if (!scopes_nl || !scopes_nl[0]) return 0;
    size_t cap = 8, n = 0;
    const char **arr = malloc(cap * sizeof(char *));
    if (!arr) return 0;
    const char *p = scopes_nl;
    while (*p) {
        const char *sep = strchr(p, '\n');
        size_t len = sep ? (size_t)(sep - p) : strlen(p);
        if (len > 0) {
            int dup = 0;
            for (size_t i = 0; i < n; i++) {
                if (strlen(arr[i]) == len && strncmp(arr[i], p, len) == 0) { dup = 1; break; }
            }
            if (!dup) {
                char *copy = malloc(len + 1);
                memcpy(copy, p, len); copy[len] = '\0';
                if (n == cap) { cap *= 2; arr = realloc(arr, cap * sizeof(char *)); }
                arr[n++] = copy;
            }
        }
        if (!sep) break;
        p = sep + 1;
    }
    *out_arr = arr; *out_n = n;
    return (int)n;
}

static void free_scopes(const char **arr, size_t n) {
    for (size_t i = 0; i < n; i++) free((void *)arr[i]);
    free(arr);
}

static int rank_posting_indexed(sqlite3 *db, const char **scopes, size_t nscopes,
                                const char *query, int64_t limit,
                                Hit **out_hits, size_t *out_n, int *out_empty_terms) {
    *out_hits = NULL; *out_n = 0;
    if (out_empty_terms) *out_empty_terms = 0;
    if (nscopes == 0 || !query || !query[0]) {
        if (out_empty_terms) *out_empty_terms = 1;
        return RB_OK;
    }

    TermCount *q_all = NULL, *q_st_unused = NULL;
    size_t nqa = 0, nqs_u = 0;
    int qla = 0, qlk = 0;
    tokenize_counts(query, &q_all, &nqa, &q_st_unused, &nqs_u, &qla, &qlk);
    free(q_st_unused);
    if (nqa == 0) {
        free(q_all);
        if (out_empty_terms) *out_empty_terms = 1;
        return RB_OK;
    }
    int keep_stops = (qlk == 0);
    char q_exact[RB_MAX_QUERY_TERMS][128];
    char q_stem[RB_MAX_QUERY_TERMS][128];
    size_t nq = 0;
    for (size_t i = 0; i < nqa && nq < RB_MAX_QUERY_TERMS; i++) {
        if (!keep_stops && q_all[i].kept == 0) continue;
        snprintf(q_exact[nq], 128, "%s", q_all[i].term);
        stem_token(q_all[i].term, q_stem[nq], 128);
        nq++;
    }
    free(q_all);
    if (nq == 0) {
        if (out_empty_terms) *out_empty_terms = 1;
        return RB_OK;
    }

    SBuf ph; sb_init(&ph);
    for (size_t i = 0; i < nscopes; i++) {
        if (i > 0) sb_putc(&ph, ',');
        sb_putc(&ph, '?');
    }

    /* Check N and sum of lengths across unique readable scopes. */
    SBuf sql_stat; sb_init(&sql_stat);
    sb_puts(&sql_stat, "SELECT coalesce(sum(memories),0), coalesce(sum(length_all),0), coalesce(sum(length_kept),0) FROM term_scopes WHERE scope IN (");
    sb_puts(&sql_stat, ph.data); sb_putc(&sql_stat, ')');
    sqlite3_stmt *s = NULL;
    int64_t n_docs = 0, sum_all = 0, sum_kept = 0;
    if (sqlite3_prepare_v2(db, sql_stat.data, -1, &s, NULL) == SQLITE_OK) {
        for (size_t i = 0; i < nscopes; i++) sqlite3_bind_text(s, (int)(i + 1), scopes[i], -1, SQLITE_TRANSIENT);
        if (sqlite3_step(s) == SQLITE_ROW) {
            n_docs = sqlite3_column_int64(s, 0);
            sum_all = sqlite3_column_int64(s, 1);
            sum_kept = sqlite3_column_int64(s, 2);
        }
        sqlite3_finalize(s);
    }
    sb_free(&sql_stat);
    if (n_docs == 0) { sb_free(&ph); return RB_OK; }

    double avgdl = (double)(keep_stops ? sum_all : sum_kept) / (double)n_docs;
    if (avgdl <= 0.0) avgdl = 1.0;

    SBuf sql_post; sb_init(&sql_post);
    sb_puts(&sql_post, "SELECT position, count_all, count_kept FROM term_postings WHERE scope IN (");
    sb_puts(&sql_post, ph.data);
    sb_puts(&sql_post, ") AND form = ? AND term = ?");
    sqlite3_stmt *ps = NULL;
    if (sqlite3_prepare_v2(db, sql_post.data, -1, &ps, NULL) != SQLITE_OK) {
        sb_free(&sql_post); sb_free(&ph); return RB_ERR_SQLITE;
    }

    PosAcc *tab = calloc(1024, sizeof(PosAcc));
    size_t tcap = 1024, tcnt = 0;
    double idf_e[RB_MAX_QUERY_TERMS] = {0};
    double idf_s[RB_MAX_QUERY_TERMS] = {0};

    for (size_t t = 0; t < nq; t++) {
        for (int form = 0; form <= 1; form++) {
            sqlite3_reset(ps);
            for (size_t i = 0; i < nscopes; i++) sqlite3_bind_text(ps, (int)(i + 1), scopes[i], -1, SQLITE_TRANSIENT);
            sqlite3_bind_int(ps, (int)(nscopes + 1), form);
            sqlite3_bind_text(ps, (int)(nscopes + 2), form == 0 ? q_exact[t] : q_stem[t], -1, SQLITE_TRANSIENT);
            int64_t df = 0;
            while (sqlite3_step(ps) == SQLITE_ROW) {
                int64_t pos = sqlite3_column_int64(ps, 0);
                int f = keep_stops ? sqlite3_column_int(ps, 1) : sqlite3_column_int(ps, 2);
                if (f <= 0) continue;
                df++;
                pos_tab_grow(&tab, &tcap, &tcnt);
                size_t idx = pos_hash_idx(tab, tcap, pos);
                if (!tab[idx].used) { tab[idx].used = 1; tab[idx].pos = pos; tcnt++; }
                if (form == 0) tab[idx].ef[t] += f;
                else tab[idx].sf[t] += f;
            }
            double idf = log(1.0 + ((double)n_docs - (double)df + 0.5) / ((double)df + 0.5));
            if (form == 0) idf_e[t] = idf;
            else idf_s[t] = idf;
        }
    }
    sqlite3_finalize(ps);
    sb_free(&sql_post);
    sb_free(&ph);

    if (tcnt == 0) { free(tab); return RB_OK; }

    /* Score candidates using term_docs lengths only for matched positions! */
    sqlite3_stmt *ds = NULL;
    sqlite3_prepare_v2(db, "SELECT seq, length_all, length_kept FROM term_docs WHERE position = ?", -1, &ds, NULL);
    Hit *scored = calloc(tcnt, sizeof(Hit));
    size_t nsc = 0;
    for (size_t i = 0; i < tcap; i++) {
        if (!tab[i].used) continue;
        sqlite3_reset(ds);
        sqlite3_bind_int64(ds, 1, tab[i].pos);
        if (sqlite3_step(ds) != SQLITE_ROW) continue;
        int64_t seq = sqlite3_column_int64(ds, 0);
        double dl = (double)(keep_stops ? sqlite3_column_int(ds, 1) : sqlite3_column_int(ds, 2));
        double norm = RB_BM25_K1 * (1.0 - RB_BM25_B + (RB_BM25_B * dl) / avgdl);
        double score = 0.0;
        for (size_t t = 0; t < nq; t++) {
            if (tab[i].ef[t] > 0) {
                score += (idf_e[t] * (double)tab[i].ef[t] * (RB_BM25_K1 + 1.0)) / ((double)tab[i].ef[t] + norm);
            } else if (tab[i].sf[t] > 0) {
                score += RB_BM25_STEM_W * ((idf_s[t] * (double)tab[i].sf[t] * (RB_BM25_K1 + 1.0)) / ((double)tab[i].sf[t] + norm));
            }
        }
        if (score > 0.0) {
            scored[nsc].pos = tab[i].pos;
            scored[nsc].seq = seq;
            scored[nsc].score = score;
            nsc++;
        }
    }
    sqlite3_finalize(ds);
    free(tab);

    /* Fetch memory metadata & tie-break id ONLY for matched positive candidates. */
    sqlite3_stmt *ms = NULL;
    sqlite3_prepare_v2(db, "SELECT id, scope, revision_number, revised_at, provenance, text FROM memories WHERE position = ? AND status = 'live'", -1, &ms, NULL);
    size_t kept = 0;
    for (size_t i = 0; i < nsc; i++) {
        sqlite3_reset(ms);
        sqlite3_bind_int64(ms, 1, scored[i].pos);
        if (sqlite3_step(ms) != SQLITE_ROW) continue;
        Hit *h = &scored[kept++];
        h->pos = scored[i].pos;
        h->seq = scored[i].seq;
        h->score = scored[i].score;
        snprintf(h->id, sizeof(h->id), "%s", (const char *)sqlite3_column_text(ms, 0));
        snprintf(h->scope, sizeof(h->scope), "%s", (const char *)sqlite3_column_text(ms, 1));
        h->rev = sqlite3_column_int(ms, 2);
        h->at = sqlite3_column_int64(ms, 3);
        extract_trust((const char *)sqlite3_column_text(ms, 4), h->trust, sizeof(h->trust));
        snprintf(h->text, sizeof(h->text), "%s", (const char *)sqlite3_column_text(ms, 5));
    }
    sqlite3_finalize(ms);
    if (kept > 1) qsort(scored, kept, sizeof(Hit), cmp_hits);
    if (limit > 0 && kept > (size_t)limit) kept = (size_t)limit;
    *out_hits = scored;
    *out_n = kept;
    return RB_OK;
}

/* ---- Exported FFI functions ---- */

int64_t rb_sqlite_init_store(const char *path, char *out, size_t out_cap) {
    sqlite3 *db = NULL;
    int rc = open_hardened_db(path, 1, &db);
    if (rc != RB_OK) return write_err(out, out_cap, rc, "failed to init store");
    sqlite3_close(db);
    const char *ok = "{\"ok\":true,\"data\":{\"schemaVersion\":6}}";
    return write_out(out, out_cap, ok, strlen(ok));
}

int64_t rb_sqlite_check(const char *path, char *out, size_t out_cap) {
    sqlite3 *db = NULL;
    int rc = open_hardened_db(path, 0, &db);
    if (rc != RB_OK) return write_err(out, out_cap, rc, "failed to open store");
    int ver = 0; schema_version_of(db, &ver);
    int integrity_ok = 0, has_origin_idx = 0;
    int64_t live_count = 0, red = 0, scr = 0;
    sqlite3_stmt *st = NULL;
    if (sqlite3_prepare_v2(db, "PRAGMA integrity_check", -1, &st, NULL) == SQLITE_OK) {
        if (sqlite3_step(st) == SQLITE_ROW) {
            const char *txt = (const char *)sqlite3_column_text(st, 0);
            integrity_ok = (txt && strcmp(txt, "ok") == 0);
        }
        sqlite3_finalize(st);
    }
    if (sqlite3_prepare_v2(db, "SELECT 1 FROM sqlite_master WHERE type='index' AND name='memories_by_origin'", -1, &st, NULL) == SQLITE_OK) {
        has_origin_idx = (sqlite3_step(st) == SQLITE_ROW); sqlite3_finalize(st);
    }
    if (sqlite3_prepare_v2(db, "SELECT count(*) FROM memories WHERE status='live'", -1, &st, NULL) == SQLITE_OK) {
        if (sqlite3_step(st) == SQLITE_ROW) live_count = sqlite3_column_int64(st, 0);
        sqlite3_finalize(st);
    }
    if (sqlite3_prepare_v2(db, "SELECT redacted, scrubbed FROM wal_scrub WHERE id=1", -1, &st, NULL) == SQLITE_OK) {
        if (sqlite3_step(st) == SQLITE_ROW) { red = sqlite3_column_int64(st, 0); scr = sqlite3_column_int64(st, 1); }
        sqlite3_finalize(st);
    }
    sqlite3_close(db);
    char buf[512];
    int n = snprintf(buf, sizeof(buf),
        "{\"ok\":%s,\"data\":{\"integrity\":\"%s\",\"schemaVersion\":%d,\"memoriesByOrigin\":%s,\"liveMemories\":%lld,\"walScrubPending\":%s}}",
        (integrity_ok && ver == 6 && has_origin_idx) ? "true" : "false",
        integrity_ok ? "ok" : "corrupt", ver, has_origin_idx ? "true" : "false",
        (long long)live_count, (red > scr) ? "true" : "false");
    return write_out(out, out_cap, buf, (size_t)n);
}

int64_t rb_sqlite_note(const char *path, const char *scope, const char *text, const char *id,
                       const char *op_id, const char *principal_id, const char *agent,
                       const char *harness, const char *model, const char *host,
                       const char *trust, int64_t pinned, int64_t now_ms, char *out, size_t out_cap) {
    if (!path || !scope || !scope[0] || !text || !id || !id[0] || !op_id || !op_id[0])
        return write_err(out, out_cap, RB_ERR_ARG, "missing required argument");
    if (validate_guard_c(text) != RB_OK)
        return write_err(out, out_cap, RB_ERR_GUARD, "guard rejected memory text");
    sqlite3 *db = NULL;
    int rc = open_hardened_db(path, 0, &db);
    if (rc != RB_OK) return write_err(out, out_cap, rc, "failed to open store");
    int tx_rc = SQLITE_OK;
    for (int a = 0; a < 30; a++) {
        tx_rc = exec_sql(db, "BEGIN IMMEDIATE");
        if (tx_rc == SQLITE_OK || (tx_rc & 0xff) != SQLITE_BUSY) break;
        usleep(10000);
    }
    if (tx_rc != SQLITE_OK) { sqlite3_close(db); return write_err(out, out_cap, RB_ERR_BUSY, "busy"); }
    int64_t seq = 0;
    int64_t actual_at = now_ms;
    int replayed = 0;
    char actual_id[132] = {0};
    rc = db_note_in_tx(db, scope, text, id, op_id, principal_id, agent, harness, model, host, trust,
                       pinned ? 1 : 0, now_ms, NULL, 0, actual_id, sizeof(actual_id), &actual_at, &seq, &replayed);
    if (rc != RB_OK || exec_sql(db, "COMMIT") != SQLITE_OK) {
        exec_sql(db, "ROLLBACK"); sqlite3_close(db);
        const char *msg = (rc == RB_ERR_CONFLICT) ? "op-id conflict" : "note commit failed";
        return write_err(out, out_cap, rc != RB_OK ? rc : RB_ERR_SQLITE, msg);
    }
    sqlite3_close(db);
    SBuf res; sb_init(&res);
    char sb[32], mb[32]; snprintf(sb, sizeof(sb), "%lld", (long long)seq); snprintf(mb, sizeof(mb), "%lld", (long long)actual_at);
    sb_puts(&res, "{\"ok\":true,\"data\":{\"memory\":{\"id\":\""); sb_json_esc(&res, actual_id);
    sb_puts(&res, "\",\"scope\":\""); sb_json_esc(&res, scope);
    sb_puts(&res, "\",\"seq\":"); sb_puts(&res, sb);
    sb_puts(&res, pinned ? ",\"pinned\":true,\"notedAt\":" : ",\"pinned\":false,\"notedAt\":"); sb_puts(&res, mb);
    sb_puts(&res, replayed ? ",\"status\":\"live\"},\"replayed\":true}}" : ",\"status\":\"live\"}}}");
    int64_t w = write_out(out, out_cap, res.data, res.len);
    sb_free(&res);
    return w;
}

static int run_wal_checkpoint_truncate(sqlite3 *db) {
    sqlite3_stmt *s = NULL;
    int busy = 1;
    for (int a = 0; a < 25; a++) {
        if (sqlite3_prepare_v2(db, "PRAGMA wal_checkpoint(TRUNCATE)", -1, &s, NULL) != SQLITE_OK) return RB_ERR_SQLITE;
        if (sqlite3_step(s) == SQLITE_ROW) busy = sqlite3_column_int(s, 0);
        sqlite3_finalize(s);
        if (busy == 0) return RB_OK;
        usleep(20000);
    }
    return RB_ERR_BUSY;
}

int64_t rb_sqlite_redact(const char *path, const char *scope, const char *memory_id,
                         const char *principal_id, char *out, size_t out_cap) {
    sqlite3 *db = NULL;
    int rc = open_hardened_db(path, 0, &db);
    if (rc != RB_OK) return write_err(out, out_cap, rc, "failed to open store");
    if (exec_sql(db, "BEGIN IMMEDIATE") != SQLITE_OK) { sqlite3_close(db); return write_err(out, out_cap, RB_ERR_BUSY, "busy"); }
    int64_t rseq = 0;
    rc = db_redact_in_tx(db, scope, memory_id, principal_id, &rseq);
    if (rc != RB_OK || exec_sql(db, "COMMIT") != SQLITE_OK) {
        exec_sql(db, "ROLLBACK"); sqlite3_close(db);
        return write_err(out, out_cap, rc != RB_OK ? rc : RB_ERR_SQLITE, "redact failed");
    }
    sqlite3_stmt *s = NULL; int64_t red_before = 0;
    if (sqlite3_prepare_v2(db, "SELECT redacted FROM wal_scrub WHERE id = 1", -1, &s, NULL) == SQLITE_OK) {
        if (sqlite3_step(s) == SQLITE_ROW) red_before = sqlite3_column_int64(s, 0);
        sqlite3_finalize(s);
    }
    if (sqlite3_prepare_v2(db, "PRAGMA data_version", -1, &s, NULL) == SQLITE_OK) {
        sqlite3_step(s); sqlite3_finalize(s);
    }
    if (run_wal_checkpoint_truncate(db) == RB_OK) {
        if (sqlite3_prepare_v2(db, "UPDATE wal_scrub SET scrubbed = max(scrubbed, ?) WHERE id = 1", -1, &s, NULL) == SQLITE_OK) {
            sqlite3_bind_int64(s, 1, red_before); sqlite3_step(s); sqlite3_finalize(s);
        }
        run_wal_checkpoint_truncate(db);
    }
    size_t plen = strlen(path);
    char *tmp_path = malloc(plen + 32), *wal_path = malloc(plen + 16), *shm_path = malloc(plen + 16);
    int swapped = 0;
    if (tmp_path && wal_path && shm_path) {
        snprintf(tmp_path, plen + 32, "%s.vacuum.%d", path, (int)getpid());
        snprintf(wal_path, plen + 16, "%s-wal", path);
        snprintf(shm_path, plen + 16, "%s-shm", path);
        unlink(tmp_path);
        mode_t old_mask = umask(0077);
        int vrc = SQLITE_ERROR;
        if (sqlite3_prepare_v2(db, "VACUUM INTO ?", -1, &s, NULL) == SQLITE_OK) {
            sqlite3_bind_text(s, 1, tmp_path, -1, SQLITE_TRANSIENT);
            vrc = sqlite3_step(s); sqlite3_finalize(s);
        }
        umask(old_mask);
        if (vrc == SQLITE_DONE) {
            chmod(tmp_path, 0600);
            sqlite3_close(db); db = NULL;
            unlink(wal_path); unlink(shm_path);
            if (rename(tmp_path, path) == 0) { chmod(path, 0600); swapped = 1; }
            else unlink(tmp_path);
        } else {
            unlink(tmp_path);
        }
    }
    free(tmp_path); free(wal_path); free(shm_path);
    if (db) sqlite3_close(db);
    char buf[512];
    int n = snprintf(buf, sizeof(buf), "{\"ok\":true,\"data\":{\"tombstone\":{\"id\":\"%s\",\"scope\":\"%s\",\"seq\":%lld,\"status\":\"redacted\"},\"vacuumSwapped\":%s}}",
        memory_id, scope, (long long)rseq, swapped ? "true" : "false");
    return write_out(out, out_cap, buf, (size_t)n);
}

int64_t rb_sqlite_retract(const char *path, const char *scope, const char *memory_id,
                          const char *principal_id, const char *caller_trust, char *out, size_t out_cap) {
    sqlite3 *db = NULL;
    int rc = open_hardened_db(path, 0, &db);
    if (rc != RB_OK) return write_err(out, out_cap, rc, "failed to open store");
    if (exec_sql(db, "BEGIN IMMEDIATE") != SQLITE_OK) { sqlite3_close(db); return write_err(out, out_cap, RB_ERR_BUSY, "busy"); }
    rc = db_retract_in_tx(db, scope, memory_id, principal_id, caller_trust);
    if (rc != RB_OK || exec_sql(db, "COMMIT") != SQLITE_OK) {
        exec_sql(db, "ROLLBACK"); sqlite3_close(db);
        const char *msg = (rc == RB_ERR_SECURITY) ? "trust ceiling denied" : "retract failed";
        return write_err(out, out_cap, rc != RB_OK ? rc : RB_ERR_SQLITE, msg);
    }
    sqlite3_close(db);
    char buf[256];
    int n = snprintf(buf, sizeof(buf), "{\"ok\":true,\"data\":{\"id\":\"%s\",\"status\":\"retracted\"}}", memory_id);
    return write_out(out, out_cap, buf, (size_t)n);
}

int64_t rb_sqlite_supersede(const char *path, const char *scope, const char *target_id,
                            const char *new_id, const char *text, const char *op_id,
                            const char *principal_id, const char *trust, int64_t now_ms,
                            char *out, size_t out_cap) {
    if (validate_guard_c(text) != RB_OK) return write_err(out, out_cap, RB_ERR_GUARD, "guard rejected");
    sqlite3 *db = NULL;
    int rc = open_hardened_db(path, 0, &db);
    if (rc != RB_OK) return write_err(out, out_cap, rc, "failed to open store");
    if (exec_sql(db, "BEGIN IMMEDIATE") != SQLITE_OK) { sqlite3_close(db); return write_err(out, out_cap, RB_ERR_BUSY, "busy"); }
    int64_t seq = 0;
    int64_t actual_at = now_ms;
    int replayed = 0;
    char actual_id[132] = {0};
    rc = db_supersede_in_tx(db, scope, target_id, new_id, text, op_id, principal_id, "blood", "cli", "local", "localhost", trust, 0, now_ms,
                            actual_id, sizeof(actual_id), &actual_at, &seq, &replayed);
    if (rc != RB_OK || exec_sql(db, "COMMIT") != SQLITE_OK) {
        exec_sql(db, "ROLLBACK"); sqlite3_close(db);
        const char *msg = (rc == RB_ERR_CONFLICT) ? "op-id conflict"
                        : (rc == RB_ERR_SECURITY) ? "trust ceiling denied"
                        : (rc == RB_ERR_ARG) ? "cannot supersede summary"
                        : "supersede failed";
        return write_err(out, out_cap, rc != RB_OK ? rc : RB_ERR_SQLITE, msg);
    }
    sqlite3_close(db);
    SBuf res; sb_init(&res);
    char sb[32]; snprintf(sb, sizeof(sb), "%lld", (long long)seq);
    sb_puts(&res, "{\"ok\":true,\"data\":{\"superseded\":\""); sb_json_esc(&res, target_id);
    sb_puts(&res, "\",\"memory\":{\"id\":\""); sb_json_esc(&res, actual_id);
    sb_puts(&res, "\",\"seq\":"); sb_puts(&res, sb);
    sb_puts(&res, replayed ? ",\"status\":\"live\"},\"replayed\":true}}" : ",\"status\":\"live\"}}}");
    int64_t w = write_out(out, out_cap, res.data, res.len);
    sb_free(&res);
    return w;
}

static void render_hits_xml(const char *kind, Hit *hits, size_t nhits, int64_t budget_bytes, SBuf *xml) {
    SBuf open_tag, close_tag;
    sb_init(&open_tag); sb_init(&close_tag);
    sb_puts(&open_tag, "<"); sb_puts(&open_tag, kind); sb_puts(&open_tag, ">\n");
    sb_puts(&close_tag, "</"); sb_puts(&close_tag, kind); sb_puts(&close_tag, ">");
    size_t overhead = open_tag.len + close_tag.len;
    if (budget_bytes > 0 && overhead > (size_t)budget_bytes) {
        sb_free(&open_tag); sb_free(&close_tag); return;
    }
    sb_puts(xml, open_tag.data);
    for (size_t i = 0; i < nhits; i++) {
        char iso[40]; format_iso_ms(hits[i].at, iso, sizeof(iso));
        SBuf line; sb_init(&line);
        sb_puts(&line, "<memory id=\""); sb_xml_esc(&line, hits[i].id);
        sb_puts(&line, "\" scope=\""); sb_xml_esc(&line, hits[i].scope);
        char rbuf[16]; snprintf(rbuf, sizeof(rbuf), "%d", hits[i].rev);
        sb_puts(&line, "\" rev=\""); sb_puts(&line, rbuf);
        sb_puts(&line, "\" at=\""); sb_puts(&line, iso);
        sb_puts(&line, "\" trust=\""); sb_puts(&line, hits[i].trust);
        sb_puts(&line, "\">"); sb_xml_esc(&line, hits[i].text);
        sb_puts(&line, "</memory>\n");
        if (budget_bytes <= 0 || xml->len + line.len + close_tag.len <= (size_t)budget_bytes) {
            sb_puts(xml, line.data);
        }
        sb_free(&line);
    }
    sb_puts(xml, close_tag.data);
    sb_free(&open_tag); sb_free(&close_tag);
}

int64_t rb_sqlite_find(const char *path, const char *scope, const char *query,
                       int64_t limit, char *out, size_t out_cap) {
    if (!path || !scope || !query) return write_err(out, out_cap, RB_ERR_ARG, "missing args");
    if (limit <= 0) limit = 10;
    if (limit > 100) limit = 100;
    sqlite3 *db = NULL;
    int rc = open_hardened_db(path, 0, &db);
    if (rc != RB_OK) return write_err(out, out_cap, rc, "failed to open store");
    exec_sql(db, "BEGIN");
    const char **scopes = NULL; size_t nscopes = 0;
    split_scopes(scope, &scopes, &nscopes);

    /* Exact-ID fast path */
    Hit exact; int got_exact = 0;
    if (query[0] && !strchr(query, ' ') && strlen(query) <= 128) {
        sqlite3_stmt *es = NULL;
        if (sqlite3_prepare_v2(db, "SELECT position, seq, id, scope, revision_number, revised_at, provenance, text FROM memories WHERE id = ? AND status = 'live'", -1, &es, NULL) == SQLITE_OK) {
            sqlite3_bind_text(es, 1, query, -1, SQLITE_TRANSIENT);
            if (sqlite3_step(es) == SQLITE_ROW) {
                const char *sc = (const char *)sqlite3_column_text(es, 3);
                for (size_t i = 0; i < nscopes; i++) {
                    if (sc && strcmp(scopes[i], sc) == 0) {
                        exact.pos = sqlite3_column_int64(es, 0);
                        exact.seq = sqlite3_column_int64(es, 1);
                        snprintf(exact.id, sizeof(exact.id), "%s", (const char *)sqlite3_column_text(es, 2));
                        snprintf(exact.scope, sizeof(exact.scope), "%s", sc);
                        exact.rev = sqlite3_column_int(es, 4);
                        exact.at = sqlite3_column_int64(es, 5);
                        extract_trust((const char *)sqlite3_column_text(es, 6), exact.trust, sizeof(exact.trust));
                        snprintf(exact.text, sizeof(exact.text), "%s", (const char *)sqlite3_column_text(es, 7));
                        exact.score = 1e9;
                        got_exact = 1;
                        break;
                    }
                }
            }
            sqlite3_finalize(es);
        }
    }

    Hit *hits = NULL; size_t nhits = 0; int empty_terms = 0;
    if (got_exact) {
        hits = malloc(sizeof(Hit)); hits[0] = exact; nhits = 1;
    } else {
        rank_posting_indexed(db, scopes, nscopes, query, limit, &hits, &nhits, &empty_terms);
    }
    exec_sql(db, "COMMIT");
    free_scopes(scopes, nscopes);
    sqlite3_close(db);

    SBuf xml; sb_init(&xml);
    render_hits_xml("find", hits, nhits, 0, &xml);
    free(hits);

    SBuf res; sb_init(&res);
    sb_puts(&res, "{\"ok\":true,\"data\":{\"text\":\"");
    sb_json_esc(&res, xml.data ? xml.data : "<find>\n</find>");
    if (empty_terms) sb_puts(&res, "\",\"emptyQueryTerms\":true}}");
    else sb_puts(&res, "\"}}");
    sb_free(&xml);
    int64_t w = write_out(out, out_cap, res.data, res.len);
    sb_free(&res);
    return w;
}

int64_t rb_sqlite_brief(const char *path, const char *scope, const char *topic,
                        int64_t budget_bytes, char *out, size_t out_cap) {
    if (budget_bytes <= 0) budget_bytes = 9500;
    sqlite3 *db = NULL;
    int rc = open_hardened_db(path, 0, &db);
    if (rc != RB_OK) return write_err(out, out_cap, rc, "failed to open store");
    exec_sql(db, "BEGIN");
    const char **scopes = NULL; size_t nscopes = 0;
    split_scopes(scope, &scopes, &nscopes);
    Hit *hits = NULL; size_t nhits = 0; int empty_terms = 0;
    rank_posting_indexed(db, scopes, nscopes, topic, 50, &hits, &nhits, &empty_terms);
    exec_sql(db, "COMMIT");
    free_scopes(scopes, nscopes);
    sqlite3_close(db);

    SBuf xml; sb_init(&xml);
    render_hits_xml("brief", hits, nhits, budget_bytes, &xml);
    free(hits);
    SBuf res; sb_init(&res);
    sb_puts(&res, "{\"ok\":true,\"data\":{\"text\":\"");
    sb_json_esc(&res, xml.data ? xml.data : "");
    if (empty_terms) sb_puts(&res, "\",\"emptyQueryTerms\":true}}");
    else sb_puts(&res, "\"}}");
    sb_free(&xml);
    int64_t w = write_out(out, out_cap, res.data, res.len);
    sb_free(&res);
    return w;
}

static void build_wake(sqlite3 *db, const char *scope, int64_t budget_bytes, SBuf *xml, SBuf *pinned_json) {
    sb_init(xml);
    if (pinned_json) { sb_init(pinned_json); sb_putc(pinned_json, '['); }
    const size_t overhead = strlen("<wake>\n</wake>");
    if (budget_bytes <= 0 || (size_t)budget_bytes < overhead) {
        if (pinned_json) sb_putc(pinned_json, ']');
        return;
    }
    sb_puts(xml, "<wake>\n");
    sqlite3_stmt *s = NULL;
    int in_pinned_prefix = 1, pinned_cnt = 0;
    if (sqlite3_prepare_v2(
            db,
            "SELECT id, scope, revision_number, revised_at, provenance, text, pinned "
            "FROM memories WHERE scope = ? AND status = 'live' "
            "ORDER BY "
            "  CASE WHEN pinned = 1 AND provenance NOT LIKE '%\"trust\":\"untrusted\"%' THEN 0 "
            "       WHEN provenance NOT LIKE '%\"trust\":\"untrusted\"%' THEN 1 ELSE 2 END ASC, "
            "  seq DESC, id ASC",
            -1, &s, NULL) == SQLITE_OK) {
        sqlite3_bind_text(s, 1, scope, -1, SQLITE_TRANSIENT);
        while (sqlite3_step(s) == SQLITE_ROW) {
            const char *id = (const char *)sqlite3_column_text(s, 0);
            const char *sc = (const char *)sqlite3_column_text(s, 1);
            int rev = sqlite3_column_int(s, 2);
            int64_t at = sqlite3_column_int64(s, 3);
            const char *prov = (const char *)sqlite3_column_text(s, 4);
            const char *txt = (const char *)sqlite3_column_text(s, 5);
            int pinned = sqlite3_column_int(s, 6);
            char trust[16]; extract_trust(prov, trust, sizeof(trust));
            int is_eff_pinned = (pinned == 1 && strcmp(trust, "untrusted") != 0);
            char iso[40]; format_iso_ms(at, iso, sizeof(iso));
            SBuf line; sb_init(&line);
            sb_puts(&line, "<memory id=\""); sb_xml_esc(&line, id);
            sb_puts(&line, "\" scope=\""); sb_xml_esc(&line, sc);
            char rb[16]; snprintf(rb, sizeof(rb), "%d", rev);
            sb_puts(&line, "\" rev=\""); sb_puts(&line, rb);
            sb_puts(&line, "\" at=\""); sb_puts(&line, iso);
            sb_puts(&line, "\" trust=\""); sb_puts(&line, trust);
            sb_puts(&line, "\">"); sb_xml_esc(&line, txt);
            sb_puts(&line, "</memory>\n");
            if (xml->len + line.len + strlen("</wake>") <= (size_t)budget_bytes) {
                sb_puts(xml, line.data);
                if (in_pinned_prefix && is_eff_pinned && pinned_json) {
                    if (pinned_cnt > 0) sb_putc(pinned_json, ',');
                    sb_putc(pinned_json, '"'); sb_json_esc(pinned_json, id); sb_putc(pinned_json, '"');
                    pinned_cnt++;
                } else {
                    in_pinned_prefix = 0;
                }
            } else {
                in_pinned_prefix = 0;
                SBuf idx; sb_init(&idx);
                sb_puts(&idx, "<index id=\""); sb_xml_esc(&idx, id); sb_puts(&idx, "\"/>\n");
                if (xml->len + idx.len + strlen("</wake>") <= (size_t)budget_bytes) {
                    sb_puts(xml, idx.data);
                }
                sb_free(&idx);
            }
            sb_free(&line);
        }
        sqlite3_finalize(s);
    }
    sb_puts(xml, "</wake>");
    if (pinned_json) sb_putc(pinned_json, ']');
}

int64_t rb_sqlite_wake(const char *path, const char *scope, int64_t budget_bytes,
                       char *out, size_t out_cap) {
    if (budget_bytes <= 0) budget_bytes = 9500;
    sqlite3 *db = NULL;
    int rc = open_hardened_db(path, 0, &db);
    if (rc != RB_OK) return write_err(out, out_cap, rc, "failed to open store");
    exec_sql(db, "BEGIN");
    SBuf xml;
    build_wake(db, scope, budget_bytes, &xml, NULL);
    exec_sql(db, "COMMIT");
    sqlite3_close(db);
    SBuf res; sb_init(&res);
    sb_puts(&res, "{\"ok\":true,\"data\":{\"text\":\"");
    sb_json_esc(&res, xml.data ? xml.data : "");
    sb_puts(&res, "\"}}");
    sb_free(&xml);
    int64_t w = write_out(out, out_cap, res.data, res.len);
    sb_free(&res);
    return w;
}

int64_t rb_sqlite_zoom(const char *path, const char *scope, const char *memory_id,
                       int64_t live_only, char *out, size_t out_cap) {
    sqlite3 *db = NULL;
    int rc = open_hardened_db(path, 0, &db);
    if (rc != RB_OK) return write_err(out, out_cap, rc, "failed to open store");
    sqlite3_stmt *s = NULL;
    SBuf res; sb_init(&res);
    int found = 0;
    const char *sql = live_only
        ? "SELECT id, scope, seq, pinned, revision_number, revised_at, provenance, text, status FROM memories WHERE id = ? AND scope = ? AND status = 'live'"
        : "SELECT id, scope, seq, pinned, revision_number, revised_at, provenance, text, status FROM memories WHERE id = ? AND scope = ?";
    if (sqlite3_prepare_v2(db, sql, -1, &s, NULL) == SQLITE_OK) {
        sqlite3_bind_text(s, 1, memory_id, -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(s, 2, scope, -1, SQLITE_TRANSIENT);
        if (sqlite3_step(s) == SQLITE_ROW) {
            char trust[16]; extract_trust((const char *)sqlite3_column_text(s, 6), trust, sizeof(trust));
            char num[64];
            sb_puts(&res, "{\"ok\":true,\"data\":{\"memory\":{\"id\":\""); sb_json_esc(&res, (const char *)sqlite3_column_text(s, 0));
            sb_puts(&res, "\",\"scope\":\""); sb_json_esc(&res, (const char *)sqlite3_column_text(s, 1));
            snprintf(num, sizeof(num), "%lld", (long long)sqlite3_column_int64(s, 2));
            sb_puts(&res, "\",\"seq\":"); sb_puts(&res, num);
            sb_puts(&res, sqlite3_column_int(s, 3) ? ",\"pinned\":true" : ",\"pinned\":false");
            snprintf(num, sizeof(num), "%d", sqlite3_column_int(s, 4));
            sb_puts(&res, ",\"rev\":"); sb_puts(&res, num);
            snprintf(num, sizeof(num), "%lld", (long long)sqlite3_column_int64(s, 5));
            sb_puts(&res, ",\"at\":"); sb_puts(&res, num);
            sb_puts(&res, ",\"trust\":\""); sb_puts(&res, trust);
            sb_puts(&res, "\",\"status\":\""); sb_json_esc(&res, (const char *)sqlite3_column_text(s, 8));
            sb_puts(&res, "\",\"text\":\""); sb_json_esc(&res, (const char *)sqlite3_column_text(s, 7));
            sb_puts(&res, "\"}}}");
            found = 1;
        }
        sqlite3_finalize(s);
    }
    sqlite3_close(db);
    if (!found) { sb_free(&res); return write_err(out, out_cap, RB_ERR_NOT_FOUND, "not-found"); }
    int64_t w = write_out(out, out_cap, res.data, res.len);
    sb_free(&res);
    return w;
}

int64_t rb_sqlite_recall(const char *path, const char *scope, int64_t limit, char *out, size_t out_cap) {
    if (limit <= 0) limit = 20;
    sqlite3 *db = NULL;
    int rc = open_hardened_db(path, 0, &db);
    if (rc != RB_OK) return write_err(out, out_cap, rc, "failed to open store");
    SBuf res; sb_init(&res);
    sb_puts(&res, "{\"ok\":true,\"data\":{\"memories\":[");
    sqlite3_stmt *s = NULL; int first = 1;
    if (sqlite3_prepare_v2(db, "SELECT id, scope, seq, text, status FROM memories WHERE scope = ? AND status = 'live' ORDER BY position DESC LIMIT ?", -1, &s, NULL) == SQLITE_OK) {
        sqlite3_bind_text(s, 1, scope, -1, SQLITE_TRANSIENT);
        sqlite3_bind_int64(s, 2, limit);
        while (sqlite3_step(s) == SQLITE_ROW) {
            if (!first) sb_putc(&res, ',');
            first = 0;
            char seqb[32]; snprintf(seqb, sizeof(seqb), "%lld", (long long)sqlite3_column_int64(s, 2));
            sb_puts(&res, "{\"id\":\""); sb_json_esc(&res, (const char *)sqlite3_column_text(s, 0));
            sb_puts(&res, "\",\"scope\":\""); sb_json_esc(&res, (const char *)sqlite3_column_text(s, 1));
            sb_puts(&res, "\",\"seq\":"); sb_puts(&res, seqb);
            sb_puts(&res, ",\"status\":\""); sb_json_esc(&res, (const char *)sqlite3_column_text(s, 4));
            sb_puts(&res, "\",\"text\":\""); sb_json_esc(&res, (const char *)sqlite3_column_text(s, 3));
            sb_puts(&res, "\"}");
        }
        sqlite3_finalize(s);
    }
    sqlite3_close(db);
    sb_puts(&res, "]}}");
    int64_t w = write_out(out, out_cap, res.data, res.len);
    sb_free(&res);
    return w;
}

int64_t rb_sqlite_audit(const char *path, const char *scope, char *out, size_t out_cap) {
    sqlite3 *db = NULL;
    int rc = open_hardened_db(path, 0, &db);
    if (rc != RB_OK) return write_err(out, out_cap, rc, "failed to open store");
    int64_t red = 0, scr = 0, live = 0, bad_sup = 0;
    sqlite3_stmt *s = NULL;
    if (sqlite3_prepare_v2(db, "SELECT redacted, scrubbed FROM wal_scrub WHERE id=1", -1, &s, NULL) == SQLITE_OK) {
        if (sqlite3_step(s) == SQLITE_ROW) { red = sqlite3_column_int64(s, 0); scr = sqlite3_column_int64(s, 1); }
        sqlite3_finalize(s);
    }
    if (sqlite3_prepare_v2(db, "SELECT count(*) FROM memories WHERE scope=? AND status='live'", -1, &s, NULL) == SQLITE_OK) {
        sqlite3_bind_text(s, 1, scope, -1, SQLITE_TRANSIENT);
        if (sqlite3_step(s) == SQLITE_ROW) live = sqlite3_column_int64(s, 0);
        sqlite3_finalize(s);
    }
    if (sqlite3_prepare_v2(db, "SELECT count(*) FROM memories m WHERE m.scope=? AND m.status='superseded' AND (m.superseded_by IS NULL OR NOT EXISTS (SELECT 1 FROM memories t WHERE t.id=m.superseded_by))", -1, &s, NULL) == SQLITE_OK) {
        sqlite3_bind_text(s, 1, scope, -1, SQLITE_TRANSIENT);
        if (sqlite3_step(s) == SQLITE_ROW) bad_sup = sqlite3_column_int64(s, 0);
        sqlite3_finalize(s);
    }
    sqlite3_close(db);
    char buf[512];
    int n = snprintf(buf, sizeof(buf),
        "{\"ok\":true,\"data\":{\"scope\":\"%s\",\"live\":%lld,\"pendingErasure\":%s,\"missingSupersedeTargets\":%lld}}",
        scope, (long long)live, (red > scr) ? "true" : "false", (long long)bad_sup);
    return write_out(out, out_cap, buf, (size_t)n);
}

int64_t rb_sqlite_export_stdio(const char *path, const char *scope, char *err_out, size_t err_cap) {
    if (!path || !scope || !scope[0]) return write_err(err_out, err_cap, RB_ERR_ARG, "missing args");
    sqlite3 *db = NULL;
    int rc = open_hardened_db(path, 0, &db);
    if (rc != RB_OK) return write_err(err_out, err_cap, rc, "failed to open store");

    if (exec_sql(db, "BEGIN") != SQLITE_OK) {
        sqlite3_close(db);
        return write_err(err_out, err_cap, RB_ERR_BUSY, "export snapshot begin failed");
    }

    int has_promote = 0;
    sqlite3_stmt *s = NULL;
    if (sqlite3_prepare_v2(db, "SELECT 1 FROM events WHERE scope = ? AND kind = 'promote' LIMIT 1", -1, &s, NULL) != SQLITE_OK) {
        exec_sql(db, "ROLLBACK");
        sqlite3_close(db);
        return write_err(err_out, err_cap, RB_ERR_SQLITE, "export format check failed");
    }
    sqlite3_bind_text(s, 1, scope, -1, SQLITE_TRANSIENT);
    int hstep = sqlite3_step(s);
    has_promote = (hstep == SQLITE_ROW);
    sqlite3_finalize(s);
    if (hstep != SQLITE_ROW && hstep != SQLITE_DONE) {
        exec_sql(db, "ROLLBACK");
        sqlite3_close(db);
        return write_err(err_out, err_cap, RB_ERR_SQLITE, "export format query failed");
    }

    SBuf hdr; sb_init(&hdr);
    sb_puts(&hdr, has_promote ? "{\"export\":\"relembra\",\"format\":2,\"relembra\":\"0.1.0\",\"scopes\":[\"" : "{\"export\":\"relembra\",\"format\":1,\"relembra\":\"0.1.0\",\"scopes\":[\"");
    sb_json_esc(&hdr, scope);
    sb_puts(&hdr, "\"]}\n");
    if (fwrite(hdr.data, 1, hdr.len, stdout) != hdr.len || ferror(stdout)) {
        sb_free(&hdr);
        exec_sql(db, "ROLLBACK");
        sqlite3_close(db);
        return write_err(err_out, err_cap, RB_ERR_IO, "export stdout write failed");
    }
    sb_free(&hdr);

    if (sqlite3_prepare_v2(db, "SELECT seq, body FROM events WHERE scope = ? ORDER BY seq ASC", -1, &s, NULL) != SQLITE_OK) {
        exec_sql(db, "ROLLBACK");
        sqlite3_close(db);
        return write_err(err_out, err_cap, RB_ERR_SQLITE, "export query failed");
    }
    sqlite3_bind_text(s, 1, scope, -1, SQLITE_TRANSIENT);
    int io_err = 0;
    int step;
    while ((step = sqlite3_step(s)) == SQLITE_ROW) {
        int64_t seq = sqlite3_column_int64(s, 0);
        const char *body = (const char *)sqlite3_column_text(s, 1);
        if (!body) continue;
        const char *p = body;
        JVal *parsed = j_parse_val(&p, 0);
        int has_seq = (parsed && parsed->kind == J_OBJ && j_get(parsed, "seq") != NULL);
        j_free(parsed);
        if (!has_seq && body[0] == '{') {
            char prefix[48];
            const char *rest = body + 1;
            while (*rest == ' ' || *rest == '\t' || *rest == '\r' || *rest == '\n') rest++;
            int pn = snprintf(prefix, sizeof(prefix), *rest == '}' ? "{\"seq\":%lld" : "{\"seq\":%lld,", (long long)seq);
            size_t rlen = strlen(body + 1);
            if (fwrite(prefix, 1, (size_t)pn, stdout) != (size_t)pn ||
                fwrite(body + 1, 1, rlen, stdout) != rlen ||
                fputc('\n', stdout) == EOF) {
                io_err = 1;
                break;
            }
        } else {
            size_t blen = strlen(body);
            if (fwrite(body, 1, blen, stdout) != blen || fputc('\n', stdout) == EOF) {
                io_err = 1;
                break;
            }
        }
    }
    sqlite3_finalize(s);
    int tx_ok = (step == SQLITE_DONE && !io_err);
    if (tx_ok) {
        if (exec_sql(db, "COMMIT") != SQLITE_OK) {
            exec_sql(db, "ROLLBACK");
            sqlite3_close(db);
            return write_err(err_out, err_cap, RB_ERR_SQLITE, "export snapshot commit failed");
        }
    } else {
        exec_sql(db, "ROLLBACK");
    }
    sqlite3_close(db);
    if (step != SQLITE_DONE && !io_err) {
        return write_err(err_out, err_cap, RB_ERR_SQLITE, "export iteration failed");
    }
    if (io_err || fflush(stdout) != 0 || ferror(stdout)) {
        return write_err(err_out, err_cap, RB_ERR_IO, "export stdout flush failed");
    }
    return RB_OK;
}

/* Benchmark helper: opens once, warms 5x, times N posting-list find calls. */
int64_t rb_sqlite_bench_find(const char *path, const char *scope, const char *query,
                             int64_t runs, char *out, size_t out_cap) {
    if (runs <= 0) runs = 50;
    sqlite3 *db = NULL;
    int rc = open_hardened_db(path, 0, &db);
    if (rc != RB_OK) return write_err(out, out_cap, rc, "open failed");
    const char **scopes = NULL; size_t nscopes = 0;
    split_scopes(scope, &scopes, &nscopes);
    for (int i = 0; i < 5; i++) {
        Hit *h = NULL; size_t n = 0;
        rank_posting_indexed(db, scopes, nscopes, query, 10, &h, &n, NULL);
        free(h);
    }
    double *ms = calloc((size_t)runs, sizeof(double));
    size_t last_n = 0;
    for (int64_t i = 0; i < runs; i++) {
        struct timeval t0, t1;
        gettimeofday(&t0, NULL);
        Hit *h = NULL; size_t n = 0;
        rank_posting_indexed(db, scopes, nscopes, query, 10, &h, &n, NULL);
        gettimeofday(&t1, NULL);
        last_n = n;
        free(h);
        ms[i] = (double)(t1.tv_sec - t0.tv_sec) * 1000.0 + (double)(t1.tv_usec - t0.tv_usec) / 1000.0;
    }
    free_scopes(scopes, nscopes);
    sqlite3_close(db);
    /* Sort timings */
    for (int64_t i = 0; i < runs; i++) {
        for (int64_t j = i + 1; j < runs; j++) {
            if (ms[j] < ms[i]) { double tmp = ms[i]; ms[i] = ms[j]; ms[j] = tmp; }
        }
    }
    int64_t p95i = (int64_t)((double)(runs - 1) * 0.95);
    char buf[256];
    int n = snprintf(buf, sizeof(buf),
        "{\"ok\":true,\"runs\":%lld,\"hits\":%zu,\"minMs\":%.3f,\"medianMs\":%.3f,\"p95Ms\":%.3f,\"maxMs\":%.3f}",
        (long long)runs, last_n, ms[0], ms[runs / 2], ms[p95i], ms[runs - 1]);
    free(ms);
    return write_out(out, out_cap, buf, (size_t)n);
}

/* ---- eval/PROTOCOL.md v1 stdio server ---- */

static void cleanup_eval_dir(sqlite3 **db, char *dir_buf, char *db_buf) {
    if (*db) { sqlite3_close(*db); *db = NULL; }
    if (db_buf[0]) {
        char side[512];
        unlink(db_buf);
        snprintf(side, sizeof(side), "%s-wal", db_buf); unlink(side);
        snprintf(side, sizeof(side), "%s-shm", db_buf); unlink(side);
        db_buf[0] = '\0';
    }
    if (dir_buf[0]) { rmdir(dir_buf); dir_buf[0] = '\0'; }
}

static void eval_reply_err(const char *id, const char *code, const char *msg) {
    SBuf b; sb_init(&b);
    sb_puts(&b, "{\"id\":\""); sb_json_esc(&b, id ? id : "");
    sb_puts(&b, "\",\"ok\":false,\"error\":{\"code\":\""); sb_json_esc(&b, code);
    sb_puts(&b, "\",\"message\":\""); sb_json_esc(&b, msg);
    sb_puts(&b, "\"}}\n");
    fwrite(b.data, 1, b.len, stdout);
    fflush(stdout);
    sb_free(&b);
}

int64_t rb_sqlite_eval_stdio_loop(void) {
    sqlite3 *db = NULL;
    char dir_buf[256] = {0};
    char db_buf[512] = {0};
    uint64_t id_counter = 0;

    char *line = NULL;
    size_t lcap = 0;
    ssize_t llen;
    while ((llen = getline(&line, &lcap, stdin)) >= 0) {
        if (llen == 0) continue;
        const char *p = line;
        JVal *req = j_parse_val(&p, 0);
        if (!req || req->kind != J_OBJ) {
            j_free(req);
            eval_reply_err("", "bad_request", "invalid json");
            continue;
        }
        const char *req_id = j_str(req, "id");
        const char *cmd = j_str(req, "cmd");
        JVal *args = j_get(req, "args");
        if (!req_id || !cmd || !args || args->kind != J_OBJ) {
            eval_reply_err(req_id, "bad_request", "missing id/cmd/args");
            j_free(req);
            continue;
        }

        if (strcmp(cmd, "reset") == 0) {
            cleanup_eval_dir(&db, dir_buf, db_buf);
            snprintf(dir_buf, sizeof(dir_buf), "/tmp/rb-eval-XXXXXX");
            if (!mkdtemp(dir_buf)) {
                dir_buf[0] = '\0';
                eval_reply_err(req_id, "internal", "mkdtemp failed");
                j_free(req); continue;
            }
            chmod(dir_buf, 0700);
            snprintf(db_buf, sizeof(db_buf), "%s/relembra.db", dir_buf);
            if (open_hardened_db(db_buf, 1, &db) != RB_OK) {
                cleanup_eval_dir(&db, dir_buf, db_buf);
                eval_reply_err(req_id, "internal", "open db failed");
                j_free(req); continue;
            }
            id_counter = 0;
            SBuf b; sb_init(&b);
            sb_puts(&b, "{\"id\":\""); sb_json_esc(&b, req_id);
            sb_puts(&b, "\",\"ok\":true,\"result\":{\"protocol\":1,\"name\":\"relembra-blood\",\"version\":\"0.1.0\"}}\n");
            fwrite(b.data, 1, b.len, stdout); fflush(stdout);
            sb_free(&b);
        } else if (strcmp(cmd, "stop") == 0) {
            cleanup_eval_dir(&db, dir_buf, db_buf);
            SBuf b; sb_init(&b);
            sb_puts(&b, "{\"id\":\""); sb_json_esc(&b, req_id);
            sb_puts(&b, "\",\"ok\":true,\"result\":{}}\n");
            fwrite(b.data, 1, b.len, stdout); fflush(stdout);
            sb_free(&b);
            j_free(req);
            break;
        } else if (!db) {
            eval_reply_err(req_id, "bad_request", "reset required first");
        } else if (strcmp(cmd, "note") == 0) {
            JVal *prin = j_get(args, "principal");
            JVal *mems = j_get(args, "memories");
            const char *pid = j_str(prin, "id");
            if (!mems || mems->kind != J_ARR) {
                eval_reply_err(req_id, "bad_request", "memories array required");
                j_free(req); continue;
            }
            exec_sql(db, "BEGIN IMMEDIATE");
            SBuf out_ids; sb_init(&out_ids);
            sb_puts(&out_ids, "{\"id\":\""); sb_json_esc(&out_ids, req_id);
            sb_puts(&out_ids, "\",\"ok\":true,\"result\":{\"ids\":[");
            int ok = 1;
            for (size_t i = 0; i < mems->len; i++) {
                JVal *m = mems->items[i];
                const char *sc = j_str(m, "scope");
                const char *tx = j_str(m, "text");
                const char *tr = j_str(m, "trust");
                const char *st = j_str(m, "state");
                const char *sup = j_str(m, "supersedes");
                int64_t at = j_num(m, "at", 0);
                int pinned = j_bool(m, "pinned", 0);
                if (!sc || !tx || !tr || !st) { ok = 0; break; }
                id_counter++;
                char mid[32], oid[40];
                snprintf(mid, sizeof(mid), "rb_%06llu", (unsigned long long)id_counter);
                snprintf(oid, sizeof(oid), "op_%06llu", (unsigned long long)id_counter);
                int64_t seq = 0;
                int64_t actual_at = at;
                int replayed = 0;
                char actual_id[132] = {0};
                int rc = sup
                    ? db_supersede_in_tx(db, sc, sup, mid, tx, oid, pid ? pid : "loader", "eval-loader", "eval", "none", "eval", tr, pinned, at, actual_id, sizeof(actual_id), &actual_at, &seq, &replayed)
                    : db_note_in_tx(db, sc, tx, mid, oid, pid ? pid : "loader", "eval-loader", "eval", "none", "eval", tr, pinned, at, NULL, 0, actual_id, sizeof(actual_id), &actual_at, &seq, &replayed);
                if (rc != RB_OK) { ok = 0; break; }
                if (strcmp(st, "retracted") == 0) {
                    if (db_retract_in_tx(db, sc, mid, pid ? pid : "loader", "owner") != RB_OK) { ok = 0; break; }
                } else if (strcmp(st, "redacted") == 0) {
                    if (db_redact_in_tx(db, sc, mid, pid ? pid : "loader", NULL) != RB_OK) { ok = 0; break; }
                }
                if (i > 0) sb_putc(&out_ids, ',');
                sb_putc(&out_ids, '"'); sb_puts(&out_ids, mid); sb_putc(&out_ids, '"');
            }
            if (ok && exec_sql(db, "COMMIT") == SQLITE_OK) {
                sb_puts(&out_ids, "]}}\n");
                fwrite(out_ids.data, 1, out_ids.len, stdout); fflush(stdout);
            } else {
                exec_sql(db, "ROLLBACK");
                eval_reply_err(req_id, "internal", "note batch failed");
            }
            sb_free(&out_ids);
        } else if (strcmp(cmd, "find") == 0) {
            JVal *prin = j_get(args, "principal");
            JVal *read_arr = j_get(prin, "readable");
            const char *q = j_str(args, "query");
            int64_t lim = j_num(args, "limit", 10);
            SBuf scopes_nl; sb_init(&scopes_nl);
            if (read_arr && read_arr->kind == J_ARR) {
                for (size_t i = 0; i < read_arr->len; i++) {
                    if (read_arr->items[i]->kind == J_STR) {
                        if (scopes_nl.len > 0) sb_putc(&scopes_nl, '\n');
                        sb_puts(&scopes_nl, read_arr->items[i]->str);
                    }
                }
            }
            const char **scopes = NULL; size_t nscopes = 0;
            split_scopes(scopes_nl.data, &scopes, &nscopes);
            sb_free(&scopes_nl);
            Hit *hits = NULL; size_t nhits = 0;
            rank_posting_indexed(db, scopes, nscopes, q ? q : "", lim, &hits, &nhits, NULL);
            free_scopes(scopes, nscopes);
            SBuf b; sb_init(&b);
            sb_puts(&b, "{\"id\":\""); sb_json_esc(&b, req_id);
            sb_puts(&b, "\",\"ok\":true,\"result\":{\"results\":[");
            for (size_t i = 0; i < nhits; i++) {
                if (i > 0) sb_putc(&b, ',');
                sb_puts(&b, "{\"id\":\""); sb_json_esc(&b, hits[i].id);
                sb_puts(&b, "\",\"text\":\""); sb_json_esc(&b, hits[i].text);
                sb_puts(&b, "\",\"trust\":\""); sb_puts(&b, hits[i].trust);
                sb_puts(&b, "\"}");
            }
            free(hits);
            sb_puts(&b, "]}}\n");
            fwrite(b.data, 1, b.len, stdout); fflush(stdout);
            sb_free(&b);
        } else if (strcmp(cmd, "brief") == 0) {
            JVal *prin = j_get(args, "principal");
            JVal *read_arr = j_get(prin, "readable");
            const char *topic = j_str(args, "topic");
            int64_t budget = j_num(args, "budgetBytes", 9500);
            SBuf scopes_nl; sb_init(&scopes_nl);
            if (read_arr && read_arr->kind == J_ARR) {
                for (size_t i = 0; i < read_arr->len; i++) {
                    if (read_arr->items[i]->kind == J_STR) {
                        if (scopes_nl.len > 0) sb_putc(&scopes_nl, '\n');
                        sb_puts(&scopes_nl, read_arr->items[i]->str);
                    }
                }
            }
            const char **scopes = NULL; size_t nscopes = 0;
            split_scopes(scopes_nl.data, &scopes, &nscopes);
            sb_free(&scopes_nl);
            Hit *hits = NULL; size_t nhits = 0;
            rank_posting_indexed(db, scopes, nscopes, topic ? topic : "", 50, &hits, &nhits, NULL);
            free_scopes(scopes, nscopes);
            SBuf xml; sb_init(&xml);
            if (nhits > 0) render_hits_xml("brief", hits, nhits, budget, &xml);
            free(hits);
            SBuf b; sb_init(&b);
            sb_puts(&b, "{\"id\":\""); sb_json_esc(&b, req_id);
            sb_puts(&b, "\",\"ok\":true,\"result\":{\"text\":\"");
            sb_json_esc(&b, xml.data ? xml.data : "");
            sb_puts(&b, "\"}}\n");
            sb_free(&xml);
            fwrite(b.data, 1, b.len, stdout); fflush(stdout);
            sb_free(&b);
        } else if (strcmp(cmd, "wake") == 0) {
            JVal *prin = j_get(args, "principal");
            JVal *read_arr = j_get(prin, "readable");
            const char *sc = j_str(args, "scope");
            int64_t budget = j_num(args, "budgetBytes", 9500);
            int allowed = 0;
            if (sc && read_arr && read_arr->kind == J_ARR) {
                for (size_t i = 0; i < read_arr->len; i++) {
                    if (read_arr->items[i]->kind == J_STR && strcmp(read_arr->items[i]->str, sc) == 0) {
                        allowed = 1; break;
                    }
                }
            }
            SBuf xml, pinned_json;
            if (allowed) {
                build_wake(db, sc, budget, &xml, &pinned_json);
            } else {
                sb_init(&xml); sb_puts(&xml, "");
                sb_init(&pinned_json); sb_puts(&pinned_json, "[]");
            }
            SBuf b; sb_init(&b);
            sb_puts(&b, "{\"id\":\""); sb_json_esc(&b, req_id);
            sb_puts(&b, "\",\"ok\":true,\"result\":{\"text\":\"");
            sb_json_esc(&b, xml.data ? xml.data : "");
            sb_puts(&b, "\",\"pinned\":");
            sb_puts(&b, pinned_json.data ? pinned_json.data : "[]");
            sb_puts(&b, "}}\n");
            sb_free(&xml); sb_free(&pinned_json);
            fwrite(b.data, 1, b.len, stdout); fflush(stdout);
            sb_free(&b);
        } else {
            eval_reply_err(req_id, "unsupported", "unknown cmd");
        }
        j_free(req);
    }
    free(line);
    cleanup_eval_dir(&db, dir_buf, db_buf);
    return 0;
}
