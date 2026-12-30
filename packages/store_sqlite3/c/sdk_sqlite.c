#include "rb_internal.h"

typedef struct {
    int64_t redacted;
    int pending;
} ScrubMark;

int rb_sdk_schema(sqlite3 *db) {
    int version;
    if (rb_schema_version_of(db, &version) != SQLITE_OK) return RB_ERR_SQLITE;
    if (version > RB_LATEST_SCHEMA) return RB_ERR_SCHEMA_NEW;
    return version == RB_LATEST_SCHEMA ? RB_OK : RB_ERR_SQLITE;
}

static int scrub_mark(sqlite3 *db, ScrubMark *mark) {
    sqlite3_stmt *s;
    const char *sql = "SELECT redacted,scrubbed FROM wal_scrub WHERE id=1";
    if (sqlite3_prepare_v2(db, sql, -1, &s, NULL) != SQLITE_OK) return RB_ERR_WAL_SCRUB;
    int rc = RB_ERR_WAL_SCRUB;
    if (sqlite3_step(s) == SQLITE_ROW) {
        mark->redacted = sqlite3_column_int64(s, 0);
        mark->pending = mark->redacted > sqlite3_column_int64(s, 1);
        rc = RB_OK;
    }
    return sqlite3_finalize(s) == SQLITE_OK ? rc : RB_ERR_WAL_SCRUB;
}

/* A concurrent commit can raise redacted even after the checkpoint succeeds.
   Only acknowledge the generation observed before truncation. */
static int acknowledge_scrub(sqlite3 *db, int64_t before) {
    sqlite3_stmt *s;
    const char *sql = "UPDATE wal_scrub SET scrubbed=max(scrubbed,?) WHERE id=1";
    if (sqlite3_prepare_v2(db, sql, -1, &s, NULL) != SQLITE_OK) return RB_ERR_WAL_SCRUB;
    int rc = sqlite3_bind_int64(s, 1, before);
    if (rc == SQLITE_OK) rc = sqlite3_step(s);
    int done = sqlite3_finalize(s);
    return rc == SQLITE_DONE && done == SQLITE_OK ? RB_OK : RB_ERR_WAL_SCRUB;
}

static int scrub(sqlite3 *db, ScrubMark *mark) {
    int rc = rb_sdk_schema(db);
    if (rc) return rc;
    rc = scrub_mark(db, mark);
    if (rc || !mark->pending) return rc;
    if (rb_run_wal_checkpoint_truncate(db) == RB_OK) {
        rc = rb_sdk_schema(db);
        if (rc) return rc;
        if (!acknowledge_scrub(db, mark->redacted)) {
            /* Only the acknowledgement itself need remain in the WAL. */
            (void)rb_run_wal_checkpoint_truncate(db);
        }
    }
    if (scrub_mark(db, mark) || mark->pending) return RB_ERR_WAL_SCRUB;
    return RB_OK;
}

static int data_version(sqlite3 *db, SBuf *out) {
    sqlite3_stmt *s;
    if (sqlite3_prepare_v2(db, "PRAGMA data_version", -1, &s, NULL) != SQLITE_OK) return RB_ERR_SQLITE;
    int step = sqlite3_step(s);
    if (step == SQLITE_ROW) rb_sb_i64(out, sqlite3_column_int64(s, 0));
    if (sqlite3_finalize(s) != SQLITE_OK || step != SQLITE_ROW) return RB_ERR_SQLITE;
    if (!sqlite3_db_readonly(db, "main")) {
        ScrubMark mark;
        int rc = scrub(db, &mark);
        if (rc && rc != RB_ERR_WAL_SCRUB) return rc;
    }
    return out->oom ? RB_ERR_IO : RB_OK;
}

static int vacant(const char *path) {
    struct stat st;
    if (lstat(path, &st) == 0) return RB_ERR_CONFLICT;
    return errno == ENOENT ? RB_OK : RB_ERR_IO;
}

static int active_path(sqlite3 *db, const char *dest) {
    const char *active = sqlite3_db_filename(db, "main");
    if (!active || !*active) return 1;
    int n = (int)strlen(active);
    if (sqlite3_strnicmp(dest, active, n)) return 0;
    const char *suffix = dest + n;
    return !*suffix || !sqlite3_stricmp(suffix, "-wal") || !sqlite3_stricmp(suffix, "-shm") ||
           !sqlite3_stricmp(suffix, "-journal");
}

/* Resolve only the directory. A dangling symlink in the last component is
   already a destination and must never be followed. */
static int destination(sqlite3 *db, const char *path, char *parent, char *dest) {
    char dir[PATH_MAX];
    const char *slash = strrchr(path, '/');
    const char *leaf = slash ? slash + 1 : path;
    if (!*leaf || !strcmp(leaf, ".") || !strcmp(leaf, "..")) return RB_ERR_ARG;
    size_t len = slash ? (size_t)(leaf - path) : 1;
    if (len >= sizeof(dir)) return RB_ERR_ARG;
    memcpy(dir, slash ? path : ".", len);
    dir[len] = 0;
    if (rb_mkdir_p_0700(dir) || !realpath(dir, parent)) return RB_ERR_IO;
    const char *sep = !strcmp(parent, "/") ? "" : "/";
    if (snprintf(dest, PATH_MAX, "%s%s%s", parent, sep, leaf) >= PATH_MAX) return RB_ERR_ARG;
    if (active_path(db, dest)) return RB_ERR_SECURITY;
    return vacant(dest);
}

static int vacuum_into(sqlite3 *db, const char *path) {
    sqlite3_stmt *s;
    if (sqlite3_prepare_v2(db, "VACUUM INTO ?", -1, &s, NULL) != SQLITE_OK) return RB_ERR_SQLITE;
    int rc = sqlite3_bind_text(s, 1, path, -1, SQLITE_TRANSIENT);
    if (rc == SQLITE_OK) rc = sqlite3_step(s);
    int done = sqlite3_finalize(s);
    if ((rc & 255) == SQLITE_BUSY) return RB_ERR_BUSY;
    return rc == SQLITE_DONE && done == SQLITE_OK ? RB_OK : RB_ERR_SQLITE;
}

/* Keep the writer lock from the final generation check through the atomic
   no-clobber link. Even an already-scrubbed intervening redaction invalidates
   this snapshot. */
static int publish(sqlite3 *db, int64_t before, int stage_fd, const char *dest) {
    int rc = rb_begin_immediate_retry(db, 0);
    if (rc) return rc;
    ScrubMark after;
    rc = rb_sdk_schema(db);
    if (!rc) rc = scrub_mark(db, &after);
    if (!rc && (after.pending || after.redacted != before)) rc = RB_ERR_WAL_SCRUB;
    if (!rc && linkat(stage_fd, "backup.db", AT_FDCWD, dest, 0)) rc = errno == EEXIST ? RB_ERR_CONFLICT : RB_ERR_IO;
    if (!rc && rb_exec_sql(db, "COMMIT") != SQLITE_OK) rc = RB_ERR_SQLITE;
    if (!sqlite3_get_autocommit(db)) rb_exec_sql(db, "ROLLBACK");
    return rc;
}

static int stage_snapshot(sqlite3 *db, int fd, const char *file) {
    int rc = fchmod(fd, 0600) ? RB_ERR_IO : RB_OK;
    if (close(fd)) return RB_ERR_IO;
    if (!rc) rc = vacuum_into(db, file);
    if (!rc) rc = rb_check_single_owner_file(file, 1, NULL);
    return rc;
}

static int clean_stage(int stage_fd, const char *stage) {
    const char *names[] = {"backup.db", "backup.db-journal", "backup.db-wal", "backup.db-shm"};
    int rc = RB_OK;
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        if (unlinkat(stage_fd, names[i], 0) && errno != ENOENT) rc = RB_ERR_IO;
    }
    if (close(stage_fd)) rc = RB_ERR_IO;
    if (rmdir(stage)) rc = RB_ERR_IO;
    return rc;
}

static int snapshot(sqlite3 *db, int64_t before, const char *parent, const char *dest) {
    char stage[PATH_MAX], file[PATH_MAX];
    int n = snprintf(stage, sizeof(stage), "%s/.relembra-backup-XXXXXX", parent);
    if (n < 0 || (size_t)n + sizeof("/backup.db-journal") > sizeof(file)) return RB_ERR_ARG;
    if (!mkdtemp(stage)) return RB_ERR_IO;
    int stage_fd = open(stage, O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
    if (stage_fd < 0) {
        rmdir(stage);
        return RB_ERR_IO;
    }
    /* VACUUM INTO accepts an empty file. Reserve it privately before writing. */
    int fd = openat(stage_fd, "backup.db", O_RDWR | O_CREAT | O_EXCL | O_NOFOLLOW, 0600);
    if (fd < 0) {
        close(stage_fd);
        rmdir(stage);
        return RB_ERR_IO;
    }
    snprintf(file, sizeof(file), "%s/backup.db", stage);
    int rc = stage_snapshot(db, fd, file);
    if (!rc) rc = publish(db, before, stage_fd, dest);
    int cleanup = clean_stage(stage_fd, stage);
    return rc ? rc : cleanup;
}

static int backup(sqlite3 *db, const JVal *arg) {
    if (!arg || arg->kind != J_STR || !arg->str_len || strlen(arg->str) != arg->str_len ||
        !rb_utf8_valid(arg->str, arg->str_len)) return RB_ERR_ARG;
    int rc = vacant(arg->str);
    if (rc) return rc;
    ScrubMark before;
    rc = scrub(db, &before);
    if (rc) return rc;
    char parent[PATH_MAX], dest[PATH_MAX];
    rc = destination(db, arg->str, parent, dest);
    if (rc) return rc;
    return snapshot(db, before.redacted, parent, dest);
}

int rb_sdk_sqlite(RbDb *db, const char *op, const JVal *a, SBuf *out) {
    if (!db->local || !op || !sqlite3_get_autocommit(db->local)) return RB_ERR_ARG;
    if (!strcmp(op, "dataVersion")) return data_version(db->local, out);
    ScrubMark mark;
    if (!strcmp(op, "walScrubPending")) {
        int rc = scrub_mark(db->local, &mark);
        if (rc) return rc;
        rb_sb_puts(out, mark.pending ? "true" : "false");
        return out->oom ? RB_ERR_IO : RB_OK;
    }
    if (sqlite3_db_readonly(db->local, "main")) return RB_ERR_READ_ONLY;
    if (!strcmp(op, "scrub")) {
        int rc = scrub(db->local, &mark);
        if (rc != RB_ERR_SCHEMA_NEW) return rc;
        /* This handle cannot maintain a newer schema. Leave its WAL alone. */
        sqlite3_db_config(db->local, SQLITE_DBCONFIG_NO_CKPT_ON_CLOSE, 1, NULL);
        return RB_OK;
    }
    if (!strcmp(op, "backup")) return backup(db->local, j_get(a, "destPath"));
    return RB_ERR_ARG;
}
