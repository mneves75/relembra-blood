#include "rb_internal.h"
#include <dirent.h>
#include <poll.h>
#include <signal.h>
#include <sys/wait.h>

#ifdef __APPLE__
#include <mach-o/dyld.h>
#include <stdlib.h>
#else
#include <sys/random.h>
#endif

static void random_bytes(unsigned char *buf, size_t n) {
#ifdef __APPLE__
    arc4random_buf(buf, n);
#else
    size_t off = 0;
    while (off < n) {
        ssize_t r = getrandom(buf + off, n - off, 0);
        if (r > 0) { off += (size_t)r; continue; }
        if (r < 0 && errno == EINTR) continue;
        int fd = open("/dev/urandom", O_RDONLY);
        if (fd >= 0) {
            while (off < n) {
                ssize_t g = read(fd, buf + off, n - off);
                if (g <= 0) break;
                off += (size_t)g;
            }
            close(fd);
        }
        break;
    }
#endif
}

void rb_gen_uuid_v4(char out[37]) {
    unsigned char b[16];
    random_bytes(b, sizeof(b));
    b[6] = (unsigned char)((b[6] & 0x0fu) | 0x40u);
    b[8] = (unsigned char)((b[8] & 0x3fu) | 0x80u);
    snprintf(out, 37,
             "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x",
             b[0], b[1], b[2], b[3], b[4], b[5], b[6], b[7],
             b[8], b[9], b[10], b[11], b[12], b[13], b[14], b[15]);
}

int rb_self_exe_path(char *out, size_t cap) {
    char raw[PATH_MAX];
#ifdef __APPLE__
    uint32_t sz = (uint32_t)sizeof(raw);
    if (_NSGetExecutablePath(raw, &sz) != 0) return -1;
#else
    ssize_t n = readlink("/proc/self/exe", raw, sizeof(raw) - 1);
    if (n <= 0) return -1;
    raw[n] = '\0';
#endif
    char rp[PATH_MAX];
    if (realpath(raw, rp) != NULL) {
        if (strlen(rp) + 1 > cap) return -1;
        strcpy(out, rp);
        return 0;
    }
    if (strlen(raw) + 1 > cap) return -1;
    strcpy(out, raw);
    return 0;
}

static void safe_realpath(const char *path, char out[PATH_MAX]) {
    if (!path || !path[0]) { out[0] = '\0'; return; }
    if (realpath(path, out) != NULL) return;
    snprintf(out, PATH_MAX, "%s", path);
}

static void path_dirname(const char *path, char out[PATH_MAX]) {
    snprintf(out, PATH_MAX, "%s", path);
    size_t len = strlen(out);
    while (len > 1 && out[len - 1] == '/') out[--len] = '\0';
    char *slash = strrchr(out, '/');
    if (!slash) { strcpy(out, "."); return; }
    if (slash == out) { out[1] = '\0'; return; }
    *slash = '\0';
}

static const char *path_basename(const char *path) {
    static char buf[PATH_MAX];
    snprintf(buf, sizeof(buf), "%s", path);
    size_t len = strlen(buf);
    while (len > 1 && buf[len - 1] == '/') buf[--len] = '\0';
    const char *slash = strrchr(buf, '/');
    return slash ? slash + 1 : buf;
}

static int path_join(const char *a, const char *b, char out[PATH_MAX]) {
    if (!a || !a[0]) return snprintf(out, PATH_MAX, "%s", b ? b : "");
    size_t alen = strlen(a);
    if (b && b[0] == '/') return snprintf(out, PATH_MAX, "%s", b);
    if (alen > 0 && a[alen - 1] == '/') return snprintf(out, PATH_MAX, "%s%s", a, b ? b : "");
    return snprintf(out, PATH_MAX, "%s/%s", a, b ? b : "");
}

int rb_resolve_store_path(const char *cwd, char *out, size_t cap) {
    const char *rh = getenv("RELEMBRA_HOME");
    char dir[PATH_MAX];
    if (rh && rh[0]) {
        if (rh[0] == '/') snprintf(dir, sizeof(dir), "%s", rh);
        else {
            char base[PATH_MAX];
            if (cwd && cwd[0]) snprintf(base, sizeof(base), "%s", cwd);
            else if (!getcwd(base, sizeof(base))) strcpy(base, ".");
            path_join(base, rh, dir);
        }
    } else {
        const char *home = getenv("HOME");
        if (!home || !home[0]) return RB_ERR_IO;
        path_join(home, ".relembra", dir);
    }
    char full[PATH_MAX];
    path_join(dir, "relembra.db", full);
    if (strlen(full) + 1 > cap) return RB_ERR_BUF;
    strcpy(out, full);
    return RB_OK;
}

/* ---- Git fencing and scope derivation (matches src/workspace/scope.ts) ---- */

static int has_control_char(const char *s, size_t len) {
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c < 0x20 || c == 0x7f) return 1;
        if (c == 0xc2 && i + 1 < len) {
            unsigned char c2 = (unsigned char)s[i + 1];
            if (c2 >= 0x80 && c2 <= 0x9f) return 1;
        }
    }
    return 0;
}

static char *read_regular_capped(const char *path, size_t max_bytes, int *out_oversized) {
    if (out_oversized) *out_oversized = 0;
    int fd = open(path, O_RDONLY | O_NONBLOCK);
    if (fd < 0) return NULL;
    struct stat st;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) {
        close(fd);
        return NULL;
    }
    if ((size_t)st.st_size > max_bytes) {
        if (out_oversized) *out_oversized = 1;
        close(fd);
        return NULL;
    }
    char *buf = malloc(max_bytes + 2);
    if (!buf) { close(fd); return NULL; }
    size_t off = 0;
    while (off <= max_bytes) {
        ssize_t r = read(fd, buf + off, (max_bytes + 1) - off);
        if (r < 0) {
            if (errno == EINTR) continue;
            free(buf); close(fd); return NULL;
        }
        if (r == 0) break;
        off += (size_t)r;
    }
    close(fd);
    if (off > max_bytes) {
        if (out_oversized) *out_oversized = 1;
        free(buf);
        return NULL;
    }
    buf[off] = '\0';
    return buf;
}

static void strip_crlf(char *s) {
    size_t len = strlen(s);
    while (len > 0 && (s[len - 1] == '\n' || s[len - 1] == '\r')) s[--len] = '\0';
}

static int path_contains_dotgit_seg(const char *p) {
    const char *s = p;
    while (*s) {
        while (*s == '/') s++;
        if (!*s) break;
        const char *e = s;
        while (*e && *e != '/') e++;
        if ((size_t)(e - s) == 4 && memcmp(s, ".git", 4) == 0) return 1;
        s = e;
    }
    return 0;
}

static int is_git_dir(const char *dir, int allow_config_only) {
    char p[PATH_MAX];
    struct stat st;
    path_join(dir, "HEAD", p);
    if (lstat(p, &st) != 0) return 0;
    path_join(dir, "commondir", p);
    if (lstat(p, &st) == 0) return 1;
    if (allow_config_only) {
        path_join(dir, "config", p);
        if (lstat(p, &st) == 0) return 1;
    }
    path_join(dir, "objects", p);
    if (stat(p, &st) == 0 && S_ISDIR(st.st_mode)) return 1;
    return 0;
}

static int is_valid_dotgit(const char *dir, int *out_oversized) {
    char dg[PATH_MAX];
    path_join(dir, ".git", dg);
    struct stat st;
    if (stat(dg, &st) != 0) return 0;
    if (S_ISDIR(st.st_mode)) return is_git_dir(dg, 0);
    char *txt = read_regular_capped(dg, 65536, out_oversized);
    if (!txt) return 0;
    strip_crlf(txt);
    int ok = (strncmp(txt, "gitdir: ", 8) == 0 && txt[8] != '\0');
    free(txt);
    return ok;
}

static int marker_at(const char *dir, int *out_oversized) {
    if (is_valid_dotgit(dir, out_oversized)) return 1; /* dotgit */
    if (out_oversized && *out_oversized) return -1;
    if (!is_git_dir(dir, 1)) return 0;
    return path_contains_dotgit_seg(dir) ? 1 : 2; /* 2 = bare */
}

static int repo_marker(const char *start_dir, int *out_oversized) {
    char cur[PATH_MAX];
    safe_realpath(start_dir, cur);
    for (;;) {
        int m = marker_at(cur, out_oversized);
        if (m != 0) return m;
        char parent[PATH_MAX];
        path_dirname(cur, parent);
        if (strcmp(parent, cur) == 0) return 0;
        strcpy(cur, parent);
    }
}

static void follow_path(const char *base, const char *target, char out[PATH_MAX]) {
    if (!target || !target[0]) { safe_realpath(base, out); return; }
    char raw[PATH_MAX];
    if (target[0] == '/') snprintf(raw, sizeof(raw), "%s", target);
    else path_join(base, target, raw);
    safe_realpath(raw, out);
}

static int resolve_common_checkout(const char *gitdir, char out[PATH_MAX]) {
    char cf[PATH_MAX];
    path_join(gitdir, "commondir", cf);
    int ov = 0;
    char *txt = read_regular_capped(cf, 65536, &ov);
    if (ov) return -1;
    struct stat st;
    if (!txt && lstat(cf, &st) == 0) return 0;
    char common[PATH_MAX];
    if (txt) {
        strip_crlf(txt);
        follow_path(gitdir, txt, common);
        free(txt);
    } else {
        safe_realpath(gitdir, common);
    }
    char *seg = strstr(common, "/.git");
    if (seg && (seg[5] == '/' || seg[5] == '\0')) {
        if (seg == common) strcpy(out, "/");
        else { *seg = '\0'; strcpy(out, common); }
    } else {
        strcpy(out, common);
    }
    return 1;
}

static int main_checkout_of(const char *dir, char out[PATH_MAX]) {
    char dg[PATH_MAX];
    path_join(dir, ".git", dg);
    int ov = 0;
    char *gitfile = read_regular_capped(dg, 65536, &ov);
    if (ov) return -1;
    if (gitfile) {
        strip_crlf(gitfile);
        if (strncmp(gitfile, "gitdir: ", 8) != 0) { free(gitfile); return 0; }
        char gd[PATH_MAX];
        follow_path(dir, gitfile + 8, gd);
        free(gitfile);
        return resolve_common_checkout(gd, out);
    }
    struct stat lst;
    if (lstat(dg, &lst) != 0) {
        int m = marker_at(dir, &ov);
        if (ov) return -1;
        if (m > 0) return resolve_common_checkout(dir, out);
        return 0;
    }
    if (!S_ISDIR(lst.st_mode) && !S_ISLNK(lst.st_mode)) return 0;
    struct stat st;
    if (stat(dg, &st) != 0 || !S_ISDIR(st.st_mode)) return 0;
    char rd[PATH_MAX];
    safe_realpath(dg, rd);
    return resolve_common_checkout(rd, out);
}

static int is_inside_dir(const char *cand, const char *root) {
    size_t rlen = strlen(root);
    if (rlen == 0) return 0;
    if (strcmp(cand, root) == 0) return 1;
    if (rlen == 1 && root[0] == '/') return cand[0] == '/';
    return (strncmp(cand, root, rlen) == 0 && cand[rlen] == '/');
}

static int find_host_git(const char *cwd, char out_git[PATH_MAX], SBuf *out_path) {
    out_git[0] = '\0';
    rb_sb_init(out_path);
    IdList fences = {0}, queue = {0}, walked = {0};
    char rcwd[PATH_MAX];
    safe_realpath(cwd, rcwd);
    rb_id_list_push(&fences, rcwd);
    rb_id_list_push(&queue, rcwd);
    for (size_t qi = 0; qi < queue.len; qi++) {
        char cur[PATH_MAX];
        snprintf(cur, sizeof(cur), "%s", queue.items[qi]);
        while (!rb_id_list_has(&walked, cur)) {
            rb_id_list_push(&walked, cur);
            char dg[PATH_MAX];
            path_join(cur, ".git", dg);
            struct stat st;
            int ov = 0;
            int has_dg = (lstat(dg, &st) == 0);
            int m = marker_at(cur, &ov);
            if (ov) {
                rb_id_list_free(&fences); rb_id_list_free(&queue); rb_id_list_free(&walked);
                return -2; /* oversized pointer */
            }
            if (has_dg || m > 0) {
                if (!rb_id_list_has(&fences, cur)) rb_id_list_push(&fences, cur);
                char main_dir[PATH_MAX];
                int mc = main_checkout_of(cur, main_dir);
                if (mc < 0) {
                    rb_id_list_free(&fences); rb_id_list_free(&queue); rb_id_list_free(&walked);
                    return -2;
                }
                if (mc == 1 && main_dir[0] && !rb_id_list_has(&fences, main_dir)) {
                    rb_id_list_push(&fences, main_dir);
                    rb_id_list_push(&queue, main_dir);
                }
            }
            char parent[PATH_MAX];
            path_dirname(cur, parent);
            if (strcmp(parent, cur) == 0) break;
            strcpy(cur, parent);
        }
    }

    const char *env_path = getenv("PATH");
    if (!env_path) env_path = "";
    IdList allowed = {0};
    const char *p = env_path;
    for (;;) {
        const char *col = strchr(p, ':');
        size_t len = col ? (size_t)(col - p) : strlen(p);
        if (len > 0 && p[0] == '/' && len < PATH_MAX) {
            char entry[PATH_MAX], r_entry[PATH_MAX];
            memcpy(entry, p, len); entry[len] = '\0';
            safe_realpath(entry, r_entry);
            int inside = 0;
            for (size_t i = 0; i < fences.len; i++) {
                if (is_inside_dir(r_entry, fences.items[i])) { inside = 1; break; }
            }
            if (!inside) rb_id_list_push(&allowed, entry);
        }
        if (!col) break;
        p = col + 1;
    }

    rb_sb_init(out_path);
    for (size_t i = 0; i < allowed.len; i++) {
        if (i > 0) rb_sb_putc(out_path, ':');
        rb_sb_puts(out_path, allowed.items[i]);
    }

    int found = 0;
    for (size_t i = 0; i < allowed.len; i++) {
        char cand[PATH_MAX], rcand[PATH_MAX];
        path_join(allowed.items[i], "git", cand);
        if (realpath(cand, rcand) == NULL) continue;
        int inside = 0;
        for (size_t j = 0; j < fences.len; j++) {
            if (is_inside_dir(rcand, fences.items[j])) { inside = 1; break; }
        }
        if (inside) continue;
        struct stat st;
        if (stat(rcand, &st) == 0 && S_ISREG(st.st_mode) && access(rcand, X_OK) == 0) {
            snprintf(out_git, PATH_MAX, "%s", rcand);
            found = 1;
            break;
        }
    }
    rb_id_list_free(&allowed);
    rb_id_list_free(&fences);
    rb_id_list_free(&queue);
    rb_id_list_free(&walked);
    return found ? 1 : 0;
}

static int run_git_cmd(const char *git_bin, const char *git_path,
                       char *const args[], size_t max_bytes, int records_mode,
                       int *out_status, SBuf *out_stdout, SBuf *out_stderr) {
    rb_sb_init(out_stdout);
    rb_sb_init(out_stderr);
    *out_status = -1;

    int p_out[2], p_err[2];
    if (pipe(p_out) != 0) return -1;
    if (pipe(p_err) != 0) { close(p_out[0]); close(p_out[1]); return -1; }

    /* Build clean environment: PATH, LC_ALL=C, LANGUAGE=C, optional HOME/XDG_CONFIG_HOME */
    char e_path[65536];
    snprintf(e_path, sizeof(e_path), "PATH=%s", git_path ? git_path : "");
    char *home = getenv("HOME");
    char *xdg = getenv("XDG_CONFIG_HOME");
    char e_home[PATH_MAX + 8], e_xdg[PATH_MAX + 24];
    char *envp[8];
    int ei = 0;
    envp[ei++] = e_path;
    envp[ei++] = "LC_ALL=C";
    envp[ei++] = "LANGUAGE=C";
    if (home && home[0]) { snprintf(e_home, sizeof(e_home), "HOME=%s", home); envp[ei++] = e_home; }
    if (xdg && xdg[0]) { snprintf(e_xdg, sizeof(e_xdg), "XDG_CONFIG_HOME=%s", xdg); envp[ei++] = e_xdg; }
    envp[ei] = NULL;

    pid_t pid = fork();
    if (pid < 0) {
        close(p_out[0]); close(p_out[1]); close(p_err[0]); close(p_err[1]);
        return -1;
    }
    if (pid == 0) {
        int devnull = open("/dev/null", O_RDONLY);
        if (devnull >= 0) { dup2(devnull, STDIN_FILENO); close(devnull); }
        dup2(p_out[1], STDOUT_FILENO);
        dup2(p_err[1], STDERR_FILENO);
        close(p_out[0]); close(p_out[1]); close(p_err[0]); close(p_err[1]);
        execve(git_bin, args, envp);
        _exit(127);
    }
    close(p_out[1]);
    close(p_err[1]);
    fcntl(p_out[0], F_SETFL, O_NONBLOCK);
    fcntl(p_err[0], F_SETFL, O_NONBLOCK);

    int64_t deadline = rb_now_epoch_ms() + 2000;
    int open_out = 1, open_err = 1, timed_out = 0;
    char tmp[4096];
    while (open_out || open_err) {
        int64_t rem = deadline - rb_now_epoch_ms();
        if (rem <= 0) { timed_out = 1; break; }
        struct pollfd fds[2];
        int nf = 0;
        if (open_out) { fds[nf].fd = p_out[0]; fds[nf].events = POLLIN; nf++; }
        if (open_err) { fds[nf].fd = p_err[0]; fds[nf].events = POLLIN; nf++; }
        int pr = poll(fds, (nfds_t)nf, (int)rem);
        if (pr < 0) { if (errno == EINTR) continue; break; }
        if (pr == 0) { timed_out = 1; break; }
        for (int i = 0; i < nf; i++) {
            int fd = fds[i].fd;
            for (;;) {
                ssize_t r = read(fd, tmp, sizeof(tmp));
                if (r > 0) {
                    SBuf *dst = (fd == p_out[0]) ? out_stdout : out_stderr;
                    if (dst->len + (size_t)r > max_bytes) { timed_out = 1; break; }
                    rb_sb_putn(dst, tmp, (size_t)r);
                } else if (r == 0) {
                    if (fd == p_out[0]) open_out = 0;
                    else open_err = 0;
                    break;
                } else {
                    if (errno == EAGAIN || errno == EWOULDBLOCK) break;
                    if (errno == EINTR) continue;
                    if (fd == p_out[0]) open_out = 0;
                    else open_err = 0;
                    break;
                }
            }
            if (timed_out) break;
        }
        if (timed_out) break;
    }
    close(p_out[0]);
    close(p_err[0]);
    if (timed_out) {
        kill(pid, SIGKILL);
        int st = 0;
        waitpid(pid, &st, 0);
        return -3;
    }
    int st = 0;
    while (waitpid(pid, &st, 0) < 0 && errno == EINTR) {}
    if (!WIFEXITED(st)) return -1;
    *out_status = WEXITSTATUS(st);
    if (!rb_utf8_valid(out_stdout->data ? out_stdout->data : "", out_stdout->len)) {
        return -2;
    }
    if (!records_mode) {
        if (out_stdout->len > 0 && out_stdout->data[out_stdout->len - 1] == '\n') {
            out_stdout->data[--out_stdout->len] = '\0';
        }
        if (*out_status == 0 && out_stdout->data && has_control_char(out_stdout->data, out_stdout->len)) {
            return -2;
        }
    }
    return 0;
}

static int hex_val(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static int decode_file_url(const char *after_scheme, char out[PATH_MAX]) {
    const char *slash = strchr(after_scheme, '/');
    if (!slash) return -1;
    size_t hlen = (size_t)(slash - after_scheme);
    if (hlen > 0 && !(hlen == 9 && strncasecmp(after_scheme, "localhost", 9) == 0)) return -1;
    size_t len = 0;
    for (const char *p = slash; *p; p++) {
        if (*p == '%') {
            int h1 = hex_val(p[1]), h2 = hex_val(p[2]);
            if (h1 < 0 || h2 < 0) return -1;
            unsigned char ch = (unsigned char)((h1 << 4) | h2);
            if (ch == '/' || ch == 0) return -1;
            if (len + 1 >= PATH_MAX) return -1;
            out[len++] = (char)ch;
            p += 2;
        } else {
            if (len + 1 >= PATH_MAX) return -1;
            out[len++] = *p;
        }
    }
    out[len] = '\0';
    if (!rb_utf8_valid(out, len)) return -1;
    if (has_control_char(out, len)) return -2;
    return 0;
}

static void make_local_key(const char *path, const char *base_dir, char out[PATH_MAX + 16]) {
    char abs_p[PATH_MAX], real_p[PATH_MAX];
    if (path[0] == '/') snprintf(abs_p, sizeof(abs_p), "%s", path);
    else {
        /* Resolve dot segments even when the upstream does not exist yet. */
        char raw[PATH_MAX], *save = NULL;
        path_join(base_dir, path, raw);
        size_t used = 0;
        for (char *part = strtok_r(raw, "/", &save); part; part = strtok_r(NULL, "/", &save)) {
            if (!strcmp(part, ".")) continue;
            if (!strcmp(part, "..")) {
                while (used && abs_p[--used] != '/') {}
                continue;
            }
            abs_p[used++] = '/';
            size_t n = strlen(part);
            memcpy(abs_p + used, part, n);
            used += n;
        }
        if (!used) abs_p[used++] = '/';
        abs_p[used] = 0;
    }
    safe_realpath(abs_p, real_p);
    size_t len = strlen(real_p);
    while (len > 1 && real_p[len - 1] == '/') real_p[--len] = '\0';
    snprintf(out, PATH_MAX + 16, "file:%s", real_p);
}

static int normalize_remote_url(const char *url, const char *git_bin, const char *git_path,
                                const char *cwd, const char *common_dir,
                                char out_key[PATH_MAX + 32], char out_name[260]) {
    char host[256] = {0}, port[32] = {0}, path[PATH_MAX] = {0};
    const char *scheme_end = strstr(url, "://");
    int scheme_ok = 0;
    if (scheme_end && scheme_end > url && isalpha((unsigned char)url[0])) {
        scheme_ok = 1;
        for (const char *p = url; p < scheme_end; p++) {
            if (!(isalnum((unsigned char)*p) || *p == '+' || *p == '.' || *p == '-')) { scheme_ok = 0; break; }
        }
    }
    char normalized[PATH_MAX + 32];
    if (scheme_ok) {
        size_t slen = (size_t)(scheme_end - url);
        char scheme[32];
        if (slen >= sizeof(scheme)) slen = sizeof(scheme) - 1;
        for (size_t i = 0; i < slen; i++) scheme[i] = (char)tolower((unsigned char)url[i]);
        scheme[slen] = '\0';
        const char *after = scheme_end + 3;
        if (strcmp(scheme, "file") == 0) {
            char decoded[PATH_MAX];
            int decoded_status = decode_file_url(after, decoded);
            if (decoded_status != 0) return decoded_status;
            char base_dir[PATH_MAX];
            SBuf sout, serr; int st = -1;
            char *args[] = {(char *)git_bin, "-c", "safe.bareRepository=explicit", "-C", (char *)cwd, "rev-parse", "--show-toplevel", NULL};
            if (run_git_cmd(git_bin, git_path, args, 65536, 0, &st, &sout, &serr) == 0 && st == 0 && sout.len > 0) {
                safe_realpath(sout.data, base_dir);
            } else {
                snprintf(base_dir, sizeof(base_dir), "%s", common_dir);
            }
            rb_sb_free(&sout); rb_sb_free(&serr);
            make_local_key(decoded, base_dir, normalized);
            goto done_norm;
        }
        const char *slash = strchr(after, '/');
        size_t alen = slash ? (size_t)(slash - after) : strlen(after);
        char auth[512];
        if (alen >= sizeof(auth)) alen = sizeof(auth) - 1;
        memcpy(auth, after, alen); auth[alen] = '\0';
        if (slash) snprintf(path, sizeof(path), "%s", slash + 1);
        const char *at = strrchr(auth, '@');
        const char *hp = at ? at + 1 : auth;
        if (hp[0] == '[') {
            const char *rb = strchr(hp, ']');
            if (rb) {
                size_t hl = (size_t)(rb - hp + 1);
                if (hl >= sizeof(host)) hl = sizeof(host) - 1;
                memcpy(host, hp, hl); host[hl] = '\0';
                if (rb[1] == ':') snprintf(port, sizeof(port), "%s", rb + 2);
            } else {
                int hw = snprintf(host, sizeof(host), "%s", hp);
                if (hw < 0 || (size_t)hw >= sizeof(host)) return 1;
            }
        } else {
            const char *col = strchr(hp, ':');
            if (col) {
                size_t hl = (size_t)(col - hp);
                if (hl >= sizeof(host)) hl = sizeof(host) - 1;
                memcpy(host, hp, hl); host[hl] = '\0';
                int pw = snprintf(port, sizeof(port), "%s", col + 1);
                if (pw < 0 || (size_t)pw >= sizeof(port)) return 1;
            } else {
                int hw = snprintf(host, sizeof(host), "%s", hp);
                if (hw < 0 || (size_t)hw >= sizeof(host)) return 1;
            }
        }
        if ((strcmp(scheme, "ssh") == 0 || strcmp(scheme, "git+ssh") == 0 || strcmp(scheme, "ssh+git") == 0) && strcmp(port, "22") == 0) port[0] = '\0';
        else if (strcmp(scheme, "https") == 0 && strcmp(port, "443") == 0) port[0] = '\0';
        else if (strcmp(scheme, "http") == 0 && strcmp(port, "80") == 0) port[0] = '\0';
        else if (strcmp(scheme, "git") == 0 && strcmp(port, "9418") == 0) port[0] = '\0';
    } else {
        /* scp-like [user@]host:path — colon must appear before any slash */
        const char *col = strchr(url, ':');
        const char *slash = strchr(url, '/');
        if (col && (!slash || col < slash)) {
            const char *at = memchr(url, '@', (size_t)(col - url));
            const char *hs = at ? at + 1 : url;
            size_t hl = (size_t)(col - hs);
            if (hl >= sizeof(host)) hl = sizeof(host) - 1;
            memcpy(host, hs, hl); host[hl] = '\0';
            snprintf(path, sizeof(path), "%s", col + 1);
        } else {
            char base_dir[PATH_MAX];
            SBuf sout, serr; int st = -1;
            char *args[] = {(char *)git_bin, "-c", "safe.bareRepository=explicit", "-C", (char *)cwd, "rev-parse", "--show-toplevel", NULL};
            if (run_git_cmd(git_bin, git_path, args, 65536, 0, &st, &sout, &serr) == 0 && st == 0 && sout.len > 0) {
                safe_realpath(sout.data, base_dir);
            } else {
                snprintf(base_dir, sizeof(base_dir), "%s", common_dir);
            }
            rb_sb_free(&sout); rb_sb_free(&serr);
            make_local_key(url, base_dir, normalized);
            goto done_norm;
        }
    }
    for (size_t i = 0; host[i]; i++) host[i] = (char)tolower((unsigned char)host[i]);
    /* Strip trailing slashes, trailing .git, leading slashes */
    size_t plen = strlen(path);
    while (plen > 0 && path[plen - 1] == '/') path[--plen] = '\0';
    if (plen >= 4 && strcmp(path + plen - 4, ".git") == 0) path[plen -= 4] = '\0';
    const char *ps = path;
    while (*ps == '/') ps++;
    if (port[0]) snprintf(normalized, sizeof(normalized), "%s:%s/%s", host, port, ps);
    else snprintf(normalized, sizeof(normalized), "%s/%s", host, ps);

done_norm: {
    int kw = snprintf(out_key, PATH_MAX + 32, "origin:%s", normalized);
    if (kw < 0 || (size_t)kw >= PATH_MAX + 32) return 1;
    const char *last = strrchr(normalized, '/');
    const char *nm = last ? last + 1 : normalized;
    int nw = snprintf(out_name, 260, "%s", nm);
    if (nw < 0 || (size_t)nw >= 260) return 1;
    size_t nlen = strlen(out_name);
    if (nlen >= 4 && strcmp(out_name + nlen - 4, ".git") == 0) out_name[nlen - 4] = '\0';
    if (!out_name[0]) {
        if (!common_dir || !common_dir[0]) return 1;
        const char *bn = path_basename(common_dir);
        char repo_dir[PATH_MAX];
        if (strcmp(bn, ".git") == 0) path_dirname(common_dir, repo_dir);
        else snprintf(repo_dir, sizeof(repo_dir), "%s", common_dir);
        int rw = snprintf(out_name, 260, "%s", path_basename(repo_dir));
        if (rw < 0 || (size_t)rw >= 260) return 1;
        size_t rl = strlen(out_name);
        if (rl >= 4 && strcmp(out_name + rl - 4, ".git") == 0) out_name[rl - 4] = '\0';
    }
    return 0;
}
}

static int git_common_dir(const char *git_bin, const char *git_path, const char *cwd,
                          int marker, char out_dir[PATH_MAX], int *out_not_repo) {
    *out_not_repo = 0;
    SBuf sout, serr; int st = -1;
    char *args[] = {(char *)git_bin, "-c", "safe.bareRepository=explicit", "-C", (char *)cwd,
                    "rev-parse", "--path-format=absolute", "--git-common-dir", NULL};
    int r = run_git_cmd(git_bin, git_path, args, 65536, 0, &st, &sout, &serr);
    if (r != 0) { rb_sb_free(&sout); rb_sb_free(&serr); return r; }
    if (st != 0) {
        if (marker == 0 && serr.data && strcasestr(serr.data, "not a git repository (or any ")) {
            *out_not_repo = 1;
            rb_sb_free(&sout); rb_sb_free(&serr);
            return 0;
        }
        rb_sb_free(&sout); rb_sb_free(&serr);
        return -1;
    }
    if (sout.len == 0) { rb_sb_free(&sout); rb_sb_free(&serr); return -1; }
    safe_realpath(sout.data, out_dir);
    rb_sb_free(&sout); rb_sb_free(&serr);
    return 1;
}

int rb_resolve_scopes_internal(const char *cwd, char *out_session, size_t ses_cap,
                               char *out_global, size_t glo_cap,
                               char *out_store, size_t st_cap,
                               const char **out_err_code, const char **out_err_rule,
                               const char **out_err_msg) {
    out_session[0] = '\0';
    out_global[0] = '\0';
    *out_err_code = NULL;
    *out_err_rule = NULL;
    *out_err_msg = NULL;
    if (rb_resolve_store_path(cwd, out_store, st_cap) != RB_OK) {
        *out_err_code = "store"; *out_err_msg = "could not resolve store path"; return RB_ERR_IO;
    }
    const char *env_global = getenv("RELEMBRA_GLOBAL_SCOPE");
    char global_buf[300] = {0};
    if (env_global && env_global[0]) {
        const char *gr = rb_find_guard_violation(env_global, RB_MAX_SCOPE_BYTES);
        if (gr) {
            *out_err_code = "bad-scope"; *out_err_rule = gr;
            *out_err_msg = "the global scope must be 1 to 256 UTF-8 bytes on one line of visible characters";
            return RB_ERR_BAD_SCOPE;
        }
        snprintf(global_buf, sizeof(global_buf), "%s", env_global);
    }
    const char *env_scope = getenv("RELEMBRA_SCOPE");
    if (env_scope && env_scope[0]) {
        const char *sr = rb_find_guard_violation(env_scope, RB_MAX_SCOPE_BYTES);
        if (sr) {
            *out_err_code = "bad-scope"; *out_err_rule = sr;
            *out_err_msg = "the scope must be 1 to 256 UTF-8 bytes on one line of visible characters";
            return RB_ERR_BAD_SCOPE;
        }
        snprintf(out_session, ses_cap, "%s", env_scope);
        if (global_buf[0] && strcmp(global_buf, env_scope) != 0) {
            snprintf(out_global, glo_cap, "%s", global_buf);
        }
        return RB_OK;
    }

    int ov = 0;
    int marker = repo_marker(cwd, &ov);
    if (ov) {
        *out_err_code = "no-scope"; *out_err_rule = "git-failed";
        *out_err_msg = "no scope: git pointer file exceeds 64 KiB; set RELEMBRA_SCOPE";
        return RB_ERR_NO_SCOPE;
    }
    if (marker == 2) {
        *out_err_code = "no-scope"; *out_err_rule = "bare-repository";
        *out_err_msg = "no scope: a bare repository is not a project; set RELEMBRA_SCOPE";
        return RB_ERR_NO_SCOPE;
    }
    char git_bin[PATH_MAX];
    SBuf git_path = {0};
    int hg = find_host_git(cwd, git_bin, &git_path);
    if (hg <= 0) {
        rb_sb_free(&git_path);
        *out_err_code = "no-scope"; *out_err_rule = (hg == -2) ? "git-failed" : "git-unavailable";
        *out_err_msg = "no scope: git did not answer; set RELEMBRA_SCOPE";
        return RB_ERR_NO_SCOPE;
    }

    char common[PATH_MAX] = {0};
    int not_repo = 0;
    if (marker == 0) {
        int cr = git_common_dir(git_bin, git_path.data, cwd, 0, common, &not_repo);
        if (cr < 0) {
            rb_sb_free(&git_path);
            *out_err_code = "no-scope"; *out_err_rule = "git-failed";
            *out_err_msg = "no scope: git failed to inspect the repository; set RELEMBRA_SCOPE";
            return RB_ERR_NO_SCOPE;
        }
        if (not_repo) {
            rb_sb_free(&git_path);
            if (global_buf[0]) {
                snprintf(out_session, ses_cap, "%s", global_buf);
                return RB_OK;
            }
            *out_err_code = "no-scope";
            *out_err_msg = "no scope: run inside a git repository, or set RELEMBRA_SCOPE or RELEMBRA_GLOBAL_SCOPE";
            return RB_ERR_NO_SCOPE;
        }
    }

    SBuf orig_out, orig_err; int orig_st = -1;
    char *orig_args[] = {git_bin, "-c", "safe.bareRepository=explicit", "-C", (char *)cwd, "remote", "get-url", "origin", NULL};
    int orr = run_git_cmd(git_bin, git_path.data, orig_args, 65536, 0, &orig_st, &orig_out, &orig_err);
    char key[PATH_MAX + 32], name[260];
    if (orr != 0) {
        rb_sb_free(&orig_out); rb_sb_free(&orig_err); rb_sb_free(&git_path);
        *out_err_code = "no-scope"; *out_err_rule = orr == -3 ? "git-unavailable" : orr == -2 ? "unsupported-path" : "git-failed";
        *out_err_msg = "no scope: git could not read the origin remote";
        return RB_ERR_NO_SCOPE;
    }
    if (orig_st != 0 || orig_out.len == 0) {
        if (!common[0]) {
            int cr = git_common_dir(git_bin, git_path.data, cwd, marker, common, &not_repo);
            if (cr < 0 || (cr == 0 && !not_repo)) {
                rb_sb_free(&orig_out); rb_sb_free(&orig_err); rb_sb_free(&git_path);
                *out_err_code = "no-scope"; *out_err_rule = cr == -2 ? "unsupported-path" : cr == -3 ? "git-unavailable" : "git-failed";
                *out_err_msg = "no scope: git failed to inspect the repository";
                return RB_ERR_NO_SCOPE;
            }
            if (not_repo) {
                rb_sb_free(&orig_out); rb_sb_free(&orig_err); rb_sb_free(&git_path);
                if (global_buf[0]) { snprintf(out_session, ses_cap, "%s", global_buf); return RB_OK; }
                *out_err_code = "no-scope"; *out_err_msg = "no scope";
                return RB_ERR_NO_SCOPE;
            }
        }
        if (orig_st != 2 && orig_st != 0) {
            rb_sb_free(&orig_out); rb_sb_free(&orig_err); rb_sb_free(&git_path);
            *out_err_code = "no-scope"; *out_err_rule = "git-failed";
            *out_err_msg = "no scope: git could not read the origin remote";
            return RB_ERR_NO_SCOPE;
        }
        snprintf(key, sizeof(key), "gitdir:%s", common);
        char repo_dir[PATH_MAX];
        if (strcmp(path_basename(common), ".git") == 0) path_dirname(common, repo_dir);
        else snprintf(repo_dir, sizeof(repo_dir), "%s", common);
        snprintf(name, sizeof(name), "%s", path_basename(repo_dir));
        size_t nl = strlen(name);
        if (nl >= 4 && strcmp(name + nl - 4, ".git") == 0) name[nl - 4] = '\0';
    } else {
        int nrc = normalize_remote_url(orig_out.data, git_bin, git_path.data, cwd, common, key, name);
        if (nrc == 1) {
            int cr = git_common_dir(git_bin, git_path.data, cwd, marker, common, &not_repo);
            if (cr <= 0) {
                rb_sb_free(&orig_out); rb_sb_free(&orig_err); rb_sb_free(&git_path);
                *out_err_code = "no-scope"; *out_err_rule = cr == -2 ? "unsupported-path" : cr == -3 ? "git-unavailable" : "git-failed";
                *out_err_msg = "no scope: git failed to inspect the repository";
                return RB_ERR_NO_SCOPE;
            }
            nrc = normalize_remote_url(orig_out.data, git_bin, git_path.data, cwd, common, key, name);
        }
        if (nrc != 0) {
            rb_sb_free(&orig_out); rb_sb_free(&orig_err); rb_sb_free(&git_path);
            *out_err_code = "no-scope"; *out_err_rule = nrc == -2 ? "unsupported-path" : "unsupported-origin";
            *out_err_msg = "no scope: unsupported origin URL";
            return RB_ERR_NO_SCOPE;
        }
    }
    rb_sb_free(&orig_out); rb_sb_free(&orig_err); rb_sb_free(&git_path);

    char hash[65];
    rb_sha256_str(key, hash);
    hash[16] = '\0';
    char derived[512];
    snprintf(derived, sizeof(derived), "uid-%lu/%s-%s", (unsigned long)getuid(), name, hash);
    const char *dr = rb_find_guard_violation(derived, RB_MAX_SCOPE_BYTES);
    if (dr) {
        *out_err_code = "bad-scope"; *out_err_rule = dr;
        *out_err_msg = "the derived scope failed validation";
        return RB_ERR_BAD_SCOPE;
    }
    snprintf(out_session, ses_cap, "%s", derived);
    if (global_buf[0] && strcmp(global_buf, derived) != 0) {
        snprintf(out_global, glo_cap, "%s", global_buf);
    }
    return RB_OK;
}

int64_t rb_sqlite_resolve_scopes(const char *cwd, char *out, size_t out_cap) {
    char ses[300], glo[300], st[PATH_MAX];
    const char *ec = NULL, *er = NULL, *em = NULL;
    char actual_cwd[PATH_MAX];
    if (cwd && cwd[0]) snprintf(actual_cwd, sizeof(actual_cwd), "%s", cwd);
    else if (!getcwd(actual_cwd, sizeof(actual_cwd))) strcpy(actual_cwd, ".");
    int rc = rb_resolve_scopes_internal(actual_cwd, ses, sizeof(ses), glo, sizeof(glo), st, sizeof(st), &ec, &er, &em);
    SBuf b; rb_sb_init(&b);
    rb_sb_puts(&b, "{\"ok\":"); rb_sb_puts(&b, rc == RB_OK ? "true" : "false");
    rb_sb_puts(&b, ",\"storePath\":"); rb_sb_json_str(&b, st);
    rb_sb_puts(&b, ",\"session\":"); if (ses[0]) rb_sb_json_str(&b, ses); else rb_sb_puts(&b, "null");
    rb_sb_puts(&b, ",\"global\":"); if (glo[0]) rb_sb_json_str(&b, glo); else rb_sb_puts(&b, "null");
    if (ec) {
        rb_sb_puts(&b, ",\"errorCode\":"); rb_sb_json_str(&b, ec);
        rb_sb_puts(&b, ",\"errorRule\":"); if (er) rb_sb_json_str(&b, er); else rb_sb_puts(&b, "null");
        rb_sb_puts(&b, ",\"errorMsg\":"); rb_sb_json_str(&b, em ? em : ec);
    }
    rb_sb_putc(&b, '}');
    int64_t w = rb_write_out(out, out_cap, b.data, b.len);
    rb_sb_free(&b);
    return w;
}

int64_t rb_sqlite_probe_git(const char *cwd, char *out, size_t out_cap) {
    char actual_cwd[PATH_MAX];
    if (cwd && cwd[0]) snprintf(actual_cwd, sizeof(actual_cwd), "%s", cwd);
    else if (!getcwd(actual_cwd, sizeof(actual_cwd))) strcpy(actual_cwd, ".");
    char git_bin[PATH_MAX];
    SBuf git_path = {0};
    int hg = find_host_git(actual_cwd, git_bin, &git_path);
    if (hg <= 0) {
        rb_sb_free(&git_path);
        const char *nf = "{\"available\":false}";
        return rb_write_out(out, out_cap, nf, strlen(nf));
    }
    SBuf sout, serr; int st = -1;
    char *args[] = {git_bin, "-c", "safe.bareRepository=explicit", "--version", NULL};
    int r = run_git_cmd(git_bin, git_path.data, args, 4096, 0, &st, &sout, &serr);
    rb_sb_free(&git_path);
    SBuf b; rb_sb_init(&b);
    if (r == 0 && st == 0) {
        rb_sb_puts(&b, "{\"available\":true");
        if (sout.len > 0) { rb_sb_puts(&b, ",\"version\":"); rb_sb_json_str(&b, sout.data); }
        rb_sb_putc(&b, '}');
    } else {
        rb_sb_puts(&b, "{\"available\":false}");
    }
    rb_sb_free(&sout); rb_sb_free(&serr);
    int64_t w = rb_write_out(out, out_cap, b.data, b.len);
    rb_sb_free(&b);
    return w;
}

/* ---- Owner TTY confirmation (matches src/cli/confirm.ts) ---- */

static int write_all_tty(int fd, const char *text, size_t len, int64_t deadline) {
    size_t off = 0;
    while (off < len) {
        int64_t rem = deadline - rb_now_epoch_ms();
        if (rem <= 0) return -2; /* timeout */
        ssize_t w = write(fd, text + off, len - off);
        if (w > 0) { off += (size_t)w; continue; }
        if (w < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) {
            struct pollfd pf = {.fd = fd, .events = POLLOUT};
            poll(&pf, 1, rem > 50 ? 50 : (int)rem);
            continue;
        }
        return -1; /* no-tty */
    }
    return 0;
}

int rb_confirm_owner_prompt(const char *lines_nl, char *err_buf, size_t err_cap) {
    int fd = open("/dev/tty", O_RDWR | O_NONBLOCK);
    if (fd < 0) {
        return (int)rb_write_cli_err(err_buf, err_cap, RB_ERR_CONFIRM, "owner-confirmation-required", "no-tty",
                                     "owner trust needs confirmation at a terminal, and this process has none");
    }
    static const char ALPH[] = "ABCDEFGHJKLMNPQRSTUVWXYZ23456789";
    unsigned char rnd[6];
    random_bytes(rnd, sizeof(rnd));
    char code[7];
    for (int i = 0; i < 6; i++) code[i] = ALPH[rnd[i] % 32];
    code[6] = '\0';

    SBuf prompt; rb_sb_init(&prompt);
    rb_sb_puts(&prompt, "relembra: this needs owner trust:\n");
    const char *p = lines_nl ? lines_nl : "";
    while (*p) {
        const char *nl = strchr(p, '\n');
        size_t ll = nl ? (size_t)(nl - p) : strlen(p);
        if (ll > 0) { rb_sb_puts(&prompt, "  "); rb_sb_putn(&prompt, p, ll); rb_sb_putc(&prompt, '\n'); }
        if (!nl) break;
        p = nl + 1;
    }
    rb_sb_puts(&prompt, "Type "); rb_sb_puts(&prompt, code); rb_sb_puts(&prompt, " to confirm (60 s): ");

    int64_t deadline = rb_now_epoch_ms() + 60000;
    int wr = write_all_tty(fd, prompt.data, prompt.len, deadline);
    rb_sb_free(&prompt);
    if (wr != 0) {
        close(fd);
        return (int)rb_write_cli_err(err_buf, err_cap, RB_ERR_CONFIRM, "owner-confirmation-required",
                                     wr == -2 ? "timeout" : "no-tty",
                                     wr == -2 ? "owner trust was not confirmed in time" : "terminal closed");
    }

    char buf[65];
    size_t len = 0;
    int got_line = 0;
    while (rb_now_epoch_ms() < deadline) {
        ssize_t r = read(fd, buf + len, sizeof(buf) - 1 - len);
        if (r > 0) {
            len += (size_t)r;
            buf[len] = '\0';
            for (size_t i = 0; i < len; i++) {
                if (buf[i] == '\r' || buf[i] == '\n') { buf[i] = '\0'; got_line = 1; break; }
            }
            if (got_line || len == sizeof(buf) - 1) { got_line = 1; break; }
        } else if (r == 0) {
            buf[len] = '\0'; got_line = 1; break;
        } else if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) {
            int64_t rem = deadline - rb_now_epoch_ms();
            if (rem <= 0) break;
            struct pollfd pf = {.fd = fd, .events = POLLIN};
            poll(&pf, 1, rem > 50 ? 50 : (int)rem);
        } else {
            buf[0] = '\0'; got_line = 1; break;
        }
    }
    if (!got_line) {
        const char *msg = "\nrelembra: not confirmed (timed out)\n";
        (void)write_all_tty(fd, msg, strlen(msg), rb_now_epoch_ms() + 1000);
        close(fd);
        return (int)rb_write_cli_err(err_buf, err_cap, RB_ERR_CONFIRM, "owner-confirmation-required", "timeout",
                                     "owner trust was not confirmed in time");
    }
    char *s = buf;
    while (*s == ' ' || *s == '\t') s++;
    size_t sl = strlen(s);
    while (sl > 0 && (s[sl - 1] == ' ' || s[sl - 1] == '\t')) s[--sl] = '\0';
    for (size_t i = 0; i < sl; i++) s[i] = (char)toupper((unsigned char)s[i]);
    if (strcmp(s, code) != 0) {
        const char *msg = "relembra: not confirmed (wrong code)\n";
        (void)write_all_tty(fd, msg, strlen(msg), rb_now_epoch_ms() + 1000);
        close(fd);
        return (int)rb_write_cli_err(err_buf, err_cap, RB_ERR_CONFIRM, "owner-confirmation-required", "mismatch",
                                     "owner trust was not confirmed: the code did not match");
    }
    close(fd);
    return RB_OK;
}

/* ---- Handoff DB (matches src/cli/handoff.ts + --ttl) ---- */

static void handoff_db_path(const char *store_path, char out[PATH_MAX]) {
    char dir[PATH_MAX], hdir[PATH_MAX];
    path_dirname(store_path, dir);
    path_join(dir, "handoffs", hdir);
    path_join(hdir, "active.db", out);
}

static int open_handoff_db(const char *file, int read_only, sqlite3 **out_db, char *err_buf, size_t err_cap) {
    *out_db = NULL;
    char dir[PATH_MAX];
    path_dirname(file, dir);
    struct stat st;
    if (lstat(dir, &st) == 0) {
        if (!S_ISDIR(st.st_mode) || st.st_uid != geteuid() || (st.st_mode & 0077) != 0) {
            return (int)rb_write_cli_err(err_buf, err_cap, RB_ERR_SECURITY, "store-file", "mode",
                                         "handoff directory must be private");
        }
    }
    if (!read_only) {
        const char *rule = NULL;
        int crc = rb_create_owner_only(file, &rule);
        if (crc != RB_OK) {
            return (int)rb_write_cli_err(err_buf, err_cap, RB_ERR_SECURITY, "store-file", rule,
                                         "handoff store file check failed");
        }
    } else {
        const char *rule = NULL;
        int crc = rb_check_owner_only(file, 1, &rule);
        if (crc != RB_OK) {
            return (int)rb_write_cli_err(err_buf, err_cap, RB_ERR_SECURITY, "store-file", rule,
                                         "handoff store file check failed");
        }
    }
    sqlite3 *db = NULL;
    int flags = read_only ? SQLITE_OPEN_READONLY : SQLITE_OPEN_READWRITE;
    if (sqlite3_open_v2(file, &db, flags, NULL) != SQLITE_OK) {
        if (db) sqlite3_close(db);
        return (int)rb_write_cli_err(err_buf, err_cap, RB_ERR_SQLITE, "store", NULL, "failed to open handoff store");
    }
    sqlite3_db_config(db, SQLITE_DBCONFIG_DEFENSIVE, 1, NULL);
    sqlite3_db_config(db, SQLITE_DBCONFIG_ENABLE_LOAD_EXTENSION, 0, NULL);
    sqlite3_busy_timeout(db, 1000);
    if (read_only) {
        sqlite3_stmt *s = NULL;
        int ok = 0;
        if (sqlite3_prepare_v2(db, "SELECT 1 FROM sqlite_master WHERE type='table' AND name='active'", -1, &s, NULL) == SQLITE_OK) {
            ok = (sqlite3_step(s) == SQLITE_ROW);
            sqlite3_finalize(s);
        }
        if (!ok) {
            sqlite3_close(db);
            return (int)rb_write_cli_err(err_buf, err_cap, RB_ERR_NOT_FOUND, "not-found", NULL, "no pending handoff");
        }
    } else {
        if (rb_exec_sql(db, "PRAGMA synchronous=FULL; PRAGMA secure_delete=ON; "
                            "CREATE TABLE IF NOT EXISTS active (location TEXT PRIMARY KEY, revision TEXT NOT NULL, body TEXT NOT NULL) WITHOUT ROWID;") != SQLITE_OK) {
            sqlite3_close(db);
            return (int)rb_write_cli_err(err_buf, err_cap, RB_ERR_SQLITE, "store", NULL, "failed to initialize handoff table");
        }
    }
    *out_db = db;
    return RB_OK;
}

static int handoff_location_key(const char *cwd, const char *scope,
                                char out_git[PATH_MAX], SBuf *out_git_path,
                                char out_root[PATH_MAX], char out_branch[PATH_MAX],
                                int *out_detached, int *out_bot, char out_key[65]) {
    /* Only the host can select a bot. Even an empty binding must not fall back to Git. */
    const char *bot = getenv("RELEMBRA_HANDOFF_KEY");
    *out_bot = bot != NULL;
    if (bot) {
        rb_sb_init(out_git_path);
        const char *explicit_scope = getenv("RELEMBRA_SCOPE");
        if (!explicit_scope || !*explicit_scope || strcmp(explicit_scope, scope) != 0)
            return RB_ERR_NO_SCOPE;
        if (rb_find_guard_violation(bot, 128) ||
            strspn(bot, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-") != strlen(bot))
            return RB_ERR_BAD_SCOPE;

        /* A Git tuple always has a string root. Null keeps the two namespaces disjoint. */
        SBuf tup; rb_sb_init(&tup);
        rb_sb_putc(&tup, '['); rb_sb_json_str(&tup, scope);
        rb_sb_puts(&tup, ",null,"); rb_sb_json_str(&tup, bot); rb_sb_putc(&tup, ']');
        if (tup.oom) { rb_sb_free(&tup); return RB_ERR_IO; }
        rb_sha256_bytes((const unsigned char *)tup.data, tup.len, out_key);
        rb_sb_free(&tup);
        return RB_OK;
    }

    int hg = find_host_git(cwd, out_git, out_git_path);
    if (hg <= 0) return -1;
    SBuf sout, serr; int st = -1;
    char *targs[] = {out_git, "-c", "safe.bareRepository=explicit", "-C", (char *)cwd, "rev-parse", "--show-toplevel", NULL};
    if (run_git_cmd(out_git, out_git_path->data, targs, 65536, 0, &st, &sout, &serr) != 0 || st != 0 || sout.len == 0) {
        rb_sb_free(&sout); rb_sb_free(&serr); return -1;
    }
    safe_realpath(sout.data, out_root);
    rb_sb_free(&sout); rb_sb_free(&serr);

    char *bargs[] = {out_git, "-c", "safe.bareRepository=explicit", "-C", out_root, "symbolic-ref", "-q", "HEAD", NULL};
    if (run_git_cmd(out_git, out_git_path->data, bargs, 65536, 0, &st, &sout, &serr) != 0 || (st != 0 && st != 1)) {
        rb_sb_free(&sout); rb_sb_free(&serr); return -1;
    }
    if (st == 1) { *out_detached = 1; out_branch[0] = '\0'; }
    else { *out_detached = 0; snprintf(out_branch, PATH_MAX, "%s", sout.data); }
    rb_sb_free(&sout); rb_sb_free(&serr);

    SBuf tup; rb_sb_init(&tup);
    rb_sb_putc(&tup, '['); rb_sb_json_str(&tup, scope); rb_sb_putc(&tup, ',');
    rb_sb_json_str(&tup, out_root); rb_sb_putc(&tup, ',');
    if (*out_detached) rb_sb_puts(&tup, "null"); else rb_sb_json_str(&tup, out_branch);
    rb_sb_putc(&tup, ']');
    rb_sha256_bytes((const unsigned char *)tup.data, tup.len, out_key);
    rb_sb_free(&tup);
    return 0;
}

static int git_snapshot(const char *git_bin, const char *git_path, const char *root,
                        const char *branch, int detached,
                        int *out_has_snap, char out_head[68], int *out_has_head,
                        int64_t *out_files, char out_digest[65]) {
    *out_has_snap = 0;
    *out_has_head = 0;
    *out_files = 0;
    out_head[0] = '\0';
    out_digest[0] = '\0';

    SBuf fout, ferr; int fst = -1;
    char *fargs[] = {(char *)git_bin, "-c", "safe.bareRepository=explicit", "-C", (char *)root,
                     "config", "--name-only", "--get-regexp", "^filter[.].*[.](clean|process)$", NULL};
    if (run_git_cmd(git_bin, git_path, fargs, 65536, 1, &fst, &fout, &ferr) != 0 || (fst != 0 && fst != 1)) {
        rb_sb_free(&fout); rb_sb_free(&ferr); return 0;
    }
    rb_sb_free(&ferr);

    IdList extra_c = {0};
    if (fout.data && fout.len > 0) {
        char *p = fout.data;
        while (*p) {
            char *nl = strchr(p, '\n');
            if (nl) *nl = '\0';
            if (*p) {
                size_t kl = strlen(p);
                /* M1: validate full git filter key before passing to -c */
                int ends_clean = (kl >= 14 && strcmp(p + kl - 6, ".clean") == 0);
                int ends_proc = (kl >= 16 && strcmp(p + kl - 8, ".process") == 0);
                int valid_key = (strncmp(p, "filter.", 7) == 0 && kl <= 480 && (ends_clean || ends_proc));
                if (!valid_key) {
                    rb_id_list_free(&extra_c); rb_sb_free(&fout); return 0;
                }
                for (size_t ki = 0; ki < kl; ki++) {
                    unsigned char kc = (unsigned char)p[ki];
                    if (kc <= 0x20 || kc >= 0x7f || kc == '=') {
                        rb_id_list_free(&extra_c); rb_sb_free(&fout); return 0;
                    }
                }
                char k1[512], k2[512];
                int n1 = snprintf(k1, sizeof(k1), "%s=", p);
                char *dot = strrchr(p, '.');
                if (!dot || n1 < 0 || (size_t)n1 >= sizeof(k1)) {
                    rb_id_list_free(&extra_c); rb_sb_free(&fout); return 0;
                }
                *dot = '\0';
                int n2 = snprintf(k2, sizeof(k2), "%s.required=false", p);
                if (n2 < 0 || (size_t)n2 >= sizeof(k2)) {
                    rb_id_list_free(&extra_c); rb_sb_free(&fout); return 0;
                }
                if (rb_id_list_push(&extra_c, "-c") != RB_OK || rb_id_list_push(&extra_c, k1) != RB_OK ||
                    rb_id_list_push(&extra_c, "-c") != RB_OK || rb_id_list_push(&extra_c, k2) != RB_OK) {
                    rb_id_list_free(&extra_c); rb_sb_free(&fout); return 0;
                }
            }
            if (!nl) break;
            p = nl + 1;
        }
    }
    rb_sb_free(&fout);

    char **args = calloc(extra_c.len + 24, sizeof(char *));
    int ai = 0;
    args[ai++] = (char *)git_bin;
    args[ai++] = "-c"; args[ai++] = "safe.bareRepository=explicit";
    args[ai++] = "-C"; args[ai++] = (char *)root;
    args[ai++] = "--no-optional-locks";
    args[ai++] = "-c"; args[ai++] = "core.fsmonitor=false";
    for (size_t i = 0; i < extra_c.len; i++) args[ai++] = extra_c.items[i];
    args[ai++] = "status";
    args[ai++] = "--porcelain=v2";
    args[ai++] = "--branch";
    args[ai++] = "--no-ahead-behind";
    args[ai++] = "--ignore-submodules=all";
    args[ai++] = "--no-renames";
    args[ai++] = "--untracked-files=all";
    args[ai++] = "-z";
    args[ai] = NULL;

    SBuf sout, serr; int st = -1;
    int rr = run_git_cmd(git_bin, git_path, args, 1024 * 1024, 1, &st, &sout, &serr);
    free(args);
    rb_id_list_free(&extra_c);
    if (rr != 0 || st != 0 || (serr.data && serr.data[0] != '\0')) {
        rb_sb_free(&sout); rb_sb_free(&serr); return 0;
    }
    rb_sb_free(&serr);

    /* Parse NUL-separated porcelain v2 rows */
    size_t pos = 0, row_idx = 0;
    char oid[68] = {0}, expected_head[PATH_MAX + 32];
    const char *bshort = detached ? "(detached)"
                                  : (strncmp(branch, "refs/heads/", 11) == 0 ? branch + 11 : branch);
    snprintf(expected_head, sizeof(expected_head), "# branch.head %s", bshort);
    int header_ok = 1;
    SBuf hbuf; rb_sb_init(&hbuf);
    int64_t files = 0;
    while (pos < sout.len) {
        const char *row = sout.data + pos;
        size_t rlen = strlen(row);
        pos += rlen + 1;
        if (row_idx == 0) {
            if (strncmp(row, "# branch.oid ", 13) != 0) { header_ok = 0; break; }
            snprintf(oid, sizeof(oid), "%s", row + 13);
        } else if (row_idx == 1) {
            if (strcmp(row, expected_head) != 0) { header_ok = 0; break; }
        } else if (rlen > 0 && !(rlen >= 2 && row[0] == '#' && row[1] == ' ')) {
            rb_sb_putn(&hbuf, row, rlen);
            rb_sb_putc(&hbuf, '\0');
            files++;
            int skip_fields = (row[0] == '1' && row[1] == ' ') ? 8
                            : (row[0] == 'u' && row[1] == ' ') ? 10 : 1;
            const char *np = row;
            for (int f = 0; f < skip_fields && np; f++) {
                const char *sp = strchr(np, ' ');
                np = sp ? sp + 1 : NULL;
            }
            if (np && *np) {
                char fp[PATH_MAX];
                path_join(root, np, fp);
                struct stat stbuf;
                if (lstat(fp, &stbuf) == 0) {
                    char meta[128];
#ifdef __APPLE__
                    int mn = snprintf(meta, sizeof(meta), "%lld:%lld:%lld",
                                      (long long)stbuf.st_size,
                                      (long long)stbuf.st_mtimespec.tv_sec * 1000000000LL + (long long)stbuf.st_mtimespec.tv_nsec,
                                      (long long)stbuf.st_ctimespec.tv_sec * 1000000000LL + (long long)stbuf.st_ctimespec.tv_nsec);
#else
                    int mn = snprintf(meta, sizeof(meta), "%lld:%lld:%lld",
                                      (long long)stbuf.st_size,
                                      (long long)stbuf.st_mtim.tv_sec * 1000000000LL + (long long)stbuf.st_mtim.tv_nsec,
                                      (long long)stbuf.st_ctim.tv_sec * 1000000000LL + (long long)stbuf.st_ctim.tv_nsec);
#endif
                    rb_sb_putn(&hbuf, meta, (size_t)mn);
                    rb_sb_putc(&hbuf, '\0');
                }
            }
        }
        row_idx++;
    }
    rb_sb_free(&sout);
    if (!header_ok) { rb_sb_free(&hbuf); return -1; } /* switched */
    rb_sha256_bytes((const unsigned char *)(hbuf.data ? hbuf.data : ""), hbuf.len, out_digest);
    rb_sb_free(&hbuf);
    *out_has_snap = 1;
    *out_files = files;
    if (strcmp(oid, "(initial)") != 0 && oid[0]) {
        *out_has_head = 1;
        snprintf(out_head, 68, "%s", oid);
    }
    return 1;
}

static int canonical_handoff_time(const JVal *value, int64_t *ms) {
    if (!value || value->kind != J_STR || rb_parse_iso_ms(value->str, ms) != 0) return 0;
    char canonical[40];
    rb_format_iso_ms(*ms, canonical, sizeof(canonical));
    return value->str_len == strlen(canonical) && strcmp(value->str, canonical) == 0;
}

int rb_handoff_hint_internal(const char *store_path, const char *cwd, const char *scope,
                             char *out_hint, size_t cap) {
    out_hint[0] = '\0';
    char file[PATH_MAX];
    handoff_db_path(store_path, file);
    struct stat st;
    if (lstat(file, &st) != 0) return 0;
    sqlite3 *db = NULL;
    char ebuf[256];
    if (open_handoff_db(file, 1, &db, ebuf, sizeof(ebuf)) != RB_OK) return 0;
    sqlite3_stmt *s = NULL;
    int any = 0;
    if (sqlite3_prepare_v2(db, "SELECT 1 FROM active LIMIT 1", -1, &s, NULL) == SQLITE_OK) {
        any = (sqlite3_step(s) == SQLITE_ROW);
        sqlite3_finalize(s);
    }
    if (!any) { sqlite3_close(db); return 0; } /* zero git probes when empty! */

    char git_bin[PATH_MAX], root[PATH_MAX], branch[PATH_MAX], key[65];
    SBuf git_path;
    int detached = 0, bot = 0;
    int loc = handoff_location_key(cwd, scope, git_bin, &git_path, root, branch, &detached, &bot, key);
    if (loc != RB_OK) {
        rb_sb_free(&git_path);
        sqlite3_close(db);
        return 0;
    }
    rb_sb_free(&git_path);
    int found = 0;
    char *body = NULL;
    if (sqlite3_prepare_v2(db, "SELECT body FROM active WHERE location = ?", -1, &s, NULL) == SQLITE_OK) {
        sqlite3_bind_text(s, 1, key, -1, SQLITE_TRANSIENT);
        if (sqlite3_step(s) == SQLITE_ROW) {
            const char *b = (const char *)sqlite3_column_text(s, 0);
            if (b) { body = strdup(b); found = 1; }
        }
        sqlite3_finalize(s);
    }
    sqlite3_close(db);
    if (!found || !body) { free(body); return 0; }
    JVal *j = NULL;
    int expired = 0;
    if (rb_parse_strict_json(body, &j) == 0 && j && j->kind == J_OBJ) {
        const JVal *exp = j_get(j, "expiresAt");
        int64_t exp_ms = 0;
        if (canonical_handoff_time(exp, &exp_ms) && exp_ms <= rb_now_epoch_ms()) expired = 1;
    }
    j_free(j);
    free(body);
    if (expired) return 0;
    snprintf(out_hint, cap, "Pending work in this %s. Inspect with relembra handoff resume.",
             bot ? "bot session" : "checkout");
    return 1;
}

static int validate_handoff_text(const char *text, const char **out_rule) {
    if (!text) { *out_rule = "blank"; return RB_ERR_GUARD; }
    size_t len = strlen(text);
    if (len > RB_MAX_HANDOFF_BYTES) { *out_rule = "too-long"; return RB_ERR_GUARD; }
    int has_nonspace = 0;
    for (size_t i = 0; i < len; i++) {
        if (text[i] != ' ' && text[i] != '\t' && text[i] != '\r' && text[i] != '\n') { has_nonspace = 1; break; }
    }
    if (!has_nonspace) { *out_rule = "blank"; return RB_ERR_GUARD; }
    const char *p = text;
    while (*p) {
        const char *nl = strchr(p, '\n');
        size_t ll = nl ? (size_t)(nl - p) : strlen(p);
        if (nl && ll && p[ll - 1] == '\r') ll--;
        if (ll > 0) {
            char *line = malloc(ll + 1);
            if (!line) { *out_rule = "oom"; return RB_ERR_IO; }
            memcpy(line, p, ll); line[ll] = '\0';
            const char *rule = rb_find_guard_violation(line, RB_MAX_HANDOFF_BYTES);
            free(line);
            if (rule) { *out_rule = rule; return RB_ERR_GUARD; }
        }
        if (!nl) break;
        p = nl + 1;
    }
    return RB_OK;
}

static int valid_handoff_checkpoint(const JVal *body, const char *revision, int bot) {
    const JVal *expires = j_get(body, "expiresAt");
    const char *state = j_str(body, "state"), *rule = NULL;
    int64_t ms;
    if (!rb_is_valid_uuid_v4(revision) || !j_str(body, "revision") ||
        strcmp(j_str(body, "revision"), revision) != 0 ||
        !state || (strcmp(state, "open") != 0 && strcmp(state, "claimed") != 0) ||
        !canonical_handoff_time(j_get(body, "savedAt"), &ms) ||
        (expires && !canonical_handoff_time(expires, &ms)) ||
        rb_find_guard_violation(j_str(body, "agent"), 128) ||
        validate_handoff_text(j_str(body, "text"), &rule) != RB_OK) return 0;

    const JVal *snap = j_get(body, "snapshot");
    if (!snap) return 0;
    if (snap->kind == J_NULL) return 1;
    if (bot || snap->kind != J_OBJ) return 0;
    const JVal *files = j_get(snap, "files"), *head = j_get(snap, "head");
    const char *digest = j_str(snap, "digest"), *hex = "0123456789abcdef";
    if (!files || !files->is_int || files->num < 0 || !head ||
        !digest || strlen(digest) != 64 || strspn(digest, hex) != 64) return 0;
    return head->kind == J_NULL || (head->kind == J_STR &&
           (head->str_len == 40 || head->str_len == 64) && strspn(head->str, hex) == head->str_len);
}

static void append_snapshot_json(SBuf *b, int has_snap, int has_head, const char *head,
                                 int64_t files, const char *digest) {
    if (!has_snap) { rb_sb_puts(b, "null"); return; }
    rb_sb_puts(b, "{\"head\":");
    if (has_head) rb_sb_json_str(b, head); else rb_sb_puts(b, "null");
    rb_sb_puts(b, ",\"files\":"); rb_sb_i64(b, files);
    rb_sb_puts(b, ",\"digest\":"); rb_sb_json_str(b, digest);
    rb_sb_putc(b, '}');
}

int rb_handoff_exec_internal(const char *store_path, const char *cwd, const char *scope,
                             const char *action, const char *text, const char *rev,
                             const char *agent_in, int64_t ttl_ms,
                             SBuf *out_json, char *err_buf, size_t err_cap) {
    rb_sb_init(out_json);
    const char *agent = agent_in ? agent_in : getenv("RELEMBRA_AGENT");
    if (!agent) agent = "unknown";

    if (strcmp(action, "save") == 0 || strcmp(action, "take") == 0) {
        const char *ar = rb_find_guard_violation(agent, 128);
        if (ar) return (int)rb_write_cli_err(err_buf, err_cap, RB_ERR_GUARD, "guard", ar, "invalid agent label");
    }
    if (strcmp(action, "save") == 0) {
        const char *tr = NULL;
        if (validate_handoff_text(text ? text : "", &tr) != RB_OK) {
            return (int)rb_write_cli_err(err_buf, err_cap, RB_ERR_GUARD, "guard", tr, "guard rejected handoff text");
        }
    }
    if ((strcmp(action, "take") == 0 || strcmp(action, "done") == 0) && (!rev || !rev[0])) {
        return (int)rb_write_cli_err(err_buf, err_cap, RB_ERR_ARG, "usage", "missing-value", "take and done require --rev");
    }

    char file[PATH_MAX];
    handoff_db_path(store_path, file);
    char git_bin[PATH_MAX], root[PATH_MAX], branch[PATH_MAX], key[65];
    SBuf git_path;
    int detached = 0, bot = 0;
    int loc = handoff_location_key(cwd, scope, git_bin, &git_path, root, branch, &detached, &bot, key);
    if (loc != RB_OK) {
        rb_sb_free(&git_path);
        if (loc == RB_ERR_BAD_SCOPE)
            return (int)rb_write_cli_err(err_buf, err_cap, loc, "bad-scope", NULL,
                                         "use a non-credential RELEMBRA_HANDOFF_KEY of 1 to 128 ASCII letters, digits, _ or -");
        if (loc == RB_ERR_IO)
            return (int)rb_write_cli_err(err_buf, err_cap, loc, "internal", NULL, "handoff location unavailable");
        return (int)rb_write_cli_err(err_buf, err_cap, RB_ERR_NO_SCOPE, "no-scope", NULL,
                                     bot ? "RELEMBRA_HANDOFF_KEY requires explicit RELEMBRA_SCOPE"
                                         : "handoff requires a Git worktree");
    }
    const char *missing = bot ? "no pending handoff for this bot" : "no pending handoff for this checkout and branch";

    struct stat st;
    if (strcmp(action, "save") != 0 && lstat(file, &st) != 0) {
        rb_sb_free(&git_path);
        return (int)rb_write_cli_err(err_buf, err_cap, RB_ERR_NOT_FOUND, "not-found", NULL, missing);
    }

    sqlite3 *db = NULL;
    int orc = open_handoff_db(file, strcmp(action, "resume") == 0, &db, err_buf, err_cap);
    if (orc != RB_OK) { rb_sb_free(&git_path); return orc; }

    int64_t now = rb_now_epoch_ms();
    sqlite3_stmt *s = NULL;
    char existing_rev[64] = {0};
    char *existing_body = NULL;
    int has_existing = 0;
    if (sqlite3_prepare_v2(db, "SELECT revision, body FROM active WHERE location = ?", -1, &s, NULL) == SQLITE_OK) {
        sqlite3_bind_text(s, 1, key, -1, SQLITE_TRANSIENT);
        if (sqlite3_step(s) == SQLITE_ROW) {
            const char *rv = (const char *)sqlite3_column_text(s, 0);
            const char *bd = (const char *)sqlite3_column_text(s, 1);
            if (rv && bd) {
                snprintf(existing_rev, sizeof(existing_rev), "%s", rv);
                existing_body = strdup(bd);
                has_existing = 1;
            }
        }
        sqlite3_finalize(s);
    }

    JVal *old_j = NULL;
    int old_expired = 0;
    int finishing = strcmp(action, "done") == 0;
    if (has_existing) {
        /* Finishing needs only the location and revision, even for a damaged body. */
        int valid = rb_parse_strict_json(existing_body, &old_j) == 0 &&
                    valid_handoff_checkpoint(old_j, existing_rev, bot);
        if (!finishing && !valid) {
            j_free(old_j); free(existing_body); sqlite3_close(db); rb_sb_free(&git_path);
            return (int)rb_write_cli_err(err_buf, err_cap, RB_ERR_INTEGRITY, "integrity", NULL, "invalid local checkpoint");
        }
        const char *exp = valid ? j_str(old_j, "expiresAt") : NULL;
        int64_t exp_ms = 0;
        if (exp && rb_parse_iso_ms(exp, &exp_ms) == 0 && exp_ms <= now) old_expired = 1;
    }

    if (finishing) {
        int changed = 0;
        if (sqlite3_prepare_v2(db, "DELETE FROM active WHERE location = ? AND revision = ?", -1, &s, NULL) == SQLITE_OK) {
            sqlite3_bind_text(s, 1, key, -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(s, 2, old_expired ? existing_rev : rev, -1, SQLITE_TRANSIENT);
            if (sqlite3_step(s) == SQLITE_DONE) changed = sqlite3_changes(db);
            sqlite3_finalize(s);
        }
        j_free(old_j); free(existing_body); sqlite3_close(db); rb_sb_free(&git_path);
        if (!changed) {
            return (int)rb_write_cli_err(err_buf, err_cap, RB_ERR_CONFLICT, "op-conflict", NULL,
                                         "checkpoint changed; inspect with relembra handoff resume");
        }
        if (old_expired)
            return (int)rb_write_cli_err(err_buf, err_cap, RB_ERR_NOT_FOUND, "not-found", NULL, missing);
        rb_sb_puts(out_json, "{\"state\":\"done\"}");
        return RB_OK;
    }

    int has_cur_snap = 0, has_cur_head = 0;
    int64_t cur_files = 0;
    char cur_head[68] = {0}, cur_digest[65] = {0};
    char new_rev[37], saved_at[40], expires_at[40] = {0};
    char expected_rev[64] = {0};
    int use_update = 0;
    const char *out_state = "open";
    const char *out_agent = agent;
    const char *out_text = text ? text : "";
    int has_next_snap = 0, has_next_head = 0;
    int64_t next_files = 0;
    char next_head[68] = {0}, next_digest[65] = {0};

    if (strcmp(action, "save") == 0) {
        if (rev && rev[0]) {
            if (!has_existing || old_expired || strcmp(existing_rev, rev) != 0) {
                j_free(old_j); free(existing_body); sqlite3_close(db); rb_sb_free(&git_path);
                return (int)rb_write_cli_err(err_buf, err_cap, RB_ERR_CONFLICT, "op-conflict", NULL,
                                             "checkpoint changed; inspect with relembra handoff resume");
            }
            use_update = 1;
            snprintf(expected_rev, sizeof(expected_rev), "%s", rev);
        } else if (has_existing && old_expired) {
            use_update = 1;
            snprintf(expected_rev, sizeof(expected_rev), "%s", existing_rev);
        }
        if (!bot && git_snapshot(git_bin, git_path.data, root, branch, detached,
                                 &has_cur_snap, cur_head, &has_cur_head, &cur_files, cur_digest) < 0) {
            j_free(old_j); free(existing_body); sqlite3_close(db); rb_sb_free(&git_path);
            return (int)rb_write_cli_err(err_buf, err_cap, RB_ERR_CONFLICT, "op-conflict", NULL,
                                         "checkout changed during inspection; retry");
        }
        rb_gen_uuid_v4(new_rev);
        rb_format_iso_ms(now, saved_at, sizeof(saved_at));
        if (ttl_ms > 0) rb_format_iso_ms(now + ttl_ms, expires_at, sizeof(expires_at));
        has_next_snap = has_cur_snap; has_next_head = has_cur_head; next_files = cur_files;
        strcpy(next_head, cur_head); strcpy(next_digest, cur_digest);
    } else {
        if (!has_existing || old_expired) {
            if (has_existing && old_expired && strcmp(action, "take") == 0) {
                if (sqlite3_prepare_v2(db, "DELETE FROM active WHERE location = ? AND revision = ?", -1, &s, NULL) == SQLITE_OK) {
                    sqlite3_bind_text(s, 1, key, -1, SQLITE_TRANSIENT);
                    sqlite3_bind_text(s, 2, existing_rev, -1, SQLITE_TRANSIENT);
                    sqlite3_step(s); sqlite3_finalize(s);
                }
            }
            j_free(old_j); free(existing_body); sqlite3_close(db); rb_sb_free(&git_path);
            return (int)rb_write_cli_err(err_buf, err_cap, RB_ERR_NOT_FOUND, "not-found", NULL, missing);
        }
        if (strcmp(action, "take") == 0 && strcmp(existing_rev, rev) != 0) {
            j_free(old_j); free(existing_body); sqlite3_close(db); rb_sb_free(&git_path);
            return (int)rb_write_cli_err(err_buf, err_cap, RB_ERR_CONFLICT, "op-conflict", NULL,
                                         "checkpoint changed; inspect with relembra handoff resume");
        }
        if (!bot && git_snapshot(git_bin, git_path.data, root, branch, detached,
                                 &has_cur_snap, cur_head, &has_cur_head, &cur_files, cur_digest) < 0) {
            j_free(old_j); free(existing_body); sqlite3_close(db); rb_sb_free(&git_path);
            return (int)rb_write_cli_err(err_buf, err_cap, RB_ERR_CONFLICT, "op-conflict", NULL,
                                         "checkout changed during inspection; retry");
        }
        const char *old_text = j_str(old_j, "text");
        const char *old_agent = j_str(old_j, "agent");
        const char *old_saved = j_str(old_j, "savedAt");
        const char *old_exp = j_str(old_j, "expiresAt");
        const char *old_state = j_str(old_j, "state");
        out_text = old_text;
        snprintf(saved_at, sizeof(saved_at), "%s", old_saved);
        if (old_exp) snprintf(expires_at, sizeof(expires_at), "%s", old_exp);
        JVal *snap = j_get(old_j, "snapshot");
        if (snap && snap->kind == J_OBJ) {
            has_next_snap = 1;
            const char *sh = j_str(snap, "head");
            if (sh) { has_next_head = 1; snprintf(next_head, sizeof(next_head), "%s", sh); }
            next_files = j_num(snap, "files", 0);
            const char *sd = j_str(snap, "digest");
            if (sd) snprintf(next_digest, sizeof(next_digest), "%s", sd);
        }
        if (strcmp(action, "take") == 0) {
            rb_gen_uuid_v4(new_rev);
            out_agent = agent;
            out_state = "claimed";
            use_update = 1;
            snprintf(expected_rev, sizeof(expected_rev), "%s", rev);
        } else {
            snprintf(new_rev, sizeof(new_rev), "%s", existing_rev);
            out_agent = old_agent;
            out_state = old_state;
        }
    }
    rb_sb_free(&git_path);

    SBuf body; rb_sb_init(&body);
    rb_sb_puts(&body, "{\"revision\":"); rb_sb_json_str(&body, new_rev);
    rb_sb_puts(&body, ",\"agent\":"); rb_sb_json_str(&body, out_agent);
    rb_sb_puts(&body, ",\"text\":"); rb_sb_json_str(&body, out_text);
    rb_sb_puts(&body, ",\"state\":"); rb_sb_json_str(&body, out_state);
    rb_sb_puts(&body, ",\"savedAt\":"); rb_sb_json_str(&body, saved_at);
    if (expires_at[0]) { rb_sb_puts(&body, ",\"expiresAt\":"); rb_sb_json_str(&body, expires_at); }
    rb_sb_puts(&body, ",\"snapshot\":");
    append_snapshot_json(&body, has_next_snap, has_next_head, next_head, next_files, next_digest);
    rb_sb_putc(&body, '}');

    if (strcmp(action, "resume") != 0) {
        int changed = 0;
        if (use_update) {
            if (sqlite3_prepare_v2(db, "UPDATE active SET revision = ?, body = ? WHERE location = ? AND revision = ?", -1, &s, NULL) == SQLITE_OK) {
                sqlite3_bind_text(s, 1, new_rev, -1, SQLITE_TRANSIENT);
                sqlite3_bind_text(s, 2, body.data, -1, SQLITE_TRANSIENT);
                sqlite3_bind_text(s, 3, key, -1, SQLITE_TRANSIENT);
                sqlite3_bind_text(s, 4, expected_rev, -1, SQLITE_TRANSIENT);
                if (sqlite3_step(s) == SQLITE_DONE) changed = sqlite3_changes(db);
                sqlite3_finalize(s);
            }
        } else {
            if (sqlite3_prepare_v2(db, "INSERT INTO active VALUES (?, ?, ?) ON CONFLICT(location) DO NOTHING", -1, &s, NULL) == SQLITE_OK) {
                sqlite3_bind_text(s, 1, key, -1, SQLITE_TRANSIENT);
                sqlite3_bind_text(s, 2, new_rev, -1, SQLITE_TRANSIENT);
                sqlite3_bind_text(s, 3, body.data, -1, SQLITE_TRANSIENT);
                if (sqlite3_step(s) == SQLITE_DONE) changed = sqlite3_changes(db);
                sqlite3_finalize(s);
            }
        }
        if (!changed) {
            rb_sb_free(&body); j_free(old_j); free(existing_body); sqlite3_close(db);
            return (int)rb_write_cli_err(err_buf, err_cap, RB_ERR_CONFLICT, "op-conflict", NULL,
                                         "checkpoint changed; inspect with relembra handoff resume");
        }
    }

    /* Build return JSON (body without closing '}' + current + changed). */
    rb_sb_putn(out_json, body.data, body.len - 1);
    rb_sb_puts(out_json, ",\"current\":");
    append_snapshot_json(out_json, has_cur_snap, has_cur_head, cur_head, cur_files, cur_digest);
    rb_sb_puts(out_json, ",\"changed\":");
    if (has_next_snap && has_cur_snap) {
        int chg = (has_next_head != has_cur_head) ||
                  (has_next_head && strcmp(next_head, cur_head) != 0) ||
                  strcmp(next_digest, cur_digest) != 0;
        rb_sb_puts(out_json, chg ? "true" : "false");
    } else {
        rb_sb_puts(out_json, "null");
    }
    rb_sb_putc(out_json, '}');

    rb_sb_free(&body);
    j_free(old_j);
    free(existing_body);
    sqlite3_close(db);
    return RB_OK;
}

int64_t rb_sqlite_handoff(const char *store_path, const char *cwd, const char *scope,
                          const char *action, const char *text, const char *rev,
                          const char *agent, int64_t ttl_ms, int64_t json_mode,
                          char *err_buf, size_t err_cap) {
    char actual_cwd[PATH_MAX];
    if (cwd && cwd[0]) snprintf(actual_cwd, sizeof(actual_cwd), "%s", cwd);
    else if (!getcwd(actual_cwd, sizeof(actual_cwd))) strcpy(actual_cwd, ".");
    SBuf res;
    int rc = rb_handoff_exec_internal(store_path, actual_cwd, scope, action, text, rev, agent, ttl_ms, &res, err_buf, err_cap);
    if (rc != RB_OK) { rb_sb_free(&res); return rc; }
    if (json_mode) {
        rb_write_stdout_all("{\"ok\":true,\"data\":", 18);
        rb_write_stdout_all(res.data, res.len);
        rb_write_stdout_all("}\n", 2);
    } else {
        rb_write_stdout_all(res.data, res.len);
        rb_write_stdout_all("\n", 1);
    }
    fflush(stdout);
    rb_sb_free(&res);
    return RB_OK;
}

int64_t rb_sqlite_read_stdin(int64_t max_bytes, char *out, size_t out_cap) {
    if (isatty(STDIN_FILENO)) {
        return rb_write_cli_err(out, out_cap, RB_ERR_ARG, "usage", "missing-argument",
                                "no text given and stdin is a terminal");
    }
    if (max_bytes <= 0) max_bytes = RB_MAX_MEMORY_BYTES;
    if ((size_t)max_bytes + 4 > out_cap) max_bytes = (int64_t)(out_cap - 4);
    SBuf b; rb_sb_init(&b);
    char chunk[1024];
    int64_t limit = max_bytes + 2;
    int64_t deadline = rb_now_epoch_ms() + 5000;
    for (;;) {
        struct pollfd wait = { .fd = STDIN_FILENO, .events = POLLIN };
        int64_t remain = deadline - rb_now_epoch_ms();
        int ready = remain > 0 ? poll(&wait, 1, (int)remain) : 0;
        if (ready < 0 && errno == EINTR) continue;
        if (ready <= 0) {
            rb_sb_free(&b);
            return rb_write_cli_err(out, out_cap, RB_ERR_ARG, "input-timeout", NULL, "stdin timed out");
        }
        ssize_t r = read(STDIN_FILENO, chunk, sizeof(chunk));
        if (r < 0) { if (errno == EINTR) continue; rb_sb_free(&b); return rb_write_cli_err(out, out_cap, RB_ERR_IO, "internal", NULL, "stdin read failed"); }
        if (r == 0) break;
        if ((int64_t)(b.len + (size_t)r) > limit) {
            rb_sb_free(&b);
            return rb_write_cli_err(out, out_cap, RB_ERR_GUARD, "guard", "too-long", "input exceeded byte limit");
        }
        rb_sb_putn(&b, chunk, (size_t)r);
    }
    if (!b.data) { rb_sb_puts(&b, ""); }
    if (b.len > 0 && b.data[b.len - 1] == '\n') b.data[--b.len] = '\0';
    if (b.len > 0 && b.data[b.len - 1] == '\r') b.data[--b.len] = '\0';
    if (!rb_utf8_valid(b.data, b.len)) {
        rb_sb_free(&b);
        return rb_write_cli_err(out, out_cap, RB_ERR_GUARD, "guard", "ill-formed", "stdin is not valid UTF-8");
    }
    int64_t w = rb_write_out(out, out_cap, b.data, b.len);
    rb_sb_free(&b);
    return w;
}

int64_t rb_sqlite_self_exe(char *out, size_t out_cap) {
    char p[PATH_MAX];
    if (rb_self_exe_path(p, sizeof(p)) != 0) return -1;
    return rb_write_out(out, out_cap, p, strlen(p));
}

int64_t rb_sqlite_hostname(char *out, size_t out_cap) {
    char h[256] = {0};
    if (gethostname(h, sizeof(h) - 1) != 0 || !h[0]) strcpy(h, "unknown");
    return rb_write_out(out, out_cap, h, strlen(h));
}

int64_t rb_sqlite_uuid_v4(char *out, size_t out_cap) {
    char u[37];
    rb_gen_uuid_v4(u);
    return rb_write_out(out, out_cap, u, strlen(u));
}

int64_t rb_sqlite_principal_id(char *out, size_t out_cap) {
    char pid[64];
    snprintf(pid, sizeof(pid), "uid-%lu", (unsigned long)getuid());
    return rb_write_out(out, out_cap, pid, strlen(pid));
}

/* ---- Ownership-aware setup (matches src/cli/setup.ts) ---- */

static void emit_json_pretty(const JVal *v, int indent, SBuf *out) {
    if (!v || v->kind == J_NULL) { rb_sb_puts(out, "null"); return; }
    if (v->kind == J_BOOL) { rb_sb_puts(out, v->b ? "true" : "false"); return; }
    if (v->kind == J_NUM) { rb_sb_i64(out, v->num); return; }
    if (v->kind == J_STR) { rb_sb_json_str(out, v->str ? v->str : ""); return; }
    if (v->kind == J_ARR) {
        if (v->len == 0) { rb_sb_puts(out, "[]"); return; }
        rb_sb_puts(out, "[\n");
        for (size_t i = 0; i < v->len; i++) {
            for (int s = 0; s < indent + 2; s++) rb_sb_putc(out, ' ');
            emit_json_pretty(v->items[i], indent + 2, out);
            if (i + 1 < v->len) rb_sb_putc(out, ',');
            rb_sb_putc(out, '\n');
        }
        for (int s = 0; s < indent; s++) rb_sb_putc(out, ' ');
        rb_sb_putc(out, ']');
        return;
    }
    if (v->len == 0) { rb_sb_puts(out, "{}"); return; }
    rb_sb_puts(out, "{\n");
    for (size_t i = 0; i < v->len; i++) {
        for (int s = 0; s < indent + 2; s++) rb_sb_putc(out, ' ');
        rb_sb_json_str(out, v->pairs[i].key);
        rb_sb_puts(out, ": ");
        emit_json_pretty(v->pairs[i].val, indent + 2, out);
        if (i + 1 < v->len) rb_sb_putc(out, ',');
        rb_sb_putc(out, '\n');
    }
    for (int s = 0; s < indent; s++) rb_sb_putc(out, ' ');
    rb_sb_putc(out, '}');
}

static int atomic_write_preserve_mode(const char *path, const char *content, size_t len) {
    char target[PATH_MAX];
    mode_t mode = 0600;
    struct stat st;
    if (lstat(path, &st) == 0) {
        if (S_ISLNK(st.st_mode)) {
            if (realpath(path, target) == NULL) return RB_ERR_SECURITY;
            struct stat rst;
            if (lstat(target, &rst) != 0 || !S_ISREG(rst.st_mode)) return RB_ERR_SECURITY;
            mode = rst.st_mode & 0777;
        } else if (!S_ISREG(st.st_mode)) {
            return RB_ERR_SECURITY;
        } else {
            snprintf(target, sizeof(target), "%s", path);
            mode = st.st_mode & 0777;
        }
    } else {
        snprintf(target, sizeof(target), "%s", path);
        char dir[PATH_MAX];
        path_dirname(target, dir);
        if (rb_mkdir_p_0700(dir) != RB_OK) return RB_ERR_IO;
    }
    char tmp[PATH_MAX + 64];
    char uuid[37]; rb_gen_uuid_v4(uuid); uuid[8] = '\0';
    snprintf(tmp, sizeof(tmp), "%s.%d.%s.tmp", target, (int)getpid(), uuid);
    int fd = open(tmp, O_WRONLY | O_CREAT | O_EXCL, mode);
    if (fd < 0) return RB_ERR_IO;
    size_t off = 0;
    while (off < len) {
        ssize_t w = write(fd, content + off, len - off);
        if (w <= 0) { close(fd); unlink(tmp); return RB_ERR_IO; }
        off += (size_t)w;
    }
    close(fd);
    chmod(tmp, mode);
    if (rename(tmp, target) != 0) { unlink(tmp); return RB_ERR_IO; }
    return RB_OK;
}

static JVal *make_owned_server(int opencode, const char *cmd) {
    const char *p = NULL;
    SBuf s; rb_sb_init(&s);
    if (opencode) {
        rb_sb_puts(&s, "{\"type\":\"local\",\"command\":[");
        rb_sb_json_str(&s, cmd); rb_sb_puts(&s, ",\"mcp\"]}");
    } else {
        rb_sb_puts(&s, "{\"command\":");
        rb_sb_json_str(&s, cmd); rb_sb_puts(&s, ",\"args\":[\"mcp\"]}");
    }
    p = s.data;
    JVal *v = j_parse_val(&p, 0);
    rb_sb_free(&s);
    return v;
}

static int j_obj_set(JVal *obj, const char *key, JVal *val) {
    for (size_t i = 0; i < obj->len; i++) {
        if (strcmp(obj->pairs[i].key, key) == 0) {
            j_free(obj->pairs[i].val);
            obj->pairs[i].val = val;
            return 0;
        }
    }
    JPair *np = realloc(obj->pairs, (obj->len + 1) * sizeof(JPair));
    if (!np) return -1;
    obj->pairs = np;
    obj->pairs[obj->len].key = strdup(key);
    obj->pairs[obj->len].val = val;
    obj->len++;
    return 0;
}

static void j_obj_del(JVal *obj, const char *key) {
    for (size_t i = 0; i < obj->len; i++) {
        if (strcmp(obj->pairs[i].key, key) == 0) {
            free(obj->pairs[i].key);
            j_free(obj->pairs[i].val);
            for (size_t j = i + 1; j < obj->len; j++) obj->pairs[j - 1] = obj->pairs[j];
            obj->len--;
            return;
        }
    }
}

static int match_owned_server(const JVal *e, int opencode, const char *cmd) {
    if (!e || e->kind != J_OBJ || e->len != 2) return 0;
    if (opencode) {
        const char *ty = j_str(e, "type");
        JVal *c = j_get(e, "command");
        return ty && strcmp(ty, "local") == 0 && c && c->kind == J_ARR && c->len == 2 &&
               c->items[0]->kind == J_STR && strcmp(c->items[0]->str, cmd) == 0 &&
               c->items[1]->kind == J_STR && strcmp(c->items[1]->str, "mcp") == 0;
    }
    const char *c = j_str(e, "command");
    JVal *a = j_get(e, "args");
    return c && strcmp(c, cmd) == 0 && a && a->kind == J_ARR && a->len == 1 &&
           a->items[0]->kind == J_STR && strcmp(a->items[0]->str, "mcp") == 0;
}

static int match_owned_hook(const JVal *e, const char *cmd) {
    if (!e || e->kind != J_OBJ || e->len != 1) return 0;
    JVal *hs = j_get(e, "hooks");
    if (!hs || hs->kind != J_ARR || hs->len != 1) return 0;
    const JVal *h = hs->items[0];
    if (!h || h->kind != J_OBJ || h->len != 2) return 0;
    const char *ty = j_str(h, "type"), *hc = j_str(h, "command");
    if (!ty || strcmp(ty, "command") != 0 || !hc) return 0;
    char c1[PATH_MAX + 32], c2[PATH_MAX + 32];
    snprintf(c1, sizeof(c1), "%s hook", cmd);
    snprintf(c2, sizeof(c2), "%s hook --status-only", cmd);
    return strcmp(hc, c1) == 0 || strcmp(hc, c2) == 0;
}

static int refs_relembra_hook(const JVal *e, const char *cmd) {
    if (!e || e->kind != J_OBJ) return 0;
    JVal *hs = j_get(e, "hooks");
    if (!hs || hs->kind != J_ARR) return 0;
    char prefix[PATH_MAX + 32];
    snprintf(prefix, sizeof(prefix), "%s hook", cmd);
    size_t pl = strlen(prefix);
    for (size_t i = 0; i < hs->len; i++) {
        const char *hc = j_str(hs->items[i], "command");
        if (hc && (strcmp(hc, prefix) == 0 || (strncmp(hc, prefix, pl) == 0 && hc[pl] == ' '))) return 1;
    }
    return 0;
}

static void append_action(SBuf *arr, int *first, const char *agent, const char *path,
                          const char *status, const char *detail, SBuf *text_out) {
    if (!*first) rb_sb_putc(arr, ',');
    *first = 0;
    rb_sb_puts(arr, "{\"agent\":"); rb_sb_json_str(arr, agent);
    rb_sb_puts(arr, ",\"path\":"); rb_sb_json_str(arr, path);
    rb_sb_puts(arr, ",\"status\":"); rb_sb_json_str(arr, status);
    rb_sb_puts(arr, ",\"detail\":"); rb_sb_json_str(arr, detail);
    rb_sb_putc(arr, '}');
    if (text_out->len > 0) rb_sb_putc(text_out, '\n');
    rb_sb_puts(text_out, agent); rb_sb_puts(text_out, ": ");
    rb_sb_puts(text_out, status); rb_sb_puts(text_out, " (");
    rb_sb_puts(text_out, path); rb_sb_puts(text_out, ") — ");
    rb_sb_puts(text_out, detail);
}

static void setup_json_agent(const char *agent, const char *file, const char *cmd,
                             int apply, int uninstall, int inc_hook, int status_only,
                             int opencode, SBuf *arr, int *first, SBuf *text_out) {
    struct stat st;
    int exists = 0;
    if (stat(file, &st) == 0) {
        if (!S_ISREG(st.st_mode)) {
            append_action(arr, first, agent, file, "conflict", "config path is not a regular file; leaving untouched", text_out);
            return;
        }
        exists = 1;
    } else if (errno != ENOENT) {
        append_action(arr, first, agent, file, "conflict", "cannot stat config path; leaving untouched", text_out);
        return;
    }
    JVal *root = NULL;
    if (exists) {
        int ov = 0;
        char *raw = read_regular_capped(file, 4 * 1024 * 1024, &ov);
        if (!raw || rb_parse_strict_json(raw, &root) != 0 || !root || root->kind != J_OBJ) {
            free(raw); j_free(root);
            append_action(arr, first, agent, file, "conflict", "unparseable JSON file; leaving untouched", text_out);
            return;
        }
        free(raw);
    } else {
        if (uninstall) { append_action(arr, first, agent, file, "skipped", "file does not exist", text_out); return; }
        root = calloc(1, sizeof(JVal)); root->kind = J_OBJ;
    }

    const char *mcp_key = opencode ? "mcp" : "mcpServers";
    if (uninstall) {
        int changed = 0, conflict = 0;
        JVal *servers = j_get(root, mcp_key);
        if (servers && servers->kind == J_OBJ && j_get(servers, "relembra")) {
            if (match_owned_server(j_get(servers, "relembra"), opencode, cmd)) {
                j_obj_del(servers, "relembra");
                if (servers->len == 0) j_obj_del(root, mcp_key);
                changed = 1;
            } else {
                conflict = 1;
            }
        }
        JVal *hooks = j_get(root, "hooks");
        JVal *ss = hooks ? j_get(hooks, "SessionStart") : NULL;
        if (inc_hook && ss && ss->kind == J_ARR) {
            size_t w = 0;
            for (size_t i = 0; i < ss->len; i++) {
                if (match_owned_hook(ss->items[i], cmd)) { j_free(ss->items[i]); changed = 1; }
                else ss->items[w++] = ss->items[i];
            }
            ss->len = w;
            for (size_t i = 0; i < ss->len; i++) if (refs_relembra_hook(ss->items[i], cmd)) conflict = 1;
            if (ss->len == 0) j_obj_del(hooks, "SessionStart");
            if (hooks->len == 0) j_obj_del(root, "hooks");
        }
        if (conflict && !changed) append_action(arr, first, agent, file, "conflict", "relembra entry was modified by user", text_out);
        else if (!changed) append_action(arr, first, agent, file, "unchanged", "no relembra entry found", text_out);
        else {
            SBuf out; rb_sb_init(&out); emit_json_pretty(root, 0, &out); rb_sb_putc(&out, '\n');
            int wrc = apply ? atomic_write_preserve_mode(file, out.data, out.len) : 0;
            rb_sb_free(&out);
            if (apply && wrc != 0) {
                append_action(arr, first, agent, file, "conflict", "failed to write config file", text_out);
            } else {
                append_action(arr, first, agent, file, apply ? "removed" : "would-remove",
                              conflict ? "removed owned entries (kept modified)" : "removed owned relembra entries", text_out);
            }
        }
        j_free(root);
        return;
    }

    int changed = 0;
    JVal *servers = j_get(root, mcp_key);
    if (!servers || servers->kind != J_OBJ) {
        servers = calloc(1, sizeof(JVal)); servers->kind = J_OBJ;
        j_obj_set(root, mcp_key, servers);
    }
    JVal *existing_srv = j_get(servers, "relembra");
    if (existing_srv) {
        if (!match_owned_server(existing_srv, opencode, cmd)) {
            j_free(root);
            append_action(arr, first, agent, file, "conflict", "existing relembra entry is customized; leaving untouched", text_out);
            return;
        }
    } else {
        j_obj_set(servers, "relembra", make_owned_server(opencode, cmd));
        changed = 1;
    }

    if (inc_hook) {
        JVal *hooks = j_get(root, "hooks");
        if (!hooks || hooks->kind != J_OBJ) {
            hooks = calloc(1, sizeof(JVal)); hooks->kind = J_OBJ;
            j_obj_set(root, "hooks", hooks);
        }
        JVal *ss = j_get(hooks, "SessionStart");
        if (!ss || ss->kind != J_ARR) {
            ss = calloc(1, sizeof(JVal)); ss->kind = J_ARR;
            j_obj_set(hooks, "SessionStart", ss);
        }
        int found_exact = 0, found_custom = 0;
        char want_cmd[PATH_MAX + 32];
        snprintf(want_cmd, sizeof(want_cmd), status_only ? "%s hook --status-only" : "%s hook", cmd);
        for (size_t i = 0; i < ss->len; i++) {
            if (match_owned_hook(ss->items[i], cmd)) {
                const char *hc = j_str(j_get(ss->items[i], "hooks")->items[0], "command");
                if (hc && strcmp(hc, want_cmd) == 0) found_exact = 1;
                else { found_exact = 1; j_free(ss->items[i]);
                    SBuf hb; rb_sb_init(&hb);
                    rb_sb_puts(&hb, "{\"hooks\":[{\"type\":\"command\",\"command\":");
                    rb_sb_json_str(&hb, want_cmd); rb_sb_puts(&hb, "}]}");
                    const char *hp = hb.data; ss->items[i] = j_parse_val(&hp, 0); rb_sb_free(&hb);
                    changed = 1;
                }
            } else if (refs_relembra_hook(ss->items[i], cmd)) {
                found_custom = 1;
            }
        }
        if (found_custom) {
            j_free(root);
            append_action(arr, first, agent, file, "conflict", "existing SessionStart hook referencing relembra is customized", text_out);
            return;
        }
        if (!found_exact) {
            SBuf hb; rb_sb_init(&hb);
            rb_sb_puts(&hb, "{\"hooks\":[{\"type\":\"command\",\"command\":");
            rb_sb_json_str(&hb, want_cmd); rb_sb_puts(&hb, "}]}");
            const char *hp = hb.data; JVal *hg = j_parse_val(&hp, 0); rb_sb_free(&hb);
            JVal **ni = realloc(ss->items, (ss->len + 1) * sizeof(JVal *));
            if (ni) { ss->items = ni; ss->items[ss->len++] = hg; changed = 1; }
            else j_free(hg);
        }
    }
    if (!changed) append_action(arr, first, agent, file, "unchanged", "already configured", text_out);
    else {
        SBuf out; rb_sb_init(&out); emit_json_pretty(root, 0, &out); rb_sb_putc(&out, '\n');
        int wrc = apply ? atomic_write_preserve_mode(file, out.data, out.len) : 0;
        rb_sb_free(&out);
        if (apply && wrc != 0) {
            append_action(arr, first, agent, file, "conflict", "failed to write config file", text_out);
        } else {
            append_action(arr, first, agent, file, apply ? "written" : "would-write", "configured relembra", text_out);
        }
    }
    j_free(root);
}

static void setup_codex_toml(const char *file, const char *cmd, int apply, int uninstall,
                             SBuf *arr, int *first, SBuf *text_out) {
    struct stat st;
    int exists = 0;
    if (stat(file, &st) == 0) {
        if (!S_ISREG(st.st_mode)) {
            append_action(arr, first, "codex", file, "conflict", "config path is not a regular file; leaving untouched", text_out);
            return;
        }
        exists = 1;
    } else if (errno != ENOENT) {
        append_action(arr, first, "codex", file, "conflict", "cannot stat config path; leaving untouched", text_out);
        return;
    }
    int ov = 0;
    char *raw = NULL;
    if (exists) {
        raw = read_regular_capped(file, 4 * 1024 * 1024, &ov);
        if (!raw || ov != 0) {
            free(raw);
            append_action(arr, first, "codex", file, "conflict", "could not read existing config file; leaving untouched", text_out);
            return;
        }
    } else {
        raw = strdup("");
        if (!raw) {
            append_action(arr, first, "codex", file, "conflict", "out of memory reading config; leaving untouched", text_out);
            return;
        }
    }
    SBuf blk; rb_sb_init(&blk);
    rb_sb_puts(&blk, "# relembra:begin\n[mcp_servers.relembra]\ncommand = ");
    rb_sb_json_str(&blk, cmd);
    rb_sb_puts(&blk, "\nargs = [\"mcp\"]\n# relembra:end\n");

    const char *bg = strstr(raw, "# relembra:begin");
    const char *ed = bg ? strstr(bg, "# relembra:end") : NULL;
    if (uninstall) {
        if (!bg || !ed) {
            append_action(arr, first, "codex", file, exists ? "unchanged" : "skipped",
                          exists ? "no managed relembra block found" : "file does not exist", text_out);
        } else {
            const char *nl = strchr(ed, '\n');
            const char *slice_end = nl ? nl + 1 : ed + strlen(ed);
            size_t bl = (size_t)(slice_end - bg);
            int same = (bl == blk.len && memcmp(bg, blk.data, bl) == 0) ||
                       (bl + 1 == blk.len && memcmp(bg, blk.data, bl) == 0 && blk.data[bl] == '\n');
            if (!same) append_action(arr, first, "codex", file, "conflict", "managed relembra block was modified; leaving untouched", text_out);
            else {
                SBuf out; rb_sb_init(&out);
                rb_sb_putn(&out, raw, (size_t)(bg - raw));
                rb_sb_puts(&out, slice_end);
                int wrc = apply ? atomic_write_preserve_mode(file, out.data ? out.data : "", out.len) : 0;
                rb_sb_free(&out);
                if (apply && wrc != 0) {
                    append_action(arr, first, "codex", file, "conflict", "failed to write config file", text_out);
                } else {
                    append_action(arr, first, "codex", file, apply ? "removed" : "would-remove", "removed managed relembra block", text_out);
                }
            }
        }
    } else if (!bg && strstr(raw, "[mcp_servers.relembra]")) {
        append_action(arr, first, "codex", file, "conflict", "unmanaged [mcp_servers.relembra] table already exists; leaving untouched", text_out);
    } else if (bg && ed) {
        const char *nl = strchr(ed, '\n');
        const char *slice_end = nl ? nl + 1 : ed + strlen(ed);
        size_t bl = (size_t)(slice_end - bg);
        int same = (bl == blk.len && memcmp(bg, blk.data, bl) == 0) ||
                   (bl + 1 == blk.len && memcmp(bg, blk.data, bl) == 0 && blk.data[bl] == '\n');
        append_action(arr, first, "codex", file, same ? "unchanged" : "conflict",
                      same ? "already configured" : "managed relembra block was modified; leaving untouched", text_out);
    } else {
        SBuf out; rb_sb_init(&out);
        rb_sb_puts(&out, raw);
        size_t rl = strlen(raw);
        if (rl > 0 && raw[rl - 1] != '\n') rb_sb_puts(&out, "\n\n");
        else if (rl > 1 && raw[rl - 2] != '\n') rb_sb_putc(&out, '\n');
        rb_sb_putn(&out, blk.data, blk.len);
        int wrc = apply ? atomic_write_preserve_mode(file, out.data, out.len) : 0;
        rb_sb_free(&out);
        if (apply && wrc != 0) {
            append_action(arr, first, "codex", file, "conflict", "failed to write config file", text_out);
        } else {
            append_action(arr, first, "codex", file, apply ? "written" : "would-write", "configured [mcp_servers.relembra]", text_out);
        }
    }
    rb_sb_free(&blk);
    free(raw);
}

int64_t rb_sqlite_setup(const char *cwd, const char *agents_nl, int64_t apply,
                        int64_t uninstall, int64_t status_only, int64_t json_mode,
                        char *err_buf, size_t err_cap) {
    char actual_cwd[PATH_MAX], cmd[PATH_MAX];
    if (cwd && cwd[0]) snprintf(actual_cwd, sizeof(actual_cwd), "%s", cwd);
    else if (!getcwd(actual_cwd, sizeof(actual_cwd))) strcpy(actual_cwd, ".");
    if (rb_self_exe_path(cmd, sizeof(cmd)) != 0) strcpy(cmd, "relembra");

    char **agents = NULL; size_t na = 0;
    const char *src = (agents_nl && agents_nl[0]) ? agents_nl : "claude-code\ncodex";
    rb_split_scopes(src, &agents, &na);
    const char *valid[6] = {"claude-code", "codex", "cursor", "gemini", "antigravity", "opencode"};
    for (size_t i = 0; i < na; i++) {
        int ok = 0;
        for (int j = 0; j < 6; j++) if (strcasecmp(agents[i], valid[j]) == 0) { ok = 1; break; }
        if (!ok) {
            rb_free_scopes(agents, na);
            return rb_write_cli_err(err_buf, err_cap, RB_ERR_ARG, "usage", "bad-value", "unknown setup agent");
        }
    }

    SBuf arr, text_out; rb_sb_init(&arr); rb_sb_init(&text_out);
    rb_sb_putc(&arr, '[');
    int first = 1;
    for (size_t i = 0; i < na; i++) {
        char fp[PATH_MAX];
        int repeated = 0;
        for (size_t j = 0; j < i; j++) if (strcasecmp(agents[j], agents[i]) == 0) repeated = 1;
        if (repeated) continue;
        if (strcasecmp(agents[i], "claude-code") == 0) {
            snprintf(fp, sizeof(fp), "%s/.claude/settings.json", actual_cwd);
            setup_json_agent("claude-code", fp, cmd, (int)apply, (int)uninstall, 1, (int)status_only, 0, &arr, &first, &text_out);
        } else if (strcasecmp(agents[i], "codex") == 0) {
            snprintf(fp, sizeof(fp), "%s/.codex/config.toml", actual_cwd);
            setup_codex_toml(fp, cmd, (int)apply, (int)uninstall, &arr, &first, &text_out);
        } else if (strcasecmp(agents[i], "cursor") == 0) {
            snprintf(fp, sizeof(fp), "%s/.cursor/mcp.json", actual_cwd);
            setup_json_agent("cursor", fp, cmd, (int)apply, (int)uninstall, 0, (int)status_only, 0, &arr, &first, &text_out);
        } else if (strcasecmp(agents[i], "gemini") == 0) {
            snprintf(fp, sizeof(fp), "%s/.gemini/settings.json", actual_cwd);
            setup_json_agent("gemini", fp, cmd, (int)apply, (int)uninstall, 1, (int)status_only, 0, &arr, &first, &text_out);
        } else if (strcasecmp(agents[i], "antigravity") == 0) {
            snprintf(fp, sizeof(fp), "%s/.antigravity/mcp.json", actual_cwd);
            setup_json_agent("antigravity", fp, cmd, (int)apply, (int)uninstall, 0, (int)status_only, 0, &arr, &first, &text_out);
        } else if (strcasecmp(agents[i], "opencode") == 0) {
            snprintf(fp, sizeof(fp), "%s/opencode.json", actual_cwd);
            setup_json_agent("opencode", fp, cmd, (int)apply, (int)uninstall, 0, (int)status_only, 1, &arr, &first, &text_out);
        }
    }
    rb_sb_putc(&arr, ']');
    rb_free_scopes(agents, na);

    if (json_mode) {
        SBuf out; rb_sb_init(&out);
        rb_sb_puts(&out, "{\"ok\":true,\"data\":{\"mode\":");
        rb_sb_puts(&out, apply ? "\"apply\"" : "\"dry-run\"");
        rb_sb_puts(&out, ",\"uninstall\":"); rb_sb_puts(&out, uninstall ? "true" : "false");
        rb_sb_puts(&out, ",\"actions\":"); rb_sb_putn(&out, arr.data, arr.len);
        rb_sb_puts(&out, "}}\n");
        rb_write_stdout_all(out.data, out.len);
        rb_sb_free(&out);
    } else {
        if (text_out.len > 0) { rb_write_stdout_all(text_out.data, text_out.len); rb_write_stdout_all("\n", 1); }
    }
    fflush(stdout);
    rb_sb_free(&arr);
    rb_sb_free(&text_out);
    return RB_OK;
}
