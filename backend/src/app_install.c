/* The Flan Saves app inside this payload: see app_install.h. */
#include <dirent.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "app_install.h"

#define APP_TITLE "PPSA99801"
#define APP_ROOT "/data/homebrew/PPSA99801"
#define APP_MARK APP_ROOT "/assets/flan-saves.version"

/* the app's folder as an uncompressed ustar archive (build.sh: app_tar.S); empty in a build without the app */
extern const unsigned char flan_app_tar[];
extern const unsigned char flan_app_tar_end[];

static int write_all(int fd, const unsigned char *d, size_t n) {
    while (n) {
        ssize_t w = write(fd, d, n);
        if (w <= 0) return -1;
        d += w;
        n -= (size_t)w;
    }
    return 0;
}

static void make_parents(const char *path) {
    char b[512];
    snprintf(b, sizeof b, "%s", path);
    for (char *p = b + 1; *p; p++) {
        if (*p != '/') continue;
        *p = 0;
        mkdir(b, 0777);
        chmod(b, 0777);
        *p = '/';
    }
}

static int store(const char *rel, const unsigned char *d, size_t n) {
    if (!rel[0] || strstr(rel, "..")) return -1;
    char path[512];
    snprintf(path, sizeof path, "%s/%s", APP_ROOT, rel);
    make_parents(path);
    int fd = open(path, O_CREAT | O_WRONLY | O_TRUNC, 0777);
    if (fd < 0) return -1;
    int rc = write_all(fd, d, n);
    close(fd);
    chmod(path, 0777);
    return rc;
}

/* the console's own UI sound clips (VAG) out of the shell's resource pack, into APP_ROOT/sounds */
static int copy_system_sounds(void) {
    static const char *const NAMES[] = {"psfx_focus_move", "psfx_enter", "psfx_cancel", "psfx_switch_on", "psfx_switch_off",
                                        "psfx_error", "psfx_open_option", "psfx_close_optio", "psfx_open_dialog", "psfx_yes_in_dial",
                                        "psfx_no_in_dialo", "psfx_change_pane", "psfx_cannot_move", "psfx_informative"};
    enum { N = sizeof NAMES / sizeof NAMES[0] };
    FILE *in = fopen("/system_ex/vsh_asset/Sce.PlayStation.PUI_UI3.rco", "rb");
    if (!in) return 0;
    fseek(in, 0, SEEK_END);
    long len = ftell(in);
    fseek(in, 0, SEEK_SET);
    unsigned char *d = len > 0 ? malloc((size_t)len) : NULL;
    if (!d || fread(d, 1, (size_t)len, in) != (size_t)len) { fclose(in); free(d); return 0; }
    fclose(in);
    mkdir(APP_ROOT "/sounds", 0777);
    chmod(APP_ROOT "/sounds", 0777);
    int done[N] = {0}, written = 0;
    for (long i = 0; i + 48 <= len && written < N; i++) {
        if (memcmp(d + i, "VAGp", 4)) continue;
        char name[17] = {0};
        memcpy(name, d + i + 32, 16);
        for (int c = 0; c < N; c++) {
            if (done[c] || strcmp(name, NAMES[c])) continue;
            done[c] = 1;                                   /* the first is the sound; later ones are haptics */
            unsigned size = (unsigned)d[i + 12] << 24 | (unsigned)d[i + 13] << 16 | (unsigned)d[i + 14] << 8 | d[i + 15];
            long total = (long)size + 48;
            if (i + total > len) break;
            char path[320];
            snprintf(path, sizeof path, "%s/sounds/%s.vag", APP_ROOT, NAMES[c]);
            int fd = open(path, O_CREAT | O_WRONLY | O_TRUNC, 0666);
            if (fd >= 0) {
                if (write_all(fd, d + i, (size_t)total) == 0) written++;
                close(fd);
                chmod(path, 0666);
            }
            break;
        }
    }
    free(d);
    return written;
}

/* the app, when it is running: closed so the next start uses the new files */
static void close_running_app(void) {
    void *h = dlopen("libSceSystemService.sprx", RTLD_LAZY);
    if (!h) return;
    int (*init)(void) = (int (*)(void))dlsym(h, "sceLncUtilInitialize");
    int (*running)(void) = (int (*)(void))dlsym(h, "sceLncUtilGetAppIdOfRunningBigApp");
    int (*title)(unsigned, char *) = (int (*)(unsigned, char *))dlsym(h, "sceLncUtilGetAppTitleId");
    int (*kill_app)(unsigned) = (int (*)(unsigned))dlsym(h, "sceLncUtilKillApp");
    if (!init || !running || !title || !kill_app) return;
    init();
    int id = running();
    if (id < 0) return;
    char t[32] = {0};
    title((unsigned)id, t);
    if (!strcmp(t, APP_TITLE)) {
        kill_app((unsigned)id);
        sleep(3);
    }
}

static int installed_version(char *out, size_t cap) {
    struct stat st;
    out[0] = 0;
    if (stat(APP_ROOT "/eboot.bin", &st) != 0) return 0;
    FILE *f = fopen(APP_MARK, "r");
    if (!f) return 1;                                       /* there, from an installer without the mark */
    if (!fgets(out, (int)cap, f)) out[0] = 0;
    fclose(f);
    char *nl = strpbrk(out, "\r\n");
    if (nl) *nl = 0;
    return 1;
}

int flan_app_install(const char *version, char *msg, size_t cap) {
    size_t used = (size_t)(flan_app_tar_end - flan_app_tar);
    msg[0] = 0;
    if (used < 1024) return 0;
    char have[64];
    int there = installed_version(have, sizeof have);
    if (there && !strcmp(have, version)) return 0;
    close_running_app();
    mkdir("/data/homebrew", 0777);
    chmod("/data/homebrew", 0777);
    mkdir(APP_ROOT, 0777);
    chmod(APP_ROOT, 0777);
    const unsigned char *p = flan_app_tar, *end = flan_app_tar + used;
    int files = 0, bad = 0;
    while (p + 512 <= end) {
        char name[101] = {0}, size_text[13] = {0};
        memcpy(name, p, 100);
        if (!name[0]) break;
        memcpy(size_text, p + 124, 12);
        size_t size = strtoul(size_text, NULL, 8);
        char type = (char)p[156];
        const unsigned char *data = p + 512;
        if (data + size > end) { bad = 1; break; }
        const char *rel = !strncmp(name, APP_TITLE "/", 10) ? name + 10 : name;
        if (rel[0]) {
            if (type == '5') {
                char path[512];
                snprintf(path, sizeof path, "%s/%s", APP_ROOT, rel);
                make_parents(path);
                mkdir(path, 0777);
                chmod(path, 0777);
            } else if (type == '0' || type == 0) {
                if (store(rel, data, size) == 0) files++;
                else bad = 1;
            }
        }
        p = data + (size + 511) / 512 * 512;
    }
    if (bad || !files) {
        snprintf(msg, cap, "the app couldn't be written to %s", APP_ROOT);
        return -1;
    }
    FILE *f = fopen(APP_MARK, "w");
    if (f) { fprintf(f, "%s\n", version); fclose(f); chmod(APP_MARK, 0666); }
    chmod(APP_ROOT, 0777);
    int sounds = copy_system_sounds();
    snprintf(msg, cap, "%d files, %d UI sounds", files, sounds);
    return there ? 2 : 1;
}

/* ---------------------------------------------------------------- the data folder */
static int copy_file(const char *from, const char *to) {
    FILE *in = fopen(from, "rb");
    if (!in) return -1;
    FILE *out = fopen(to, "wb");
    if (!out) { fclose(in); return -1; }
    char b[16384];
    size_t n;
    int rc = 0;
    while ((n = fread(b, 1, sizeof b, in)) > 0) if (fwrite(b, 1, n, out) != n) { rc = -1; break; }
    fclose(in);
    if (fclose(out) != 0) rc = -1;
    return rc;
}

void flan_data_migrate(void) {
    struct stat st;
    if (stat("/data/flan-saves", &st) == 0 || stat("/data/garlic", &st) != 0) return;
    mkdir("/data/flan-saves", 0777);
    mkdir("/data/flan-saves/catalogs", 0777);
    static const char *const FILES[] = {"title_names.txt", "cloud.json"};
    char a[512], b[512];
    for (size_t i = 0; i < sizeof FILES / sizeof FILES[0]; i++) {
        snprintf(a, sizeof a, "/data/garlic/%s", FILES[i]);
        snprintf(b, sizeof b, "/data/flan-saves/%s", FILES[i]);
        copy_file(a, b);
    }
    DIR *d = opendir("/data/garlic/catalogs");
    struct dirent *de;
    while (d && (de = readdir(d)) != NULL) {
        size_t l = strlen(de->d_name);
        if (de->d_name[0] == '.' || (l > 5 && !strcmp(de->d_name + l - 5, ".want"))) continue;
        snprintf(a, sizeof a, "/data/garlic/catalogs/%s", de->d_name);
        snprintf(b, sizeof b, "/data/flan-saves/catalogs/%s", de->d_name);
        copy_file(a, b);
    }
    if (d) closedir(d);
    /* the editors' backups: this payload's own, moved */
    rename("/data/garlic/game_backups", "/data/flan-saves/game_backups");
}
