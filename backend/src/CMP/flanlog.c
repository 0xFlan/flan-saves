#include "flanlog.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

static pthread_mutex_t g_mtx = PTHREAD_MUTEX_INITIALIZER;
static char g_ring[FLANLOG_RING];
static size_t g_head;          /* next byte written */
static int g_wrapped;
static int g_line_start = 1;
static int g_fd = -1;
static size_t g_file_size;
static char g_cur[512], g_prev[512], g_crash[512], g_last[512];   /* g_last: the file flanlog_prev reads */
static int g_prev_clean = -1;
static volatile char g_ctx[512];

static void ring_put(const char *s, size_t n) {
    while (n) {
        size_t room = FLANLOG_RING - g_head, k = n < room ? n : room;
        memcpy(g_ring + g_head, s, k);
        g_head += k;
        s += k;
        n -= k;
        if (g_head == FLANLOG_RING) { g_head = 0; g_wrapped = 1; }
    }
}

static void write_all(int fd, const char *s, size_t n) {
    while (n) {
        ssize_t w = write(fd, s, n);
        if (w < 0 && errno == EINTR) continue;
        if (w <= 0) return;
        s += w;
        n -= (size_t)w;
    }
}

/* a full file goes to .prev and a new one starts: two caps at most */
static void file_put(const char *s, size_t n) {
    if (g_fd < 0) return;
    if (g_file_size + n > FLANLOG_FILE_CAP) {
        close(g_fd);
        rename(g_cur, g_prev);
        snprintf(g_last, sizeof g_last, "%s", g_prev);
        g_fd = open(g_cur, O_WRONLY | O_CREAT | O_TRUNC | O_APPEND, 0666);
        g_file_size = 0;
        if (g_fd < 0) return;
        static const char note[] = "--- continued; the earlier lines of this run are in flan-saves.prev.log ---\n";
        write_all(g_fd, note, sizeof note - 1);
        g_file_size += sizeof note - 1;
    }
    write_all(g_fd, s, n);
    g_file_size += n;
}

static void put(const char *s, size_t n) {
    ring_put(s, n);
    file_put(s, n);
}

static void stamp(char *out, size_t cap) {
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    time_t t = ts.tv_sec;
    struct tm tm;
    gmtime_r(&t, &tm);
    snprintf(out, cap, "%02d:%02d:%02d.%03ld ", tm.tm_hour, tm.tm_min, tm.tm_sec, ts.tv_nsec / 1000000L);
}

void flanlog_write(const char *text, size_t len) {
    if (!text || !len) return;
    pthread_mutex_lock(&g_mtx);
    while (len) {
        if (g_line_start) {
            char ts[24];
            stamp(ts, sizeof ts);
            put(ts, strlen(ts));
            g_line_start = 0;
        }
        const char *nl = memchr(text, '\n', len);
        size_t k = nl ? (size_t)(nl - text) + 1 : len;
        put(text, k);
        if (nl) g_line_start = 1;
        text += k;
        len -= k;
    }
    pthread_mutex_unlock(&g_mtx);
}

static size_t ring_copy_locked(char *out, size_t cap) {
    if (!cap) return 0;
    size_t n = 0;
    if (g_wrapped) {
        /* from the first whole line after the oldest byte */
        size_t i = g_head;
        while (i < FLANLOG_RING && g_ring[i] != '\n') i++;
        if (i < FLANLOG_RING) i++;
        size_t a = FLANLOG_RING - i;
        if (a > cap - 1) a = cap - 1;
        memcpy(out, g_ring + i, a);
        n = a;
    }
    size_t b = g_head;
    if (b > cap - 1 - n) b = cap - 1 - n;
    memcpy(out + n, g_ring, b);
    n += b;
    out[n] = 0;
    return n;
}

size_t flanlog_ring(char *out, size_t cap) {
    pthread_mutex_lock(&g_mtx);
    size_t n = ring_copy_locked(out, cap);
    pthread_mutex_unlock(&g_mtx);
    return n;
}

static size_t tail_of(const char *path, char *out, size_t cap) {
    if (!cap) return 0;
    out[0] = 0;
    int fd = open(path, O_RDONLY);
    if (fd < 0) return 0;
    struct stat st;
    if (fstat(fd, &st) < 0) { close(fd); return 0; }
    off_t from = st.st_size > (off_t)(cap - 1) ? st.st_size - (off_t)(cap - 1) : 0;
    ssize_t n = pread(fd, out, cap - 1, from);
    close(fd);
    if (n <= 0) return 0;
    size_t len = (size_t)n, skip = 0;
    if (from > 0) {
        while (skip < len && out[skip] != '\n') skip++;
        if (skip < len) skip++;
        memmove(out, out + skip, len - skip);
        len -= skip;
    }
    out[len] = 0;
    return len;
}

size_t flanlog_prev(char *out, size_t cap) {
    pthread_mutex_lock(&g_mtx);
    size_t n = g_last[0] ? tail_of(g_last, out, cap) : 0;
    pthread_mutex_unlock(&g_mtx);
    if (!n && cap) out[0] = 0;
    return n;
}

size_t flanlog_crashed(char *out, size_t cap) {
    pthread_mutex_lock(&g_mtx);
    struct stat st;
    size_t n = g_crash[0] && strcmp(g_last, g_crash) && stat(g_crash, &st) == 0 ? tail_of(g_crash, out, cap) : 0;
    pthread_mutex_unlock(&g_mtx);
    if (!n && cap) out[0] = 0;
    return n;
}

int flanlog_prev_clean(void) { return g_prev_clean; }

void flanlog_init(const char *dir) {
    pthread_mutex_lock(&g_mtx);
    mkdir(dir, 0777);
    snprintf(g_cur, sizeof g_cur, "%s/flan-saves.log", dir);
    snprintf(g_prev, sizeof g_prev, "%s/flan-saves.prev.log", dir);
    snprintf(g_crash, sizeof g_crash, "%s/flan-saves.crash.log", dir);
    snprintf(g_last, sizeof g_last, "%s", g_prev);
    struct stat st;
    if (stat(g_cur, &st) == 0) {
        char tail[1024];
        size_t n = tail_of(g_cur, tail, sizeof tail);
        g_prev_clean = n && (strstr(tail, "--- Flan Saves stopped") || strstr(tail, "Shutdown cleanup complete")) ? 1 : 0;
        if (g_prev_clean) rename(g_cur, g_prev);
        else {
            /* a run that ended without stopping is kept apart, so starts after it don't push it out */
            rename(g_cur, g_crash);
            unlink(g_prev);
            snprintf(g_last, sizeof g_last, "%s", g_crash);
        }
    } else if (stat(g_prev, &st) != 0) {
        g_prev_clean = -1;
    }
    g_fd = open(g_cur, O_WRONLY | O_CREAT | O_TRUNC | O_APPEND, 0666);
    g_file_size = 0;
    if (g_fd >= 0) {
        /* what was logged before the file was open */
        static char early[FLANLOG_RING];
        size_t n = ring_copy_locked(early, sizeof early);
        if (n > FLANLOG_FILE_CAP / 2) n = FLANLOG_FILE_CAP / 2;
        write_all(g_fd, early, n);
        g_file_size = n;
    }
    pthread_mutex_unlock(&g_mtx);
}

void flanlog_stop(void) {
    static const char line[] = "--- Flan Saves stopped ---\n";
    flanlog_write(line, sizeof line - 1);
    pthread_mutex_lock(&g_mtx);
    if (g_fd >= 0) fsync(g_fd);
    pthread_mutex_unlock(&g_mtx);
}

void flanlog_context(const char *text) {
    size_t i = 0;
    for (; text && text[i] && i < sizeof g_ctx - 1; i++) g_ctx[i] = text[i];
    g_ctx[i] = 0;
}

/* ── crash: only async-signal-safe calls ── */
static size_t put_text(char *b, size_t at, size_t cap, const char *s) {
    while (*s && at < cap - 1) b[at++] = *s++;
    return at;
}
static size_t put_num(char *b, size_t at, size_t cap, unsigned long long v, int base) {
    char tmp[24];
    int n = 0;
    do { int d = (int)(v % (unsigned)base); tmp[n++] = (char)(d < 10 ? '0' + d : 'a' + d - 10); v /= (unsigned)base; } while (v && n < 24);
    while (n && at < cap - 1) b[at++] = tmp[--n];
    return at;
}

static void on_crash(int sig, siginfo_t *info, void *uc) {
    (void)uc;
    char b[900];
    size_t at = 0;
    const char *name = sig == SIGSEGV ? "SIGSEGV (bad memory access)" : sig == SIGBUS ? "SIGBUS (bad memory access)"
                     : sig == SIGILL ? "SIGILL (bad instruction)" : sig == SIGFPE ? "SIGFPE (arithmetic error)"
                     : sig == SIGABRT ? "SIGABRT (abort)" : "a signal";
    at = put_text(b, at, sizeof b, "\n*** Flan Saves crashed: ");
    at = put_text(b, at, sizeof b, name);
    at = put_text(b, at, sizeof b, " at address 0x");
    at = put_num(b, at, sizeof b, (unsigned long long)(uintptr_t)(info ? info->si_addr : 0), 16);
    at = put_text(b, at, sizeof b, "; doing: ");
    char ctx[sizeof g_ctx];
    size_t i = 0;
    for (; i < sizeof ctx - 1 && g_ctx[i]; i++) ctx[i] = g_ctx[i];
    ctx[i] = 0;
    at = put_text(b, at, sizeof b, ctx[0] ? ctx : "nothing (idle)");
    at = put_text(b, at, sizeof b, " ***\n");
    if (g_fd >= 0) { write_all(g_fd, b, at); fsync(g_fd); }
    ring_put(b, at);
    signal(sig, SIG_DFL);
    raise(sig);
}

void flanlog_crash_handlers(void) {
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_sigaction = on_crash;
    sa.sa_flags = SA_SIGINFO | SA_RESETHAND;
    sigemptyset(&sa.sa_mask);
    const int sigs[] = {SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT};
    for (size_t i = 0; i < sizeof sigs / sizeof sigs[0]; i++) sigaction(sigs[i], &sa, NULL);
}

/* ── redaction ── */
static int word_char(const char *start, const char *p) {
    if (p < start) return 0;
    if (*p == 'x' && p > start && p[-1] == '0') return 0; /* 0x before a number */
    return isalnum((unsigned char)*p);                     /* _ ends a word: an id in acct_<id> is still found */
}

static size_t emit(char *out, size_t at, size_t cap, const char *s, size_t n) {
    while (n-- && at < cap - 1) out[at++] = *s++;
    return at;
}

size_t flanlog_redact(const char *in, size_t len, char *out, size_t cap, const flanlog_sub *subs, int nsubs) {
    if (!cap) return 0;
    size_t at = 0;
    const char *p = in, *end = in + len;
    while (p < end && at < cap - 1) {
        int prev_word = word_char(in, p - 1);
        if (!prev_word) {
            int done = 0;
            for (int k = 0; k < nsubs && !done; k++) {
                size_t fl = strlen(subs[k].from);
                if (fl < 2 || (size_t)(end - p) < fl || strncasecmp(p, subs[k].from, fl)) continue;
                if (p + fl < end && isalnum((unsigned char)p[fl])) continue;
                at = emit(out, at, cap, subs[k].to, strlen(subs[k].to));
                p += fl;
                done = 1;
            }
            if (done) continue;
            /* IPv4 */
            if (isdigit((unsigned char)*p) && !(p - in >= 2 && p[-1] == '.' && isdigit((unsigned char)p[-2]))) {
                const char *q = p;
                int parts = 0, ok = 1;
                while (parts < 4 && ok) {
                    int d = 0, v = 0;
                    while (q < end && isdigit((unsigned char)*q) && d < 4) { v = v * 10 + (*q - '0'); q++; d++; }
                    if (!d || v > 255) ok = 0;
                    parts++;
                    if (parts < 4) { if (q < end && *q == '.') q++; else ok = 0; }
                }
                /* a . after it only when a sentence ends there, not a fifth number */
                if (ok && parts == 4 && !(q < end && (isalnum((unsigned char)*q) ||
                                                     (*q == '.' && q + 1 < end && isdigit((unsigned char)q[1]))))) {
                    size_t n = (size_t)(q - p);
                    if ((n == 9 && !strncmp(p, "127.0.0.1", 9)) || (n == 7 && !strncmp(p, "0.0.0.0", 7))) {
                        at = emit(out, at, cap, p, n);
                    } else {
                        at = emit(out, at, cap, "<ip>", 4);
                    }
                    p = q;
                    continue;
                }
            }
            /* hex runs of 15, 16 or 32 digits */
            if (isxdigit((unsigned char)*p)) {
                const char *q = p;
                while (q < end && isxdigit((unsigned char)*q)) q++;
                size_t n = (size_t)(q - p);
                int digit = 0;
                for (const char *r = p; r < q; r++) digit |= isdigit((unsigned char)*r) != 0;
                if ((n == 15 || n == 16 || n == 32) && digit && !(q < end && isalnum((unsigned char)*q))) {
                    at = emit(out, at, cap, "<id>", 4);
                    p = q;
                    continue;
                }
            }
        }
        /* e-mail: the word before @ is already written; drop it back */
        if (*p == '@' && p > in && word_char(in, p - 1)) {
            const char *q = p + 1;
            int dot = 0;
            while (q < end && (isalnum((unsigned char)*q) || *q == '.' || *q == '-' || *q == '_')) { dot |= *q == '.'; q++; }
            if (dot && q > p + 3) {
                while (at > 0 && (isalnum((unsigned char)out[at - 1]) || out[at - 1] == '.' || out[at - 1] == '_' ||
                                  out[at - 1] == '-' || out[at - 1] == '+')) at--;
                at = emit(out, at, cap, "<email>", 7);
                p = q;
                continue;
            }
        }
        out[at++] = *p++;
    }
    out[at] = 0;
    return at;
}
