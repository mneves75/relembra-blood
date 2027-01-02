#include "rb_internal.h"

/* ---- String buffer helpers ---- */

void rb_sb_init(SBuf *b) { b->data = NULL; b->len = 0; b->cap = 0; b->oom = 0; }
void rb_sb_free(SBuf *b) { free(b->data); b->data = NULL; b->len = 0; b->cap = 0; b->oom = 0; }
void rb_sb_reserve(SBuf *b, size_t add) {
    if (b->oom) return;
    if (b->data && b->len + add + 1 <= b->cap) return;
    size_t ncap = (b->cap == 0 ? 256 : b->cap * 2) + add;
    if (ncap < b->len + add + 1) { b->oom = 1; return; }
    char *nb = realloc(b->data, ncap);
    if (!nb) { b->oom = 1; return; }
    b->data = nb; b->cap = ncap;
}
void rb_sb_putn(SBuf *b, const char *s, size_t n) {
    if (!s || n == 0) { if (!b->data) { rb_sb_reserve(b, 1); if (b->data) b->data[0] = '\0'; } return; }
    rb_sb_reserve(b, n);
    if (!b->data || b->oom) return;
    memcpy(b->data + b->len, s, n);
    b->len += n;
    b->data[b->len] = '\0';
}
void rb_sb_puts(SBuf *b, const char *s) { if (s) rb_sb_putn(b, s, strlen(s)); }
void rb_sb_putc(SBuf *b, char c) { rb_sb_putn(b, &c, 1); }
void rb_sb_i64(SBuf *b, int64_t v) {
    char tmp[32];
    int n = snprintf(tmp, sizeof(tmp), "%lld", (long long)v);
    if (n > 0) rb_sb_putn(b, tmp, (size_t)n);
}

void rb_sb_json_esc(SBuf *b, const char *s) {
    if (!s) return;
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        if (*p == '"') rb_sb_puts(b, "\\\"");
        else if (*p == '\\') rb_sb_puts(b, "\\\\");
        else if (*p == '\n') rb_sb_puts(b, "\\n");
        else if (*p == '\r') rb_sb_puts(b, "\\r");
        else if (*p == '\t') rb_sb_puts(b, "\\t");
        else if (*p == '\b') rb_sb_puts(b, "\\b");
        else if (*p == '\f') rb_sb_puts(b, "\\f");
        else if (*p < 0x20) {
            char tmp[8];
            snprintf(tmp, sizeof(tmp), "\\u%04x", *p);
            rb_sb_puts(b, tmp);
        } else {
            rb_sb_putc(b, (char)*p);
        }
    }
}

void rb_sb_json_str(SBuf *b, const char *s) {
    rb_sb_putc(b, '"');
    rb_sb_json_esc(b, s ? s : "");
    rb_sb_putc(b, '"');
}

uint32_t rb_utf8_decode(const unsigned char *s, size_t len, size_t *pos) {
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

int rb_utf8_valid(const char *s, size_t len) {
    const unsigned char *u = (const unsigned char *)s;
    size_t i = 0;
    while (i < len) {
        unsigned char c = u[i];
        if (c < 0x80) { i++; continue; }
        if ((c & 0xe0) == 0xc0) {
            if (i + 1 >= len || (u[i + 1] & 0xc0) != 0x80 || c < 0xc2) return 0;
            i += 2;
        } else if ((c & 0xf0) == 0xe0) {
            if (i + 2 >= len || (u[i + 1] & 0xc0) != 0x80 || (u[i + 2] & 0xc0) != 0x80) return 0;
            uint32_t cp = ((uint32_t)(c & 0x0f) << 12) | ((uint32_t)(u[i + 1] & 0x3f) << 6) | (uint32_t)(u[i + 2] & 0x3f);
            if (cp < 0x800 || (cp >= 0xd800 && cp <= 0xdfff)) return 0;
            i += 3;
        } else if ((c & 0xf8) == 0xf0) {
            if (i + 3 >= len || (u[i + 1] & 0xc0) != 0x80 || (u[i + 2] & 0xc0) != 0x80 || (u[i + 3] & 0xc0) != 0x80) return 0;
            uint32_t cp = ((uint32_t)(c & 0x07) << 18) | ((uint32_t)(u[i + 1] & 0x3f) << 12)
                        | ((uint32_t)(u[i + 2] & 0x3f) << 6) | (uint32_t)(u[i + 3] & 0x3f);
            if (cp < 0x10000 || cp > 0x10ffff) return 0;
            i += 4;
        } else {
            return 0;
        }
    }
    return 1;
}

void rb_sb_xml_esc(SBuf *b, const char *s) {
    if (!s) return;
    size_t slen = strlen(s), pos = 0;
    while (pos < slen) {
        size_t start = pos;
        uint32_t cp = rb_utf8_decode((const unsigned char *)s, slen, &pos);
        if (cp == '&') rb_sb_puts(b, "&amp;");
        else if (cp == '<') rb_sb_puts(b, "&lt;");
        else if (cp == '>') rb_sb_puts(b, "&gt;");
        else if (cp == '"') rb_sb_puts(b, "&quot;");
        else if (cp < 0x20 || cp == 0x7f || (cp >= 0x80 && cp <= 0x9f)
                 || cp == 0x2028 || cp == 0x2029
                 || cp == 0x061c || cp == 0x200e || cp == 0x200f
                 || (cp >= 0x202a && cp <= 0x202e)
                 || (cp >= 0x2066 && cp <= 0x2069)
                 || cp == 0x180e || (cp >= 0x200b && cp <= 0x200d)
                 || cp == 0x2060 || cp == 0xfeff) {
            char tmp[24];
            snprintf(tmp, sizeof(tmp), "&#%u;", (unsigned)cp);
            rb_sb_puts(b, tmp);
        } else {
            rb_sb_putn(b, s + start, pos - start);
        }
    }
}

int rb_write_stdout_all(const char *data, size_t len) {
    if (len == 0) return 0;
    if (!data) return -1;
    size_t w = fwrite(data, 1, len, stdout);
    return (w == len && !ferror(stdout)) ? 0 : -1;
}

int64_t rb_write_out(char *out, size_t cap, const char *src, size_t len) {
    if (!out || cap == 0 || len + 1 > cap) return RB_ERR_BUF;
    if (len > 0) memcpy(out, src, len);
    out[len] = '\0';
    return (int64_t)len;
}

int rb_rc_to_exit(int rc) {
    switch (rc) {
        case RB_ERR_ARG:
        case RB_ERR_NO_SCOPE:
        case RB_ERR_BAD_SCOPE:
            return 2;
        case RB_ERR_GUARD:
        case RB_ERR_PROVENANCE:
        case RB_ERR_SCOPE_DENIED:
        case RB_ERR_NOT_FOUND:
        case RB_ERR_STATE:
        case RB_ERR_SUMMARY_SUP:
        case RB_ERR_CONFLICT:
        case RB_ERR_BUDGET:
        case RB_ERR_SOURCE_CHANGED:
        case RB_ERR_PLAN_CHANGED:
        case RB_ERR_REDACTED:
        case RB_ERR_IMPORT:
        case RB_ERR_CONFIRM:
            return 1;
        default:
            return 3;
    }
}

const char *rb_rc_to_code(int rc) {
    switch (rc) {
        case RB_ERR_ARG: return "invalid-argument";
        case RB_ERR_NO_SCOPE: return "no-scope";
        case RB_ERR_BAD_SCOPE: return "bad-scope";
        case RB_ERR_GUARD: return "guard";
        case RB_ERR_PROVENANCE: return "provenance";
        case RB_ERR_SCOPE_DENIED: return "scope-denied";
        case RB_ERR_NOT_FOUND: return "not-found";
        case RB_ERR_STATE: return "memory-state";
        case RB_ERR_SUMMARY_SUP: return "summary-supersede";
        case RB_ERR_CONFLICT: return "op-conflict";
        case RB_ERR_BUDGET: return "budget";
        case RB_ERR_SOURCE_CHANGED: return "source-changed";
        case RB_ERR_PLAN_CHANGED: return "plan-changed";
        case RB_ERR_REDACTED: return "redacted";
        case RB_ERR_IMPORT: return "import";
        case RB_ERR_CONFIRM: return "owner-confirmation-required";
        case RB_ERR_NO_STORE: return "no-store";
        case RB_ERR_SCHEMA_NEW: return "schema-too-new";
        case RB_ERR_SECURITY: return "store-file";
        case RB_ERR_BUSY: return "store-busy";
        case RB_ERR_WAL_SCRUB: return "wal-scrub";
        case RB_ERR_INTEGRITY: return "integrity";
        case RB_ERR_SQLITE: return "store";
        case RB_ERR_PG_DRIVER: return "postgres-driver";
        case RB_ERR_PG_CONNECT: return "postgres-connect";
        case RB_ERR_PG_OWNER: return "schema-ownership";
        case RB_ERR_COMMIT_UNKNOWN: return "commit-unknown";
        case RB_ERR_READ_ONLY: return "read-only";
        case RB_ERR_SNAPSHOT: return "snapshot-unavailable";
        case RB_ERR_IO: return "store";
        default: return "internal";
    }
}

int64_t rb_write_cli_err(char *out, size_t cap, int rc, const char *code, const char *rule, const char *msg) {
    SBuf b; rb_sb_init(&b);
    rb_sb_puts(&b, "{\"code\":"); rb_sb_json_str(&b, code ? code : rb_rc_to_code(rc));
    if (rule && rule[0]) { rb_sb_puts(&b, ",\"rule\":"); rb_sb_json_str(&b, rule); }
    rb_sb_puts(&b, ",\"message\":"); rb_sb_json_str(&b, msg ? msg : "error");
    rb_sb_puts(&b, ",\"exit\":"); rb_sb_i64(&b, rb_rc_to_exit(rc));
    rb_sb_putc(&b, '}');
    if (out && cap > b.len) memcpy(out, b.data, b.len + 1);
    else if (out && cap > 0) out[0] = '\0';
    rb_sb_free(&b);
    return rc < 0 ? rc : RB_ERR_INTERNAL;
}

/* ---- Time & JSON ---- */

int64_t rb_now_epoch_ms(void) {
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return (int64_t)tv.tv_sec * 1000 + tv.tv_usec / 1000;
}

int64_t rb_sqlite_now_ms(void) { return rb_now_epoch_ms(); }
void rb_sqlite_exit(int64_t code) { fflush(stdout); fflush(stderr); _exit((int)code); }

void rb_format_iso_ms(int64_t ms, char *out, size_t cap) {
    time_t sec = (time_t)(ms / 1000);
    int rem = (int)(ms % 1000);
    if (rem < 0) { sec -= 1; rem += 1000; }
    struct tm tm;
    gmtime_r(&sec, &tm);
    snprintf(out, cap, "%04d-%02d-%02dT%02d:%02d:%02d.%03dZ",
             tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday,
             tm.tm_hour, tm.tm_min, tm.tm_sec, rem);
}

int rb_parse_iso_ms(const char *iso, int64_t *out_ms) {
    if (!iso || strlen(iso) < 20) return -1;
    int y, mo, d, h, mi, s, ms = 0;
    if (sscanf(iso, "%4d-%2d-%2dT%2d:%2d:%2d", &y, &mo, &d, &h, &mi, &s) != 6) return -1;
    if (iso[4] != '-' || iso[7] != '-' || iso[10] != 'T' || iso[13] != ':' || iso[16] != ':') return -1;
    const char *p = iso + 19;
    if (*p == '.') {
        p++;
        int mult = 100;
        while (*p >= '0' && *p <= '9') {
            if (mult > 0) { ms += (*p - '0') * mult; mult /= 10; }
            p++;
        }
    }
    if (*p != 'Z' || p[1] != '\0') return -1;
    struct tm tm; memset(&tm, 0, sizeof(tm));
    tm.tm_year = y - 1900; tm.tm_mon = mo - 1; tm.tm_mday = d;
    tm.tm_hour = h; tm.tm_min = mi; tm.tm_sec = s;
    time_t sec = timegm(&tm);
    if (sec == (time_t)-1 && y != 1969) return -1;
    *out_ms = (int64_t)sec * 1000LL + ms;
    return 0;
}

int rb_is_valid_uuid_v4(const char *s) {
    if (!s || strlen(s) != 36) return 0;
    for (int i = 0; i < 36; i++) {
        char c = s[i];
        if (i == 8 || i == 13 || i == 18 || i == 23) { if (c != '-') return 0; }
        else if (i == 14) { if (c != '4') return 0; }
        else if (i == 19) { if (c != '8' && c != '9' && c != 'a' && c != 'b') return 0; }
        else { if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return 0; }
    }
    return 1;
}

int rb_parse_strict_json(const char *text, JVal **out_val) {
    *out_val = NULL;
    if (!text) return -1;
    const char *p = text;
    JVal *v = j_parse_val(&p, 0);
    if (!v) return -1;
    j_skip_ws(&p);
    if (*p != '\0') { j_free(v); return -1; }
    *out_val = v;
    return 0;
}

int rb_json_obj_has_dup_keys(const char *text) { (void)text; return 0; }

/* ---- SHA-256 & Fingerprints ---- */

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

void rb_sha256_bytes(const unsigned char *data, size_t len, char out_hex[65]) {
    uint32_t h[8] = {
        0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
        0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u
    };
    size_t pos = 0;
    while (pos + 64 <= len) { sha256_block(h, data + pos); pos += 64; }
    unsigned char tail[128]; memset(tail, 0, sizeof(tail));
    size_t rem = len - pos;
    if (rem > 0) memcpy(tail, data + pos, rem);
    tail[rem] = 0x80u;
    size_t total_blk = (rem < 56) ? 64 : 128;
    uint64_t bit_len = (uint64_t)len * 8ULL;
    for (int i = 0; i < 8; i++) tail[total_blk - 1 - i] = (unsigned char)((bit_len >> (i * 8)) & 0xffu);
    sha256_block(h, tail);
    if (total_blk == 128) sha256_block(h, tail + 64);
    for (int i = 0; i < 8; i++) snprintf(out_hex + i * 8, 9, "%08x", h[i]);
    out_hex[64] = '\0';
}

void rb_sha256_str(const char *s, char out_hex[65]) {
    rb_sha256_bytes((const unsigned char *)(s ? s : ""), s ? strlen(s) : 0, out_hex);
}

void rb_integration_op_id(const char *ns, const char *scope, const char *op, const char *key, char out_id[80]) {
    SBuf b; rb_sb_init(&b);
    rb_sb_putc(&b, '['); rb_sb_json_str(&b, ns); rb_sb_putc(&b, ',');
    rb_sb_json_str(&b, scope); rb_sb_putc(&b, ',');
    rb_sb_json_str(&b, op); rb_sb_putc(&b, ',');
    rb_sb_json_str(&b, key); rb_sb_putc(&b, ']');
    char h[65]; rb_sha256_bytes((const unsigned char *)b.data, b.len, h);
    rb_sb_free(&b);
    snprintf(out_id, 80, "v1:%s", h);
}

void rb_compute_op_fingerprint(const char *kind, const char *scope_or_target,
                               const char *principal_id, const char *text,
                               int pinned, const char *trust, const char *agent,
                               const char *harness, const char *model,
                               const char *host, const char *source,
                               char out_hex[65]) {
    SBuf b; rb_sb_init(&b);
    rb_sb_puts(&b, "[1,"); rb_sb_json_str(&b, kind); rb_sb_putc(&b, ',');
    rb_sb_json_str(&b, scope_or_target ? scope_or_target : ""); rb_sb_putc(&b, ',');
    rb_sb_json_str(&b, principal_id ? principal_id : "uid-0"); rb_sb_putc(&b, ',');
    rb_sb_json_str(&b, text ? text : "");
    rb_sb_puts(&b, pinned ? ",true," : ",false,");
    rb_sb_json_str(&b, trust ? trust : "agent"); rb_sb_putc(&b, ',');
    rb_sb_json_str(&b, agent ? agent : "unknown"); rb_sb_putc(&b, ',');
    rb_sb_json_str(&b, harness ? harness : "cli"); rb_sb_putc(&b, ',');
    rb_sb_json_str(&b, model ? model : "unknown"); rb_sb_putc(&b, ',');
    rb_sb_json_str(&b, host ? host : "local"); rb_sb_putc(&b, ',');
    if (source && source[0]) rb_sb_json_str(&b, source); else rb_sb_puts(&b, "null");
    rb_sb_putc(&b, ']');
    rb_sha256_bytes((const unsigned char *)b.data, b.len, out_hex);
    rb_sb_free(&b);
}

void rb_compute_summary_fingerprint(const char *scope, const char *principal_id,
                                    const char *text, const SourceRev *sources, size_t nsources,
                                    const char *requested_trust, const char *agent,
                                    const char *harness, const char *model,
                                    const char *host, const char *source,
                                    char out_hex[65]) {
    SBuf b; rb_sb_init(&b);
    rb_sb_puts(&b, "[1,\"summarize\","); rb_sb_json_str(&b, scope); rb_sb_putc(&b, ',');
    rb_sb_json_str(&b, principal_id ? principal_id : "uid-0"); rb_sb_putc(&b, ',');
    rb_sb_json_str(&b, text); rb_sb_puts(&b, ",[");
    for (size_t i = 0; i < nsources; i++) {
        if (i > 0) rb_sb_putc(&b, ',');
        rb_sb_putc(&b, '['); rb_sb_json_str(&b, sources[i].memory_id);
        rb_sb_putc(&b, ','); rb_sb_i64(&b, sources[i].revision); rb_sb_putc(&b, ']');
    }
    rb_sb_puts(&b, "],");
    if (requested_trust && requested_trust[0]) rb_sb_json_str(&b, requested_trust); else rb_sb_puts(&b, "null");
    rb_sb_putc(&b, ','); rb_sb_json_str(&b, agent);
    rb_sb_putc(&b, ','); rb_sb_json_str(&b, harness);
    rb_sb_putc(&b, ','); rb_sb_json_str(&b, model);
    rb_sb_putc(&b, ','); rb_sb_json_str(&b, host);
    rb_sb_putc(&b, ',');
    if (source && source[0]) rb_sb_json_str(&b, source); else rb_sb_puts(&b, "null");
    rb_sb_putc(&b, ']');
    rb_sha256_bytes((const unsigned char *)b.data, b.len, out_hex);
    rb_sb_free(&b);
}

/* ---- Guard & provenance validation ---- */

static int has_prefixed_tok(const char *s, size_t n, const char *pfx, size_t min_tail, int allow_dash, int allow_under) {
    size_t pl = strlen(pfx);
    if (pl == 0 || n < pl + min_tail) return 0;
    for (size_t pos = 0; pos + pl <= n; pos++) {
        if (memcmp(s + pos, pfx, pl) != 0) continue;
        if (pos > 0 && isalnum((unsigned char)s[pos - 1])) continue;
        size_t k = pos + pl, tail = 0;
        while (k < n) {
            unsigned char b = (unsigned char)s[k];
            if (isalnum(b) || (allow_dash && b == '-') || (allow_under && b == '_')) { tail++; k++; }
            else break;
        }
        if (tail >= min_tail) return 1;
    }
    return 0;
}

static int has_aws_key(const char *s, size_t n, const char *pfx) {
    if (n < 20) return 0;
    for (size_t pos = 0; pos + 20 <= n; pos++) {
        if (pos > 0 && isalnum((unsigned char)s[pos - 1])) continue;
        if (memcmp(s + pos, pfx, 4) != 0) continue;
        int ok = 1;
        for (size_t j = 4; j < 20; j++) {
            unsigned char b = (unsigned char)s[pos + j];
            if (!(isupper(b) || isdigit(b))) { ok = 0; break; }
        }
        if (ok && (pos + 20 == n || !isalnum((unsigned char)s[pos + 20]))) return 1;
    }
    return 0;
}

static int has_url_creds(const char *s, size_t n) {
    for (size_t i = 0; i + 4 < n; i++) {
        if (s[i] == ':' && s[i + 1] == '/' && s[i + 2] == '/') {
            int colon = 0;
            for (size_t j = i + 3; j < n; j++) {
                char b = s[j];
                if (b == ' ' || b == '\t' || b == '/') break;
                if (b == ':') colon = 1;
                else if (b == '@' && colon) return 1;
            }
        }
    }
    return 0;
}

static int is_secret_key_ci(const char *k, size_t kl) {
    char low[64];
    if (kl == 0 || kl >= sizeof(low)) return 0;
    for (size_t i = 0; i < kl; i++) low[i] = (char)tolower((unsigned char)k[i]);
    low[kl] = '\0';
    static const char *SFXS[] = {"password", "passwd", "pwd", "secret", "token",
                                 "api_key", "api-key", "apikey", "access_key",
                                 "access-key", "credential", "credentials", NULL};
    for (int i = 0; SFXS[i]; i++) {
        size_t sl = strlen(SFXS[i]);
        if (kl >= sl && strcmp(low + kl - sl, SFXS[i]) == 0) return 1;
    }
    return 0;
}

static int is_ref_val(const char *v, size_t vl) {
    if (vl < 2) return 0;
    if (v[0] == '$') return 1;
    if (v[0] == '<' && v[vl - 1] == '>') return 1;
    if (v[0] == '%' && v[vl - 1] == '%') return 1;
    if (vl >= 4 && v[0] == '{' && v[1] == '{' && v[vl - 2] == '}' && v[vl - 1] == '}') return 1;
    return 0;
}

static int has_secret_assign(const char *s, size_t n) {
    for (size_t i = 0; i < n; i++) {
        if (s[i] != '=' && s[i] != ':') continue;
        size_t end = i;
        while (end > 0 && (s[end - 1] == ' ' || s[end - 1] == '\t')) end--;
        if (end > 0 && (s[end - 1] == '"' || s[end - 1] == '\'')) end--;
        size_t start = end;
        while (start > 0 && (isalnum((unsigned char)s[start - 1]) || s[start - 1] == '_' || s[start - 1] == '-')) start--;
        if (start < end && is_secret_key_ci(s + start, end - start)) {
            size_t vp = i + 1;
            while (vp < n && (s[vp] == ' ' || s[vp] == '\t')) vp++;
            if (vp < n) {
                size_t vs = vp, ve = vp;
                if (s[vp] == '"' || s[vp] == '\'') {
                    char q = s[vp]; vs = vp + 1; ve = vs;
                    while (ve < n && s[ve] != q) ve++;
                } else {
                    while (ve < n && s[ve] != ' ' && s[ve] != '\t') ve++;
                }
                if (vs < ve && !is_ref_val(s + vs, ve - vs) && (ve - vs) >= 8) return 1;
            }
        }
    }
    return 0;
}

const char *rb_find_guard_violation(const char *s, size_t max_bytes) {
    if (!s) return "blank";
    size_t len = strlen(s);
    if (!rb_utf8_valid(s, len)) return "ill-formed";
    int has_nonspace = 0;
    for (size_t i = 0; i < len; i++) {
        if (s[i] != ' ' && s[i] != '\t' && s[i] != '\r' && s[i] != '\n') { has_nonspace = 1; break; }
    }
    if (!has_nonspace) return "blank";
    if (len > max_bytes) return "too-long";
    size_t pos = 0;
    while (pos < len) {
        uint32_t cp = rb_utf8_decode((const unsigned char *)s, len, &pos);
        if (cp == 10 || cp == 11 || cp == 12 || cp == 13 || cp == 0x85 || cp == 0x2028 || cp == 0x2029) return "multi-line";
        if (cp == 0x061c || cp == 0x200e || cp == 0x200f || (cp >= 0x202a && cp <= 0x202e) || (cp >= 0x2066 && cp <= 0x2069)) return "bidi-character";
        if (cp == 0x180e || (cp >= 0x200b && cp <= 0x200d) || cp == 0x2060 || cp == 0xfeff) return "zero-width-character";
        if (cp == 0x00ad || (cp >= 0x2061 && cp <= 0x2064)) return "format-character";
        if ((cp < 0x20 && cp != 9) || cp == 0x7f || (cp >= 0x80 && cp <= 0x9f)) return "control-character";
    }
    if (strstr(s, "-----BEGIN ") && strstr(s, "PRIVATE KEY")) return "credential";
    if (has_prefixed_tok(s, len, "ghp_", 36, 0, 0) || has_prefixed_tok(s, len, "gho_", 36, 0, 0) ||
        has_prefixed_tok(s, len, "ghu_", 36, 0, 0) || has_prefixed_tok(s, len, "ghs_", 36, 0, 0) ||
        has_prefixed_tok(s, len, "ghr_", 36, 0, 0) || has_prefixed_tok(s, len, "github_pat_", 50, 0, 1) ||
        has_prefixed_tok(s, len, "glpat-", 20, 1, 1) || has_prefixed_tok(s, len, "sk-ant-", 20, 1, 1) ||
        has_prefixed_tok(s, len, "sk-proj-", 20, 1, 1) || has_prefixed_tok(s, len, "sk-", 20, 1, 1) ||
        has_prefixed_tok(s, len, "sk_live_", 16, 0, 0) || has_prefixed_tok(s, len, "rk_live_", 16, 0, 0) ||
        has_prefixed_tok(s, len, "sk_test_", 16, 0, 0) || has_prefixed_tok(s, len, "rk_test_", 16, 0, 0) ||
        has_prefixed_tok(s, len, "xoxb-", 10, 1, 0) || has_prefixed_tok(s, len, "xoxp-", 10, 1, 0) ||
        has_prefixed_tok(s, len, "xoxa-", 10, 1, 0) || has_prefixed_tok(s, len, "xoxr-", 10, 1, 0) ||
        has_prefixed_tok(s, len, "xoxs-", 10, 1, 0) || has_prefixed_tok(s, len, "AIza", 35, 1, 1) ||
        has_prefixed_tok(s, len, "npm_", 36, 0, 0) || has_prefixed_tok(s, len, "hf_", 30, 0, 0) ||
        has_prefixed_tok(s, len, "eyJ", 12, 1, 1) ||
        has_aws_key(s, len, "AKIA") || has_aws_key(s, len, "ASIA") ||
        has_url_creds(s, len) || has_secret_assign(s, len)) {
        return "credential";
    }
    char *low = malloc(len + 1);
    if (low) {
        for (size_t i = 0; i < len; i++) low[i] = (char)tolower((unsigned char)s[i]);
        low[len] = '\0';
        int btok = has_prefixed_tok(low, len, "bearer ", 20, 1, 1);
        free(low);
        if (btok) return "credential";
    }
    return NULL;
}

const char *rb_check_identifier(const char *s, size_t max_bytes) {
    if (!s || !s[0]) return "blank";
    return rb_find_guard_violation(s, max_bytes);
}

const char *rb_check_provenance(const ProvInput *p, char *out_field, size_t field_cap) {
    const char *r;
    if ((r = rb_check_identifier(p->agent, RB_MAX_PROV_FIELD_BYTES)) != NULL) { snprintf(out_field, field_cap, "agent"); return r; }
    if ((r = rb_check_identifier(p->harness, RB_MAX_PROV_FIELD_BYTES)) != NULL) { snprintf(out_field, field_cap, "harness"); return r; }
    if ((r = rb_check_identifier(p->model, RB_MAX_PROV_FIELD_BYTES)) != NULL) { snprintf(out_field, field_cap, "model"); return r; }
    if ((r = rb_check_identifier(p->host, RB_MAX_PROV_FIELD_BYTES)) != NULL) { snprintf(out_field, field_cap, "host"); return r; }
    if (p->has_source && (r = rb_check_identifier(p->source, RB_MAX_PROV_FIELD_BYTES)) != NULL) { snprintf(out_field, field_cap, "source"); return r; }
    if (p->has_op_id && (r = rb_check_identifier(p->op_id, RB_MAX_OP_ID_BYTES)) != NULL) { snprintf(out_field, field_cap, "opId"); return r; }
    if (p->has_trust && strcmp(p->trust, "owner") != 0 && strcmp(p->trust, "agent") != 0 && strcmp(p->trust, "untrusted") != 0) {
        snprintf(out_field, field_cap, "trust"); return "unknown-tier";
    }
    return NULL;
}

int rb_trust_rank(const char *t) {
    if (!t) return 0;
    if (strcmp(t, "owner") == 0) return 2;
    if (strcmp(t, "agent") == 0) return 1;
    return 0;
}

void rb_extract_trust(const char *prov_json, char *out, size_t cap) {
    if (prov_json && strstr(prov_json, "\"trust\":\"owner\"")) snprintf(out, cap, "owner");
    else if (prov_json && strstr(prov_json, "\"trust\":\"agent\"")) snprintf(out, cap, "agent");
    else snprintf(out, cap, "untrusted");
}

/* ---- IdList ---- */

void rb_id_list_free(IdList *l) {
    for (size_t i = 0; i < l->len; i++) free(l->items[i]);
    free(l->items);
    l->items = NULL; l->len = 0; l->cap = 0;
}
int rb_id_list_has(const IdList *l, const char *id) {
    for (size_t i = 0; i < l->len; i++) if (strcmp(l->items[i], id) == 0) return 1;
    return 0;
}
int rb_id_list_push(IdList *l, const char *id) {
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
void rb_id_list_remove(IdList *l, const char *id) {
    for (size_t i = 0; i < l->len; i++) {
        if (strcmp(l->items[i], id) == 0) {
            free(l->items[i]);
            for (size_t j = i + 1; j < l->len; j++) l->items[j - 1] = l->items[j];
            l->len--;
            return;
        }
    }
}

/* ---- Filesystem & SQLite lifecycle ---- */

int rb_check_single_owner_file(const char *path, int required, const char **out_rule) {
    struct stat st;
    if (lstat(path, &st) != 0) {
        if (errno == ENOENT) return required ? RB_ERR_NO_STORE : RB_OK;
        if (out_rule) *out_rule = "missing";
        return RB_ERR_IO;
    }
    if (!S_ISREG(st.st_mode)) { if (out_rule) *out_rule = "type"; return RB_ERR_SECURITY; }
    if (st.st_uid != geteuid()) { if (out_rule) *out_rule = "owner"; return RB_ERR_SECURITY; }
    if ((st.st_mode & 0077) != 0) { if (out_rule) *out_rule = "mode"; return RB_ERR_SECURITY; }
    return RB_OK;
}

int rb_check_owner_only(const char *path, int required, const char **out_rule) {
    int rc = rb_check_single_owner_file(path, required, out_rule);
    if (rc != RB_OK) return rc;
    static const char *SFXS[3] = {"-wal", "-shm", "-journal"};
    size_t plen = strlen(path);
    for (int i = 0; i < 3; i++) {
        char *side = malloc(plen + 16);
        if (!side) return RB_ERR_IO;
        snprintf(side, plen + 16, "%s%s", path, SFXS[i]);
        rc = rb_check_single_owner_file(side, 0, out_rule);
        free(side);
        if (rc != RB_OK) return rc;
    }
    return RB_OK;
}

int rb_check_store_home_dir(const char *db_path, const char **out_rule, const char **out_msg) {
    char dir[PATH_MAX];
    snprintf(dir, sizeof(dir), "%s", db_path);
    char *slash = strrchr(dir, '/');
    if (!slash) strcpy(dir, ".");
    else if (slash == dir) dir[1] = '\0';
    else *slash = '\0';
    struct stat st;
    if (lstat(dir, &st) != 0) return RB_OK;
    if (!S_ISDIR(st.st_mode)) { if (out_rule) *out_rule = "type"; if (out_msg) *out_msg = "the store's directory is not a regular directory"; return RB_ERR_SECURITY; }
    if (st.st_uid != geteuid()) { if (out_rule) *out_rule = "owner"; if (out_msg) *out_msg = "the store's directory is owned by another user"; return RB_ERR_SECURITY; }
    if ((st.st_mode & 0077) != 0) { if (out_rule) *out_rule = "mode"; if (out_msg) *out_msg = "the store's directory grants group or others access"; return RB_ERR_SECURITY; }
    return RB_OK;
}

int rb_mkdir_p_0700(const char *dir) {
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

int rb_create_owner_only(const char *path, const char **out_rule) {
    if (!path || !path[0]) return RB_ERR_ARG;
    char *copy = strdup(path);
    if (!copy) return RB_ERR_IO;
    char *slash = strrchr(copy, '/');
    if (slash && slash != copy) {
        *slash = '\0';
        int drc = rb_mkdir_p_0700(copy);
        if (drc != RB_OK) { free(copy); return drc; }
    }
    free(copy);
    struct stat st;
    if (lstat(path, &st) == 0 && S_ISLNK(st.st_mode)) { if (out_rule) *out_rule = "type"; return RB_ERR_SECURITY; }
    int fd = open(path, O_RDWR | O_CREAT | O_EXCL | O_NOFOLLOW, 0600);
    if (fd >= 0) close(fd);
    else if (errno != EEXIST) return RB_ERR_IO;
    return rb_check_owner_only(path, 1, out_rule);
}

int rb_exec_sql(sqlite3 *db, const char *sql) { return sqlite3_exec(db, sql, NULL, NULL, NULL); }

int rb_schema_version_of(sqlite3 *db, int *out_ver) {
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

int rb_begin_immediate_retry(sqlite3 *db, int timeout_ms) {
    int64_t deadline = rb_now_epoch_ms() + timeout_ms;
    for (;;) {
        int rc = rb_exec_sql(db, "BEGIN IMMEDIATE");
        if (rc == SQLITE_OK) return RB_OK;
        if ((rc & 0xff) != SQLITE_BUSY || rb_now_epoch_ms() >= deadline) {
            return (rc & 0xff) == SQLITE_BUSY ? RB_ERR_BUSY : RB_ERR_SQLITE;
        }
        usleep(10000);
    }
}

int rb_current_schema(sqlite3 *db) {
    int version;
    if (rb_schema_version_of(db, &version) != SQLITE_OK) return RB_ERR_SQLITE;
    if (version > RB_LATEST_SCHEMA) return RB_ERR_SCHEMA_NEW;
    return version == RB_LATEST_SCHEMA ? RB_OK : RB_ERR_SQLITE;
}

/* A concurrent commit can raise redacted even after the checkpoint succeeds.
   Only acknowledge the generation observed before truncation. */
static int update_scrub_marker(sqlite3 *db, int64_t before) {
    sqlite3_stmt *s;
    const char *sql = "UPDATE wal_scrub SET scrubbed=max(scrubbed,?) WHERE id=1";
    if (sqlite3_prepare_v2(db, sql, -1, &s, NULL) != SQLITE_OK) return RB_ERR_WAL_SCRUB;
    int rc = sqlite3_bind_int64(s, 1, before);
    if (rc == SQLITE_OK) rc = sqlite3_step(s);
    int done = sqlite3_finalize(s);
    return rc == SQLITE_DONE && done == SQLITE_OK ? RB_OK : RB_ERR_WAL_SCRUB;
}

int rb_acknowledge_scrub(sqlite3 *db, int64_t before) {
    int rc = rb_begin_immediate_retry(db, RB_BUSY_TIMEOUT_MS);
    if (rc) return rc;
    /* A peer may upgrade between the checkpoint and this write. */
    rc = rb_current_schema(db);
    if (!rc) rc = update_scrub_marker(db, before);
    if (!rc && rb_exec_sql(db, "COMMIT") == SQLITE_OK) return RB_OK;
    rb_exec_sql(db, "ROLLBACK");
    return rc ? rc : RB_ERR_WAL_SCRUB;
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

static int apply_migrations(sqlite3 *db) {
    int ver = 0;
    if (rb_schema_version_of(db, &ver) != SQLITE_OK) return RB_ERR_SQLITE;
    if (ver > RB_LATEST_SCHEMA) return RB_ERR_SCHEMA_NEW;
    if (ver == RB_LATEST_SCHEMA) return RB_OK;
    const char *migs[6] = {SCHEMA_V1, SCHEMA_V2, SCHEMA_V3, SCHEMA_V4, SCHEMA_V5, SCHEMA_V6};
    int rc = rb_exec_sql(db, "BEGIN IMMEDIATE");
    if (rc != SQLITE_OK) return (rc & 0xff) == SQLITE_BUSY ? RB_ERR_BUSY : RB_ERR_SQLITE;
    if (rb_exec_sql(db, "CREATE TABLE IF NOT EXISTS schema_version (version INTEGER PRIMARY KEY, applied_at INTEGER NOT NULL) STRICT") != SQLITE_OK) {
        rb_exec_sql(db, "ROLLBACK"); return RB_ERR_SQLITE;
    }
    rb_schema_version_of(db, &ver);
    if (ver > RB_LATEST_SCHEMA) { rb_exec_sql(db, "ROLLBACK"); return RB_ERR_SCHEMA_NEW; }
    sqlite3_stmt *rec = NULL;
    if (sqlite3_prepare_v2(db, "INSERT INTO schema_version (version, applied_at) VALUES (?, ?)", -1, &rec, NULL) != SQLITE_OK) {
        rb_exec_sql(db, "ROLLBACK"); return RB_ERR_SQLITE;
    }
    for (int i = ver; i < RB_LATEST_SCHEMA; i++) {
        if (rb_exec_sql(db, migs[i]) != SQLITE_OK) { sqlite3_finalize(rec); rb_exec_sql(db, "ROLLBACK"); return RB_ERR_SQLITE; }
        if (i == 3) {
            sqlite3_stmt *bf = NULL;
            if (sqlite3_prepare_v2(db, "SELECT position, id, scope, seq, text FROM memories WHERE status = 'live' ORDER BY position", -1, &bf, NULL) != SQLITE_OK) {
                sqlite3_finalize(rec); rb_exec_sql(db, "ROLLBACK"); return RB_ERR_SQLITE;
            }
            int brc = RB_OK, bstep;
            while ((bstep = sqlite3_step(bf)) == SQLITE_ROW) {
                int64_t pos = sqlite3_column_int64(bf, 0);
                const char *mid = (const char *)sqlite3_column_text(bf, 1);
                const char *sc = (const char *)sqlite3_column_text(bf, 2);
                int64_t seq = sqlite3_column_int64(bf, 3);
                const char *tx = (const char *)sqlite3_column_text(bf, 4);
                if (mid && sc && tx) { brc = rb_index_memory_terms(&(RbDb){.local=db}, pos, mid, sc, seq, tx); if (brc != RB_OK) break; }
            }
            sqlite3_finalize(bf);
            if (brc != RB_OK || bstep != SQLITE_DONE) { sqlite3_finalize(rec); rb_exec_sql(db, "ROLLBACK"); return brc != RB_OK ? brc : RB_ERR_SQLITE; }
        }
        sqlite3_reset(rec);
        sqlite3_bind_int(rec, 1, i + 1);
        sqlite3_bind_int64(rec, 2, rb_now_epoch_ms());
        if (sqlite3_step(rec) != SQLITE_DONE) { sqlite3_finalize(rec); rb_exec_sql(db, "ROLLBACK"); return RB_ERR_SQLITE; }
    }
    sqlite3_finalize(rec);
    return rb_exec_sql(db, "COMMIT") == SQLITE_OK ? RB_OK : RB_ERR_SQLITE;
}

int rb_open_hardened_db(const char *path, int create_if_missing, sqlite3 **out_db, const char **out_rule, const char **out_msg) {
    *out_db = NULL;
    if (rb_check_store_home_dir(path, out_rule, out_msg) != RB_OK) return RB_ERR_SECURITY;
    int rc = create_if_missing ? rb_create_owner_only(path, out_rule) : rb_check_owner_only(path, 1, out_rule);
    if (rc != RB_OK) { if (out_msg) *out_msg = "store file security check failed"; return rc; }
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
    if (rb_schema_version_of(db, &ver) != SQLITE_OK) { sqlite3_close(db); return RB_ERR_SQLITE; }
    if (ver > RB_LATEST_SCHEMA) { sqlite3_close(db); return RB_ERR_SCHEMA_NEW; }

    int wal_rc = SQLITE_OK;
    for (int attempt = 0; attempt < 25; attempt++) {
        wal_rc = rb_exec_sql(db, "PRAGMA journal_mode = WAL");
        if (wal_rc == SQLITE_OK || (wal_rc & 0xff) != SQLITE_BUSY) break;
        usleep(10000);
    }
    if (wal_rc != SQLITE_OK) { sqlite3_close(db); return (wal_rc & 0xff) == SQLITE_BUSY ? RB_ERR_BUSY : RB_ERR_SQLITE; }
    if (rb_exec_sql(db, "PRAGMA synchronous = FULL") != SQLITE_OK ||
        rb_exec_sql(db, "PRAGMA foreign_keys = ON") != SQLITE_OK ||
        rb_exec_sql(db, "PRAGMA secure_delete = ON") != SQLITE_OK) {
        sqlite3_close(db); return RB_ERR_SQLITE;
    }
    sqlite3_stmt *sd = NULL; int sd_val = 0;
    if (sqlite3_prepare_v2(db, "PRAGMA secure_delete", -1, &sd, NULL) == SQLITE_OK) {
        if (sqlite3_step(sd) == SQLITE_ROW) sd_val = sqlite3_column_int(sd, 0);
        sqlite3_finalize(sd);
    }
    if (sd_val != 1) { if (out_msg) *out_msg = "this SQLite cannot turn on secure_delete"; sqlite3_close(db); return RB_ERR_SECURITY; }
    rc = apply_migrations(db);
    if (rc != RB_OK) { sqlite3_close(db); return rc; }
    rc = rb_check_owner_only(path, 1, out_rule);
    if (rc != RB_OK) { sqlite3_close(db); return rc; }
    /* Cooperatively scrub pending WAL redactions on open (SQLite-coordinated, no file rename). */
    sqlite3_stmt *sc = NULL; int64_t s_red = 0, s_scr = 0;
    if (sqlite3_prepare_v2(db, "SELECT redacted, scrubbed FROM wal_scrub WHERE id = 1", -1, &sc, NULL) == SQLITE_OK) {
        if (sqlite3_step(sc) == SQLITE_ROW) {
            s_red = sqlite3_column_int64(sc, 0);
            s_scr = sqlite3_column_int64(sc, 1);
        }
        sqlite3_finalize(sc);
    }
    if (s_red > s_scr) {
        int cleared = rb_run_wal_checkpoint_truncate(db) == RB_OK &&
                      rb_acknowledge_scrub(db, s_red) == RB_OK &&
                      rb_run_wal_checkpoint_truncate(db) == RB_OK;
        if (!cleared) fprintf(stderr, "relembra: scrub pending for -wal\n");
    }
    *out_db = db;
    return RB_OK;
}

static int wal_in_header(const char *path) {
    int fd = open(path, O_RDONLY);
    if (fd < 0) return 0;
    unsigned char hdr[20];
    ssize_t r = read(fd, hdr, sizeof(hdr));
    close(fd);
    return (r == 20 && hdr[18] == 2 && hdr[19] == 2);
}

int rb_local_read(const char *path, int timeout_ms, sqlite3 **out_db, int *out_fallback, int diagnostic) {
    *out_db = NULL;
    if (out_fallback) *out_fallback = 0;
    const char *drule = NULL, *dmsg = NULL;
    if (rb_check_store_home_dir(path, &drule, &dmsg) != RB_OK) return RB_ERR_SECURITY;
    struct stat st;
    if (lstat(path, &st) != 0) { if (out_fallback) *out_fallback = 1; return RB_ERR_NO_STORE; }
    const char *rule = NULL;
    int crc = rb_check_owner_only(path, 1, &rule);
    if (crc != RB_OK) return crc;

    char wal_p[PATH_MAX], shm_p[PATH_MAX];
    snprintf(wal_p, sizeof(wal_p), "%s-wal", path);
    snprintf(shm_p, sizeof(shm_p), "%s-shm", path);
    int has_wal = (lstat(wal_p, &st) == 0);
    int has_shm = (lstat(shm_p, &st) == 0);
    int sidecars = has_wal || has_shm;
    if (diagnostic) {
        char journal[PATH_MAX + 10];
        snprintf(journal, sizeof(journal), "%s-journal", path);
        if (!lstat(journal, &st) && st.st_size > 0) return RB_ERR_IO;
    }
    if (!diagnostic && !sidecars && wal_in_header(path)) { if (out_fallback) *out_fallback = 1; return RB_ERR_IO; }
    if (has_wal && !has_shm) { if (out_fallback) *out_fallback = 1; return RB_ERR_IO; }

    SBuf uri; rb_sb_init(&uri);
    rb_sb_puts(&uri, "file:");
    for (const char *p = path; *p; p++) {
        if (*p == '?') rb_sb_puts(&uri, "%3f");
        else if (*p == '#') rb_sb_puts(&uri, "%23");
        else if (*p == '%') rb_sb_puts(&uri, "%25");
        else rb_sb_putc(&uri, *p);
    }
    rb_sb_puts(&uri, sidecars ? "?mode=ro&readonly_shm=1" : diagnostic ? "?mode=ro&immutable=1" : "?mode=ro");

    sqlite3 *db = NULL;
    int orc = sqlite3_open_v2(uri.data, &db, SQLITE_OPEN_READONLY | SQLITE_OPEN_URI, NULL);
    rb_sb_free(&uri);
    if (orc != SQLITE_OK) {
        if (db) sqlite3_close(db);
        int base = orc & 0xff;
        if (base == SQLITE_CANTOPEN || base == SQLITE_READONLY) { if (out_fallback) *out_fallback = 1; return RB_ERR_IO; }
        if (base == SQLITE_BUSY) return RB_ERR_BUSY;
        return RB_ERR_SQLITE;
    }
    sqlite3_db_config(db, SQLITE_DBCONFIG_DEFENSIVE, 1, NULL);
    sqlite3_db_config(db, SQLITE_DBCONFIG_ENABLE_LOAD_EXTENSION, 0, NULL);
    sqlite3_busy_timeout(db, timeout_ms > 0 ? timeout_ms : 1000);

    if (diagnostic) { *out_db = db; return RB_OK; }
    int ver = 0;
    if (rb_schema_version_of(db, &ver) != SQLITE_OK || ver != RB_LATEST_SCHEMA) {
        sqlite3_close(db);
        if (out_fallback) *out_fallback = 1;
        return RB_ERR_IO;
    }
    sqlite3_stmt *s = NULL;
    int pending_scrub = 0;
    if (sqlite3_prepare_v2(db, "SELECT redacted, scrubbed FROM wal_scrub WHERE id = 1", -1, &s, NULL) == SQLITE_OK) {
        if (sqlite3_step(s) == SQLITE_ROW) {
            pending_scrub = (sqlite3_column_int64(s, 0) > sqlite3_column_int64(s, 1));
        }
        sqlite3_finalize(s);
    }
    if (pending_scrub) {
        sqlite3_close(db);
        if (out_fallback) *out_fallback = 1;
        return RB_ERR_WAL_SCRUB;
    }
    *out_db = db;
    return RB_OK;
}

int rb_run_wal_checkpoint_truncate(sqlite3 *db) {
    sqlite3_stmt *s = NULL; int busy = 1;
    /* SQLite already waits up to busy_timeout per attempt. */
    if (sqlite3_prepare_v2(db, "PRAGMA wal_checkpoint(TRUNCATE)", -1, &s, NULL) != SQLITE_OK) return RB_ERR_SQLITE;
    if (sqlite3_step(s) == SQLITE_ROW) busy = sqlite3_column_int(s, 0);
    sqlite3_finalize(s);
    return busy ? RB_ERR_BUSY : RB_OK;
}

int rb_run_wal_scrub_and_vacuum(sqlite3 *db, const char *path, int *out_swapped) {
    (void)path;
    if (out_swapped) *out_swapped = 0;
    sqlite3_stmt *s = NULL;
    int64_t red_before = 0;
    int st = SQLITE_ERROR;
    if (sqlite3_prepare_v2(db, "SELECT redacted FROM wal_scrub WHERE id = 1", -1, &s, NULL) != SQLITE_OK) {
        sqlite3_close(db);
        return RB_ERR_WAL_SCRUB;
    }
    st = sqlite3_step(s);
    if (st == SQLITE_ROW) {
        red_before = sqlite3_column_int64(s, 0);
    }
    sqlite3_finalize(s);
    if (st != SQLITE_ROW) {
        sqlite3_close(db);
        return RB_ERR_WAL_SCRUB;
    }

    if (sqlite3_prepare_v2(db, "PRAGMA data_version", -1, &s, NULL) == SQLITE_OK) {
        (void)sqlite3_step(s);
        sqlite3_finalize(s);
    }

    /* Strictly SQLite-coordinated maintenance: never unlink -wal/-shm or rename over a live DB. */
    if (rb_run_wal_checkpoint_truncate(db) != RB_OK) {
        sqlite3_close(db);
        return RB_ERR_WAL_SCRUB;
    }
    if (rb_acknowledge_scrub(db, red_before) != RB_OK) {
        sqlite3_close(db);
        return RB_ERR_WAL_SCRUB;
    }
    if (rb_run_wal_checkpoint_truncate(db) != RB_OK) {
        sqlite3_close(db);
        return RB_ERR_WAL_SCRUB;
    }
    sqlite3_close(db);
    if (out_swapped) *out_swapped = 1;
    return RB_OK;
}

/* ---- Tokenizer & BM25 ranking ---- */

static const char *STOP_WORDS[] = {
    "a", "o", "e", "de", "da", "do", "das", "dos", "em", "no", "na", "nos", "nas",
    "um", "uma", "uns", "umas", "para", "por", "com", "sem", "que", "se", "ao", "aos",
    "as", "os", "ou", "mas", "como", "mais", "muito", "ja", "nao", "sim", "seu", "sua",
    "seus", "suas", "ele", "ela", "eles", "elas", "isso", "esse", "essa", "este", "esta",
    "foi", "ser", "sao", "tem", "ter", "pra", "pro", "pela", "pelo", "pelas", "pelos",
    "the", "an", "and", "or", "of", "to", "in", "on", "at", "for", "with", "without",
    "is", "are", "was", "were", "be", "been", "it", "its", "this", "that", "these",
    "those", "by", "from", "not", "yes", "does", "did", NULL
};

int rb_is_stop_word(const char *tok) {
    for (int i = 0; STOP_WORDS[i]; i++) if (strcmp(tok, STOP_WORDS[i]) == 0) return 1;
    return 0;
}

int rb_fold_cp(uint32_t cp, char *out) {
    if (cp >= 0x0300 && cp <= 0x036f) return 0;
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
    return -1;
}

void rb_stem_token(const char *tok, char *out, size_t cap) {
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

static void bump_term(TermCount **arr, size_t *n, size_t *cap, const char *tok, int stop) {
    for (size_t i = 0; i < *n; i++) {
        if (strcmp((*arr)[i].term, tok) == 0) { (*arr)[i].all++; if (!stop) (*arr)[i].kept++; return; }
    }
    if (*n == *cap) { size_t nc = *cap == 0 ? 16 : *cap * 2; *arr = realloc(*arr, nc * sizeof(TermCount)); *cap = nc; }
    snprintf((*arr)[*n].term, 128, "%s", tok);
    (*arr)[*n].all = 1; (*arr)[*n].kept = stop ? 0 : 1; (*n)++;
}

void rb_tokenize_counts(const char *text, TermCount **exact, size_t *n_exact,
                        TermCount **stems, size_t *n_stems, int *len_all, int *len_kept) {
    *exact = NULL; *n_exact = 0; size_t ce = 0;
    *stems = NULL; *n_stems = 0; size_t cs = 0;
    *len_all = 0; *len_kept = 0;
    if (!text) return;
    size_t slen = strlen(text), pos = 0;
    char tok[128]; size_t tlen = 0;
    while (pos <= slen) {
        int kind = -1; char folded = 0;
        if (pos < slen) { uint32_t cp = rb_utf8_decode((const unsigned char *)text, slen, &pos); kind = rb_fold_cp(cp, &folded); }
        else pos++;
        if (kind == 0) continue;
        if (kind == 1) { if (tlen < sizeof(tok) - 1) tok[tlen++] = folded; }
        else if (tlen > 0) {
            tok[tlen] = '\0';
            if (tlen > 1 || (tok[0] >= '0' && tok[0] <= '9')) {
                int stop = rb_is_stop_word(tok);
                (*len_all)++; if (!stop) (*len_kept)++;
                bump_term(exact, n_exact, &ce, tok, stop);
                char st[128]; rb_stem_token(tok, st, sizeof(st));
                bump_term(stems, n_stems, &cs, st, stop);
            }
            tlen = 0;
        }
    }
}

int rb_index_memory_terms(RbDb *db, int64_t position, const char *memory_id,
                          const char *scope, int64_t seq, const char *text) {
    TermCount *exact = NULL, *stems = NULL; size_t ne = 0, ns = 0; int la = 0, lk = 0;
    rb_tokenize_counts(text, &exact, &ne, &stems, &ns, &la, &lk);
    RbStmt *s = NULL;
    if (rb_prepare(db, "INSERT INTO term_docs (position, memory_id, scope, seq, length_all, length_kept) VALUES (?, ?, ?, ?, ?, ?)", &s) != SQLITE_OK) { free(exact); free(stems); return RB_ERR_SQLITE; }
    rb_bind_int(s, 1, position); rb_bind_text(s, 2, memory_id);
    rb_bind_text(s, 3, scope); rb_bind_int(s, 4, seq);
    rb_bind_int(s, 5, la); rb_bind_int(s, 6, lk);
    int rc = rb_step(s); rb_finalize(s);
    if (rc != SQLITE_DONE) { free(exact); free(stems); return RB_ERR_SQLITE; }

    if (rb_prepare(db, "INSERT INTO term_scopes (scope, memories, length_all, length_kept) VALUES (?, 1, ?, ?) ON CONFLICT (scope) DO UPDATE SET memories = term_scopes.memories + 1, length_all = term_scopes.length_all + excluded.length_all, length_kept = term_scopes.length_kept + excluded.length_kept", &s) != SQLITE_OK) { free(exact); free(stems); return RB_ERR_SQLITE; }
    rb_bind_text(s, 1, scope); rb_bind_int(s, 2, la); rb_bind_int(s, 3, lk);
    rc = rb_step(s); rb_finalize(s);
    if (rc != SQLITE_DONE) { free(exact); free(stems); return RB_ERR_SQLITE; }

    if (rb_prepare(db, "INSERT INTO term_postings (scope, form, term, position, count_all, count_kept) VALUES (?, ?, ?, ?, ?, ?)", &s) != SQLITE_OK) { free(exact); free(stems); return RB_ERR_SQLITE; }
    for (size_t i = 0; i < ne; i++) {
        rb_reset(s);
        rb_bind_text(s, 1, scope); rb_bind_int(s, 2, 0);
        rb_bind_text(s, 3, exact[i].term); rb_bind_int(s, 4, position);
        rb_bind_int(s, 5, exact[i].all); rb_bind_int(s, 6, exact[i].kept);
        if (rb_step(s) != SQLITE_DONE) { rb_finalize(s); free(exact); free(stems); return RB_ERR_SQLITE; }
    }
    for (size_t i = 0; i < ns; i++) {
        rb_reset(s);
        rb_bind_text(s, 1, scope); rb_bind_int(s, 2, 1);
        rb_bind_text(s, 3, stems[i].term); rb_bind_int(s, 4, position);
        rb_bind_int(s, 5, stems[i].all); rb_bind_int(s, 6, stems[i].kept);
        if (rb_step(s) != SQLITE_DONE) { rb_finalize(s); free(exact); free(stems); return RB_ERR_SQLITE; }
    }
    rb_finalize(s); free(exact); free(stems);
    return RB_OK;
}

int rb_remove_memory_terms(RbDb *db, int64_t position) {
    RbStmt *s = NULL; char scope[264] = {0}; int la = 0, lk = 0, found = 0;
    if (rb_prepare(db, "SELECT scope, length_all, length_kept FROM term_docs WHERE position = ?", &s) != SQLITE_OK) return RB_ERR_SQLITE;
    rb_bind_int(s, 1, position);
    int st = rb_step(s);
    if (st == SQLITE_ROW) {
        const char *sc = rb_text(s, 0);
        if (sc) snprintf(scope, sizeof(scope), "%s", (const char *)sc);
        la = rb_int(s, 1); lk = rb_int(s, 2); found = 1;
    }
    rb_finalize(s);
    if (st != SQLITE_ROW && st != SQLITE_DONE) return RB_ERR_SQLITE;
    if (!found) return RB_OK;
    if (rb_prepare(db, "DELETE FROM term_postings WHERE position = ?", &s) != SQLITE_OK) return RB_ERR_SQLITE;
    rb_bind_int(s, 1, position); st = rb_step(s); rb_finalize(s);
    if (st != SQLITE_DONE) return RB_ERR_SQLITE;
    if (rb_prepare(db, "DELETE FROM term_docs WHERE position = ?", &s) != SQLITE_OK) return RB_ERR_SQLITE;
    rb_bind_int(s, 1, position); st = rb_step(s); rb_finalize(s);
    if (st != SQLITE_DONE) return RB_ERR_SQLITE;
    if (rb_prepare(db, "UPDATE term_scopes SET memories = memories - 1, length_all = length_all - ?, length_kept = length_kept - ? WHERE scope = ?", &s) != SQLITE_OK) return RB_ERR_SQLITE;
    rb_bind_int(s, 1, la); rb_bind_int(s, 2, lk); rb_bind_text(s, 3, scope);
    st = rb_step(s); rb_finalize(s);
    if (st != SQLITE_DONE) return RB_ERR_SQLITE;
    if (rb_prepare(db, "DELETE FROM term_scopes WHERE scope = ? AND memories <= 0", &s) != SQLITE_OK) return RB_ERR_SQLITE;
    rb_bind_text(s, 1, scope); st = rb_step(s); rb_finalize(s);
    if (st != SQLITE_DONE) return RB_ERR_SQLITE;
    return RB_OK;
}

int rb_split_scopes(const char *scopes_nl, char ***out_arr, size_t *out_n) {
    *out_arr = NULL; *out_n = 0;
    if (!scopes_nl || !scopes_nl[0]) return 0;
    size_t cap = 8, n = 0;
    char **arr = malloc(cap * sizeof(char *));
    if (!arr) return 0;
    const char *p = scopes_nl;
    while (*p) {
        const char *sep = strchr(p, '\n');
        size_t len = sep ? (size_t)(sep - p) : strlen(p);
        if (len > 0) {
            int dup = 0;
            for (size_t i = 0; i < n; i++) if (strlen(arr[i]) == len && strncmp(arr[i], p, len) == 0) { dup = 1; break; }
            if (!dup) {
                char *copy = malloc(len + 1); memcpy(copy, p, len); copy[len] = '\0';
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

void rb_free_scopes(char **arr, size_t n) {
    for (size_t i = 0; i < n; i++) free(arr[i]);
    free(arr);
}

typedef struct {
    int64_t pos, seq;
    char id[260];
    int used, length, ef[RB_MAX_QUERY_TERMS], sf[RB_MAX_QUERY_TERMS];
} PosAcc;

static int cmp_hits(const void *a, const void *b) {
    const Hit *ha = (const Hit *)a, *hb = (const Hit *)b;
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

static int pos_tab_grow(PosAcc **tab, size_t *cap, size_t *count) {
    if ((*count + 1) * 2 <= *cap) return 1;
    size_t ncap = (*cap == 0) ? 64 : (*cap * 2);
    PosAcc *nt = calloc(ncap, sizeof(PosAcc));
    if (!nt) return 0;
    for (size_t i = 0; i < *cap; i++) {
        if ((*tab)[i].used) { nt[pos_hash_idx(nt, ncap, (*tab)[i].pos)] = (*tab)[i]; }
    }
    free(*tab); *tab = nt; *cap = ncap; return 1;
}

int rb_rank_posting_indexed(RbDb *db, char **scopes, size_t nscopes,
                            const char *query, int64_t limit,
                            Hit **out_hits, size_t *out_n, int *out_empty_terms) {
    *out_hits = NULL; *out_n = 0;
    if (out_empty_terms) *out_empty_terms = 0;
    if (nscopes == 0 || !query || !query[0]) { if (out_empty_terms) *out_empty_terms = 1; return RB_OK; }

    TermCount *q_all = NULL, *q_unused = NULL; size_t nqa = 0, nu = 0; int qla = 0, qlk = 0;
    rb_tokenize_counts(query, &q_all, &nqa, &q_unused, &nu, &qla, &qlk);
    free(q_unused);
    if (nqa == 0) { free(q_all); if (out_empty_terms) *out_empty_terms = 1; return RB_OK; }
    int keep_stops = (qlk == 0);
    char q_exact[RB_MAX_QUERY_TERMS][128], q_stem[RB_MAX_QUERY_TERMS][128];
    size_t nq = 0;
    for (size_t i = 0; i < nqa && nq < RB_MAX_QUERY_TERMS; i++) {
        if (!keep_stops && q_all[i].kept == 0) continue;
        snprintf(q_exact[nq], 128, "%s", q_all[i].term);
        rb_stem_token(q_all[i].term, q_stem[nq], 128);
        nq++;
    }
    free(q_all);
    if (nq == 0) { if (out_empty_terms) *out_empty_terms = 1; return RB_OK; }

    SBuf ph; rb_sb_init(&ph);
    for (size_t i = 0; i < nscopes; i++) { if (i > 0) rb_sb_putc(&ph, ','); rb_sb_putc(&ph, '?'); }
    SBuf sql_stat; rb_sb_init(&sql_stat);
    rb_sb_puts(&sql_stat, "SELECT coalesce(sum(memories),0), coalesce(sum(length_all),0), coalesce(sum(length_kept),0) FROM term_scopes WHERE scope IN (");
    rb_sb_puts(&sql_stat, ph.data); rb_sb_putc(&sql_stat, ')');
    RbStmt *s = NULL; int64_t n_docs = 0, sum_all = 0, sum_kept = 0;
    if (rb_prepare(db, sql_stat.data, &s) == SQLITE_OK) {
        for (size_t i = 0; i < nscopes; i++) rb_bind_text(s, (int)(i + 1), scopes[i]);
        if (rb_step(s) == SQLITE_ROW) { n_docs = rb_int(s, 0); sum_all = rb_int(s, 1); sum_kept = rb_int(s, 2); }
        rb_finalize(s);
    }
    rb_sb_free(&sql_stat);
    if (db->error || n_docs == 0) { rb_sb_free(&ph); return db->error; }
    double avgdl = (double)(keep_stops ? sum_all : sum_kept) / (double)n_docs;
    if (avgdl <= 0.0) avgdl = 1.0;

    SBuf sql_post; rb_sb_init(&sql_post);
    rb_sb_puts(&sql_post, "SELECT p.position, p.count_all, p.count_kept, d.seq, d.length_all, d.length_kept, d.memory_id "
                         "FROM term_postings p JOIN term_docs d ON d.position=p.position AND d.scope=p.scope WHERE p.scope IN (");
    rb_sb_puts(&sql_post, ph.data); rb_sb_puts(&sql_post, ") AND form = ? AND term = ?");
    RbStmt *ps = NULL;
    if (rb_prepare(db, sql_post.data, &ps) != SQLITE_OK) { rb_sb_free(&sql_post); rb_sb_free(&ph); return RB_ERR_SQLITE; }
    PosAcc *tab = calloc(64, sizeof(PosAcc)); size_t tcap = 64, tcnt = 0;
    if (!tab) { rb_finalize(ps); rb_sb_free(&sql_post); rb_sb_free(&ph); return RB_ERR_IO; }
    double idf_e[RB_MAX_QUERY_TERMS] = {0}, idf_s[RB_MAX_QUERY_TERMS] = {0};
    for (size_t t = 0; t < nq; t++) {
        for (int form = 0; form <= 1; form++) {
            rb_reset(ps);
            for (size_t i = 0; i < nscopes; i++) rb_bind_text(ps, (int)(i + 1), scopes[i]);
            rb_bind_int(ps, (int)(nscopes + 1), form);
            rb_bind_text(ps, (int)(nscopes + 2), form == 0 ? q_exact[t] : q_stem[t]);
            int64_t df = 0;
            while (rb_step(ps) == SQLITE_ROW) {
                int64_t pos = rb_int(ps, 0);
                int f = keep_stops ? rb_int(ps, 1) : rb_int(ps, 2);
                if (f <= 0) continue;
                df++;
                if (!pos_tab_grow(&tab, &tcap, &tcnt)) { db->error = RB_ERR_IO; break; }
                size_t idx = pos_hash_idx(tab, tcap, pos);
                if (!tab[idx].used) {
                    tab[idx].used = 1; tab[idx].pos = pos; tcnt++;
                    tab[idx].seq = rb_int(ps, 3);
                    tab[idx].length = rb_int(ps, keep_stops ? 4 : 5);
                    snprintf(tab[idx].id, sizeof(tab[idx].id), "%s", rb_text(ps, 6));
                }
                if (form == 0) tab[idx].ef[t] += f; else tab[idx].sf[t] += f;
            }
            double idf = log(1.0 + ((double)n_docs - (double)df + 0.5) / ((double)df + 0.5));
            if (form == 0) idf_e[t] = idf; else idf_s[t] = idf;
        }
    }
    rb_finalize(ps); rb_sb_free(&sql_post); rb_sb_free(&ph);
    if (db->error || tcnt == 0) { free(tab); return db->error; }

    Hit *scored = calloc(tcnt, sizeof(Hit)); size_t nsc = 0;
    if (!scored) { free(tab); return RB_ERR_IO; }
    for (size_t i = 0; i < tcap; i++) {
        if (!tab[i].used) continue;
        double dl = tab[i].length;
        double norm = RB_BM25_K1 * (1.0 - RB_BM25_B + (RB_BM25_B * dl) / avgdl);
        double score = 0.0;
        for (size_t t = 0; t < nq; t++) {
            if (tab[i].ef[t] > 0) score += (idf_e[t] * (double)tab[i].ef[t] * (RB_BM25_K1 + 1.0)) / ((double)tab[i].ef[t] + norm);
            else if (tab[i].sf[t] > 0) score += RB_BM25_STEM_W * ((idf_s[t] * (double)tab[i].sf[t] * (RB_BM25_K1 + 1.0)) / ((double)tab[i].sf[t] + norm));
        }
        if (score > 0.0) {
            Hit *h = &scored[nsc++];
            h->pos = tab[i].pos; h->seq = tab[i].seq; h->score = score;
            strcpy(h->id, tab[i].id);
        }
    }
    free(tab);
    if (nsc > 1) qsort(scored, nsc, sizeof(Hit), cmp_hits);

    RbStmt *ms = NULL;
    rb_prepare(db, "SELECT id, scope, pinned, noted_at, revision_number, revised_at, provenance, text, status FROM memories WHERE position = ? AND status = 'live'", &ms);
    size_t kept = 0;
    for (size_t i = 0; i < nsc && (limit <= 0 || kept < (size_t)limit); i++) {
        rb_reset(ms); rb_bind_int(ms, 1, scored[i].pos);
        if (rb_step(ms) != SQLITE_ROW) continue;
        int allowed = 0;
        for (size_t j = 0; j < nscopes; ++j)
            if (!strcmp(scopes[j], rb_text(ms, 1))) allowed = 1;
        if (!allowed || strcmp(scored[i].id, rb_text(ms, 0))) { db->error = RB_ERR_INTEGRITY; break; }
        Hit *h = &scored[kept++];
        h->pos = scored[i].pos; h->seq = scored[i].seq; h->score = scored[i].score;
        snprintf(h->id, sizeof(h->id), "%s", rb_text(ms, 0));
        snprintf(h->scope, sizeof(h->scope), "%s", rb_text(ms, 1));
        h->pinned = rb_int(ms, 2); h->noted_at = rb_int(ms, 3);
        h->rev = rb_int(ms, 4); h->at = rb_int(ms, 5);
        rb_extract_trust(rb_text(ms, 6), h->trust, sizeof(h->trust));
        snprintf(h->text, sizeof(h->text), "%s", rb_text(ms, 7));
        snprintf(h->status, sizeof(h->status), "%s", rb_text(ms, 8));
    }
    rb_finalize(ms);
    if (db->error) { free(scored); return db->error; }
    *out_hits = scored; *out_n = kept;
    return RB_OK;
}

/* ---- Core DB mutations & serializers ---- */

static int check_existing_op(RbDb *db, const char *pid, const char *op_id, const char *expected_fp,
                             char *out_mem_id, size_t out_mem_cap, int64_t *out_at, int64_t *out_seq) {
    RbStmt *s = NULL;
    if (rb_prepare(db, "SELECT fingerprint, memory_id, at, seq,"
                       " EXISTS(SELECT 1 FROM memories m WHERE m.id = ops.memory_id)"
                       " FROM ops WHERE principal_id = ? AND op_id = ?", &s) != SQLITE_OK) return RB_ERR_SQLITE;
    rb_bind_text(s, 1, pid);
    rb_bind_text(s, 2, op_id);
    int step = rb_step(s);
    if (step == SQLITE_DONE) { rb_finalize(s); return 0; }
    if (step != SQLITE_ROW) { rb_finalize(s); return RB_ERR_SQLITE; }
    const char *fp = (rb_is_null(s, 0)) ? NULL : rb_text(s, 0);
    const char *mid = rb_text(s, 1);
    int64_t at = rb_int(s, 2), seq = rb_int(s, 3);
    if (!fp || strcmp(fp, expected_fp) != 0) { rb_finalize(s); return RB_ERR_CONFLICT; }
    if (!rb_int(s, 4)) { rb_finalize(s); return RB_ERR_INTEGRITY; }
    if (out_mem_id && out_mem_cap > 0 && mid) snprintf(out_mem_id, out_mem_cap, "%s", mid);
    if (out_at) *out_at = at;
    if (out_seq) *out_seq = seq;
    rb_finalize(s);
    return 1;
}

static void build_prov_json(const ProvInput *prov, const char *trust, const char *op_id, SBuf *out) {
    rb_sb_puts(out, "{\"agent\":"); rb_sb_json_str(out, prov->agent[0] ? prov->agent : "unknown");
    rb_sb_puts(out, ",\"harness\":"); rb_sb_json_str(out, prov->harness[0] ? prov->harness : "cli");
    rb_sb_puts(out, ",\"model\":"); rb_sb_json_str(out, prov->model[0] ? prov->model : "unknown");
    rb_sb_puts(out, ",\"host\":"); rb_sb_json_str(out, prov->host[0] ? prov->host : "unknown");
    if (prov->has_source && prov->source[0]) { rb_sb_puts(out, ",\"source\":"); rb_sb_json_str(out, prov->source); }
    rb_sb_puts(out, ",\"trust\":"); rb_sb_json_str(out, trust && trust[0] ? trust : "agent");
    rb_sb_puts(out, ",\"opId\":"); rb_sb_json_str(out, op_id);
    rb_sb_putc(out, '}');
}

int rb_db_note_in_tx(RbDb *db, const char *scope, const char *text, const char *id,
                     const char *op_id, const char *principal_id, const ProvInput *prov,
                     const char *trust, int pinned, int64_t now_ms,
                     const char *fp_override, int skip_op_check,
                     char *out_actual_id, size_t out_actual_cap,
                     int64_t *out_at, int64_t *out_seq, int *out_replayed) {
    if (out_replayed) *out_replayed = 0;
    const char *pid = (principal_id && principal_id[0]) ? principal_id : "uid-0";
    char fp[65];
    if (fp_override) snprintf(fp, sizeof(fp), "%s", fp_override);
    else rb_compute_op_fingerprint("note", scope, pid, text, pinned, trust, prov->agent, prov->harness, prov->model, prov->host, prov->has_source ? prov->source : NULL, fp);
    if (!skip_op_check) {
        int existing = check_existing_op(db, pid, op_id, fp, out_actual_id, out_actual_cap, out_at, out_seq);
        if (existing < 0) return existing;
        if (existing == 1) { if (out_replayed) *out_replayed = 1; return RB_OK; }
    }

    SBuf pj; rb_sb_init(&pj);
    build_prov_json(prov, trust, op_id, &pj);
    RbStmt *s = NULL;
    int64_t seq = 0;
    if (rb_event_seq(db, "note", id, scope, &seq) != RB_OK) { rb_sb_free(&pj); return RB_ERR_SQLITE; }

    SBuf evt; rb_sb_init(&evt);
    rb_sb_puts(&evt, "{\"format\":1,\"kind\":\"note\",\"seq\":"); rb_sb_i64(&evt, seq);
    rb_sb_puts(&evt, ",\"memoryId\":"); rb_sb_json_str(&evt, id);
    rb_sb_puts(&evt, ",\"scope\":"); rb_sb_json_str(&evt, scope);
    rb_sb_puts(&evt, ",\"principalId\":"); rb_sb_json_str(&evt, pid);
    rb_sb_puts(&evt, pinned ? ",\"pinned\":true,\"revision\":{\"number\":1,\"text\":" : ",\"pinned\":false,\"revision\":{\"number\":1,\"text\":");
    rb_sb_json_str(&evt, text); rb_sb_puts(&evt, ",\"at\":"); rb_sb_i64(&evt, now_ms);
    rb_sb_puts(&evt, ",\"provenance\":"); rb_sb_putn(&evt, pj.data, pj.len); rb_sb_puts(&evt, "}}");
    if (rb_prepare(db, "UPDATE events SET body = ? WHERE seq = ?", &s) != SQLITE_OK) { rb_sb_free(&evt); rb_sb_free(&pj); return RB_ERR_SQLITE; }
    rb_bind_text(s, 1, evt.data); rb_bind_int(s, 2, seq);
    int urc = rb_step(s); rb_finalize(s); rb_sb_free(&evt);
    if (urc != SQLITE_DONE) { rb_sb_free(&pj); return RB_ERR_SQLITE; }

    int64_t pos = 0;
    if (rb_prepare(db, "INSERT INTO memories (id, scope, seq, pinned, noted_at, revision_number, text, revised_at, provenance, status, superseded_by, sources, origin) VALUES (?, ?, ?, ?, ?, 1, ?, ?, ?, 'live', NULL, NULL, NULL) RETURNING position", &s) != SQLITE_OK) { rb_sb_free(&pj); return RB_ERR_SQLITE; }
    rb_bind_text(s, 1, id); rb_bind_text(s, 2, scope);
    rb_bind_int(s, 3, seq); rb_bind_int(s, 4, pinned ? 1 : 0); rb_bind_int(s, 5, rb_db_clock(db, now_ms));
    rb_bind_text(s, 6, text); rb_bind_int(s, 7, now_ms);
    rb_bind_text(s, 8, pj.data);
    int src = rb_step(s); if (src == SQLITE_ROW) pos = rb_int(s, 0);
    rb_finalize(s); rb_sb_free(&pj);
    if (src != SQLITE_ROW) return RB_ERR_SQLITE;
    int irc = rb_index_memory_terms(db, pos, id, scope, seq, text);
    if (irc != RB_OK) return irc;
    if (!skip_op_check || fp_override != NULL) {
        if (rb_prepare(db, "INSERT INTO ops (principal_id, op_id, fingerprint, memory_id, at, seq) VALUES (?, ?, ?, ?, ?, ?)", &s) != SQLITE_OK) return RB_ERR_SQLITE;
        rb_bind_text(s, 1, pid); rb_bind_text(s, 2, op_id);
        rb_bind_text(s, 3, fp); rb_bind_text(s, 4, id);
        rb_bind_int(s, 5, now_ms); rb_bind_int(s, 6, seq);
        int orc = rb_step(s); rb_finalize(s);
        if (orc != SQLITE_DONE) return RB_ERR_SQLITE;
    }
    if (out_actual_id && out_actual_cap > 0) snprintf(out_actual_id, out_actual_cap, "%s", id);
    if (out_at) *out_at = now_ms;
    if (out_seq) *out_seq = seq;
    return RB_OK;
}

int rb_db_retract_one_in_tx(RbDb *db, int64_t pos, const char *memory_id,
                            const char *scope, const char *principal_id) {
    int rrc = rb_remove_memory_terms(db, pos);
    if (rrc != RB_OK) return rrc;
    RbStmt *s = NULL;
    int64_t seq = 0;
    if (rb_event_seq(db, "retract", memory_id, scope, &seq) != RB_OK) return RB_ERR_SQLITE;
    SBuf eb; rb_sb_init(&eb);
    rb_sb_puts(&eb, "{\"format\":1,\"kind\":\"retract\",\"seq\":"); rb_sb_i64(&eb, seq);
    rb_sb_puts(&eb, ",\"memoryId\":"); rb_sb_json_str(&eb, memory_id);
    rb_sb_puts(&eb, ",\"scope\":"); rb_sb_json_str(&eb, scope);
    rb_sb_puts(&eb, ",\"principalId\":"); rb_sb_json_str(&eb, principal_id ? principal_id : "uid-0"); rb_sb_putc(&eb, '}');
    if (rb_prepare(db, "UPDATE events SET body = ? WHERE seq = ?", &s) != SQLITE_OK) { rb_sb_free(&eb); return RB_ERR_SQLITE; }
    rb_bind_text(s, 1, eb.data); rb_bind_int(s, 2, seq);
    int step = rb_step(s); rb_finalize(s); rb_sb_free(&eb);
    if (step != SQLITE_DONE) return RB_ERR_SQLITE;
    if (rb_prepare(db, "UPDATE memories SET status = 'retracted', seq = ? WHERE position = ?", &s) != SQLITE_OK) return RB_ERR_SQLITE;
    rb_bind_int(s, 1, seq); rb_bind_int(s, 2, pos);
    step = rb_step(s); rb_finalize(s);
    return step == SQLITE_DONE ? RB_OK : RB_ERR_SQLITE;
}

typedef struct { int64_t pos; char *id; char *scope; } DerivedRetract;

int rb_retract_derived_summaries_in_tx(RbDb *db, const char *root_id, const char *pid, const char *caller_trust) {
    IdList seen = {0}; DerivedRetract *list = NULL; size_t nr = 0, capr = 0;
    int crank = rb_trust_rank(caller_trust);
    int rc = rb_id_list_push(&seen, root_id); if (rc != RB_OK) return rc;
    for (size_t qi = 0; qi < seen.len; qi++) {
        RbStmt *s = NULL;
        if (rb_prepare(db,
                db->pg ? "SELECT position, id, scope, status, provenance FROM memories WHERE origin IS NULL "
                         "AND sources IS NOT NULL AND sources::jsonb @> jsonb_build_array(jsonb_build_object('memoryId',?::text)) ORDER BY position" :
                "SELECT position, id, scope, status, provenance FROM memories "
                "WHERE sources IS NOT NULL AND origin IS NULL "
                "AND EXISTS (SELECT 1 FROM json_each(memories.sources) WHERE json_extract(value, '$.memoryId') = ?) ORDER BY position", &s) != SQLITE_OK) { rc = RB_ERR_SQLITE; goto cleanup; }
        rb_bind_text(s, 1, seen.items[qi]);
        int step;
        while ((step = rb_step(s)) == SQLITE_ROW) {
            int64_t dpos = rb_int(s, 0);
            const char *did = rb_text(s, 1);
            const char *dsc = rb_text(s, 2);
            const char *dst = rb_text(s, 3);
            const char *dprov = rb_text(s, 4);
            if (!did || !dsc || !dst || rb_id_list_has(&seen, did)) continue;
            rb_id_list_push(&seen, did);
            if (strcmp(dst, "live") == 0) {
                char dt[16]; rb_extract_trust(dprov, dt, sizeof(dt));
                if (crank < rb_trust_rank(dt)) { rb_finalize(s); rc = RB_ERR_SECURITY; goto cleanup; }
                if (nr == capr) { capr = capr == 0 ? 16 : capr * 2; list = realloc(list, capr * sizeof(DerivedRetract)); }
                list[nr].pos = dpos; list[nr].id = strdup(did); list[nr].scope = strdup(dsc); nr++;
            }
        }
        rb_finalize(s);
        if (step != SQLITE_DONE) { rc = RB_ERR_SQLITE; goto cleanup; }
    }
    for (size_t i = 0; i < nr; i++) {
        rc = rb_db_retract_one_in_tx(db, list[i].pos, list[i].id, list[i].scope, pid);
        if (rc != RB_OK) goto cleanup;
    }
    rc = RB_OK;
cleanup:
    for (size_t i = 0; i < nr; i++) { free(list[i].id); free(list[i].scope); }
    free(list); rb_id_list_free(&seen);
    return rc;
}

/* Distinguish a readable but non-writable global memory from an invisible id. */
static int missing_local_id(RbDb *db, const char *id) {
    const char *global = getenv("RELEMBRA_GLOBAL_SCOPE");
    if (!global || !*global) return RB_ERR_NOT_FOUND;
    RbStmt *s = NULL;
    if (rb_prepare(db, "SELECT 1 FROM memories WHERE id=? AND scope=? AND status != 'retracted'", &s) != SQLITE_OK) return RB_ERR_SQLITE;
    rb_bind_text(s, 1, id);
    rb_bind_text(s, 2, global);
    int step = rb_step(s);
    rb_finalize(s);
    return step == SQLITE_ROW ? RB_ERR_SCOPE_DENIED : RB_ERR_NOT_FOUND;
}

int rb_db_retract_in_tx(RbDb *db, const char *scope, const char *memory_id,
                        const char *principal_id, const char *caller_trust) {
    RbStmt *s = NULL; int64_t pos = -1; char ttrust[16] = "untrusted"; char st[20] = {0};
    if (rb_prepare(db, "SELECT position, provenance, status FROM memories WHERE id = ? AND scope = ?", &s) != SQLITE_OK) return RB_ERR_SQLITE;
    rb_bind_text(s, 1, memory_id); rb_bind_text(s, 2, scope);
    if (rb_step(s) == SQLITE_ROW) {
        pos = rb_int(s, 0);
        rb_extract_trust(rb_text(s, 1), ttrust, sizeof(ttrust));
        snprintf(st, sizeof(st), "%s", rb_text(s, 2));
    }
    rb_finalize(s);
    if (pos < 0) return missing_local_id(db, memory_id);
    if (strcmp(st, "retracted") == 0) return RB_OK; /* idempotent */
    if (strcmp(st, "live") != 0) return RB_ERR_STATE;
    if (rb_trust_rank(caller_trust) < rb_trust_rank(ttrust)) return RB_ERR_SECURITY;
    int rc = rb_retract_derived_summaries_in_tx(db, memory_id, principal_id, caller_trust);
    if (rc != RB_OK) return rc;
    return rb_db_retract_one_in_tx(db, pos, memory_id, scope, principal_id);
}

int rb_db_supersede_in_tx(RbDb *db, const char *scope, const char *target_id, const char *new_id,
                          const char *text, const char *op_id, const char *principal_id,
                          const ProvInput *prov, const char *trust, const char *caller_trust,
                          int pinned, int64_t now_ms,
                          char *out_actual_id, size_t out_actual_cap,
                          int64_t *out_at, int64_t *out_seq, int *out_replayed) {
    if (out_replayed) *out_replayed = 0;
    const char *pid = (principal_id && principal_id[0]) ? principal_id : "uid-0";
    char sup_fp[65];
    rb_compute_op_fingerprint("supersede", target_id, pid, text, pinned, trust, prov->agent, prov->harness, prov->model, prov->host, prov->has_source ? prov->source : NULL, sup_fp);
    int existing = check_existing_op(db, pid, op_id, sup_fp, out_actual_id, out_actual_cap, out_at, out_seq);
    if (existing < 0) return existing;
    if (existing == 1) {
        RbStmt *sc = NULL; int scope_ok = 0;
        if (rb_prepare(db, "SELECT scope FROM memories WHERE id = ?1 UNION ALL SELECT scope FROM tombstones WHERE id = ?1 LIMIT 1", &sc) != SQLITE_OK) return RB_ERR_SQLITE;
        rb_bind_text(sc, 1, out_actual_id);
        if (rb_step(sc) == SQLITE_ROW) {
            const char *rs = rb_text(sc, 0);
            if (rs && strcmp(rs, scope) == 0) scope_ok = 1;
        }
        rb_finalize(sc);
        if (!scope_ok) return RB_ERR_NOT_FOUND;
        if (out_replayed) *out_replayed = 1;
        return RB_OK;
    }

    RbStmt *s = NULL; int64_t pos = -1; int is_sum = 0; char ttrust[16] = "untrusted"; char st[20] = {0};
    if (rb_prepare(db, "SELECT position, provenance, sources, status FROM memories WHERE id = ? AND scope = ?", &s) != SQLITE_OK) return RB_ERR_SQLITE;
    rb_bind_text(s, 1, target_id); rb_bind_text(s, 2, scope);
    if (rb_step(s) == SQLITE_ROW) {
        pos = rb_int(s, 0);
        rb_extract_trust(rb_text(s, 1), ttrust, sizeof(ttrust));
        is_sum = (!rb_is_null(s, 2));
        snprintf(st, sizeof(st), "%s", rb_text(s, 3));
    }
    rb_finalize(s);
    if (pos < 0) return RB_ERR_NOT_FOUND;
    if (strcmp(st, "live") != 0) return RB_ERR_STATE;
    if (is_sum) return RB_ERR_SUMMARY_SUP;
    if (rb_trust_rank(caller_trust) < rb_trust_rank(ttrust)) return RB_ERR_SECURITY;

    int rc = rb_retract_derived_summaries_in_tx(db, target_id, pid, caller_trust);
    if (rc != RB_OK) return rc;
    rc = rb_db_note_in_tx(db, scope, text, new_id, op_id, pid, prov, trust, pinned, now_ms, sup_fp, 1, out_actual_id, out_actual_cap, out_at, out_seq, out_replayed);
    if (rc != RB_OK) return rc;
    rc = rb_remove_memory_terms(db, pos); if (rc != RB_OK) return rc;

    int64_t sseq = 0;
    if (rb_event_seq(db, "supersede", target_id, scope, &sseq) != RB_OK) return RB_ERR_SQLITE;
    SBuf eb; rb_sb_init(&eb);
    rb_sb_puts(&eb, "{\"format\":1,\"kind\":\"supersede\",\"seq\":"); rb_sb_i64(&eb, sseq);
    rb_sb_puts(&eb, ",\"memoryId\":"); rb_sb_json_str(&eb, target_id);
    rb_sb_puts(&eb, ",\"scope\":"); rb_sb_json_str(&eb, scope);
    rb_sb_puts(&eb, ",\"principalId\":"); rb_sb_json_str(&eb, pid);
    rb_sb_puts(&eb, ",\"by\":"); rb_sb_json_str(&eb, new_id); rb_sb_putc(&eb, '}');
    if (rb_prepare(db, "UPDATE events SET body = ? WHERE seq = ?", &s) != SQLITE_OK) { rb_sb_free(&eb); return RB_ERR_SQLITE; }
    rb_bind_text(s, 1, eb.data); rb_bind_int(s, 2, sseq);
    int urc = rb_step(s); rb_finalize(s); rb_sb_free(&eb);
    if (urc != SQLITE_DONE) return RB_ERR_SQLITE;

    if (rb_prepare(db, "UPDATE memories SET status = 'superseded', superseded_by = ?, seq = ? WHERE position = ?", &s) != SQLITE_OK) return RB_ERR_SQLITE;
    rb_bind_text(s, 1, new_id); rb_bind_int(s, 2, sseq); rb_bind_int(s, 3, pos);
    urc = rb_step(s); rb_finalize(s);
    return urc == SQLITE_DONE ? RB_OK : RB_ERR_SQLITE;
}

int rb_db_redact_single_in_tx(RbDb *db, const char *memory_id,
                              const char *principal_id, const char *cause,
                              int64_t *out_rseq) {
    RbStmt *s = NULL;
    int64_t pos = -1; int pinned = 0; char scope_buf[264] = {0};
    char *sources_json = NULL, *origin_json = NULL;
    if (rb_prepare(db, "SELECT position, scope, pinned, sources, origin FROM memories WHERE id = ?", &s) != SQLITE_OK) return RB_ERR_SQLITE;
    rb_bind_text(s, 1, memory_id);
    int mstep = rb_step(s);
    if (mstep == SQLITE_ROW) {
        pos = rb_int(s, 0);
        snprintf(scope_buf, sizeof(scope_buf), "%s", rb_text(s, 1));
        pinned = rb_int(s, 2);
        if (!rb_is_null(s, 3)) sources_json = strdup(rb_text(s, 3));
        if (!rb_is_null(s, 4)) origin_json = strdup(rb_text(s, 4));
    }
    rb_finalize(s);
    if (mstep != SQLITE_ROW) { free(sources_json); free(origin_json); return mstep == SQLITE_DONE ? RB_ERR_NOT_FOUND : RB_ERR_SQLITE; }

    int rc = rb_remove_memory_terms(db, pos);
    if (rc != RB_OK) { free(sources_json); free(origin_json); return rc; }

    BufferedEvent *evts = NULL; size_t ne = 0, cape = 0;
    if (rb_prepare(db, "SELECT seq, kind, body FROM events WHERE memory_id = ?", &s) != SQLITE_OK) {
        free(sources_json); free(origin_json); return RB_ERR_SQLITE;
    }
    rb_bind_text(s, 1, memory_id);
    int estep;
    while ((estep = rb_step(s)) == SQLITE_ROW) {
        const char *ek = rb_text(s, 1);
        const char *eb = rb_text(s, 2);
        if (!ek) continue;
        if (strcmp(ek, "note") == 0 || strcmp(ek, "summarize") == 0 || strcmp(ek, "promote") == 0) {
            if (ne == cape) { cape = cape == 0 ? 8 : cape * 2; evts = realloc(evts, cape * sizeof(BufferedEvent)); }
            evts[ne].seq = rb_int(s, 0); evts[ne].kind = strdup(ek); evts[ne].body = eb ? strdup(eb) : strdup("{}"); ne++;
        }
    }
    rb_finalize(s);
    if (estep != SQLITE_DONE) { rc = RB_ERR_SQLITE; goto redact_cleanup; }

    for (size_t i = 0; i < ne; i++) {
        const char *ek = evts[i].kind;
        JVal *parsed = NULL; rb_parse_strict_json(evts[i].body, &parsed);
        const char *opid = j_str(parsed, "principalId");
        const char *pout = (opid && opid[0]) ? opid : (principal_id ? principal_id : "uid-0");
        SBuf rb; rb_sb_init(&rb);
        if (strcmp(ek, "note") == 0) {
            rb_sb_puts(&rb, "{\"format\":1,\"kind\":\"note\",\"seq\":"); rb_sb_i64(&rb, evts[i].seq);
            rb_sb_puts(&rb, ",\"memoryId\":"); rb_sb_json_str(&rb, memory_id);
            rb_sb_puts(&rb, ",\"scope\":"); rb_sb_json_str(&rb, scope_buf);
            rb_sb_puts(&rb, ",\"principalId\":"); rb_sb_json_str(&rb, pout);
            rb_sb_puts(&rb, pinned ? ",\"pinned\":true,\"redacted\":true}" : ",\"pinned\":false,\"redacted\":true}");
        } else if (strcmp(ek, "summarize") == 0) {
            rb_sb_puts(&rb, "{\"format\":1,\"kind\":\"summarize\",\"seq\":"); rb_sb_i64(&rb, evts[i].seq);
            rb_sb_puts(&rb, ",\"memoryId\":"); rb_sb_json_str(&rb, memory_id);
            rb_sb_puts(&rb, ",\"scope\":"); rb_sb_json_str(&rb, scope_buf);
            rb_sb_puts(&rb, ",\"principalId\":"); rb_sb_json_str(&rb, pout);
            rb_sb_puts(&rb, ",\"sources\":"); rb_sb_puts(&rb, sources_json ? sources_json : "[]");
            rb_sb_puts(&rb, ",\"redacted\":true}");
        } else {
            rb_sb_puts(&rb, "{\"format\":2,\"kind\":\"promote\",\"seq\":"); rb_sb_i64(&rb, evts[i].seq);
            rb_sb_puts(&rb, ",\"memoryId\":"); rb_sb_json_str(&rb, memory_id);
            rb_sb_puts(&rb, ",\"scope\":"); rb_sb_json_str(&rb, scope_buf);
            rb_sb_puts(&rb, ",\"principalId\":"); rb_sb_json_str(&rb, pout);
            rb_sb_puts(&rb, ",\"origin\":"); rb_sb_puts(&rb, origin_json ? origin_json : "null");
            rb_sb_puts(&rb, ",\"redacted\":true}");
        }
        j_free(parsed);
        RbStmt *u = NULL;
        if (rb_prepare(db, "UPDATE events SET body = ? WHERE seq = ?", &u) != SQLITE_OK) { rb_sb_free(&rb); rc = RB_ERR_SQLITE; goto redact_cleanup; }
        rb_bind_text(u, 1, rb.data); rb_bind_int(u, 2, evts[i].seq);
        int urc = rb_step(u); rb_finalize(u); rb_sb_free(&rb);
        if (urc != SQLITE_DONE) { rc = RB_ERR_SQLITE; goto redact_cleanup; }
    }

    int64_t rseq = 0;
    if (rb_event_seq(db, "redact", memory_id, scope_buf, &rseq) != RB_OK) { rc = RB_ERR_SQLITE; goto redact_cleanup; }

    SBuf re; rb_sb_init(&re);
    rb_sb_puts(&re, "{\"format\":1,\"kind\":\"redact\",\"seq\":"); rb_sb_i64(&re, rseq);
    rb_sb_puts(&re, ",\"memoryId\":"); rb_sb_json_str(&re, memory_id);
    rb_sb_puts(&re, ",\"scope\":"); rb_sb_json_str(&re, scope_buf);
    rb_sb_puts(&re, ",\"cause\":"); rb_sb_json_str(&re, cause && cause[0] ? cause : "request");
    rb_sb_puts(&re, ",\"principalId\":"); rb_sb_json_str(&re, principal_id ? principal_id : "uid-0");
    rb_sb_putc(&re, '}');
    if (rb_prepare(db, "UPDATE events SET body = ? WHERE seq = ?", &s) != SQLITE_OK) { rb_sb_free(&re); rc = RB_ERR_SQLITE; goto redact_cleanup; }
    rb_bind_text(s, 1, re.data); rb_bind_int(s, 2, rseq);
    int urc = rb_step(s); rb_finalize(s); rb_sb_free(&re);
    if (urc != SQLITE_DONE) { rc = RB_ERR_SQLITE; goto redact_cleanup; }

    /* Collect exposures into erasure_outbox + erasure_pending */
    SBuf carr; rb_sb_init(&carr); rb_sb_putc(&carr, '['); int cfirst = 1;
    if (db->pg && rb_pg_erase_lock(db)) { rb_sb_free(&carr); rc = db->error; goto redact_cleanup; }
    if (rb_prepare(db, "SELECT carrier_id, carrier_kind FROM exposures WHERE memory_id = ? ORDER BY carrier_id", &s) != SQLITE_OK) {
        rb_sb_free(&carr); rc = RB_ERR_SQLITE; goto redact_cleanup;
    }
    rb_bind_text(s, 1, memory_id);
    int exp_step;
    while ((exp_step = rb_step(s)) == SQLITE_ROW) {
        const char *cid = rb_text(s, 0);
        const char *ck = rb_text(s, 1);
        if (!cid || !ck) continue;
        if (!cfirst) rb_sb_putc(&carr, ',');
        cfirst = 0;
        rb_sb_puts(&carr, "{\"id\":"); rb_sb_json_str(&carr, cid);
        rb_sb_puts(&carr, ",\"kind\":"); rb_sb_json_str(&carr, ck); rb_sb_putc(&carr, '}');
        RbStmt *ep = NULL;
        if (rb_prepare(db, "INSERT INTO erasure_pending (seq, carrier_id, carrier_kind) VALUES (?, ?, ?) ON CONFLICT DO NOTHING", &ep) != SQLITE_OK) {
            rb_finalize(s); rb_sb_free(&carr); rc = RB_ERR_SQLITE; goto redact_cleanup;
        }
        rb_bind_int(ep, 1, rseq); rb_bind_text(ep, 2, cid);
        rb_bind_text(ep, 3, ck);
        int ep_st = rb_step(ep);
        rb_finalize(ep);
        if (ep_st != SQLITE_DONE) {
            rb_finalize(s); rb_sb_free(&carr); rc = RB_ERR_SQLITE; goto redact_cleanup;
        }
    }
    rb_finalize(s);
    if (exp_step != SQLITE_DONE) { rb_sb_free(&carr); rc = RB_ERR_SQLITE; goto redact_cleanup; }
    rb_sb_putc(&carr, ']');
    if (rb_prepare(db, "INSERT INTO erasure_outbox (seq, memory_id, carriers) VALUES (?, ?, ?)", &s) != SQLITE_OK) {
        rb_sb_free(&carr); rc = RB_ERR_SQLITE; goto redact_cleanup;
    }
    rb_bind_int(s, 1, rseq); rb_bind_text(s, 2, memory_id);
    rb_bind_text(s, 3, carr.data);
    urc = rb_step(s);
    rb_finalize(s);
    rb_sb_free(&carr);
    if (urc != SQLITE_DONE) { rc = RB_ERR_SQLITE; goto redact_cleanup; }

    if (rb_prepare(db, "DELETE FROM memories WHERE position = ?", &s) != SQLITE_OK) { rc = RB_ERR_SQLITE; goto redact_cleanup; }
    rb_bind_int(s, 1, pos); urc = rb_step(s); rb_finalize(s);
    if (urc != SQLITE_DONE) { rc = RB_ERR_SQLITE; goto redact_cleanup; }
    if (rb_prepare(db, "INSERT INTO tombstones (id, scope, seq) VALUES (?, ?, ?) ON CONFLICT (id) DO UPDATE SET scope=excluded.scope, seq=excluded.seq", &s) != SQLITE_OK) { rc = RB_ERR_SQLITE; goto redact_cleanup; }
    rb_bind_text(s, 1, memory_id); rb_bind_text(s, 2, scope_buf);
    rb_bind_int(s, 3, rseq); urc = rb_step(s); rb_finalize(s);
    if (urc != SQLITE_DONE) { rc = RB_ERR_SQLITE; goto redact_cleanup; }
    if (rb_prepare(db, "UPDATE ops SET fingerprint = NULL WHERE memory_id = ?", &s) != SQLITE_OK) { rc = RB_ERR_SQLITE; goto redact_cleanup; }
    rb_bind_text(s, 1, memory_id); urc = rb_step(s); rb_finalize(s);
    if (urc != SQLITE_DONE) { rc = RB_ERR_SQLITE; goto redact_cleanup; }
    if (!db->pg && rb_db_exec(db, "UPDATE wal_scrub SET redacted = redacted + 1 WHERE id = 1") != SQLITE_OK) { rc = RB_ERR_SQLITE; goto redact_cleanup; }
    if (out_rseq) *out_rseq = rseq;
    rc = RB_OK;
redact_cleanup:
    for (size_t i = 0; i < ne; i++) { free(evts[i].kind); free(evts[i].body); }
    free(evts); free(sources_json); free(origin_json);
    return rc;
}

int rb_collect_redaction_plan(RbDb *db, const char *scope, const char *memory_id,
                              IdList *out_ids, int *out_owner_count,
                              char *out_status, size_t st_cap, int *out_is_summary) {
    if (out_owner_count) *out_owner_count = 0;
    if (out_is_summary) *out_is_summary = 0;
    if (out_status && st_cap > 0) out_status[0] = '\0';
    RbStmt *s = NULL;
    int exists = 0;
    if (rb_prepare(db, "SELECT status, provenance, sources FROM memories WHERE id = ? AND scope = ?", &s) != SQLITE_OK) return RB_ERR_SQLITE;
    rb_bind_text(s, 1, memory_id); rb_bind_text(s, 2, scope);
    int st = rb_step(s);
    if (st == SQLITE_ROW) {
        exists = 1;
        if (out_status && st_cap > 0) snprintf(out_status, st_cap, "%s", rb_text(s, 0));
        char tr[16]; rb_extract_trust(rb_text(s, 1), tr, sizeof(tr));
        if (out_owner_count && strcmp(tr, "owner") == 0) (*out_owner_count)++;
        if (out_is_summary && !rb_is_null(s, 2)) *out_is_summary = 1;
    }
    rb_finalize(s);
    if (st != SQLITE_ROW && st != SQLITE_DONE) return RB_ERR_SQLITE;
    if (!exists) return RB_ERR_NOT_FOUND;

    if (rb_id_list_push(out_ids, memory_id) != RB_OK) return RB_ERR_IO;
    for (size_t qi = 0; qi < out_ids->len; qi++) {
        if (rb_prepare(db,
                db->pg ? "SELECT id, provenance FROM memories WHERE "
                         "(sources IS NOT NULL AND sources::jsonb @> jsonb_build_array(jsonb_build_object('memoryId',?1::text))) "
                         "OR (origin IS NOT NULL AND (origin::jsonb)->>'memoryId' = ?1) ORDER BY position" :
                "SELECT id, provenance FROM memories WHERE "
                "(sources IS NOT NULL AND EXISTS (SELECT 1 FROM json_each(memories.sources) WHERE json_extract(value, '$.memoryId') = ?1)) "
                "OR (origin IS NOT NULL AND json_extract(origin, '$.memoryId') = ?1) ORDER BY position", &s) != SQLITE_OK) return RB_ERR_SQLITE;
        rb_bind_text(s, 1, out_ids->items[qi]);
        int bstep;
        while ((bstep = rb_step(s)) == SQLITE_ROW) {
            const char *did = rb_text(s, 0);
            if (did && !rb_id_list_has(out_ids, did)) {
                if (rb_id_list_push(out_ids, did) != RB_OK) { rb_finalize(s); return RB_ERR_IO; }
                char tr[16]; rb_extract_trust(rb_text(s, 1), tr, sizeof(tr));
                if (out_owner_count && strcmp(tr, "owner") == 0) (*out_owner_count)++;
            }
        }
        rb_finalize(s);
        if (bstep != SQLITE_DONE) return RB_ERR_SQLITE;
    }
    return RB_OK;
}

int rb_db_redact_in_tx(RbDb *db, const char *scope, const char *memory_id,
                       const char *principal_id, const char *caller_trust, const char *cause,
                       IdList *out_redacted, IdList *out_derived, int64_t *out_rseq) {
    IdList list = {0};
    int owners = 0;
    int rc = rb_collect_redaction_plan(db, scope, memory_id, &list, &owners, NULL, 0, NULL);
    if (rc != RB_OK) { rb_id_list_free(&list); return rc; }
    if (owners > 0 && rb_trust_rank(caller_trust) < rb_trust_rank("owner")) {
        rb_id_list_free(&list);
        return RB_ERR_SCOPE_DENIED;
    }
    for (size_t i = 0; i < list.len; i++) {
        int64_t seq = 0;
        rc = rb_db_redact_single_in_tx(db, list.items[i], principal_id, i == 0 ? cause : "source", &seq);
        if (rc != RB_OK) { rb_id_list_free(&list); return rc; }
        if (i == 0) {
            if (out_rseq) *out_rseq = seq;
            if (out_redacted && rb_id_list_push(out_redacted, list.items[i]) != RB_OK) { rb_id_list_free(&list); return RB_ERR_IO; }
        } else {
            if (out_derived && rb_id_list_push(out_derived, list.items[i]) != RB_OK) { rb_id_list_free(&list); return RB_ERR_IO; }
        }
    }
    rb_id_list_free(&list);
    return RB_OK;
}

int rb_db_summarize_in_tx(RbDb *db, const char *scope, const char *text,
                          const SourceRev *sources, size_t nsources,
                          const char *id, const char *op_id, const char *principal_id,
                          const ProvInput *prov, const char *requested_trust,
                          int64_t now_ms, char *out_actual_id, size_t out_actual_cap,
                          int64_t *out_at, int64_t *out_seq, int *out_replayed,
                          char *err_buf, size_t err_cap) {
    if (out_replayed) *out_replayed = 0;
    const char *pid = (principal_id && principal_id[0]) ? principal_id : "uid-0";
    char fp[65];
    rb_compute_summary_fingerprint(scope, pid, text, sources, nsources, requested_trust,
                                   prov->agent, prov->harness, prov->model, prov->host,
                                   prov->has_source ? prov->source : NULL, fp);
    int existing = check_existing_op(db, pid, op_id, fp, out_actual_id, out_actual_cap, out_at, out_seq);
    if (existing < 0) return existing;
    if (existing == 1) { if (out_replayed) *out_replayed = 1; return RB_OK; }

    int min_rank = rb_trust_rank(requested_trust && requested_trust[0] ? requested_trust : "agent");
    for (size_t i = 0; i < nsources; i++) {
        RbStmt *s = NULL; int found = 0;
        if (rb_prepare(db, "SELECT scope, status, revision_number, provenance FROM memories WHERE id = ?", &s) != SQLITE_OK) return RB_ERR_SQLITE;
        rb_bind_text(s, 1, sources[i].memory_id);
        if (rb_step(s) == SQLITE_ROW) {
            found = 1;
            const char *sc = rb_text(s, 0);
            const char *st = rb_text(s, 1);
            int64_t rnum = rb_int(s, 2);
            char tr[16]; rb_extract_trust(rb_text(s, 3), tr, sizeof(tr));
            int sr = rb_trust_rank(tr); if (sr < min_rank) min_rank = sr;
            if (!sc || strcmp(sc, scope) != 0) { rb_finalize(s); return (int)rb_write_cli_err(err_buf, err_cap, RB_ERR_NOT_FOUND, "not-found", NULL, "source memory not found"); }
            if (!st || strcmp(st, "live") != 0 || rnum != sources[i].revision) { rb_finalize(s); return (int)rb_write_cli_err(err_buf, err_cap, RB_ERR_SOURCE_CHANGED, "source-changed", NULL, "a source changed since it was read"); }
        }
        rb_finalize(s);
        if (!found) return (int)rb_write_cli_err(err_buf, err_cap, RB_ERR_NOT_FOUND, "not-found", NULL, "source memory not found");
    }
    const char *eff_trust = (min_rank >= 2) ? "owner" : (min_rank == 1) ? "agent" : "untrusted";
    SBuf sjson; rb_sb_init(&sjson); rb_sb_putc(&sjson, '[');
    for (size_t i = 0; i < nsources; i++) {
        if (i > 0) rb_sb_putc(&sjson, ',');
        rb_sb_puts(&sjson, "{\"memoryId\":"); rb_sb_json_str(&sjson, sources[i].memory_id);
        rb_sb_puts(&sjson, ",\"revision\":"); rb_sb_i64(&sjson, sources[i].revision); rb_sb_putc(&sjson, '}');
    }
    rb_sb_putc(&sjson, ']');
    SBuf pj; rb_sb_init(&pj); build_prov_json(prov, eff_trust, op_id, &pj);

    RbStmt *s = NULL;
    int64_t seq = 0;
    if (rb_event_seq(db, "summarize", id, scope, &seq) != RB_OK) { rb_sb_free(&sjson); rb_sb_free(&pj); return RB_ERR_SQLITE; }

    SBuf eb; rb_sb_init(&eb);
    rb_sb_puts(&eb, "{\"format\":1,\"kind\":\"summarize\",\"seq\":"); rb_sb_i64(&eb, seq);
    rb_sb_puts(&eb, ",\"memoryId\":"); rb_sb_json_str(&eb, id);
    rb_sb_puts(&eb, ",\"scope\":"); rb_sb_json_str(&eb, scope);
    rb_sb_puts(&eb, ",\"principalId\":"); rb_sb_json_str(&eb, pid);
    rb_sb_puts(&eb, ",\"sources\":"); rb_sb_putn(&eb, sjson.data, sjson.len);
    rb_sb_puts(&eb, ",\"revision\":{\"number\":1,\"text\":"); rb_sb_json_str(&eb, text);
    rb_sb_puts(&eb, ",\"at\":"); rb_sb_i64(&eb, now_ms);
    rb_sb_puts(&eb, ",\"provenance\":"); rb_sb_putn(&eb, pj.data, pj.len); rb_sb_puts(&eb, "}}");
    if (rb_prepare(db, "UPDATE events SET body = ? WHERE seq = ?", &s) != SQLITE_OK) { rb_sb_free(&eb); rb_sb_free(&sjson); rb_sb_free(&pj); return RB_ERR_SQLITE; }
    rb_bind_text(s, 1, eb.data); rb_bind_int(s, 2, seq);
    int urc = rb_step(s); rb_finalize(s); rb_sb_free(&eb);
    if (urc != SQLITE_DONE) { rb_sb_free(&sjson); rb_sb_free(&pj); return RB_ERR_SQLITE; }

    int64_t pos = 0;
    if (rb_prepare(db, "INSERT INTO memories (id, scope, seq, pinned, noted_at, revision_number, text, revised_at, provenance, status, superseded_by, sources, origin) VALUES (?, ?, ?, FALSE, ?, 1, ?, ?, ?, 'live', NULL, ?, NULL) RETURNING position", &s) != SQLITE_OK) { rb_sb_free(&sjson); rb_sb_free(&pj); return RB_ERR_SQLITE; }
    rb_bind_text(s, 1, id); rb_bind_text(s, 2, scope);
    rb_bind_int(s, 3, seq); rb_bind_int(s, 4, rb_db_clock(db, now_ms));
    rb_bind_text(s, 5, text); rb_bind_int(s, 6, now_ms);
    rb_bind_text(s, 7, pj.data); rb_bind_text(s, 8, sjson.data);
    int src = rb_step(s); if (src == SQLITE_ROW) pos = rb_int(s, 0);
    rb_finalize(s); rb_sb_free(&sjson); rb_sb_free(&pj);
    if (src != SQLITE_ROW) return RB_ERR_SQLITE;
    if (rb_index_memory_terms(db, pos, id, scope, seq, text) != RB_OK) return RB_ERR_SQLITE;

    if (rb_prepare(db, "INSERT INTO ops (principal_id, op_id, fingerprint, memory_id, at, seq) VALUES (?, ?, ?, ?, ?, ?)", &s) != SQLITE_OK) return RB_ERR_SQLITE;
    rb_bind_text(s, 1, pid); rb_bind_text(s, 2, op_id);
    rb_bind_text(s, 3, fp); rb_bind_text(s, 4, id);
    rb_bind_int(s, 5, now_ms); rb_bind_int(s, 6, seq);
    urc = rb_step(s); rb_finalize(s);
    if (urc != SQLITE_DONE) return RB_ERR_SQLITE;
    if (out_actual_id && out_actual_cap > 0) snprintf(out_actual_id, out_actual_cap, "%s", id);
    if (out_at) *out_at = now_ms;
    if (out_seq) *out_seq = seq;
    return RB_OK;
}

/* ---- Serializers ---- */

void rb_append_memory_row_json(RbStmt *s, int c, SBuf *out) {
    /* Columns: id, scope, seq, pinned, noted_at, revision_number, text, revised_at, provenance, status, superseded_by, sources, origin */
    const char *id = rb_text(s, c + 0);
    const char *sc = rb_text(s, c + 1);
    int64_t seq = rb_int(s, c + 2);
    int pinned = rb_int(s, c + 3);
    int64_t noted = rb_int(s, c + 4);
    int64_t rev = rb_int(s, c + 5);
    const char *tx = rb_text(s, c + 6);
    int64_t rat = rb_int(s, c + 7);
    const char *prov = rb_text(s, c + 8);
    const char *st = rb_text(s, c + 9);
    rb_sb_puts(out, "{\"id\":"); rb_sb_json_str(out, id);
    rb_sb_puts(out, ",\"scope\":"); rb_sb_json_str(out, sc);
    rb_sb_puts(out, ",\"seq\":"); rb_sb_i64(out, seq);
    rb_sb_puts(out, pinned ? ",\"pinned\":true" : ",\"pinned\":false");
    rb_sb_puts(out, ",\"notedAt\":"); rb_sb_i64(out, noted);
    rb_sb_puts(out, ",\"revision\":{\"number\":"); rb_sb_i64(out, rev);
    rb_sb_puts(out, ",\"text\":"); rb_sb_json_str(out, tx ? tx : "");
    rb_sb_puts(out, ",\"at\":"); rb_sb_i64(out, rat);
    rb_sb_puts(out, ",\"provenance\":"); rb_sb_puts(out, (prov && prov[0]) ? prov : "{}");
    rb_sb_puts(out, "},\"status\":"); rb_sb_json_str(out, st ? st : "live");
    if (!rb_is_null(s, c + 10)) { rb_sb_puts(out, ",\"supersededBy\":"); rb_sb_json_str(out, rb_text(s, c + 10)); }
    if (!rb_is_null(s, c + 11)) { rb_sb_puts(out, ",\"sources\":"); rb_sb_puts(out, rb_text(s, c + 11)); }
    if (!rb_is_null(s, c + 12)) { rb_sb_puts(out, ",\"origin\":"); rb_sb_puts(out, rb_text(s, c + 12)); }
    rb_sb_putc(out, '}');
}

void rb_append_memory_json(RbDb *db, const char *id, SBuf *out, int *out_found) {
    if (out_found) *out_found = 0;
    RbStmt *s = NULL;
    if (rb_prepare(db, "SELECT id, scope, seq, pinned, noted_at, revision_number, text, revised_at, provenance, status, superseded_by, sources, origin FROM memories WHERE id = ?", &s) == SQLITE_OK) {
        rb_bind_text(s, 1, id);
        if (rb_step(s) == SQLITE_ROW) { rb_append_memory_row_json(s, 0, out); if (out_found) *out_found = 1; rb_finalize(s); return; }
        rb_finalize(s);
    }
    if (rb_prepare(db, "SELECT id, scope, seq FROM tombstones WHERE id = ?", &s) == SQLITE_OK) {
        rb_bind_text(s, 1, id);
        if (rb_step(s) == SQLITE_ROW) {
            rb_sb_puts(out, "{\"id\":"); rb_sb_json_str(out, rb_text(s, 0));
            rb_sb_puts(out, ",\"scope\":"); rb_sb_json_str(out, rb_text(s, 1));
            rb_sb_puts(out, ",\"seq\":"); rb_sb_i64(out, rb_int(s, 2));
            rb_sb_puts(out, ",\"status\":\"redacted\"}");
            if (out_found) *out_found = 1;
        }
        rb_finalize(s);
    }
}

void rb_append_xml_memory(SBuf *out, const char *id, const char *scope, int64_t rev,
                          int64_t at_ms, const char *trust, const char *text,
                          const char *status_prefix) {
    char iso[40]; rb_format_iso_ms(at_ms, iso, sizeof(iso));
    if (status_prefix && status_prefix[0] && strcmp(status_prefix, "live") != 0) {
        rb_sb_putc(out, '['); rb_sb_puts(out, status_prefix); rb_sb_puts(out, "] ");
    }
    rb_sb_puts(out, "<memory id=\""); rb_sb_xml_esc(out, id);
    rb_sb_puts(out, "\" scope=\""); rb_sb_xml_esc(out, scope);
    rb_sb_puts(out, "\" rev=\""); rb_sb_i64(out, rev);
    rb_sb_puts(out, "\" at=\""); rb_sb_puts(out, iso);
    rb_sb_puts(out, "\" trust=\""); rb_sb_puts(out, trust ? trust : "agent");
    rb_sb_puts(out, "\">"); rb_sb_xml_esc(out, text ? text : "");
    rb_sb_puts(out, "</memory>");
}

typedef struct {
    int64_t seq;
    int64_t pos;
    uint32_t id_len;
    uint8_t group;
    uint8_t trust_rank;
    uint8_t is_summary;
    uint8_t pinned;
} WakeKey;

typedef struct {
    WakeKey key;
    char *id;
} WakeTie;

static int cmp_i64_asc(const void *a, const void *b) {
    int64_t x = *(const int64_t *)a, y = *(const int64_t *)b;
    return (x > y) - (x < y);
}

static int cmp_wake_key(const void *a, const void *b) {
    const WakeKey *ka = (const WakeKey *)a, *kb = (const WakeKey *)b;
    if (ka->group != kb->group) return (ka->group < kb->group) ? -1 : 1;
    if (ka->group == 2 && ka->trust_rank != kb->trust_rank) {
        return (ka->trust_rank > kb->trust_rank) ? -1 : 1;
    }
    if (ka->seq != kb->seq) return (ka->seq > kb->seq) ? -1 : 1;
    if (ka->pos != kb->pos) return (ka->pos < kb->pos) ? -1 : 1;
    return 0;
}

static uint32_t first_u16(uint32_t cp) {
    return (cp >= 0x10000u && cp <= 0x10FFFFu) ? (0xD800u + ((cp - 0x10000u) >> 10)) : cp;
}

static int cmp_utf16(const char *a, const char *b) {
    const unsigned char *ua = (const unsigned char *)a;
    const unsigned char *ub = (const unsigned char *)b;
    size_t la = strlen(a), lb = strlen(b), pa = 0, pb = 0;
    while (pa < la && pb < lb) {
        uint32_t ca = rb_utf8_decode(ua, la, &pa);
        uint32_t cb = rb_utf8_decode(ub, lb, &pb);
        if (ca != cb) {
            uint32_t ha = first_u16(ca), hb = first_u16(cb);
            if (ha != hb) return ha < hb ? -1 : 1;
            return ca < cb ? -1 : 1;
        }
    }
    return (pa < la) - (pb < lb);
}

static int cmp_wake_tie(const void *a, const void *b) {
    const WakeTie *ta = (const WakeTie *)a, *tb = (const WakeTie *)b;
    return cmp_utf16(ta->id, tb->id);
}

static uint8_t wake_group_of(const WakeKey *k, int covered) {
    if (k->pinned && k->trust_rank > 0) return 0;
    if (k->trust_rank > 0) {
        if (covered) return 3;
        return k->is_summary ? 2 : 1;
    }
    if (covered) return 6;
    return k->is_summary ? 5 : 4;
}

int rb_build_wake_xml(RbDb *db, const char *scope, int64_t budget_bytes,
                      SBuf *xml, IdList *out_ids, SBuf *pinned_json) {
    rb_sb_init(xml);
    if (pinned_json) { rb_sb_init(pinned_json); rb_sb_putc(pinned_json, '['); }
    const size_t open_len = strlen("<wake>\n");
    const size_t close_len = strlen("</wake>");
    const size_t overhead = open_len + close_len;
    if (budget_bytes <= 0 || (size_t)budget_bytes < overhead) {
        if (pinned_json) rb_sb_putc(pinned_json, ']');
        return (xml->oom || (pinned_json && pinned_json->oom)) ? RB_ERR_IO : RB_OK;
    }
    const size_t end = (size_t)budget_bytes - close_len;
    const size_t index_frame = strlen("<index id=\"\"/>\n");
    int local_tx = 0;
    if (!db->pg && db->local && sqlite3_get_autocommit(db->local)) {
        if (rb_exec_sql(db->local, "BEGIN DEFERRED") != SQLITE_OK) return RB_ERR_SQLITE;
        local_tx = 1;
    }

    int rc = RB_OK;
    WakeKey *keys = NULL; size_t nkeys = 0, cap_keys = 0;
    int64_t *covered_pos = NULL; size_t n_cov = 0, cap_cov = 0;
    int has_summaries = 0;
    RbStmt *s = NULL;
    const char *key_sql = db->pg
        ? "SELECT CASE WHEN strpos(provenance, '\"trust\":\"owner\"') > 0 THEN 2 "
          "            WHEN strpos(provenance, '\"trust\":\"agent\"') > 0 THEN 1 ELSE 0 END, "
          "pinned, CASE WHEN sources IS NOT NULL THEN 1 ELSE 0 END, seq, position, octet_length(id), "
          "CASE WHEN id = '' OR octet_length(id) > 128 "
          "       OR scope = '' OR octet_length(scope) > 256 "
          "       OR revision_number < 1 OR revision_number > 9007199254740991 "
          "       OR revised_at < -8640000000000000 OR revised_at > 8640000000000000 "
          "     THEN 1 ELSE 0 END "
          "FROM memories WHERE scope = ? AND status = 'live'"
        : "SELECT CASE WHEN instr(provenance, '\"trust\":\"owner\"') > 0 THEN 2 "
          "            WHEN instr(provenance, '\"trust\":\"agent\"') > 0 THEN 1 ELSE 0 END, "
          "pinned, CASE WHEN sources IS NOT NULL THEN 1 ELSE 0 END, seq, position, length(CAST(id AS BLOB)), "
          "CASE WHEN typeof(id) != 'text' OR id = '' OR length(CAST(id AS BLOB)) > 128 "
          "       OR typeof(scope) != 'text' OR scope = '' OR length(CAST(scope AS BLOB)) > 256 "
          "       OR typeof(revision_number) != 'integer' OR revision_number < 1 OR revision_number > 9007199254740991 "
          "       OR typeof(revised_at) != 'integer' OR revised_at < -8640000000000000 OR revised_at > 8640000000000000 "
          "     THEN 1 ELSE 0 END "
          "FROM memories WHERE scope = ? AND status = 'live'";
    if (rb_prepare(db, key_sql, &s) != SQLITE_OK) { rc = db->error ? db->error : RB_ERR_SQLITE; goto wake_done; }
    rb_bind_text(s, 1, scope);
    int wstep;
    while ((wstep = rb_step(s)) == SQLITE_ROW) {
        if (rb_int(s, 6) != 0) { rb_finalize(s); rc = RB_ERR_INTEGRITY; goto wake_done; }
        if (nkeys == cap_keys) {
            size_t ncap = cap_keys == 0 ? 64 : cap_keys * 2;
            WakeKey *nk = realloc(keys, ncap * sizeof(WakeKey));
            if (!nk) { rb_finalize(s); rc = RB_ERR_IO; goto wake_done; }
            keys = nk; cap_keys = ncap;
        }
        int64_t tr = rb_int(s, 0);
        int64_t pin = rb_int(s, 1);
        int64_t is_sum = rb_int(s, 2);
        int64_t raw_len = rb_int(s, 5);
        WakeKey k;
        k.trust_rank = (uint8_t)(tr < 0 ? 0 : (tr > 2 ? 2 : tr));
        k.pinned = pin ? 1u : 0u;
        k.is_summary = is_sum ? 1u : 0u;
        k.seq = rb_int(s, 3);
        k.pos = rb_int(s, 4);
        k.id_len = raw_len <= 0 ? 0u : (raw_len > (int64_t)UINT32_MAX ? UINT32_MAX : (uint32_t)raw_len);
        k.group = wake_group_of(&k, 0);
        if (k.is_summary) has_summaries = 1;
        keys[nkeys++] = k;
    }
    rb_finalize(s);
    if (wstep != SQLITE_DONE) { rc = db->error ? db->error : RB_ERR_SQLITE; goto wake_done; }

    /* Match TS wakeOrder/coveredIds: a live memory listed at its current revision by a live summary
       with trust >= its own moves into the covered group after non-covered recent/summary rows. */
    if (has_summaries && nkeys > 0) {
        RbStmt *ss = NULL, *lu = NULL;
        if (rb_prepare(db, "SELECT sources FROM memories WHERE position = ?", &ss) != SQLITE_OK ||
            rb_prepare(db, "SELECT position, revision_number, provenance FROM memories WHERE scope = ? AND status = 'live' AND id = ?", &lu) != SQLITE_OK) {
            rb_finalize(ss); rb_finalize(lu);
            rc = db->error ? db->error : RB_ERR_SQLITE;
            goto wake_done;
        }
        for (size_t i = 0; i < nkeys && rc == RB_OK; i++) {
            if (!keys[i].is_summary) continue;
            rb_reset(ss);
            rb_bind_int(ss, 1, keys[i].pos);
            int sst = rb_step(ss);
            if (sst == SQLITE_DONE) continue;
            if (sst != SQLITE_ROW) { rc = db->error ? db->error : RB_ERR_SQLITE; break; }
            if (rb_is_null(ss, 0)) continue;
            const char *src_json = rb_text(ss, 0);
            if (!src_json || !src_json[0]) continue;
            JVal *arr = NULL;
            if (rb_parse_strict_json(src_json, &arr) == 0 && arr && arr->kind == J_ARR) {
                for (size_t m = 0; m < arr->len && rc == RB_OK; m++) {
                    JVal *item = arr->items[m];
                    const char *mid = j_str(item, "memoryId");
                    JVal *rv = j_get(item, "revision");
                    if (!mid || !rv || rv->kind != J_NUM || !rv->is_int) continue;
                    rb_reset(lu);
                    rb_bind_text(lu, 1, scope);
                    rb_bind_text(lu, 2, mid);
                    int lst = rb_step(lu);
                    if (lst == SQLITE_DONE) continue;
                    if (lst != SQLITE_ROW) { rc = db->error ? db->error : RB_ERR_SQLITE; break; }
                    if (rb_int(lu, 1) != rv->num) continue;
                    char mtr[16]; rb_extract_trust(rb_text(lu, 2), mtr, sizeof(mtr));
                    if (keys[i].trust_rank >= rb_trust_rank(mtr)) {
                        if (n_cov == cap_cov) {
                            size_t nc = cap_cov == 0 ? 16 : cap_cov * 2;
                            int64_t *np = realloc(covered_pos, nc * sizeof(int64_t));
                            if (!np) { rc = RB_ERR_IO; break; }
                            covered_pos = np; cap_cov = nc;
                        }
                        covered_pos[n_cov++] = rb_int(lu, 0);
                    }
                }
            }
            j_free(arr);
        }
        rb_finalize(ss);
        rb_finalize(lu);
        if (rc != RB_OK) goto wake_done;
        if (n_cov > 0) {
            qsort(covered_pos, n_cov, sizeof(int64_t), cmp_i64_asc);
            for (size_t i = 0; i < nkeys; i++) {
                if (bsearch(&keys[i].pos, covered_pos, n_cov, sizeof(int64_t), cmp_i64_asc)) {
                    keys[i].group = wake_group_of(&keys[i], 1);
                }
            }
        }
    }

    if (nkeys > 1) {
        qsort(keys, nkeys, sizeof(WakeKey), cmp_wake_key);
        /* Tie-break rare equal-(group, summary_trust, seq) runs by id ASC to match TS newestFirst. */
        size_t i = 0;
        while (i < nkeys) {
            size_t j = i + 1;
            uint8_t key_tr = keys[i].group == 2 ? keys[i].trust_rank : 0;
            while (j < nkeys && keys[j].group == keys[i].group &&
                   (keys[j].group == 2 ? keys[j].trust_rank : 0) == key_tr &&
                   keys[j].seq == keys[i].seq) j++;
            if (j - i > 1) {
                size_t run = j - i;
                WakeTie *ties = calloc(run, sizeof(WakeTie));
                RbStmt *ts = NULL;
                if (!ties || rb_prepare(db, "SELECT id FROM memories WHERE position = ?", &ts) != SQLITE_OK) {
                    free(ties); rc = db->error ? db->error : RB_ERR_IO; goto wake_done;
                }
                for (size_t k = 0; k < run; k++) {
                    ties[k].key = keys[i + k];
                    rb_reset(ts);
                    rb_bind_int(ts, 1, ties[k].key.pos);
                    int tr = rb_step(ts);
                    if (tr == SQLITE_ROW) {
                        const char *tid = rb_text(ts, 0);
                        ties[k].id = strdup(tid ? tid : "");
                    } else if (tr == SQLITE_DONE) {
                        ties[k].id = strdup("");
                    } else {
                        rc = db->error ? db->error : RB_ERR_SQLITE;
                    }
                    if (!ties[k].id && rc == RB_OK) rc = RB_ERR_IO;
                    if (rc != RB_OK) break;
                }
                rb_finalize(ts);
                if (rc == RB_OK) {
                    qsort(ties, run, sizeof(WakeTie), cmp_wake_tie);
                    for (size_t k = 0; k < run; k++) keys[i + k] = ties[k].key;
                }
                for (size_t k = 0; k < run; k++) free(ties[k].id);
                free(ties);
                if (rc != RB_OK) goto wake_done;
            }
            i = j;
        }
    }

    rb_sb_putn(xml, "<wake>\n", open_len);
    if (xml->oom) { rc = RB_ERR_IO; goto wake_done; }

    /* Irreversible phases matching TS src/render.ts: full -> index -> stop on first overflow. */
    if (nkeys > 0) {
        RbStmt *rs = NULL, *id_s = NULL;
        if (rb_prepare(db,
                "SELECT id, scope, revision_number, revised_at, provenance, text, pinned "
                "FROM memories WHERE position = ?", &rs) != SQLITE_OK) {
            rc = db->error ? db->error : RB_ERR_SQLITE;
            goto wake_done;
        }
        SBuf line; rb_sb_init(&line);
        SBuf idx; rb_sb_init(&idx);
        int phase = 0;
        int in_pinned_prefix = 1, pinned_cnt = 0;
        for (size_t i = 0; i < nkeys; i++) {
            if (phase == 0) {
                rb_reset(rs);
                rb_bind_int(rs, 1, keys[i].pos);
                int rstep = rb_step(rs);
                if (rstep == SQLITE_DONE) continue;
                if (rstep != SQLITE_ROW) { rc = db->error ? db->error : RB_ERR_SQLITE; break; }

                const char *id = rb_text(rs, 0);
                const char *sc = rb_text(rs, 1);
                int64_t rev = rb_int(rs, 2);
                int64_t at = rb_int(rs, 3);
                const char *prov = rb_text(rs, 4);
                const char *txt = rb_text(rs, 5);
                int pinned = rb_int(rs, 6);
                char trust[16]; rb_extract_trust(prov, trust, sizeof(trust));
                int is_eff_pinned = (pinned == 1 && strcmp(trust, "untrusted") != 0);

                line.len = 0;
                if (line.data) line.data[0] = '\0';
                rb_append_xml_memory(&line, id, sc, rev, at, trust, txt, NULL);
                rb_sb_putc(&line, '\n');
                if (line.oom) { rc = RB_ERR_IO; break; }

                if (xml->len + line.len <= end) {
                    rb_sb_putn(xml, line.data, line.len);
                    if (xml->oom || (out_ids && rb_id_list_push(out_ids, id) != RB_OK)) { rc = RB_ERR_IO; break; }
                    if (in_pinned_prefix && is_eff_pinned && pinned_json) {
                        if (pinned_cnt > 0) rb_sb_putc(pinned_json, ',');
                        rb_sb_json_str(pinned_json, id); pinned_cnt++;
                        if (pinned_json->oom) { rc = RB_ERR_IO; break; }
                    } else in_pinned_prefix = 0;
                    continue;
                }
                phase = 1;
                in_pinned_prefix = 0;
                idx.len = 0;
                if (idx.data) idx.data[0] = '\0';
                rb_sb_puts(&idx, "<index id=\""); rb_sb_xml_esc(&idx, id); rb_sb_puts(&idx, "\"/>\n");
                if (idx.oom) { rc = RB_ERR_IO; break; }
                if (xml->len + idx.len <= end) {
                    rb_sb_putn(xml, idx.data, idx.len);
                    if (xml->oom) { rc = RB_ERR_IO; break; }
                } else {
                    break;
                }
            } else {
                size_t id_len = (size_t)keys[i].id_len;
                if (id_len > end || index_frame > end - id_len || xml->len > end - index_frame - id_len) {
                    break;
                }
                if (!id_s && rb_prepare(db, "SELECT id FROM memories WHERE position = ?", &id_s) != SQLITE_OK) {
                    rc = db->error ? db->error : RB_ERR_SQLITE; break;
                }
                rb_reset(id_s);
                rb_bind_int(id_s, 1, keys[i].pos);
                int istep = rb_step(id_s);
                if (istep == SQLITE_DONE) continue;
                if (istep != SQLITE_ROW) { rc = db->error ? db->error : RB_ERR_SQLITE; break; }
                const char *id = rb_text(id_s, 0);
                idx.len = 0;
                if (idx.data) idx.data[0] = '\0';
                rb_sb_puts(&idx, "<index id=\""); rb_sb_xml_esc(&idx, id); rb_sb_puts(&idx, "\"/>\n");
                if (idx.oom) { rc = RB_ERR_IO; break; }
                if (xml->len + idx.len <= end) {
                    rb_sb_putn(xml, idx.data, idx.len);
                    if (xml->oom) { rc = RB_ERR_IO; break; }
                } else {
                    break;
                }
            }
        }
        rb_sb_free(&line);
        rb_sb_free(&idx);
        rb_finalize(rs);
        rb_finalize(id_s);
        if (rc != RB_OK) goto wake_done;
    }

    rb_sb_putn(xml, "</wake>", close_len);
    if (pinned_json) rb_sb_putc(pinned_json, ']');
    if (xml->oom || (pinned_json && pinned_json->oom)) rc = RB_ERR_IO;

wake_done:
    free(covered_pos);
    free(keys);
    if (local_tx) {
        if (rc == RB_OK) {
            if (rb_exec_sql(db->local, "COMMIT") != SQLITE_OK) {
                rb_exec_sql(db->local, "ROLLBACK");
                rc = RB_ERR_SQLITE;
            }
        } else {
            rb_exec_sql(db->local, "ROLLBACK");
        }
    }
    return rc;
}

int rb_record_exposures_in_tx(RbDb *db, const char *carrier_id, const char *carrier_kind,
                              const IdList *ids, int64_t now_ms, int *out_hit_redacted) {
    if (out_hit_redacted) *out_hit_redacted = 0;
    if (!carrier_id || !carrier_id[0] || !ids || ids->len == 0) return RB_OK;
    RbStmt *ins = NULL, *chk = NULL;
    if (rb_prepare(db, "INSERT INTO exposures (carrier_id, memory_id, carrier_kind, first_seen) VALUES (?, ?, ?, ?) ON CONFLICT DO NOTHING", &ins) != SQLITE_OK) return RB_ERR_SQLITE;
    if (rb_prepare(db, "SELECT 1 FROM tombstones WHERE id = ?", &chk) != SQLITE_OK) { rb_finalize(ins); return RB_ERR_SQLITE; }
    for (size_t i = 0; i < ids->len; i++) {
        rb_reset(ins);
        rb_bind_text(ins, 1, carrier_id);
        rb_bind_text(ins, 2, ids->items[i]);
        rb_bind_text(ins, 3, carrier_kind ? carrier_kind : "hook");
        rb_bind_int(ins, 4, rb_db_clock(db, now_ms));
        if (rb_step(ins) != SQLITE_DONE) { rb_finalize(ins); rb_finalize(chk); return RB_ERR_SQLITE; }
        rb_reset(chk); rb_bind_text(chk, 1, ids->items[i]);
        int cst = rb_step(chk);
        if (cst == SQLITE_ROW) { if (out_hit_redacted) *out_hit_redacted = 1; }
        else if (cst != SQLITE_DONE) { rb_finalize(ins); rb_finalize(chk); return RB_ERR_SQLITE; }
    }
    rb_finalize(ins); rb_finalize(chk);
    return RB_OK;
}

int rb_needs_exposure_write(RbDb *db, const char *carrier_id, const IdList *ids) {
    if (!carrier_id || !carrier_id[0] || !ids || ids->len == 0) return 0;
    RbStmt *s = NULL;
    if (rb_prepare(db, "SELECT 1 FROM exposures WHERE carrier_id = ? AND memory_id = ?", &s) != SQLITE_OK) return 1;
    int need = 0;
    for (size_t i = 0; i < ids->len; i++) {
        rb_reset(s);
        rb_bind_text(s, 1, carrier_id);
        rb_bind_text(s, 2, ids->items[i]);
        if (rb_step(s) != SQLITE_ROW) { need = 1; break; }
    }
    rb_finalize(s);
    return need;
}

int rb_has_tombstoned_id(RbDb *db, const IdList *ids) {
    if (!ids || ids->len == 0) return 0;
    RbStmt *s = NULL;
    if (rb_prepare(db, "SELECT 1 FROM tombstones WHERE id = ?", &s) != SQLITE_OK) {
        return db->error ? db->error : RB_ERR_SQLITE;
    }
    int hit = 0;
    for (size_t i = 0; i < ids->len; i++) {
        rb_reset(s);
        rb_bind_text(s, 1, ids->items[i]);
        int st = rb_step(s);
        if (st == SQLITE_ROW) { hit = 1; break; }
        if (st != SQLITE_DONE) { hit = db->error ? db->error : RB_ERR_SQLITE; break; }
    }
    rb_finalize(s);
    return hit;
}

int rb_compose_wake_db(RbDb *db, const char *session_scope, const char *global_scope,
                       int64_t budget_bytes, const char *carrier_id, const char *carrier_kind,
                       SBuf *out_text, IdList *out_ids, char *err_buf, size_t err_cap) {
    rb_sb_init(out_text);
    const size_t min_frame = strlen("<wake>\n</wake>");
    if (budget_bytes <= 0) budget_bytes = RB_DEFAULT_BUDGET_BYTES;
    int has_global = (global_scope && global_scope[0] && strcmp(global_scope, session_scope) != 0);

    if (!has_global) {
        if ((size_t)budget_bytes < min_frame) {
            return (int)rb_write_cli_err(err_buf, err_cap, RB_ERR_BUDGET, "budget", NULL, "budget cannot hold wake frame");
        }
        int brc = rb_build_wake_xml(db, session_scope, budget_bytes, out_text, out_ids, NULL);
        if (brc != RB_OK) {
            rb_sb_free(out_text);
            return (int)rb_write_cli_err(err_buf, err_cap, brc, rb_rc_to_code(brc), NULL, "failed to compose wake");
        }
    } else {
        int64_t shared = budget_bytes - 1;
        int64_t session_share = shared / 2;
        if ((size_t)session_share < min_frame) {
            return (int)rb_write_cli_err(err_buf, err_cap, RB_ERR_BUDGET, "budget", NULL, "budget cannot hold two wake frames");
        }
        SBuf probe, glo, ses;
        IdList g_ids = {0}, s_ids = {0};
        int brc = rb_build_wake_xml(db, session_scope, session_share, &probe, NULL, NULL);
        if (brc == RB_OK) brc = rb_build_wake_xml(db, global_scope, shared - (int64_t)probe.len, &glo, &g_ids, NULL);
        else rb_sb_init(&glo);
        rb_sb_free(&probe);
        if (brc == RB_OK) brc = rb_build_wake_xml(db, session_scope, shared - (int64_t)glo.len, &ses, &s_ids, NULL);
        else rb_sb_init(&ses);
        if (brc == RB_OK) {
            rb_sb_putn(out_text, ses.data, ses.len);
            rb_sb_putc(out_text, '\n');
            rb_sb_putn(out_text, glo.data, glo.len);
            if (out_text->oom) brc = RB_ERR_IO;
        }
        rb_sb_free(&ses); rb_sb_free(&glo);
        if (brc == RB_OK) {
            for (size_t i = 0; i < s_ids.len; i++) {
                if (rb_id_list_push(out_ids, s_ids.items[i]) != RB_OK) { brc = RB_ERR_IO; break; }
            }
        }
        if (brc == RB_OK) {
            for (size_t i = 0; i < g_ids.len; i++) {
                if (!rb_id_list_has(out_ids, g_ids.items[i]) && rb_id_list_push(out_ids, g_ids.items[i]) != RB_OK) {
                    brc = RB_ERR_IO; break;
                }
            }
        }
        rb_id_list_free(&s_ids); rb_id_list_free(&g_ids);
        if (brc != RB_OK) {
            rb_sb_free(out_text);
            return (int)rb_write_cli_err(err_buf, err_cap, brc, rb_rc_to_code(brc), NULL, "failed to compose wake");
        }
    }

    if (carrier_id && carrier_id[0] && out_ids && out_ids->len > 0) {
        int esrc = rb_db_end_snapshot(db);
        if (esrc != RB_OK) {
            rb_sb_free(out_text);
            return (int)rb_write_cli_err(err_buf, err_cap, esrc, rb_rc_to_code(esrc), NULL, "could not record exposure");
        }
        if (rb_needs_exposure_write(db, carrier_id, out_ids)) {
            int rc = rb_db_begin(db, RB_BUSY_TIMEOUT_MS);
            if (rc != RB_OK) {
                rb_sb_free(out_text);
                return (int)rb_write_cli_err(err_buf, err_cap, rc, rb_rc_to_code(rc), NULL, "could not record exposure");
            }
            int hit_red = 0;
            int erc = rb_record_exposures_in_tx(db, carrier_id, carrier_kind, out_ids, rb_now_epoch_ms(), &hit_red);
            if (hit_red || (erc = rb_db_commit(db, erc)) != RB_OK) {
                rb_db_exec(db, "ROLLBACK");
                rb_sb_free(out_text);
                if (hit_red) return (int)rb_write_cli_err(err_buf, err_cap, RB_ERR_REDACTED, "redacted", NULL, "memory redacted during wake");
                return (int)rb_write_cli_err(err_buf, err_cap, erc, rb_rc_to_code(erc), NULL, "failed to record exposure");
            }
        } else {
            int trc = rb_has_tombstoned_id(db, out_ids);
            if (trc != 0) {
                rb_sb_free(out_text);
                if (trc > 0) return (int)rb_write_cli_err(err_buf, err_cap, RB_ERR_REDACTED, "redacted", NULL, "memory redacted during wake");
                return (int)rb_write_cli_err(err_buf, err_cap, trc, rb_rc_to_code(trc), NULL, "failed to verify exposure");
            }
        }
    }
    return RB_OK;
}

int rb_read_store_snapshot(RbDb *db, int64_t *out_ver, int64_t *out_events,
                           int64_t *out_memories, int *out_wal_pending,
                           int64_t *out_erase_work, int64_t *out_erase_carriers,
                           const char **out_rule, const char **out_msg) {
    *out_ver = 0; *out_events = 0; *out_memories = 0; *out_wal_pending = 0;
    *out_erase_work = 0; *out_erase_carriers = 0;
    if (out_rule) *out_rule = NULL;
    if (out_msg) *out_msg = NULL;

    int ver = 0;
    if (db->pg) ver = PG_STORE_VERSION;
    else if (rb_schema_version_of(db->local, &ver) != SQLITE_OK) return RB_ERR_SQLITE;
    if (ver > RB_LATEST_SCHEMA) { if (out_msg) *out_msg = "schema version newer than supported"; return RB_ERR_SCHEMA_NEW; }
    *out_ver = ver;

    RbStmt *s = NULL;
    int integrity_ok = 0;
    if (db->pg) {
        int rc = rb_pg_check(db);
        if (rc) return rc;
        integrity_ok = 1;
    } else if (rb_prepare(db, "PRAGMA integrity_check", &s) == SQLITE_OK) {
        if (rb_step(s) == SQLITE_ROW) {
            const char *txt = rb_text(s, 0);
            integrity_ok = (txt && strcmp(txt, "ok") == 0);
        }
        rb_finalize(s);
    }
    if (!integrity_ok) { if (out_rule) *out_rule = "sqlite"; if (out_msg) *out_msg = "SQLite's integrity check failed"; return RB_ERR_INTEGRITY; }
    if (ver == 0) return RB_OK;

    if (rb_prepare(db, "SELECT body FROM events", &s) != SQLITE_OK) return RB_ERR_SQLITE;
    int64_t ev_cnt = 0; int step;
    while ((step = rb_step(s)) == SQLITE_ROW) {
        const char *body = rb_text(s, 0);
        JVal *p = NULL;
        if (!body || rb_parse_strict_json(body, &p) != 0 || !p || p->kind != J_OBJ) {
            j_free(p);
            rb_finalize(s);
            if (out_rule) { *out_rule = "event-json"; }
            if (out_msg) { *out_msg = "an event is not valid JSON"; }
            return RB_ERR_INTEGRITY;
        }
        int64_t fmt = j_num(p, "format", -1);
        j_free(p);
        if (fmt < 1 || fmt > RB_PROMOTE_FORMAT) {
            rb_finalize(s);
            if (out_rule) { *out_rule = "event-format"; }
            if (out_msg) { *out_msg = "an event has an unknown format"; }
            return RB_ERR_INTEGRITY;
        }
        ev_cnt++;
    }
    rb_finalize(s);
    if (step != SQLITE_DONE) return RB_ERR_SQLITE;
    *out_events = ev_cnt;

    if (rb_prepare(db, "SELECT count(*) FROM memories", &s) == SQLITE_OK) {
        if (rb_step(s) == SQLITE_ROW) *out_memories = rb_int(s, 0);
        rb_finalize(s);
    }
    if (!db->pg && ver >= 2 && rb_prepare(db, "SELECT redacted, scrubbed FROM wal_scrub WHERE id = 1", &s) == SQLITE_OK) {
        if (rb_step(s) == SQLITE_ROW) *out_wal_pending = (rb_int(s, 0) > rb_int(s, 1));
        rb_finalize(s);
    }
    if ((db->pg || ver >= 6) && rb_prepare(db, "SELECT count(DISTINCT seq), count(*) FROM erasure_pending", &s) == SQLITE_OK) {
        if (rb_step(s) == SQLITE_ROW) { *out_erase_work = rb_int(s, 0); *out_erase_carriers = rb_int(s, 1); }
        rb_finalize(s);
    }
    return db->error;
}

/* ---- CLI stdout-streaming commands (exported to Blood) ---- */

static int open_obs_or_rw(const char *path, RbDb **out_db, const char **out_rule, const char **out_msg) {
    if (rb_backend() != RB_LOCAL) {
        int rc = rb_db_open(path, 0, out_db, out_rule, out_msg);
        if (rc == RB_OK && (rc = rb_db_snapshot(*out_db)) != RB_OK) {
            rb_db_close(*out_db);
            *out_db = NULL;
        }
        return rc;
    }
    if (rb_check_store_home_dir(path, out_rule, out_msg) != RB_OK) return RB_ERR_SECURITY;
    int valid = rb_check_owner_only(path, 1, out_rule);
    if (valid != RB_OK) return valid;
    int fb = 0;
    int rc = rb_db_read(path, 1000, out_db, &fb, 0);
    if (rc == RB_OK && !fb) return RB_OK;
    if (fb) return rb_db_open(path, 0, out_db, out_rule, out_msg);
    return rc;
}

static void emit_json_ok_raw(const char *data_json, size_t len) {
    rb_write_stdout_all("{\"ok\":true,\"data\":", 18);
    rb_write_stdout_all(data_json, len);
    rb_write_stdout_all("}\n", 2);
    fflush(stdout);
}

static void emit_plain_line(const char *s, size_t len) {
    if (len > 0) {
        rb_write_stdout_all(s, len);
        if (s[len - 1] != '\n') rb_write_stdout_all("\n", 1);
    }
    fflush(stdout);
}

int64_t rb_sqlite_init_store(const char *path, char *out, size_t out_cap) {
    RbDb *db = NULL; const char *r = NULL, *m = NULL;
    int rc = rb_db_open(path, 1, &db, &r, &m);
    if (rc != RB_OK) return rb_write_cli_err(out, out_cap, rc, rb_rc_to_code(rc), r, m ? m : "failed to init store");
    rb_db_close(db);
    char ok[64];
    int len = snprintf(ok, sizeof(ok), "{\"ok\":true,\"data\":{\"schemaVersion\":%d}}",
                       rb_backend() == RB_POSTGRES ? PG_STORE_VERSION : RB_LATEST_SCHEMA);
    return rb_write_out(out, out_cap, ok, (size_t)len);
}

int64_t rb_sqlite_cli_init(const char *path, const char *scope, int64_t json_mode, char *err_buf, size_t err_cap) {
    const char *r = NULL, *m = NULL;
    if (rb_backend() == RB_LOCAL && rb_check_store_home_dir(path, &r, &m) != RB_OK) return rb_write_cli_err(err_buf, err_cap, RB_ERR_SECURITY, "store-file", r, m);
    struct stat st; int created = rb_backend() == RB_LOCAL && lstat(path, &st) != 0;
    RbDb *db = NULL;
    int rc = rb_db_open(path, 1, &db, &r, &m);
    if (rc != RB_OK) return rb_write_cli_err(err_buf, err_cap, rc, rb_rc_to_code(rc), r, m ? m : "failed to init store");
    if (db->pg) created = db->created;
    rb_db_close(db);
    char exe[PATH_MAX]; if (rb_self_exe_path(exe, sizeof(exe)) != 0) strcpy(exe, "relembra");
    SBuf hcmd; rb_sb_init(&hcmd);
    if (rb_backend() == RB_POSTGRES) {
        /* Credentials stay in the launcher environment, never in argv or config. */
        rb_sb_puts(&hcmd, "RELEMBRA_BACKEND=postgres RELEMBRA_POSTGRES_SCHEMA=");
        rb_sb_puts(&hcmd, rb_pg_schema());
        rb_sb_puts(&hcmd, " '");
        for (const char *p = exe; *p; ++p) {
            if (*p == '\'') rb_sb_puts(&hcmd, "'\\''");
            else rb_sb_putc(&hcmd, *p);
        }
        rb_sb_puts(&hcmd, "' hook");
    } else {
        rb_sb_puts(&hcmd, "/usr/bin/env -i RELEMBRA_HOME=\"$RELEMBRA_HOME\" RELEMBRA_SCOPE=\"$RELEMBRA_SCOPE\" RELEMBRA_GLOBAL_SCOPE=\"$RELEMBRA_GLOBAL_SCOPE\" RELEMBRA_AGENT=\"$RELEMBRA_AGENT\" RELEMBRA_HARNESS=\"$RELEMBRA_HARNESS\" RELEMBRA_MODEL=\"$RELEMBRA_MODEL\" RELEMBRA_WAKE_BUDGET=\"$RELEMBRA_WAKE_BUDGET\" PATH=\"$PATH\" HOME=\"$HOME\" XDG_CONFIG_HOME=\"$XDG_CONFIG_HOME\" ");
        /* Preserve unset versus empty at hook execution, independent of the init environment. */
        rb_sb_puts(&hcmd, "${RELEMBRA_HANDOFF_KEY+\"RELEMBRA_HANDOFF_KEY=$RELEMBRA_HANDOFF_KEY\"} ");
        rb_sb_puts(&hcmd, exe); rb_sb_puts(&hcmd, " hook");
    }
    SBuf snip; rb_sb_init(&snip);
    rb_sb_puts(&snip, "{\"hooks\":{\"SessionStart\":[{\"matcher\":\"startup|resume|clear|compact|fork\",\"hooks\":[{\"type\":\"command\",\"command\":");
    rb_sb_json_str(&snip, hcmd.data); rb_sb_puts(&snip, "}]}]}}");
    rb_sb_free(&hcmd);
    if (json_mode) {
        SBuf out; rb_sb_init(&out);
        rb_sb_puts(&out, "{\"scope\":"); if (scope && scope[0]) rb_sb_json_str(&out, scope); else rb_sb_puts(&out, "null");
        rb_sb_puts(&out, ",\"store\":"); rb_sb_json_str(&out, rb_store_label(path));
        rb_sb_puts(&out, created ? ",\"created\":true" : ",\"created\":false");
        rb_sb_puts(&out, ",\"hooks\":{\"claudeCode\":"); rb_sb_putn(&out, snip.data, snip.len);
        rb_sb_puts(&out, ",\"codex\":"); rb_sb_putn(&out, snip.data, snip.len); rb_sb_puts(&out, "}}");
        emit_json_ok_raw(out.data, out.len); rb_sb_free(&out);
    } else {
        SBuf out; rb_sb_init(&out);
        rb_sb_puts(&out, "store: "); rb_sb_puts(&out, rb_store_label(path)); rb_sb_puts(&out, created ? " (created)\n" : " (already there)\n");
        rb_sb_puts(&out, "scope: "); rb_sb_puts(&out, (scope && scope[0]) ? scope : "none here: run inside a git repository, or set RELEMBRA_SCOPE or RELEMBRA_GLOBAL_SCOPE");
        rb_sb_puts(&out, "\n\nTo wake every Claude Code session, add to .claude/settings.json (or ~/.claude/settings.json):\n");
        rb_sb_putn(&out, snip.data, snip.len);
        rb_sb_puts(&out, "\n\nTo wake every Codex session, add to .codex/hooks.json (or ~/.codex/hooks.json):\n");
        rb_sb_putn(&out, snip.data, snip.len); rb_sb_putc(&out, '\n');
        emit_plain_line(out.data, out.len); rb_sb_free(&out);
    }
    rb_sb_free(&snip);
    return RB_OK;
}

/* Capture the result under the same writer lock as the mutation. A lost
   connection after COMMIT must never turn a missing body into invalid JSON. */
static int finish_memory_write(RbDb *db, int rc, const char *id, int json_mode,
                               char *err, size_t cap, const char *failure) {
    SBuf out; rb_sb_init(&out);
    if (rc == RB_OK && json_mode) {
        int found = 0;
        rb_sb_puts(&out, "{\"memory\":");
        rb_append_memory_json(db, id, &out, &found);
        rb_sb_putc(&out, '}');
        if (!found) rc = RB_ERR_INTEGRITY;
        if (out.oom) rc = RB_ERR_IO;
    }
    rc = rb_db_commit(db, rc);
    if (rc != RB_OK) rb_db_exec(db, "ROLLBACK");
    rb_db_close(db);
    if (rc == RB_OK) {
        if (json_mode) emit_json_ok_raw(out.data, out.len);
        else emit_plain_line(id, strlen(id));
    } else if (rc == RB_ERR_SECURITY) {
        rc = rb_write_cli_err(err, cap, RB_ERR_PROVENANCE, "provenance", "trust:above-ceiling", failure);
    } else if (!err[0]) {
        rb_write_cli_err(err, cap, rc, rb_rc_to_code(rc), NULL, failure);
    }
    rb_sb_free(&out);
    return rc;
}

int64_t rb_sqlite_cli_note(const char *path, const char *scope, const char *text, int64_t pinned,
                           const char *agent, const char *harness, const char *model,
                           const char *host, const char *source, const char *trust,
                           const char *op_id, int64_t json_mode, char *err_buf, size_t err_cap) {
    const char *gr = rb_find_guard_violation(text, RB_MAX_MEMORY_BYTES);
    if (gr) return rb_write_cli_err(err_buf, err_cap, RB_ERR_GUARD, "guard", gr, "guard rejected the memory");
    const char *tr = (trust && trust[0]) ? trust : "agent";
    if (strcmp(tr, "owner") != 0 && strcmp(tr, "agent") != 0 && strcmp(tr, "untrusted") != 0) {
        return rb_write_cli_err(err_buf, err_cap, RB_ERR_ARG, "usage", "bad-value", "--trust takes owner, agent or untrusted");
    }
    ProvInput prov; memset(&prov, 0, sizeof(prov));
    snprintf(prov.agent, sizeof(prov.agent), "%s", agent && agent[0] ? agent : "unknown");
    snprintf(prov.harness, sizeof(prov.harness), "%s", harness && harness[0] ? harness : "cli");
    snprintf(prov.model, sizeof(prov.model), "%s", model && model[0] ? model : "unknown");
    snprintf(prov.host, sizeof(prov.host), "%s", host && host[0] ? host : "unknown");
    if (source && source[0]) { prov.has_source = 1; snprintf(prov.source, sizeof(prov.source), "%s", source); }
    prov.has_trust = 1; snprintf(prov.trust, sizeof(prov.trust), "%s", tr);
    char oid[264];
    if (op_id && op_id[0]) snprintf(oid, sizeof(oid), "%s", op_id);
    else { char u[37]; rb_gen_uuid_v4(u); snprintf(oid, sizeof(oid), "cli-%s", u); }
    prov.has_op_id = 1; snprintf(prov.op_id, sizeof(prov.op_id), "%s", oid);
    char pf[64];
    const char *pr = rb_check_provenance(&prov, pf, sizeof(pf));
    if (pr) { char rl[128]; snprintf(rl, sizeof(rl), "%s:%s", pf, pr); return rb_write_cli_err(err_buf, err_cap, RB_ERR_PROVENANCE, "provenance", rl, "provenance rejected"); }
    if (strcmp(tr, "owner") == 0) {
        SBuf pl; rb_sb_init(&pl); rb_sb_puts(&pl, "note: "); rb_sb_puts(&pl, text);
        int crc = rb_confirm_owner_prompt(pl.data, err_buf, err_cap);
        rb_sb_free(&pl);
        if (crc != RB_OK) return crc;
    }

    RbDb *db = NULL; const char *r = NULL, *m = NULL;
    int rc = rb_db_open(path, 0, &db, &r, &m);
    if (rc != RB_OK) return rb_write_cli_err(err_buf, err_cap, rc, rb_rc_to_code(rc), r, m ? m : "open failed");
    if ((rc = rb_db_begin(db, RB_BUSY_TIMEOUT_MS)) != RB_OK) { rb_db_close(db); return rb_write_cli_err(err_buf, err_cap, rc, rb_rc_to_code(rc), NULL, "could not begin store transaction"); }
    char pid[64]; snprintf(pid, sizeof(pid), "uid-%lu", (unsigned long)getuid());
    char id[37], actual_id[260]; rb_gen_uuid_v4(id);
    int64_t now = rb_now_epoch_ms(), aat = now, aseq = 0; int rep = 0;
    rc = rb_db_note_in_tx(db, scope, text, id, oid, pid, &prov, tr, pinned ? 1 : 0, now, NULL, 0, actual_id, sizeof(actual_id), &aat, &aseq, &rep);
    return finish_memory_write(db, rc, actual_id, json_mode, err_buf, err_cap, "note failed");
}

int rb_find_ranked(RbDb *db, char **scopes, size_t ns,
                            const char *query, int64_t limit,
                            Hit **out_hits, size_t *out_n, int *out_empty_terms) {
    Hit exact; int got_exact = 0;
    const char *qtrim = query; while (isspace((unsigned char)*qtrim)) qtrim++;
    size_t qlen = strlen(qtrim); while (qlen > 0 && isspace((unsigned char)qtrim[qlen - 1])) qlen--;
    if (qlen > 0 && qlen <= RB_MAX_ID_BYTES && !memchr(qtrim, ' ', qlen) && !memchr(qtrim, '\t', qlen)) {
        char *qid = malloc(qlen + 1); if (!qid) return RB_ERR_IO; memcpy(qid, qtrim, qlen); qid[qlen] = '\0';
        RbStmt *es = NULL;
        if (rb_prepare(db, "SELECT position, seq, id, scope, pinned, noted_at, revision_number, revised_at, provenance, text, status FROM memories WHERE id = ? AND status = 'live'", &es) == SQLITE_OK) {
            rb_bind_text(es, 1, qid);
            if (rb_step(es) == SQLITE_ROW) {
                const char *sc = rb_text(es, 3);
                for (size_t i = 0; i < ns; i++) if (sc && strcmp(scopes[i], sc) == 0) {
                    exact.pos = rb_int(es, 0); exact.seq = rb_int(es, 1);
                    snprintf(exact.id, sizeof(exact.id), "%s", rb_text(es, 2));
                    snprintf(exact.scope, sizeof(exact.scope), "%s", sc);
                    exact.pinned = rb_int(es, 4); exact.noted_at = rb_int(es, 5);
                    exact.rev = rb_int(es, 6); exact.at = rb_int(es, 7);
                    rb_extract_trust(rb_text(es, 8), exact.trust, sizeof(exact.trust));
                    snprintf(exact.text, sizeof(exact.text), "%s", rb_text(es, 9));
                    snprintf(exact.status, sizeof(exact.status), "%s", rb_text(es, 10));
                    exact.score = 1e9; got_exact = 1; break;
                }
            }
            rb_finalize(es);
        }
        free(qid);
    }

    if (!got_exact) return rb_rank_posting_indexed(db, scopes, ns, query, limit, out_hits, out_n, out_empty_terms);
    *out_hits = malloc(sizeof(Hit));
    if (!*out_hits) return RB_ERR_IO;
    **out_hits = exact;
    *out_n = 1;
    if (out_empty_terms) *out_empty_terms = 0;
    return RB_OK;
}

int64_t rb_sqlite_cli_find(const char *path, const char *session, const char *global,
                           const char *query, int64_t limit, int64_t json_mode,
                           char *err_buf, size_t err_cap) {
    if (!query || rb_string_length(query, 1) > RB_MAX_QUERY_LEN) return rb_write_cli_err(err_buf, err_cap, RB_ERR_ARG, "invalid-argument", NULL, "find query too long");
    if (limit <= 0) limit = 10;
    if (limit > RB_MAX_FIND_LIMIT) return rb_write_cli_err(err_buf, err_cap, RB_ERR_ARG, "invalid-argument", NULL, "find limit out of range");
    RbDb *db = NULL; const char *r = NULL, *m = NULL;
    int rc = open_obs_or_rw(path, &db, &r, &m);
    if (rc != RB_OK) return rb_write_cli_err(err_buf, err_cap, rc, rb_rc_to_code(rc), r, m ? m : "open failed");

    char *scopes[2]; size_t ns = 0; scopes[ns++] = (char *)session;
    if (global && global[0] && strcmp(global, session) != 0) scopes[ns++] = (char *)global;

    Hit *hits = NULL; size_t nh = 0; int empty_terms = 0;
    rc = rb_find_ranked(db, scopes, ns, query, limit, &hits, &nh, &empty_terms);
    if (rc != RB_OK) {
        rb_db_close(db);
        return rb_write_cli_err(err_buf, err_cap, rc, rb_rc_to_code(rc), NULL, "find failed");
    }

    if (json_mode) {
        SBuf out; rb_sb_init(&out); rb_sb_puts(&out, "{\"results\":[");
        for (size_t i = 0; i < nh; i++) {
            if (i > 0) rb_sb_putc(&out, ',');
            rb_sb_puts(&out, "{\"memory\":"); int f = 0; rb_append_memory_json(db, hits[i].id, &out, &f);
            if (db->error || !f) {
                rc = db->error ? db->error : RB_ERR_STATE;
                free(hits); rb_sb_free(&out); rb_db_close(db);
                return rb_write_cli_err(err_buf, err_cap, rc, rb_rc_to_code(rc), NULL, "find row unavailable");
            }
            char scb[48]; snprintf(scb, sizeof(scb), "%.15g", hits[i].score);
            rb_sb_puts(&out, ",\"score\":"); rb_sb_puts(&out, scb); rb_sb_putc(&out, '}');
        }
        rb_sb_puts(&out, nh == 0 && empty_terms ? "],\"emptyQueryTerms\":true}" : "]}");
        emit_json_ok_raw(out.data, out.len); rb_sb_free(&out);
    } else if (nh == 0 && empty_terms) {
        const char *msg = "notice: query yielded no searchable terms (distinct from 0 matching memories)";
        emit_plain_line(msg, strlen(msg));
    } else {
        SBuf out; rb_sb_init(&out);
        for (size_t i = 0; i < nh; i++) {
            if (i > 0) rb_sb_putc(&out, '\n');
            rb_append_xml_memory(&out, hits[i].id, hits[i].scope, hits[i].rev, hits[i].at, hits[i].trust, hits[i].text, NULL);
        }
        if (out.len > 0) emit_plain_line(out.data, out.len);
        rb_sb_free(&out);
    }
    free(hits);
    rb_db_close(db);
    return RB_OK;
}

int64_t rb_sqlite_cli_recall(const char *path, const char *session, const char *global,
                             int64_t limit, int64_t include_retracted, int64_t json_mode,
                             char *err_buf, size_t err_cap) {
    if (limit <= 0) limit = 20;
    if (limit > RB_MAX_RECALL_LIMIT) return rb_write_cli_err(err_buf, err_cap, RB_ERR_ARG, "invalid-argument", NULL, "recall limit out of range");
    RbDb *db = NULL; const char *r = NULL, *m = NULL;
    int rc = open_obs_or_rw(path, &db, &r, &m);
    if (rc != RB_OK) return rb_write_cli_err(err_buf, err_cap, rc, rb_rc_to_code(rc), r, m ? m : "open failed");
    const char *glo = (global && global[0] && strcmp(global, session) != 0) ? global : session;
    const char *sql = include_retracted
        ? "SELECT id, scope, seq, pinned, noted_at, revision_number, text, revised_at, provenance, status, superseded_by, sources, origin FROM memories WHERE (scope IN (?1, ?2) AND status = 'live') OR (scope = ?1 AND status = 'retracted') ORDER BY seq DESC, id ASC LIMIT ?3"
        : "SELECT id, scope, seq, pinned, noted_at, revision_number, text, revised_at, provenance, status, superseded_by, sources, origin FROM memories WHERE scope IN (?1, ?2) AND status = 'live' ORDER BY seq DESC, id ASC LIMIT ?3";
    RbStmt *s = NULL;
    SBuf jout, tout; rb_sb_init(&jout); rb_sb_init(&tout);
    rb_sb_puts(&jout, "{\"memories\":["); int first = 1;
    if (rb_prepare(db, sql, &s) == SQLITE_OK) {
        rb_bind_text(s, 1, session);
        rb_bind_text(s, 2, glo);
        rb_bind_int(s, 3, limit);
        while (rb_step(s) == SQLITE_ROW) {
            if (json_mode) { if (!first) rb_sb_putc(&jout, ','); rb_append_memory_row_json(s, 0, &jout); }
            else {
                if (!first) rb_sb_putc(&tout, '\n');
                char tr[16]; rb_extract_trust(rb_text(s, 8), tr, sizeof(tr));
                rb_append_xml_memory(&tout, rb_text(s, 0), rb_text(s, 1),
                                     rb_int(s, 5), rb_int(s, 7), tr,
                                     rb_text(s, 6), rb_text(s, 9));
            }
            first = 0;
        }
        rb_finalize(s);
    }
    rc = rb_db_close(db);
    if (rc) {
        rb_sb_free(&jout); rb_sb_free(&tout);
        return rb_write_cli_err(err_buf, err_cap, rc, rb_rc_to_code(rc), NULL, "memory read failed");
    }
    rb_sb_puts(&jout, "]}");
    if (json_mode) emit_json_ok_raw(jout.data, jout.len);
    else if (tout.len > 0) emit_plain_line(tout.data, tout.len);
    rb_sb_free(&jout); rb_sb_free(&tout);
    return RB_OK;
}

int64_t rb_sqlite_cli_wake(const char *path, const char *session, const char *global,
                           int64_t budget, int64_t json_mode, char *err_buf, size_t err_cap) {
    if (budget < 0 || budget > RB_MAX_BUDGET_BYTES) return rb_write_cli_err(err_buf, err_cap, RB_ERR_ARG, "invalid-argument", NULL, "budget out of range");
    RbDb *db = NULL; const char *r = NULL, *m = NULL;
    int rc = open_obs_or_rw(path, &db, &r, &m);
    if (rc != RB_OK) return rb_write_cli_err(err_buf, err_cap, rc, rb_rc_to_code(rc), r, m ? m : "open failed");
    SBuf xml; IdList ids = {0};
    rc = rb_compose_wake_db(db, session, global, budget > 0 ? budget : RB_DEFAULT_BUDGET_BYTES, NULL, NULL, &xml, &ids, err_buf, err_cap);
    rb_db_close(db);
    if (rc != RB_OK) { rb_sb_free(&xml); rb_id_list_free(&ids); return rc; }
    if (json_mode) {
        SBuf out; rb_sb_init(&out);
        rb_sb_puts(&out, "{\"text\":"); rb_sb_json_str(&out, xml.data ? xml.data : "");
        rb_sb_puts(&out, ",\"memoryIds\":[");
        for (size_t i = 0; i < ids.len; i++) { if (i > 0) rb_sb_putc(&out, ','); rb_sb_json_str(&out, ids.items[i]); }
        rb_sb_puts(&out, "]}");
        emit_json_ok_raw(out.data, out.len); rb_sb_free(&out);
    } else emit_plain_line(xml.data ? xml.data : "", xml.len);
    rb_sb_free(&xml); rb_id_list_free(&ids);
    return RB_OK;
}

int64_t rb_sqlite_cli_brief(const char *path, const char *session, const char *global,
                            const char *topic, int64_t budget, int64_t json_mode,
                            char *err_buf, size_t err_cap) {
    if (!topic || rb_string_length(topic, 1) > RB_MAX_QUERY_LEN) return rb_write_cli_err(err_buf, err_cap, RB_ERR_ARG, "invalid-argument", NULL, "brief topic too long");
    if (budget < 0 || budget > RB_MAX_BUDGET_BYTES) return rb_write_cli_err(err_buf, err_cap, RB_ERR_ARG, "invalid-argument", NULL, "budget out of range");
    int64_t b = budget > 0 ? budget : RB_DEFAULT_BUDGET_BYTES;
    if ((size_t)b < strlen("<brief>\n</brief>")) return rb_write_cli_err(err_buf, err_cap, RB_ERR_BUDGET, "budget", NULL, "budget cannot hold brief frame");
    RbDb *db = NULL; const char *r = NULL, *m = NULL;
    int rc = open_obs_or_rw(path, &db, &r, &m);
    if (rc != RB_OK) return rb_write_cli_err(err_buf, err_cap, rc, rb_rc_to_code(rc), r, m ? m : "open failed");
    char *scopes[2]; size_t ns = 0; scopes[ns++] = (char *)session;
    if (global && global[0] && strcmp(global, session) != 0) scopes[ns++] = (char *)global;
    Hit *hits = NULL; size_t nh = 0; int empty_terms = 0;
    rc = rb_rank_posting_indexed(db, scopes, ns, topic, 50, &hits, &nh, &empty_terms);
    rb_db_close(db);
    if (rc) return rb_write_cli_err(err_buf, err_cap, rc, rb_rc_to_code(rc), NULL, "brief failed");

    SBuf xml; rb_sb_init(&xml); IdList ids = {0};
    rb_sb_puts(&xml, "<brief>\n");
    for (size_t i = 0; i < nh; i++) {
        SBuf ln; rb_sb_init(&ln);
        rb_append_xml_memory(&ln, hits[i].id, hits[i].scope, hits[i].rev, hits[i].at, hits[i].trust, hits[i].text, NULL);
        rb_sb_putc(&ln, '\n');
        if (xml.len + ln.len + strlen("</brief>") <= (size_t)b) { rb_sb_putn(&xml, ln.data, ln.len); rb_id_list_push(&ids, hits[i].id); }
        rb_sb_free(&ln);
    }
    rb_sb_puts(&xml, "</brief>"); free(hits);
    if (json_mode) {
        SBuf out; rb_sb_init(&out);
        rb_sb_puts(&out, "{\"text\":"); rb_sb_json_str(&out, xml.data);
        rb_sb_puts(&out, ",\"memoryIds\":[");
        for (size_t i = 0; i < ids.len; i++) { if (i > 0) rb_sb_putc(&out, ','); rb_sb_json_str(&out, ids.items[i]); }
        rb_sb_puts(&out, empty_terms ? "],\"emptyQueryTerms\":true}" : "]}");
        emit_json_ok_raw(out.data, out.len); rb_sb_free(&out);
    } else {
        if (empty_terms) { rb_sb_puts(&xml, "\nnotice: query yielded no searchable terms (distinct from 0 matching memories)"); }
        emit_plain_line(xml.data, xml.len);
    }
    rb_sb_free(&xml); rb_id_list_free(&ids);
    return RB_OK;
}

static int invalid_id(const char *id, char *err, size_t cap) {
    const char *reason = rb_check_identifier(id, RB_MAX_ID_BYTES);
    if (!reason) return 0;
    char rule[96]; snprintf(rule, sizeof(rule), "memory-id:%s", reason);
    return (int)rb_write_cli_err(err, cap, RB_ERR_ARG, "invalid-argument", rule, "invalid memory id");
}

int64_t rb_sqlite_cli_zoom(const char *path, const char *session, const char *global,
                           const char *memory_id, int64_t json_mode, char *err_buf, size_t err_cap) {
    if (invalid_id(memory_id, err_buf, err_cap)) return RB_ERR_ARG;
    RbDb *db = NULL; const char *r = NULL, *m = NULL;
    int rc = open_obs_or_rw(path, &db, &r, &m);
    if (rc != RB_OK) return rb_write_cli_err(err_buf, err_cap, rc, rb_rc_to_code(rc), r, m ? m : "open failed");
    SBuf mjson; rb_sb_init(&mjson); int found = 0;
    rb_append_memory_json(db, memory_id, &mjson, &found);
    if (db->error) {
        rc = rb_db_close(db); rb_sb_free(&mjson);
        return rb_write_cli_err(err_buf, err_cap, rc, rb_rc_to_code(rc), NULL, "memory read failed");
    }
    if (!found) { rb_sb_free(&mjson); rb_db_close(db); return rb_write_cli_err(err_buf, err_cap, RB_ERR_NOT_FOUND, "not-found", NULL, "memory not found"); }

    JVal *mj = NULL; rb_parse_strict_json(mjson.data, &mj);
    const char *msc = j_str(mj, "scope"), *mst = j_str(mj, "status");
    int is_owned = (msc && strcmp(msc, session) == 0);
    int is_glo = (msc && global && global[0] && strcmp(msc, global) == 0);
    if (!is_owned && (!is_glo || !mst || strcmp(mst, "live") != 0)) {
        j_free(mj); rb_sb_free(&mjson); rb_db_close(db);
        return rb_write_cli_err(err_buf, err_cap, RB_ERR_NOT_FOUND, "not-found", NULL, "memory not found");
    }

    SBuf sarr; rb_sb_init(&sarr); rb_sb_putc(&sarr, '[');
    SBuf stxt; rb_sb_init(&stxt);
    JVal *srcs = j_get(mj, "sources");
    if (srcs && srcs->kind == J_ARR) {
        for (size_t i = 0; i < srcs->len; i++) {
            const char *sid = j_str(srcs->items[i], "memoryId");
            int64_t srev = j_num(srcs->items[i], "revision", 0);
            if (!sid) continue;
            SBuf sm; rb_sb_init(&sm); int sf = 0; rb_append_memory_json(db, sid, &sm, &sf);
            JVal *smj = NULL; if (sf) rb_parse_strict_json(sm.data, &smj);
            const char *smsc = j_str(smj, "scope"), *smst = j_str(smj, "status");
            int vis = sf && ((smsc && strcmp(smsc, session) == 0) || (smsc && global && global[0] && strcmp(smsc, global) == 0 && smst && strcmp(smst, "live") == 0));
            if (i > 0) rb_sb_putc(&sarr, ',');
            rb_sb_puts(&sarr, "{\"memoryId\":"); rb_sb_json_str(&sarr, sid);
            rb_sb_puts(&sarr, ",\"revision\":"); rb_sb_i64(&sarr, srev);
            rb_sb_puts(&sarr, ",\"memory\":"); if (vis) rb_sb_putn(&sarr, sm.data, sm.len); else rb_sb_puts(&sarr, "null");
            rb_sb_putc(&sarr, '}');
            rb_sb_puts(&stxt, "\nsource memory: "); rb_sb_xml_esc(&stxt, sid); rb_sb_putc(&stxt, '@'); rb_sb_i64(&stxt, srev);
            rb_sb_putc(&stxt, ' '); rb_sb_puts(&stxt, vis && smst ? smst : "not visible");
            j_free(smj); rb_sb_free(&sm);
        }
    }
    rb_sb_putc(&sarr, ']');
    rc = rb_db_close(db);
    if (rc) {
        j_free(mj); rb_sb_free(&mjson); rb_sb_free(&sarr); rb_sb_free(&stxt);
        return rb_write_cli_err(err_buf, err_cap, rc, rb_rc_to_code(rc), NULL, "sources read failed");
    }

    if (json_mode) {
        SBuf out; rb_sb_init(&out);
        rb_sb_puts(&out, "{\"memory\":"); rb_sb_putn(&out, mjson.data, mjson.len);
        rb_sb_puts(&out, ",\"sources\":"); rb_sb_putn(&out, sarr.data, sarr.len); rb_sb_putc(&out, '}');
        emit_json_ok_raw(out.data, out.len); rb_sb_free(&out);
    } else if (mst && strcmp(mst, "redacted") == 0) {
        SBuf out; rb_sb_init(&out);
        rb_sb_puts(&out, "id: "); rb_sb_xml_esc(&out, memory_id); rb_sb_puts(&out, "\nscope: "); rb_sb_xml_esc(&out, msc); rb_sb_puts(&out, "\nstatus: redacted");
        emit_plain_line(out.data, out.len); rb_sb_free(&out);
    } else {
        JVal *rev = j_get(mj, "revision"), *pv = j_get(rev, "provenance");
        char iso[40]; rb_format_iso_ms(j_num(mj, "notedAt", 0), iso, sizeof(iso));
        SBuf out; rb_sb_init(&out);
        rb_append_xml_memory(&out, memory_id, msc, j_num(rev, "number", 1), j_num(rev, "at", 0), j_str(pv, "trust"), j_str(rev, "text"), NULL);
        rb_sb_puts(&out, "\nstatus: "); rb_sb_puts(&out, mst);
        if (j_str(mj, "supersededBy")) { rb_sb_puts(&out, " by "); rb_sb_xml_esc(&out, j_str(mj, "supersededBy")); }
        rb_sb_puts(&out, j_bool(mj, "pinned", 0) ? "\npinned: true" : "\npinned: false");
        rb_sb_puts(&out, "\nnoted: "); rb_sb_puts(&out, iso);
        rb_sb_puts(&out, "\ntrust: "); rb_sb_xml_esc(&out, j_str(pv, "trust") ? j_str(pv, "trust") : "untrusted");
        rb_sb_puts(&out, "\nagent: "); rb_sb_xml_esc(&out, j_str(pv, "agent") ? j_str(pv, "agent") : "unknown");
        rb_sb_puts(&out, "\nharness: "); rb_sb_xml_esc(&out, j_str(pv, "harness") ? j_str(pv, "harness") : "unknown");
        rb_sb_puts(&out, "\nmodel: "); rb_sb_xml_esc(&out, j_str(pv, "model") ? j_str(pv, "model") : "unknown");
        rb_sb_puts(&out, "\nhost: "); rb_sb_xml_esc(&out, j_str(pv, "host") ? j_str(pv, "host") : "unknown");
        if (j_str(pv, "source")) { rb_sb_puts(&out, "\nsource: "); rb_sb_xml_esc(&out, j_str(pv, "source")); }
        rb_sb_puts(&out, "\nop: "); rb_sb_xml_esc(&out, j_str(pv, "opId") ? j_str(pv, "opId") : "");
        JVal *origin = j_get(mj, "origin");
        if (origin && origin->kind == J_OBJ) {
            rb_sb_puts(&out, "\norigin: "); rb_sb_xml_esc(&out, j_str(origin, "memoryId"));
            rb_sb_putc(&out, '@'); rb_sb_i64(&out, j_num(origin, "revision", 0));
        }
        if (stxt.len > 0) rb_sb_putn(&out, stxt.data, stxt.len);
        emit_plain_line(out.data, out.len); rb_sb_free(&out);
    }
    j_free(mj); rb_sb_free(&mjson); rb_sb_free(&sarr); rb_sb_free(&stxt);
    return RB_OK;
}

/* Under the writer lock build an exact description of the affected rows. Release
   the lock for the prompt, then bind approval to that plan in the write transaction. */
static int collect_cli_preview(RbDb *db, const char *scope, const char *id, int64_t cutoff,
                               const char *op, const char *replacement, IdList *roots,
                               SBuf *preview, SBuf *snapshot, int *owners) {
    RbStmt *s = NULL;
    int rc = RB_OK, step;
    if (id) rc = rb_id_list_push(roots, id);
    else {
        if (rb_prepare(db, "SELECT id FROM memories WHERE scope=? AND noted_at < ? ORDER BY position", &s) != SQLITE_OK) return RB_ERR_SQLITE;
        rb_bind_text(s, 1, scope);
        rb_bind_int(s, 2, cutoff);
        while ((step = rb_step(s)) == SQLITE_ROW) {
            rc = rb_id_list_push(roots, rb_text(s, 0));
            if (rc != RB_OK) break;
        }
        rb_finalize(s);
        if (step != SQLITE_DONE) return RB_ERR_SQLITE;
    }
    rb_sb_puts(preview, op); rb_sb_puts(preview, " in "); rb_sb_xml_esc(preview, scope);
    if (replacement) { rb_sb_puts(preview, "\nwith: "); rb_sb_xml_esc(preview, replacement); }
    if (rb_prepare(db, db->pg ?
            "SELECT scope, seq, revision_number, status, text, provenance, json_build_array(id,scope,seq,revision_number,status,text,provenance,sources,origin,pinned,noted_at,revised_at,superseded_by) FROM memories WHERE id=?" :
            "SELECT scope, seq, revision_number, status, text, provenance, json_array(id,scope,seq,revision_number,status,text,provenance,sources,origin,pinned,noted_at,revised_at,superseded_by) FROM memories WHERE id=?", &s) != SQLITE_OK) return RB_ERR_SQLITE;
    for (size_t i = 0; i < roots->len && rc == RB_OK; i++) {
        IdList affected = {0};
        int n = 0, summary = 0;
        char status[20];
        rc = rb_collect_redaction_plan(db, scope, roots->items[i], &affected, &n, status, sizeof(status), &summary);
        if (rc == RB_ERR_NOT_FOUND) rc = missing_local_id(db, roots->items[i]);
        int erase = !strcmp(op, "redact") || !strcmp(op, "sweep");
        if (rc == RB_OK && (erase || (!strcmp(status, "live") && !(replacement && summary)))) *owners += n;
        for (size_t k = 0; k < affected.len && rc == RB_OK; k++) {
            rb_reset(s);
            rb_bind_text(s, 1, affected.items[k]);
            if (rb_step(s) != SQLITE_ROW) { rc = RB_ERR_SQLITE; break; }
            const char *row = rb_text(s, 6);
            if (!row) { rc = RB_ERR_SQLITE; break; }
            rb_sb_putc(snapshot, k ? '+' : '=');
            rb_sb_puts(snapshot, row);
            const char *row_scope = rb_text(s, 0);
            const char *text = rb_text(s, 4);
            char trust[16]; rb_extract_trust(rb_text(s, 5), trust, sizeof(trust));
            rb_sb_puts(preview, k ? "\n  derived " : "\n  target ");
            /* A promoted copy can be outside the current principal's readable scopes. */
            if (strcmp(row_scope, scope)) {
                rb_sb_puts(preview, "[other scope]");
                continue;
            } else {
                rb_sb_xml_esc(preview, affected.items[k]); rb_sb_putc(preview, ' ');
                rb_sb_xml_esc(preview, text);
            }
            rb_sb_puts(preview, " @"); rb_sb_i64(preview, rb_int(s, 2));
            rb_sb_putc(preview, '/'); rb_sb_i64(preview, rb_int(s, 1));
            rb_sb_putc(preview, ' '); rb_sb_puts(preview, rb_text(s, 3));
            rb_sb_putc(preview, ' '); rb_sb_puts(preview, trust);
        }
        rb_id_list_free(&affected);
    }
    rb_finalize(s);
    return preview->oom || snapshot->oom ? RB_ERR_IO : rc;
}

static int begin_cli_change(RbDb *db, const char *scope, const char *id, int64_t max_age_ms,
                            const char *op, const char *replacement, int owner_write,
                            IdList *sweep, const char **ceiling, char *err, size_t cap) {
    if (id && invalid_id(id, err, cap)) return RB_ERR_ARG;
    SBuf approved = {0};
    int rc;
    for (int prompts = 0; ; prompts++) {
        rc = rb_db_begin(db, RB_BUSY_TIMEOUT_MS);
        if (rc != RB_OK) break;
        SBuf preview = {0}, snapshot = {0};
        rb_sb_putc(&snapshot, '[');
        IdList roots = {0};
        int owners = 0;
        int64_t cutoff = rb_db_clock(db, rb_now_epoch_ms()) - max_age_ms;
        rc = collect_cli_preview(db, scope, id, cutoff, op, replacement, &roots, &preview, &snapshot, &owners);
        int need = owners || owner_write;
        if (rc == RB_OK && ((!need && !approved.data) ||
            (approved.data && !strcmp(approved.data, snapshot.data)))) {
            *ceiling = need ? "owner" : "agent";
            if (sweep) *sweep = roots;
            else rb_id_list_free(&roots);
            rb_sb_free(&approved); rb_sb_free(&preview); rb_sb_free(&snapshot);
            return RB_OK;
        }
        rb_id_list_free(&roots);
        rb_sb_free(&approved);
        if (rb_db_exec(db, "ROLLBACK") != SQLITE_OK) rc = RB_ERR_SQLITE;
        if (rc != RB_OK || prompts == 3) {
            rb_sb_free(&preview); rb_sb_free(&snapshot);
            if (rc == RB_OK) rc = RB_ERR_PLAN_CHANGED;
            break;
        }
        rc = rb_confirm_owner_prompt(preview.data, err, cap);
        rb_sb_free(&preview);
        if (rc != RB_OK) { rb_sb_free(&snapshot); return rc; }
        approved = snapshot;
    }
    rb_sb_free(&approved);
    return (int)rb_write_cli_err(err, cap, rc, rb_rc_to_code(rc), NULL,
                                 rc == RB_ERR_PLAN_CHANGED ? "plan changed" : "cannot prepare change");
}

int64_t rb_sqlite_cli_retract(const char *path, const char *scope, const char *memory_id, int64_t json_mode, char *err_buf, size_t err_cap) {
    RbDb *db = NULL; const char *r = NULL, *m = NULL;
    int rc = rb_db_open(path, 0, &db, &r, &m);
    if (rc != RB_OK) return rb_write_cli_err(err_buf, err_cap, rc, rb_rc_to_code(rc), r, m ? m : "open failed");
    const char *ctrust = "agent";
    rc = begin_cli_change(db, scope, memory_id, 0, "retract", NULL, 0,
                          NULL, &ctrust, err_buf, err_cap);
    if (rc != RB_OK) { rb_db_close(db); return rc; }
    char pid[64]; snprintf(pid, sizeof(pid), "uid-%lu", (unsigned long)getuid());
    rc = rb_db_retract_in_tx(db, scope, memory_id, pid, ctrust);
    if ((rc = rb_db_commit(db, rc)) != RB_OK) {
        rb_db_exec(db, "ROLLBACK"); rb_db_close(db);
        int er = rc;
        int wrc = (er == RB_ERR_SECURITY) ? RB_ERR_PROVENANCE : er;
        return rb_write_cli_err(err_buf, err_cap, wrc, er == RB_ERR_SECURITY ? "provenance" : rb_rc_to_code(er),
                                er == RB_ERR_SECURITY ? "trust:above-ceiling" : NULL, "retract failed");
    }
    rb_db_close(db);
    if (json_mode) { SBuf out; rb_sb_init(&out); rb_sb_puts(&out, "{\"memoryId\":"); rb_sb_json_str(&out, memory_id); rb_sb_putc(&out, '}'); emit_json_ok_raw(out.data, out.len); rb_sb_free(&out); }
    else emit_plain_line(memory_id, strlen(memory_id));
    return RB_OK;
}

int64_t rb_sqlite_cli_redact(const char *path, const char *scope, const char *memory_id, int64_t json_mode, char *err_buf, size_t err_cap) {
    RbDb *db = NULL; const char *r = NULL, *m = NULL;
    int rc = rb_db_open(path, 0, &db, &r, &m);
    if (rc != RB_OK) return rb_write_cli_err(err_buf, err_cap, rc, rb_rc_to_code(rc), r, m ? m : "open failed");
    const char *ctrust = "agent";
    rc = begin_cli_change(db, scope, memory_id, 0, "redact", NULL, 0,
                          NULL, &ctrust, err_buf, err_cap);
    if (rc != RB_OK) { rb_db_close(db); return rc; }
    char pid[64]; snprintf(pid, sizeof(pid), "uid-%lu", (unsigned long)getuid());
    IdList red = {0}, der = {0}; int64_t rseq = 0;
    rc = rb_db_redact_in_tx(db, scope, memory_id, pid, ctrust, "request", &red, &der, &rseq);
    if ((rc = rb_db_commit(db, rc)) != RB_OK) {
        rb_db_exec(db, "ROLLBACK"); rb_db_close(db); rb_id_list_free(&red); rb_id_list_free(&der);
        return rb_write_cli_err(err_buf, err_cap, rc, rb_rc_to_code(rc), NULL, "redact failed");
    }
    int sw = 0;
    int src = rb_db_after_erase(db, path, &sw);
    if (src != RB_OK) {
        rb_id_list_free(&red); rb_id_list_free(&der);
        return rb_write_cli_err(err_buf, err_cap, src, "wal-scrub", NULL, "redaction committed, but WAL scrub remains pending");
    }
    if (json_mode) {
        SBuf out; rb_sb_init(&out); rb_sb_puts(&out, "{\"redacted\":[");
        for (size_t i = 0; i < red.len; i++) { if (i > 0) rb_sb_putc(&out, ','); rb_sb_json_str(&out, red.items[i]); }
        rb_sb_puts(&out, "],\"derived\":[");
        for (size_t i = 0; i < der.len; i++) { if (i > 0) rb_sb_putc(&out, ','); rb_sb_json_str(&out, der.items[i]); }
        rb_sb_puts(&out, "]}"); emit_json_ok_raw(out.data, out.len); rb_sb_free(&out);
    } else {
        SBuf out; rb_sb_init(&out); rb_sb_puts(&out, "redacted:");
        for (size_t i = 0; i < red.len; i++) { rb_sb_putc(&out, ' '); rb_sb_xml_esc(&out, red.items[i]); }
        rb_sb_puts(&out, "\nderived:");
        for (size_t i = 0; i < der.len; i++) { rb_sb_putc(&out, ' '); rb_sb_xml_esc(&out, der.items[i]); }
        emit_plain_line(out.data, out.len); rb_sb_free(&out);
    }
    rb_id_list_free(&red); rb_id_list_free(&der);
    return RB_OK;
}

int64_t rb_sqlite_cli_supersede(const char *path, const char *scope, const char *target_id, const char *text,
                                int64_t pinned, const char *agent, const char *harness, const char *model,
                                const char *host, const char *source, const char *trust,
                                const char *op_id, int64_t json_mode, char *err_buf, size_t err_cap) {
    const char *gr = rb_find_guard_violation(text, RB_MAX_MEMORY_BYTES);
    if (gr) return rb_write_cli_err(err_buf, err_cap, RB_ERR_GUARD, "guard", gr, "guard rejected the memory");
    const char *tr = (trust && trust[0]) ? trust : "agent";
    if (strcmp(tr, "owner") != 0 && strcmp(tr, "agent") != 0 && strcmp(tr, "untrusted") != 0)
        return rb_write_cli_err(err_buf, err_cap, RB_ERR_ARG, "usage", "bad-value", "--trust takes owner, agent or untrusted");
    ProvInput prov; memset(&prov, 0, sizeof(prov));
    snprintf(prov.agent, sizeof(prov.agent), "%s", agent && agent[0] ? agent : "unknown");
    snprintf(prov.harness, sizeof(prov.harness), "%s", harness && harness[0] ? harness : "cli");
    snprintf(prov.model, sizeof(prov.model), "%s", model && model[0] ? model : "unknown");
    snprintf(prov.host, sizeof(prov.host), "%s", host && host[0] ? host : "unknown");
    if (source && source[0]) { prov.has_source = 1; snprintf(prov.source, sizeof(prov.source), "%s", source); }
    prov.has_trust = 1; snprintf(prov.trust, sizeof(prov.trust), "%s", tr);
    char oid[264];
    if (op_id && op_id[0]) snprintf(oid, sizeof(oid), "%s", op_id);
    else { char u[37]; rb_gen_uuid_v4(u); snprintf(oid, sizeof(oid), "cli-%s", u); }
    prov.has_op_id = 1; snprintf(prov.op_id, sizeof(prov.op_id), "%s", oid);
    char pf[64];
    const char *pr = rb_check_provenance(&prov, pf, sizeof(pf));
    if (pr) { char rl[128]; snprintf(rl, sizeof(rl), "%s:%s", pf, pr); return rb_write_cli_err(err_buf, err_cap, RB_ERR_PROVENANCE, "provenance", rl, "provenance rejected"); }

    RbDb *db = NULL; const char *r = NULL, *m = NULL;
    int rc = rb_db_open(path, 0, &db, &r, &m);
    if (rc != RB_OK) return rb_write_cli_err(err_buf, err_cap, rc, rb_rc_to_code(rc), r, m ? m : "open failed");
    const char *ctrust = "agent";
    rc = begin_cli_change(db, scope, target_id, 0, "supersede", text, !strcmp(tr, "owner"),
                          NULL, &ctrust, err_buf, err_cap);
    if (rc != RB_OK) { rb_db_close(db); return rc; }
    char pid[64]; snprintf(pid, sizeof(pid), "uid-%lu", (unsigned long)getuid());
    char nid[37], amid[260]; rb_gen_uuid_v4(nid); int64_t now = rb_now_epoch_ms(), aat = now, aseq = 0; int rep = 0;
    rc = rb_db_supersede_in_tx(db, scope, target_id, nid, text, oid, pid, &prov, tr, ctrust, pinned ? 1 : 0, now, amid, sizeof(amid), &aat, &aseq, &rep);
    return finish_memory_write(db, rc, amid, json_mode, err_buf, err_cap, "supersede failed");
}

int64_t rb_sqlite_cli_pending(const char *path, const char *scope, int64_t limit, int64_t json_mode, char *err_buf, size_t err_cap) {
    if (limit <= 0) limit = 100;
    RbDb *db = NULL; const char *r = NULL, *m = NULL;
    int rc = open_obs_or_rw(path, &db, &r, &m);
    if (rc != RB_OK) return rb_write_cli_err(err_buf, err_cap, rc, rb_rc_to_code(rc), r, m ? m : "open failed");
    RbStmt *s = NULL; SBuf jout, tout; rb_sb_init(&jout); rb_sb_init(&tout);
    rb_sb_puts(&jout, "{\"memories\":["); int first = 1;
    if (rb_prepare(db,
            db->pg ?
            "SELECT m.id, m.scope, m.seq, m.pinned, m.noted_at, m.revision_number, m.text, m.revised_at, m.provenance, m.status, m.superseded_by, m.sources, m.origin "
            "FROM memories m WHERE m.scope = ?1 AND m.status = 'live' AND NOT m.pinned AND m.sources IS NULL "
            "AND NOT EXISTS (SELECT 1 FROM memories sm WHERE sm.scope = ?1 AND sm.status = 'live' AND sm.sources IS NOT NULL AND sm.sources::jsonb @> jsonb_build_array(jsonb_build_object('memoryId',m.id,'revision',m.revision_number))) "
            "ORDER BY m.seq ASC, m.id ASC LIMIT ?2" :
            "SELECT m.id, m.scope, m.seq, m.pinned, m.noted_at, m.revision_number, m.text, m.revised_at, m.provenance, m.status, m.superseded_by, m.sources, m.origin "
            "FROM memories m WHERE m.scope = ?1 AND m.status = 'live' AND NOT m.pinned AND m.sources IS NULL "
            "AND NOT EXISTS (SELECT 1 FROM memories sm, json_each(sm.sources) je WHERE sm.scope = ?1 AND sm.status = 'live' AND sm.sources IS NOT NULL AND json_extract(je.value, '$.memoryId') = m.id AND json_extract(je.value, '$.revision') = m.revision_number) "
            "ORDER BY m.seq ASC, m.id ASC LIMIT ?2", &s) == SQLITE_OK) {
        rb_bind_text(s, 1, scope); rb_bind_int(s, 2, limit);
        while (rb_step(s) == SQLITE_ROW) {
            if (json_mode) { if (!first) rb_sb_putc(&jout, ','); rb_append_memory_row_json(s, 0, &jout); }
            else {
                if (!first) rb_sb_putc(&tout, '\n');
                char tr[16]; rb_extract_trust(rb_text(s, 8), tr, sizeof(tr));
                rb_append_xml_memory(&tout, rb_text(s, 0), rb_text(s, 1),
                                     rb_int(s, 5), rb_int(s, 7), tr, rb_text(s, 6), NULL);
            }
            first = 0;
        }
        rb_finalize(s);
    }
    rc = rb_db_close(db);
    if (rc) {
        rb_sb_free(&jout); rb_sb_free(&tout);
        return rb_write_cli_err(err_buf, err_cap, rc, rb_rc_to_code(rc), NULL, "memory read failed");
    }
    rb_sb_puts(&jout, "]}");
    if (json_mode) emit_json_ok_raw(jout.data, jout.len);
    else if (tout.len > 0) emit_plain_line(tout.data, tout.len);
    rb_sb_free(&jout); rb_sb_free(&tout);
    return RB_OK;
}

int64_t rb_sqlite_cli_summarize(const char *path, const char *scope, const char *text, const char *sources_nl,
                                const char *agent, const char *harness, const char *model, const char *host,
                                const char *source, const char *trust, const char *op_id,
                                int64_t json_mode, char *err_buf, size_t err_cap) {
    const char *gr = rb_find_guard_violation(text, RB_MAX_MEMORY_BYTES);
    if (gr) return rb_write_cli_err(err_buf, err_cap, RB_ERR_GUARD, "guard", gr, "guard rejected summary text");
    char **items = NULL; size_t ni = 0;
    size_t supplied = 0;
    for (const char *s = sources_nl; s && *s; s++) if (s == sources_nl || *s == '\n') supplied++;
    if (supplied > RB_MAX_SUMMARY_SOURCES)
        return rb_write_cli_err(err_buf, err_cap, RB_ERR_ARG, "usage", "bad-value", "summarize takes at most 100 --of sources");
    rb_split_scopes(sources_nl, &items, &ni);
    if (ni == 0) {
        rb_free_scopes(items, ni);
        return rb_write_cli_err(err_buf, err_cap, RB_ERR_ARG, "usage", "missing-value", "summarize needs --of <id>@<revision>");
    }
    SourceRev *srs = calloc(ni, sizeof(SourceRev));
    for (size_t i = 0; i < ni; i++) {
        char *at = strrchr(items[i], '@');
        if (!at || at == items[i] || at[1] < '1' || at[1] > '9' ||
            strlen(at + 1) > 15 || strspn(at + 1, "0123456789") != strlen(at + 1)) {
            free(srs); rb_free_scopes(items, ni);
            return rb_write_cli_err(err_buf, err_cap, RB_ERR_ARG, "usage", "bad-value",
                                    "--of takes <id>@<revision>, the revision a whole number from 1");
        }
        *at = '\0';
        int64_t rv = strtoll(at + 1, NULL, 10);
        if (invalid_id(items[i], err_buf, err_cap)) { free(srs); rb_free_scopes(items, ni); return RB_ERR_ARG; }
        snprintf(srs[i].memory_id, sizeof(srs[i].memory_id), "%s", items[i]);
        srs[i].revision = rv;
    }
    rb_free_scopes(items, ni);
    /* rb_split_scopes folds identical entries. Distinct revisions of the same
       memory also count as duplicates. Both cases must fail before writing. */
    for (size_t i = 0; i < ni; i++) {
        for (size_t j = i + 1; j < ni; j++) {
            if (strcmp(srs[i].memory_id, srs[j].memory_id) > 0) {
                SourceRev t = srs[i]; srs[i] = srs[j]; srs[j] = t;
            }
        }
        if (ni != supplied || (i && !strcmp(srs[i-1].memory_id, srs[i].memory_id))) {
            free(srs);
            return rb_write_cli_err(err_buf, err_cap, RB_ERR_ARG, "invalid-argument", NULL, "a summary lists each source once");
        }
    }

    const char *tr = (trust && trust[0]) ? trust : "agent";
    if (strcmp(tr, "owner") != 0 && strcmp(tr, "agent") != 0 && strcmp(tr, "untrusted") != 0) {
        free(srs);
        return rb_write_cli_err(err_buf, err_cap, RB_ERR_ARG, "usage", "bad-value", "--trust takes owner, agent or untrusted");
    }
    ProvInput prov; memset(&prov, 0, sizeof(prov));
    snprintf(prov.agent, sizeof(prov.agent), "%s", agent && agent[0] ? agent : "unknown");
    snprintf(prov.harness, sizeof(prov.harness), "%s", harness && harness[0] ? harness : "cli");
    snprintf(prov.model, sizeof(prov.model), "%s", model && model[0] ? model : "unknown");
    snprintf(prov.host, sizeof(prov.host), "%s", host && host[0] ? host : "unknown");
    if (source && source[0]) { prov.has_source = 1; snprintf(prov.source, sizeof(prov.source), "%s", source); }
    prov.has_trust = 1; snprintf(prov.trust, sizeof(prov.trust), "%s", tr);
    char oid[264];
    if (op_id && op_id[0]) snprintf(oid, sizeof(oid), "%s", op_id);
    else { char u[37]; rb_gen_uuid_v4(u); snprintf(oid, sizeof(oid), "cli-%s", u); }
    prov.has_op_id = 1; snprintf(prov.op_id, sizeof(prov.op_id), "%s", oid);
    char pf[64];
    const char *pr = rb_check_provenance(&prov, pf, sizeof(pf));
    if (pr) { free(srs); char rl[128]; snprintf(rl, sizeof(rl), "%s:%s", pf, pr); return rb_write_cli_err(err_buf, err_cap, RB_ERR_PROVENANCE, "provenance", rl, "provenance rejected"); }
    if (strcmp(tr, "owner") == 0) {
        SBuf pl; rb_sb_init(&pl); rb_sb_puts(&pl, "summary: "); rb_sb_puts(&pl, text);
        int crc = rb_confirm_owner_prompt(pl.data, err_buf, err_cap);
        rb_sb_free(&pl);
        if (crc != RB_OK) { free(srs); return crc; }
    }

    RbDb *db = NULL; const char *r = NULL, *m = NULL;
    int rc = rb_db_open(path, 0, &db, &r, &m);
    if (rc != RB_OK) { free(srs); return rb_write_cli_err(err_buf, err_cap, rc, rb_rc_to_code(rc), r, m ? m : "open failed"); }
    if ((rc = rb_db_begin(db, RB_BUSY_TIMEOUT_MS)) != RB_OK) { rb_db_close(db); free(srs); return rb_write_cli_err(err_buf, err_cap, rc, rb_rc_to_code(rc), NULL, "could not begin store transaction"); }
    char pid[64]; snprintf(pid, sizeof(pid), "uid-%lu", (unsigned long)getuid());
    char id[37], amid[260]; rb_gen_uuid_v4(id); int64_t now = rb_now_epoch_ms(), aat = now, aseq = 0; int rep = 0;
    rc = rb_db_summarize_in_tx(db, scope, text, srs, ni, id, oid, pid, &prov, trust && trust[0] ? trust : NULL, now, amid, sizeof(amid), &aat, &aseq, &rep, err_buf, err_cap);
    free(srs);
    return finish_memory_write(db, rc, amid, json_mode, err_buf, err_cap, "summarize failed");
}

int64_t rb_sqlite_cli_sweep(const char *path, const char *scope, int64_t max_age_days, int64_t json_mode, char *err_buf, size_t err_cap) {
    if (max_age_days < 0 || max_age_days > RB_MAX_AGE_DAYS) return rb_write_cli_err(err_buf, err_cap, RB_ERR_ARG, "invalid-argument", NULL, "max-age-days out of range");
    RbDb *db = NULL; const char *r = NULL, *m = NULL;
    int rc = rb_db_open(path, 0, &db, &r, &m);
    if (rc != RB_OK) return rb_write_cli_err(err_buf, err_cap, rc, rb_rc_to_code(rc), r, m ? m : "open failed");
    IdList roots = {0};
    const char *ctrust = "agent";
    rc = begin_cli_change(db, scope, NULL, max_age_days * 86400000LL, "sweep", NULL, 0,
                          &roots, &ctrust, err_buf, err_cap);
    if (rc != RB_OK) { rb_db_close(db); return rc; }
    IdList red = {0}, der = {0};
    if (roots.len > 0) {
        char pid[64]; snprintf(pid, sizeof(pid), "uid-%lu", (unsigned long)getuid());
        for (size_t i = 0; i < roots.len; i++) {
            int64_t rseq = 0;
            int rrc = rb_db_redact_in_tx(db, scope, roots.items[i], pid, ctrust, "retention", &red, &der, &rseq);
            if (rrc == RB_ERR_NOT_FOUND) continue; /* already redacted as derived from an earlier root */
            if (rrc != RB_OK) {
                rb_db_exec(db, "ROLLBACK"); rb_db_close(db);
                rb_id_list_free(&roots); rb_id_list_free(&red); rb_id_list_free(&der);
                return rb_write_cli_err(err_buf, err_cap, rrc, rb_rc_to_code(rrc),
                                        rrc == RB_ERR_SCOPE_DENIED ? "above-ceiling" : NULL, "sweep failed");
            }
        }
        if ((rc = rb_db_commit(db, RB_OK)) != RB_OK) {
            rb_db_exec(db, "ROLLBACK"); rb_db_close(db);
            rb_id_list_free(&roots); rb_id_list_free(&red); rb_id_list_free(&der);
            return rb_write_cli_err(err_buf, err_cap, rc, rb_rc_to_code(rc), NULL, "sweep commit failed");
        }
        int sw = 0;
        int src = rb_db_after_erase(db, path, &sw);
        if (src != RB_OK) {
            rb_id_list_free(&roots); rb_id_list_free(&red); rb_id_list_free(&der);
            return rb_write_cli_err(err_buf, err_cap, src, "wal-scrub", NULL, "sweep committed, but WAL scrub remains pending");
        }
    } else rb_db_close(db);
    rb_id_list_free(&roots);
    if (json_mode) {
        SBuf out; rb_sb_init(&out); rb_sb_puts(&out, "{\"redacted\":[");
        for (size_t i = 0; i < red.len; i++) { if (i > 0) rb_sb_putc(&out, ','); rb_sb_json_str(&out, red.items[i]); }
        rb_sb_puts(&out, "],\"derived\":[");
        for (size_t i = 0; i < der.len; i++) { if (i > 0) rb_sb_putc(&out, ','); rb_sb_json_str(&out, der.items[i]); }
        rb_sb_puts(&out, "]}"); emit_json_ok_raw(out.data, out.len); rb_sb_free(&out);
    } else {
        SBuf out; rb_sb_init(&out); rb_sb_puts(&out, "redacted:");
        for (size_t i = 0; i < red.len; i++) { rb_sb_putc(&out, ' '); rb_sb_xml_esc(&out, red.items[i]); }
        rb_sb_puts(&out, "\nderived:");
        for (size_t i = 0; i < der.len; i++) { rb_sb_putc(&out, ' '); rb_sb_xml_esc(&out, der.items[i]); }
        emit_plain_line(out.data, out.len); rb_sb_free(&out);
    }
    rb_id_list_free(&red); rb_id_list_free(&der);
    return RB_OK;
}

int64_t rb_sqlite_cli_check(const char *path, const char *scope, int64_t json_mode, char *err_buf, size_t err_cap) {
    RbDb *db = NULL; const char *r = NULL, *m = NULL;
    int rc = open_obs_or_rw(path, &db, &r, &m);
    if (rc != RB_OK) return rb_write_cli_err(err_buf, err_cap, rc, rb_rc_to_code(rc), r, m ? m : "open failed");
    int64_t ver = 0, evs = 0, mems = 0, ew = 0, ec = 0; int wp = 0;
    rc = rb_read_store_snapshot(db, &ver, &evs, &mems, &wp, &ew, &ec, &r, &m);
    rb_db_close(db);
    if (rc != RB_OK) return rb_write_cli_err(err_buf, err_cap, rc, rb_rc_to_code(rc), r, m ? m : "integrity check failed");
    if (json_mode) {
        SBuf out; rb_sb_init(&out);
        rb_sb_puts(&out, "{\"scope\":"); rb_sb_json_str(&out, scope);
        rb_sb_puts(&out, ",\"store\":"); rb_sb_json_str(&out, rb_store_label(path));
        rb_sb_puts(&out, ",\"integrity\":\"ok\",\"schemaVersion\":"); rb_sb_i64(&out, ver);
        rb_sb_puts(&out, ",\"events\":"); rb_sb_i64(&out, evs);
        rb_sb_puts(&out, ",\"memories\":"); rb_sb_i64(&out, mems);
        rb_sb_puts(&out, ",\"erasurePending\":{\"work\":"); rb_sb_i64(&out, ew);
        rb_sb_puts(&out, ",\"carriers\":"); rb_sb_i64(&out, ec);
        rb_sb_puts(&out, "},\"walScrubPending\":"); rb_sb_puts(&out, wp ? "true}" : "false}");
        emit_json_ok_raw(out.data, out.len); rb_sb_free(&out);
    } else {
        SBuf out; rb_sb_init(&out);
        rb_sb_puts(&out, "store: "); rb_sb_puts(&out, rb_store_label(path));
        rb_sb_puts(&out, "\nscope: "); rb_sb_puts(&out, scope);
        rb_sb_puts(&out, "\nintegrity: ok\nschema version: "); rb_sb_i64(&out, ver);
        rb_sb_puts(&out, "\nevents: "); rb_sb_i64(&out, evs);
        rb_sb_puts(&out, "\nmemories: "); rb_sb_i64(&out, mems);
        if (wp) rb_sb_puts(&out, "\nwal scrub: pending");
        if (ec > 0) { rb_sb_puts(&out, "\nerasure pending: "); rb_sb_i64(&out, ew); rb_sb_puts(&out, ew == 1 ? " redaction, " : " redactions, "); rb_sb_i64(&out, ec); rb_sb_puts(&out, ec == 1 ? " carrier" : " carriers"); }
        emit_plain_line(out.data, out.len); rb_sb_free(&out);
    }
    return RB_OK;
}

int64_t rb_sqlite_cli_doctor(const char *path, const char *cwd, const char *session, const char *global,
                             const char *scope_err, int64_t json_mode, char *err_buf, size_t err_cap) {
    const char *r = NULL, *m = NULL;
    if (rb_backend() == RB_LOCAL && rb_check_store_home_dir(path, &r, &m) != RB_OK) return rb_write_cli_err(err_buf, err_cap, RB_ERR_SECURITY, "store-file", r, m);
    char git_json[256]; rb_sqlite_probe_git(cwd, git_json, sizeof(git_json));
    char exe[PATH_MAX]; if (rb_self_exe_path(exe, sizeof(exe)) != 0) strcpy(exe, "relembra");
    struct stat st; int exists = rb_backend() != RB_LOCAL || lstat(path, &st) == 0;
    int64_t ver = 0, evs = 0, mems = 0, ew = 0, ec = 0; int wp = 0, busy = 0;
    if (exists) {
        RbDb *db = NULL;
        int rc = rb_db_read(path, 1000, &db, NULL, 1);
        if (rc == RB_ERR_NO_STORE) exists = 0;
        else if (rc == RB_ERR_BUSY) busy = 1;
        else if (rc != RB_OK) return rb_write_cli_err(err_buf, err_cap, rc, rb_rc_to_code(rc), r, m ? m : "open failed");
        else {
            rc = rb_read_store_snapshot(db, &ver, &evs, &mems, &wp, &ew, &ec, &r, &m);
            rb_db_close(db);
            if (rc == RB_ERR_BUSY) busy = 1;
            else if (rc != RB_OK) return rb_write_cli_err(err_buf, err_cap, rc, rb_rc_to_code(rc), r, m ? m : "integrity check failed");
        }
    }
    if (json_mode) {
        SBuf out; rb_sb_init(&out);
        rb_sb_puts(&out, "{\"version\":"); rb_sb_json_str(&out, RB_VERSION);
        rb_sb_puts(&out, ",\"runtime\":"); rb_sb_json_str(&out, RB_BLOOD_RUNTIME);
        rb_sb_puts(&out, ",\"git\":"); rb_sb_puts(&out, git_json);
        rb_sb_puts(&out, ",\"scope\":"); if (session && session[0]) rb_sb_json_str(&out, session); else rb_sb_puts(&out, "null");
        rb_sb_puts(&out, ",\"globalScope\":"); if (global && global[0]) rb_sb_json_str(&out, global); else rb_sb_puts(&out, "null");
        if (scope_err && scope_err[0]) { rb_sb_puts(&out, ",\"scopeError\":"); rb_sb_json_str(&out, scope_err); }
        rb_sb_puts(&out, ",\"mcp\":{\"server\":\"relembra\",\"command\":"); rb_sb_json_str(&out, exe);
        rb_sb_puts(&out, ",\"args\":[\"mcp\"],\"tools\":10,\"protocol\":"); rb_sb_json_str(&out, RB_MCP_PROTOCOL);
        rb_sb_puts(&out, "},\"store\":{\"store\":"); rb_sb_json_str(&out, rb_store_label(path));
        if (!exists) rb_sb_puts(&out, ",\"exists\":false}}");
        else if (busy) rb_sb_puts(&out, ",\"exists\":true,\"integrity\":\"busy\"}}");
        else {
            rb_sb_puts(&out, ",\"exists\":true,\"integrity\":\"ok\",\"schemaVersion\":"); rb_sb_i64(&out, ver);
            rb_sb_puts(&out, ",\"events\":"); rb_sb_i64(&out, evs);
            rb_sb_puts(&out, ",\"memories\":"); rb_sb_i64(&out, mems);
            rb_sb_puts(&out, ",\"walScrubPending\":"); rb_sb_puts(&out, wp ? "true" : "false");
            rb_sb_puts(&out, ",\"erasurePending\":{\"work\":"); rb_sb_i64(&out, ew);
            rb_sb_puts(&out, ",\"carriers\":"); rb_sb_i64(&out, ec); rb_sb_puts(&out, "}}}");
        }
        emit_json_ok_raw(out.data, out.len); rb_sb_free(&out);
    } else {
        SBuf out; rb_sb_init(&out);
        rb_sb_puts(&out, "relembra: " RB_VERSION "\nruntime: " RB_BLOOD_RUNTIME "\nscope: ");
        rb_sb_puts(&out, (session && session[0]) ? session : "none");
        rb_sb_puts(&out, "\nmcp: "); rb_sb_puts(&out, exe); rb_sb_puts(&out, " mcp (10 tools, " RB_MCP_PROTOCOL ")\nstore: ");
        rb_sb_puts(&out, rb_store_label(path));
        if (!exists) rb_sb_puts(&out, " (not initialized)");
        else if (busy) rb_sb_puts(&out, " (busy)");
        else { rb_sb_puts(&out, " (ok)\nschema version: "); rb_sb_i64(&out, ver); rb_sb_puts(&out, "\nevents: "); rb_sb_i64(&out, evs); rb_sb_puts(&out, "\nmemories: "); rb_sb_i64(&out, mems); }
        if (wp) rb_sb_puts(&out, "\nwal scrub: pending");
        if (ec) {
            rb_sb_puts(&out, "\nerasure pending: "); rb_sb_i64(&out, ew);
            rb_sb_puts(&out, ew == 1 ? " redaction, " : " redactions, "); rb_sb_i64(&out, ec);
            rb_sb_puts(&out, ec == 1 ? " carrier" : " carriers");
        }
        rb_sb_puts(&out, "\nmcp: "); rb_sb_puts(&out, exe); rb_sb_puts(&out, " mcp");
        emit_plain_line(out.data, out.len); rb_sb_free(&out);
    }
    return RB_OK;
}

#include "audit.h"
static AudRec *find_aud(AudRec *arr, size_t n, const char *id) {
    for (size_t i = 0; i < n; i++) if (strcmp(arr[i].id, id) == 0) return &arr[i];
    return NULL;
}

static int audit_store_file(const char *path, const struct stat *target) {
    const char *suffixes[] = {"", "-wal", "-shm", "-journal"};
    for (size_t i = 0; i < 4; i++) {
        struct stat file;
        char name[PATH_MAX + 10];
        snprintf(name, sizeof(name), "%s%s", path, suffixes[i]);
        if (stat(name, &file)) {
            if (!i || errno != ENOENT) return 1;
        } else if (file.st_dev == target->st_dev && file.st_ino == target->st_ino) return 1;
    }
    return 0;
}

int64_t rb_sqlite_cli_audit(const char *path, const char *session, const char *global,
                            const char *md_path, int64_t json_mode, char *err_buf, size_t err_cap) {
    RbDb *db = NULL; const char *r = NULL, *m = NULL;
    int rc = open_obs_or_rw(path, &db, &r, &m);
    if (rc != RB_OK) return rb_write_cli_err(err_buf, err_cap, rc, rb_rc_to_code(rc), r, m ? m : "open failed");
    int has_glo = (global && global[0] && strcmp(global, session) != 0);
    const char *glo = has_glo ? global : session;

    AudRec *recs = NULL; size_t nr = 0, capr = 0; int64_t live_cnt = 0;
    RbStmt *s = NULL;
    int step;
    if (rb_db_exec(db, "BEGIN") != RB_OK) goto read_error;
    if (rb_prepare(db, "SELECT id, scope, status, superseded_by, provenance, text, sources, revision_number FROM memories WHERE (scope IN (?1, ?2) AND status IN ('live', 'superseded')) OR (scope = ?1 AND status = 'retracted') ORDER BY id", &s) == SQLITE_OK) {
        rb_bind_text(s, 1, session); rb_bind_text(s, 2, glo);
        while ((step = rb_step(s)) == SQLITE_ROW) {
            if (nr == capr) { capr = capr == 0 ? 64 : capr * 2; AudRec *next = realloc(recs, capr * sizeof(AudRec)); if (!next) goto read_error; recs = next; }
            AudRec *ar = &recs[nr++]; memset(ar, 0, sizeof(*ar));
            snprintf(ar->id, sizeof(ar->id), "%s", rb_text(s, 0));
            snprintf(ar->scope, sizeof(ar->scope), "%s", rb_text(s, 1));
            snprintf(ar->status, sizeof(ar->status), "%s", rb_text(s, 2));
            if (!rb_is_null(s, 3)) snprintf(ar->sup_by, sizeof(ar->sup_by), "%s", rb_text(s, 3));
            rb_extract_trust(rb_text(s, 4), ar->trust, sizeof(ar->trust));
            ar->revision = rb_int(s, 7);
            ar->text = strdup(rb_text(s, 5));
            if (!rb_is_null(s, 6)) ar->sources = strdup(rb_text(s, 6));
            if (!ar->text || (!rb_is_null(s, 6) && !ar->sources)) goto read_error;
            if (strcmp(ar->status, "live") == 0) live_cnt++;
        }
        if (step != SQLITE_DONE) goto read_error;
        rb_finalize(s); s = NULL;
    } else goto read_error;
    if (rb_prepare(db, "SELECT id, scope FROM tombstones WHERE scope IN (?1, ?2) ORDER BY id", &s) == SQLITE_OK) {
        rb_bind_text(s, 1, session); rb_bind_text(s, 2, glo);
        while ((step = rb_step(s)) == SQLITE_ROW) {
            if (nr == capr) { capr = capr == 0 ? 64 : capr * 2; AudRec *next = realloc(recs, capr * sizeof(AudRec)); if (!next) goto read_error; recs = next; }
            AudRec *ar = &recs[nr++]; memset(ar, 0, sizeof(*ar));
            snprintf(ar->id, sizeof(ar->id), "%s", rb_text(s, 0));
            snprintf(ar->scope, sizeof(ar->scope), "%s", rb_text(s, 1));
            strcpy(ar->status, "redacted");
        }
        if (step != SQLITE_DONE) goto read_error;
        rb_finalize(s); s = NULL;
    } else goto read_error;
    int64_t ew = 0, ec = 0;
    if (rb_prepare(db, "SELECT count(DISTINCT seq), count(*) FROM erasure_pending", &s) == SQLITE_OK) {
        if ((step = rb_step(s)) == SQLITE_ROW) { ew = rb_int(s, 0); ec = rb_int(s, 1); step = rb_step(s); } else goto read_error;
        if (step != SQLITE_DONE) goto read_error;
        rb_finalize(s); s = NULL;
    } else goto read_error;
    rb_db_exec(db, "ROLLBACK");
    rb_db_close(db);

    SBuf sup_arr = {0}, stale_arr = {0}, sup_md = {0}, stale_md = {0};
    SBuf overlap = {0}, one_time = {0}, details = {0}, md = {0}, out = {0};
    size_t nsup = 0, nstale = 0, npairs = 0, nonce = 0;
    AuditPair pairs[AUDIT_CAP];
    const char *first = has_glo && strcmp(global, session) < 0 ? global : session;
    const char *second = first == session ? glo : session;
    int64_t result = RB_OK;
    for (size_t i = 0; i < nr; i++) {
        if (strcmp(recs[i].status, "superseded") == 0 && recs[i].sup_by[0]) {
            IdList seen = {0}; rb_id_list_push(&seen, recs[i].id);
            const char *cur = recs[i].sup_by; const char *kind = NULL;
            while (cur && cur[0]) {
                if (rb_id_list_has(&seen, cur)) { kind = "cycle"; rb_id_list_push(&seen, cur); break; }
                rb_id_list_push(&seen, cur);
                AudRec *t = find_aud(recs, nr, cur);
                if (!t) { kind = "missing-target"; break; }
                if (strcmp(t->status, "redacted") == 0) { kind = "redacted-target"; break; }
                if (strcmp(t->status, "retracted") == 0) { kind = "retracted-target"; break; }
                if (strcmp(t->status, "superseded") == 0) { cur = t->sup_by; continue; }
                break;
            }
            if (kind) {
                if (nsup++) rb_sb_putc(&sup_arr, ',');
                else rb_sb_puts(&sup_md, "\n\n## Supersession issues");
                rb_sb_puts(&sup_arr, "{\"memoryId\":"); rb_sb_json_str(&sup_arr, recs[i].id);
                rb_sb_puts(&sup_arr, ",\"scope\":"); rb_sb_json_str(&sup_arr, recs[i].scope);
                rb_sb_puts(&sup_arr, ",\"kind\":"); rb_sb_json_str(&sup_arr, kind);
                rb_sb_puts(&sup_arr, ",\"chain\":[");
                for (size_t k = 0; k < seen.len; k++) { if (k > 0) rb_sb_putc(&sup_arr, ','); rb_sb_json_str(&sup_arr, seen.items[k]); }
                rb_sb_puts(&sup_arr, "]}");
                rb_sb_puts(&sup_md, "\n- `"); rb_sb_puts(&sup_md, recs[i].id);
                rb_sb_puts(&sup_md, "` ("); rb_sb_puts(&sup_md, kind); rb_sb_puts(&sup_md, "): ");
                for (size_t k = 0; k < seen.len; k++) {
                    if (k) rb_sb_puts(&sup_md, " -> ");
                    rb_sb_puts(&sup_md, seen.items[k]);
                }
            }
            rb_id_list_free(&seen);
        }
        if (strcmp(recs[i].status, "live") == 0 && recs[i].sources) {
            JVal *sa = NULL;
            if (rb_parse_strict_json(recs[i].sources, &sa) == 0 && sa && sa->kind == J_ARR) {
                for (size_t k = 0; k < sa->len; k++) {
                    const char *sid = j_str(sa->items[k], "memoryId");
                    int64_t srev = j_num(sa->items[k], "revision", 0);
                    if (!sid) continue;
                    AudRec *t = find_aud(recs, nr, sid);
                    const char *reason = !t ? "missing" : strcmp(t->status, "live") != 0 ? t->status :
                                         t->revision != srev ? "revision-changed" : NULL;
                    if (reason) {
                        if (nstale++) rb_sb_putc(&stale_arr, ',');
                        else rb_sb_puts(&stale_md, "\n\n## Stale summaries");
                        rb_sb_puts(&stale_md, "\n- `"); rb_sb_puts(&stale_md, recs[i].id);
                        rb_sb_puts(&stale_md, "` source `"); rb_sb_puts(&stale_md, sid);
                        rb_sb_putc(&stale_md, '@'); rb_sb_i64(&stale_md, srev);
                        rb_sb_puts(&stale_md, "` ("); rb_sb_puts(&stale_md, reason); rb_sb_putc(&stale_md, ')');
                        rb_sb_puts(&stale_arr, "{\"summaryId\":"); rb_sb_json_str(&stale_arr, recs[i].id);
                        rb_sb_puts(&stale_arr, ",\"scope\":"); rb_sb_json_str(&stale_arr, recs[i].scope);
                        rb_sb_puts(&stale_arr, ",\"sourceId\":"); rb_sb_json_str(&stale_arr, sid);
                        rb_sb_puts(&stale_arr, ",\"expectedRevision\":"); rb_sb_i64(&stale_arr, srev);
                        rb_sb_puts(&stale_arr, ",\"reason\":"); rb_sb_json_str(&stale_arr, reason); rb_sb_putc(&stale_arr, '}');
                    }
                }
            }
            j_free(sa);
        }
    }
    if (audit_pairs(recs, nr, pairs, &npairs)) goto output_error;
    audit_overlap(recs, pairs, npairs, &overlap, &details);
    if (audit_one_time(recs, nr, &one_time, &details, &nonce)) goto output_error;

    rb_sb_puts(&md, "# relembra audit\n\n- Scopes: "); rb_sb_puts(&md, first);
    if (has_glo) { rb_sb_puts(&md, ", "); rb_sb_puts(&md, second); }
    rb_sb_puts(&md, "\n- Memories inspected: "); rb_sb_i64(&md, nr);
    rb_sb_puts(&md, " ("); rb_sb_i64(&md, live_cnt); rb_sb_puts(&md, " live)");
    rb_sb_puts(&md, "\n- Supersession issues: "); rb_sb_i64(&md, nsup);
    rb_sb_puts(&md, "\n- Stale summaries: "); rb_sb_i64(&md, nstale);
    rb_sb_puts(&md, "\n- Pending erasures: "); rb_sb_i64(&md, ew);
    rb_sb_puts(&md, " redaction(s), "); rb_sb_i64(&md, ec); rb_sb_puts(&md, " carrier(s)");
    rb_sb_puts(&md, "\n- Overlap review leads (advisory): "); rb_sb_i64(&md, npairs);
    rb_sb_puts(&md, "\n- Possible one-time notes (advisory): "); rb_sb_i64(&md, nonce);
    rb_sb_puts(&md, sup_md.data); rb_sb_puts(&md, stale_md.data);
    rb_sb_puts(&md, details.data); rb_sb_putc(&md, '\n');
    if (json_mode) {
        rb_sb_puts(&out, "{\"scopes\":["); rb_sb_json_str(&out, first);
        if (has_glo) { rb_sb_putc(&out, ','); rb_sb_json_str(&out, second); }
        rb_sb_puts(&out, "],\"totalMemories\":"); rb_sb_i64(&out, nr);
        rb_sb_puts(&out, ",\"liveMemories\":"); rb_sb_i64(&out, live_cnt);
        rb_sb_puts(&out, ",\"supersessionIssues\":["); rb_sb_puts(&out, sup_arr.data);
        rb_sb_puts(&out, "],\"staleSummaries\":["); rb_sb_puts(&out, stale_arr.data);
        rb_sb_puts(&out, "],\"pendingErasures\":{\"work\":"); rb_sb_i64(&out, ew);
        rb_sb_puts(&out, ",\"carriers\":"); rb_sb_i64(&out, ec);
        rb_sb_puts(&out, "},\"overlapLeads\":["); rb_sb_puts(&out, overlap.data);
        rb_sb_puts(&out, "],\"possibleOneTime\":["); rb_sb_puts(&out, one_time.data);
        rb_sb_puts(&out, "]}");
    }
    if (out.oom || md.oom || sup_arr.oom || stale_arr.oom || sup_md.oom || stale_md.oom ||
        details.oom || overlap.oom || one_time.oom) goto output_error;
    if (md_path && md_path[0]) {
        struct stat st;
        int fd = open(md_path, O_WRONLY | O_CREAT | O_NOFOLLOW | O_NONBLOCK, 0600);
        if (fd < 0 || fstat(fd, &st) || !S_ISREG(st.st_mode) || st.st_nlink != 1 ||
            audit_store_file(path, &st)) {
            if (fd >= 0) close(fd);
            result = rb_write_cli_err(err_buf, err_cap, RB_ERR_ARG, "usage", "bad-value", "invalid --md output path");
            goto finish;
        }
        int failed = ftruncate(fd, 0);
        for (size_t off = 0; !failed && off < md.len;) {
            ssize_t wrote = write(fd, md.data + off, md.len - off);
            if (wrote < 0 && errno == EINTR) continue;
            if (wrote <= 0) failed = 1;
            else off += (size_t)wrote;
        }
        if (close(fd) || failed) goto output_error;
    }
    if (json_mode) emit_json_ok_raw(out.data, out.len);
    else emit_plain_line(md.data, md.len);
    goto finish;
output_error:
    result = rb_write_cli_err(err_buf, err_cap, RB_ERR_IO, "store", NULL, "audit output failed");
finish:
    rb_sb_free(&sup_arr); rb_sb_free(&stale_arr); rb_sb_free(&sup_md); rb_sb_free(&stale_md);
    rb_sb_free(&details); rb_sb_free(&md); rb_sb_free(&out); rb_sb_free(&overlap); rb_sb_free(&one_time);
    goto cleanup;
read_error:
    rb_finalize(s);
    rb_db_close(db);
    result = rb_write_cli_err(err_buf, err_cap, RB_ERR_SQLITE, "store", NULL, "audit read failed");
cleanup:
    for (size_t i = 0; i < nr; i++) { free(recs[i].text); free(recs[i].sources); }
    free(recs);
    return result;
}

int64_t rb_sqlite_cli_hook(const char *path, const char *cwd, const char *session, const char *global,
                           int64_t budget, int64_t status_only, int64_t json_mode,
                           char *err_buf, size_t err_cap) {
    char hint[256] = {0};
    int has_hint = rb_handoff_hint_internal(path, cwd, session, hint, sizeof(hint));
    SBuf ctx; rb_sb_init(&ctx);
    if (status_only) {
        RbDb *db = NULL; const char *r = NULL, *m = NULL;
        int rc = open_obs_or_rw(path, &db, &r, &m);
        if (rc != RB_OK) { rb_sb_free(&ctx); return rb_write_cli_err(err_buf, err_cap, rc, rb_rc_to_code(rc), r, m ? m : "open failed"); }
        int has_glo = (global && global[0] && strcmp(global, session) != 0);
        const char *glo = has_glo ? global : session;
        int64_t live = 0; RbStmt *s = NULL;
        if (rb_prepare(db, "SELECT count(*) FROM memories WHERE scope IN (?1, ?2) AND status = 'live'", &s) == SQLITE_OK) {
            rb_bind_text(s, 1, session); rb_bind_text(s, 2, glo);
            if (rb_step(s) == SQLITE_ROW) live = rb_int(s, 0);
            rb_finalize(s);
        }
        rc = rb_db_close(db);
        if (rc) { rb_sb_free(&ctx); return rb_write_cli_err(err_buf, err_cap, rc, rb_rc_to_code(rc), NULL, "status read failed"); }
        if (has_hint) { rb_sb_puts(&ctx, hint); rb_sb_putc(&ctx, '\n'); }
        rb_sb_puts(&ctx, "relembra: "); rb_sb_i64(&ctx, live);
        rb_sb_puts(&ctx, live == 1 ? " live memory in " : " live memories in "); rb_sb_puts(&ctx, session);
        if (has_glo) { rb_sb_puts(&ctx, " (+ global "); rb_sb_puts(&ctx, global); rb_sb_putc(&ctx, ')'); }
        rb_sb_puts(&ctx, ". Call find/brief/wake on demand.");
    } else {
        int64_t b = budget > 0 ? budget : RB_DEFAULT_BUDGET_BYTES;
        int has_glo = (global && global[0] && strcmp(global, session) != 0);
        int64_t min_bytes = has_glo ? 2 * (int64_t)strlen("<wake>\n</wake>") + 1 : (int64_t)strlen("<wake>\n</wake>");
        int use_hint = has_hint && ((int64_t)strlen(hint) + 1 + min_bytes <= b);
        if (use_hint) { rb_sb_puts(&ctx, hint); rb_sb_putc(&ctx, '\n'); b -= (int64_t)strlen(hint) + 1; }
        RbDb *db = NULL; const char *r = NULL, *m = NULL;
        int rc = open_obs_or_rw(path, &db, &r, &m);
        if (rc != RB_OK) { rb_sb_free(&ctx); return rb_write_cli_err(err_buf, err_cap, rc, rb_rc_to_code(rc), r, m ? m : "open failed"); }
        SBuf xml; IdList ids = {0};
        rc = rb_compose_wake_db(db, session, has_glo ? global : NULL, b, NULL, NULL, &xml, &ids, err_buf, err_cap);
        if (rc == RB_OK && ids.len > 0) {
            int esrc = rb_db_end_snapshot(db);
            if (esrc != RB_OK) {
                rb_db_close(db); rb_id_list_free(&ids); rb_sb_free(&xml); rb_sb_free(&ctx);
                return rb_write_cli_err(err_buf, err_cap, esrc, rb_rc_to_code(esrc), NULL, "could not record hook exposure");
            }
            if (rb_needs_exposure_write(db, "hook:session-start", &ids)) {
                rb_db_close(db);
                db = NULL;
                if (rb_db_open(path, 0, &db, &r, &m) != RB_OK) {
                    rb_id_list_free(&ids); rb_sb_free(&xml); rb_sb_free(&ctx);
                    return rb_write_cli_err(err_buf, err_cap, RB_ERR_IO, "store", r, m ? m : "could not reopen store to record hook exposure");
                }
                if ((rc = rb_db_begin(db, RB_BUSY_TIMEOUT_MS)) != RB_OK) {
                    rb_db_close(db); rb_id_list_free(&ids); rb_sb_free(&xml); rb_sb_free(&ctx);
                    return rb_write_cli_err(err_buf, err_cap, rc, rb_rc_to_code(rc), NULL, "could not record hook exposure");
                }
                int hr = 0;
                int erc = rb_record_exposures_in_tx(db, "hook:session-start", "hook", &ids, rb_now_epoch_ms(), &hr);
                if (hr || (erc = rb_db_commit(db, erc)) != RB_OK) {
                    rb_db_exec(db, "ROLLBACK");
                    rb_db_close(db); rb_id_list_free(&ids); rb_sb_free(&xml); rb_sb_free(&ctx);
                    return rb_write_cli_err(err_buf, err_cap, hr ? RB_ERR_REDACTED : erc,
                                            hr ? "redacted" : rb_rc_to_code(erc), NULL, "failed to commit hook exposure");
                }
                rb_db_close(db);
            } else {
                int trc = rb_has_tombstoned_id(db, &ids);
                rb_db_close(db);
                if (trc != 0) {
                    rb_id_list_free(&ids); rb_sb_free(&xml); rb_sb_free(&ctx);
                    return rb_write_cli_err(err_buf, err_cap, trc > 0 ? RB_ERR_REDACTED : trc,
                                            trc > 0 ? "redacted" : rb_rc_to_code(trc), NULL,
                                            trc > 0 ? "memory redacted during hook" : "failed to verify hook exposure");
                }
            }
        } else {
            rb_db_close(db);
        }
        rb_id_list_free(&ids);
        if (rc != RB_OK) { rb_sb_free(&xml); rb_sb_free(&ctx); return rc; }
        rb_sb_putn(&ctx, xml.data, xml.len);
        rb_sb_free(&xml);
    }
    SBuf hook_obj; rb_sb_init(&hook_obj);
    rb_sb_puts(&hook_obj, "{\"hookSpecificOutput\":{\"hookEventName\":\"SessionStart\",\"additionalContext\":");
    rb_sb_json_str(&hook_obj, ctx.data ? ctx.data : "");
    rb_sb_puts(&hook_obj, "}}");
    rb_sb_free(&ctx);
    if (json_mode) emit_json_ok_raw(hook_obj.data, hook_obj.len);
    else emit_plain_line(hook_obj.data, hook_obj.len);
    rb_sb_free(&hook_obj);
    return RB_OK;
}

int64_t rb_sqlite_cli_mcp_config(const char *path, const char *session, const char *global,
                                 int64_t env_vars, int64_t json_mode, char *err_buf, size_t err_cap) {
    if (rb_backend() == RB_INVALID_BACKEND || (rb_backend() == RB_POSTGRES && !rb_pg_schema()))
        return rb_write_cli_err(err_buf, err_cap, RB_ERR_ARG, "invalid-argument", NULL, "invalid backend or schema");
    char exe[PATH_MAX]; if (rb_self_exe_path(exe, sizeof(exe)) != 0) strcpy(exe, "relembra");
    char home_dir[PATH_MAX]; snprintf(home_dir, sizeof(home_dir), "%s", path);
    char *sl = strrchr(home_dir, '/'); if (sl && sl != home_dir) *sl = '\0';
    SBuf cfg; rb_sb_init(&cfg);
    rb_sb_puts(&cfg, "{\"mcpServers\":{\"relembra\":{\"command\":"); rb_sb_json_str(&cfg, exe);
    rb_sb_puts(&cfg, ",\"args\":[\"mcp\"]");
    if (env_vars || rb_backend() == RB_POSTGRES) {
        rb_sb_puts(&cfg, ",\"env\":{");
        if (rb_backend() == RB_POSTGRES) {
            rb_sb_puts(&cfg, "\"RELEMBRA_BACKEND\":\"postgres\",\"RELEMBRA_POSTGRES_SCHEMA\":");
            rb_sb_json_str(&cfg, rb_pg_schema());
            if (env_vars) rb_sb_putc(&cfg, ',');
        }
        if (env_vars) {
            rb_sb_puts(&cfg, "\"RELEMBRA_HOME\":"); rb_sb_json_str(&cfg, home_dir);
            if (session && session[0]) { rb_sb_puts(&cfg, ",\"RELEMBRA_SCOPE\":"); rb_sb_json_str(&cfg, session); }
            if (global && global[0]) { rb_sb_puts(&cfg, ",\"RELEMBRA_GLOBAL_SCOPE\":"); rb_sb_json_str(&cfg, global); }
        }
        rb_sb_putc(&cfg, '}');
    }
    rb_sb_puts(&cfg, "}}}");
    if (json_mode) {
        SBuf out; rb_sb_init(&out);
        rb_sb_puts(&out, "{\"server\":\"relembra\",\"command\":"); rb_sb_json_str(&out, exe);
        rb_sb_puts(&out, ",\"args\":[\"mcp\"],\"store\":"); rb_sb_json_str(&out, rb_store_label(path));
        rb_sb_puts(&out, ",\"scope\":"); if (session && session[0]) rb_sb_json_str(&out, session); else rb_sb_puts(&out, "null");
        rb_sb_puts(&out, ",\"config\":"); rb_sb_putn(&out, cfg.data, cfg.len); rb_sb_putc(&out, '}');
        emit_json_ok_raw(out.data, out.len); rb_sb_free(&out);
    } else emit_plain_line(cfg.data, cfg.len);
    rb_sb_free(&cfg);
    return RB_OK;
}

/* ---- Benchmark & eval-candidate ---- */

int64_t rb_sqlite_bench_find(const char *path, const char *scope, const char *query,
                             int64_t runs, char *out, size_t out_cap) {
    if (runs <= 0) runs = 50;
    RbDb *db = NULL; const char *r = NULL, *m = NULL;
    int rc = open_obs_or_rw(path, &db, &r, &m);
    if (rc != RB_OK) return rb_write_cli_err(out, out_cap, rc, rb_rc_to_code(rc), r, m ? m : "open failed");
    char **scopes = NULL; size_t nscopes = 0; rb_split_scopes(scope, &scopes, &nscopes);
    for (int i = 0; i < 5; i++) { Hit *h = NULL; size_t n = 0; rb_rank_posting_indexed(db, scopes, nscopes, query, 10, &h, &n, NULL); free(h); }
    double *ms = calloc((size_t)runs, sizeof(double)); size_t last_n = 0;
    for (int64_t i = 0; i < runs; i++) {
        struct timeval t0, t1; gettimeofday(&t0, NULL);
        Hit *h = NULL; size_t n = 0; rb_rank_posting_indexed(db, scopes, nscopes, query, 10, &h, &n, NULL);
        gettimeofday(&t1, NULL); last_n = n; free(h);
        ms[i] = (double)(t1.tv_sec - t0.tv_sec) * 1000.0 + (double)(t1.tv_usec - t0.tv_usec) / 1000.0;
    }
    rb_free_scopes(scopes, nscopes); rb_db_close(db);
    for (int64_t i = 0; i < runs; i++) for (int64_t j = i + 1; j < runs; j++) if (ms[j] < ms[i]) { double t = ms[i]; ms[i] = ms[j]; ms[j] = t; }
    int64_t p95i = (int64_t)((double)(runs - 1) * 0.95);
    char buf[256];
    int n = snprintf(buf, sizeof(buf), "{\"ok\":true,\"runs\":%lld,\"hits\":%zu,\"minMs\":%.3f,\"medianMs\":%.3f,\"p95Ms\":%.3f,\"maxMs\":%.3f}",
                     (long long)runs, last_n, ms[0], ms[runs / 2], ms[p95i], ms[runs - 1]);
    free(ms);
    return rb_write_out(out, out_cap, buf, (size_t)n);
}

static void cleanup_eval_dir(RbDb **db, char *dir_buf, char *db_buf) {
    if (*db) { rb_db_close(*db); *db = NULL; }
    if (db_buf[0]) { char side[512]; unlink(db_buf); snprintf(side, sizeof(side), "%s-wal", db_buf); unlink(side); snprintf(side, sizeof(side), "%s-shm", db_buf); unlink(side); db_buf[0] = '\0'; }
    if (dir_buf[0]) { rmdir(dir_buf); dir_buf[0] = '\0'; }
}

static void eval_reply_err(const char *id, const char *code, const char *msg) {
    SBuf b; rb_sb_init(&b);
    rb_sb_puts(&b, "{\"id\":"); rb_sb_json_str(&b, id ? id : "");
    rb_sb_puts(&b, ",\"ok\":false,\"error\":{\"code\":"); rb_sb_json_str(&b, code);
    rb_sb_puts(&b, ",\"message\":"); rb_sb_json_str(&b, msg); rb_sb_puts(&b, "}}\n");
    fwrite(b.data, 1, b.len, stdout); fflush(stdout); rb_sb_free(&b);
}

int64_t rb_sqlite_eval_stdio_loop(void) {
    if (rb_backend() != RB_LOCAL) return RB_ERR_ARG;
    RbDb *db = NULL; char dir_buf[256] = {0}, db_buf[512] = {0}; uint64_t id_counter = 0;
    char *line = NULL; size_t lcap = 0; ssize_t llen;
    while ((llen = getline(&line, &lcap, stdin)) >= 0) {
        if (llen == 0) continue;
        JVal *req = NULL;
        if (rb_parse_strict_json(line, &req) != 0 || !req || req->kind != J_OBJ) { j_free(req); eval_reply_err("", "bad_request", "invalid json"); continue; }
        const char *req_id = j_str(req, "id"), *cmd = j_str(req, "cmd");
        JVal *args = j_get(req, "args");
        if (!req_id || !cmd || !args || args->kind != J_OBJ) { eval_reply_err(req_id, "bad_request", "missing id/cmd/args"); j_free(req); continue; }
        if (strcmp(cmd, "reset") == 0) {
            cleanup_eval_dir(&db, dir_buf, db_buf);
            snprintf(dir_buf, sizeof(dir_buf), "/tmp/rb-eval-XXXXXX");
            if (!mkdtemp(dir_buf)) { dir_buf[0] = '\0'; eval_reply_err(req_id, "internal", "mkdtemp failed"); j_free(req); continue; }
            chmod(dir_buf, 0700); snprintf(db_buf, sizeof(db_buf), "%s/relembra.db", dir_buf);
            const char *er = NULL, *em = NULL;
            if (rb_db_open(db_buf, 1, &db, &er, &em) != RB_OK) { cleanup_eval_dir(&db, dir_buf, db_buf); eval_reply_err(req_id, "internal", "open db failed"); j_free(req); continue; }
            id_counter = 0;
            SBuf b; rb_sb_init(&b);
            rb_sb_puts(&b, "{\"id\":"); rb_sb_json_str(&b, req_id);
            rb_sb_puts(&b, ",\"ok\":true,\"result\":{\"protocol\":1,\"name\":\"relembra-blood\",\"version\":\"" RB_VERSION "\"}}\n");
            fwrite(b.data, 1, b.len, stdout); fflush(stdout); rb_sb_free(&b);
        } else if (strcmp(cmd, "stop") == 0) {
            cleanup_eval_dir(&db, dir_buf, db_buf);
            SBuf b; rb_sb_init(&b); rb_sb_puts(&b, "{\"id\":"); rb_sb_json_str(&b, req_id); rb_sb_puts(&b, ",\"ok\":true,\"result\":{}}\n");
            fwrite(b.data, 1, b.len, stdout); fflush(stdout); rb_sb_free(&b); j_free(req); break;
        } else if (!db) {
            eval_reply_err(req_id, "bad_request", "reset required first");
        } else if (strcmp(cmd, "note") == 0) {
            JVal *prin = j_get(args, "principal"), *mems = j_get(args, "memories");
            const char *pid = j_str(prin, "id");
            if (!mems || mems->kind != J_ARR) { eval_reply_err(req_id, "bad_request", "memories array required"); j_free(req); continue; }
            rb_db_exec(db, "BEGIN IMMEDIATE");
            SBuf out_ids; rb_sb_init(&out_ids); rb_sb_puts(&out_ids, "{\"id\":"); rb_sb_json_str(&out_ids, req_id); rb_sb_puts(&out_ids, ",\"ok\":true,\"result\":{\"ids\":[");
            int ok = 1;
            ProvInput pv; memset(&pv, 0, sizeof(pv));
            strcpy(pv.agent, "eval-loader"); strcpy(pv.harness, "eval"); strcpy(pv.model, "none"); strcpy(pv.host, "eval");
            for (size_t i = 0; i < mems->len; i++) {
                JVal *m = mems->items[i];
                const char *sc = j_str(m, "scope"), *tx = j_str(m, "text"), *tr = j_str(m, "trust"), *st = j_str(m, "state"), *sup = j_str(m, "supersedes");
                int64_t at = j_num(m, "at", 0); int pinned = j_bool(m, "pinned", 0);
                if (!sc || !tx || !tr || !st) { ok = 0; break; }
                id_counter++; char mid[32], oid[40]; snprintf(mid, sizeof(mid), "rb_%06llu", (unsigned long long)id_counter); snprintf(oid, sizeof(oid), "op_%06llu", (unsigned long long)id_counter);
                int64_t seq = 0, aat = at; int rep = 0; char amid[260];
                int rc = sup ? rb_db_supersede_in_tx(db, sc, sup, mid, tx, oid, pid ? pid : "loader", &pv, tr, "owner", pinned, at, amid, sizeof(amid), &aat, &seq, &rep)
                             : rb_db_note_in_tx(db, sc, tx, mid, oid, pid ? pid : "loader", &pv, tr, pinned, at, NULL, 0, amid, sizeof(amid), &aat, &seq, &rep);
                if (rc != RB_OK) { ok = 0; break; }
                if (strcmp(st, "retracted") == 0) { if (rb_db_retract_in_tx(db, sc, mid, pid ? pid : "loader", "owner") != RB_OK) { ok = 0; break; } }
                else if (strcmp(st, "redacted") == 0) {
                    int64_t rs = 0;
                    if (rb_db_redact_in_tx(db, sc, mid, pid ? pid : "loader", "owner", "request", NULL, NULL, &rs) != RB_OK) { ok = 0; break; }
                }
                if (i > 0) {
                    rb_sb_putc(&out_ids, ',');
                }
                rb_sb_json_str(&out_ids, mid);
            }
            if (ok && rb_db_exec(db, "COMMIT") == SQLITE_OK) { rb_sb_puts(&out_ids, "]}}\n"); fwrite(out_ids.data, 1, out_ids.len, stdout); fflush(stdout); }
            else { rb_db_exec(db, "ROLLBACK"); eval_reply_err(req_id, "internal", "note batch failed"); }
            rb_sb_free(&out_ids);
        } else if (strcmp(cmd, "find") == 0 || strcmp(cmd, "brief") == 0) {
            int is_b = (strcmp(cmd, "brief") == 0);
            JVal *prin = j_get(args, "principal"), *ra = j_get(prin, "readable");
            const char *q = j_str(args, is_b ? "topic" : "query");
            int64_t lim = is_b ? 50 : j_num(args, "limit", 10);
            int64_t bud = j_num(args, "budgetBytes", RB_DEFAULT_BUDGET_BYTES);
            SBuf snl; rb_sb_init(&snl);
            if (ra && ra->kind == J_ARR) for (size_t i = 0; i < ra->len; i++) if (ra->items[i]->kind == J_STR) { if (snl.len > 0) rb_sb_putc(&snl, '\n'); rb_sb_puts(&snl, ra->items[i]->str); }
            char **scopes = NULL; size_t ns = 0; rb_split_scopes(snl.data, &scopes, &ns); rb_sb_free(&snl);
            Hit *hits = NULL; size_t nh = 0; rb_rank_posting_indexed(db, scopes, ns, q ? q : "", lim, &hits, &nh, NULL);
            rb_free_scopes(scopes, ns);
            SBuf b; rb_sb_init(&b); rb_sb_puts(&b, "{\"id\":"); rb_sb_json_str(&b, req_id);
            if (is_b) {
                SBuf xml; rb_sb_init(&xml);
                if (nh > 0) {
                    rb_sb_puts(&xml, "<brief>\n");
                    for (size_t i = 0; i < nh; i++) {
                        SBuf ln; rb_sb_init(&ln); rb_append_xml_memory(&ln, hits[i].id, hits[i].scope, hits[i].rev, hits[i].at, hits[i].trust, hits[i].text, NULL); rb_sb_putc(&ln, '\n');
                        if (xml.len + ln.len + strlen("</brief>") <= (size_t)bud) rb_sb_putn(&xml, ln.data, ln.len);
                        rb_sb_free(&ln);
                    }
                    rb_sb_puts(&xml, "</brief>");
                }
                rb_sb_puts(&b, ",\"ok\":true,\"result\":{\"text\":"); rb_sb_json_str(&b, xml.data ? xml.data : ""); rb_sb_puts(&b, "}}\n");
                rb_sb_free(&xml);
            } else {
                rb_sb_puts(&b, ",\"ok\":true,\"result\":{\"results\":[");
                for (size_t i = 0; i < nh; i++) {
                    if (i > 0) rb_sb_putc(&b, ',');
                    rb_sb_puts(&b, "{\"id\":"); rb_sb_json_str(&b, hits[i].id);
                    rb_sb_puts(&b, ",\"text\":"); rb_sb_json_str(&b, hits[i].text);
                    rb_sb_puts(&b, ",\"trust\":"); rb_sb_json_str(&b, hits[i].trust); rb_sb_putc(&b, '}');
                }
                rb_sb_puts(&b, "]}}\n");
            }
            free(hits); fwrite(b.data, 1, b.len, stdout); fflush(stdout); rb_sb_free(&b);
        } else if (strcmp(cmd, "wake") == 0) {
            JVal *prin = j_get(args, "principal"), *ra = j_get(prin, "readable");
            const char *sc = j_str(args, "scope"); int64_t bud = j_num(args, "budgetBytes", RB_DEFAULT_BUDGET_BYTES);
            int allowed = 0;
            if (sc && ra && ra->kind == J_ARR) for (size_t i = 0; i < ra->len; i++) if (ra->items[i]->kind == J_STR && strcmp(ra->items[i]->str, sc) == 0) { allowed = 1; break; }
            SBuf xml, pj;
            if (allowed) {
                int brc = rb_build_wake_xml(db, sc, bud, &xml, NULL, &pj);
                if (brc != RB_OK) {
                    rb_sb_free(&xml); rb_sb_free(&pj);
                    eval_reply_err(req_id, rb_rc_to_code(brc), "wake failed");
                    j_free(req); continue;
                }
            } else { rb_sb_init(&xml); rb_sb_puts(&xml, ""); rb_sb_init(&pj); rb_sb_puts(&pj, "[]"); }
            SBuf b; rb_sb_init(&b); rb_sb_puts(&b, "{\"id\":"); rb_sb_json_str(&b, req_id);
            rb_sb_puts(&b, ",\"ok\":true,\"result\":{\"text\":"); rb_sb_json_str(&b, xml.data ? xml.data : "");
            rb_sb_puts(&b, ",\"pinned\":"); rb_sb_puts(&b, pj.data ? pj.data : "[]"); rb_sb_puts(&b, "}}\n");
            rb_sb_free(&xml); rb_sb_free(&pj); fwrite(b.data, 1, b.len, stdout); fflush(stdout); rb_sb_free(&b);
        } else {
            eval_reply_err(req_id, "unsupported", "unknown cmd");
        }
        j_free(req);
    }
    free(line); cleanup_eval_dir(&db, dir_buf, db_buf);
    return 0;
}
