/*
 * Flan Saves for PS5: the save service (mount, decrypt, edit, re-encrypt) with its web UI on port 8082, and the
 * installer of the Flan Saves app.
 * Based on garlic-savemgr by earthonion (GPL-3.0).
 */

 #include <stdio.h>
 #include <stdlib.h>
 #include <string.h>
 #include <stdarg.h>
 #include <unistd.h>
 #include <fcntl.h>
 #include <errno.h>
 #include <ctype.h>
 #include <dirent.h>
 #include <signal.h>
 #include <time.h>
 #include <sys/stat.h>
 #include <sys/mount.h>
 #include <stdatomic.h>
 #include <sys/socket.h>
 #include <sys/ioctl.h>
 #include <sys/sysctl.h>
 #include <netinet/in.h>
 #include <netinet/tcp.h>
 #include <arpa/inet.h>
 #include <netdb.h>
 #include <sys/select.h>
 #include <dlfcn.h>
 #include <pthread.h>

 #include <ps5/kernel.h>
 #include "sqlite3.h"
 #include "CMP/ps5param.h"
 #include "CMP/pfs_rebuild.h"
 #include "CMP/lifecycle.h"
 #include "CMP/accounts.h"
 #include "CMP/native_key.h"
 #include "sfo_account.h"
 #include "CMP/chives.h"
 #include "CMP/metadata_layout.h"
 #include "CMP/key_capture.h"
 #include "CMP/save_usage.h"
 #include "CMP/upload_io.h"
 #include "CMP/transfer_control.h"
 #include "CMP/pfs_diagnostics.h"
 #include "CMP/instance_control.h"
 #include "CMP/second_layer.h"
 #include "CMP/gta6_save.h"
#include "CMP/ron_save.h"
#include "CMP/dd2_save.h"
#include "CMP/universal.h"
#include "CMP/uv_hash.h"
#include "CMP/ue_catalog.h"
#include "CMP/ac6_save.h"
#include "CMP/yotei_save.h"
#include "CMP/pc_import.h"
#include <strings.h>
#include "app_install.h"
#include "CMP/flanlog.h"
#include "miniz_tinfl.h"
#include <dirent.h>
#ifndef GARLIC_VERSION
#define GARLIC_VERSION "unversioned"
#endif

 /* ── SDK imports ────────────────────────────────────────────────── */

 int sceFsInitMountSaveDataOpt(MountOpt *opt);
 int sceFsMountSaveData(MountOpt *opt, const char *path, const char *mount, uint8_t *key);
 int sceFsInitUmountSaveDataOpt(UmountOpt *opt);
 int sceFsUmountSaveData(UmountOpt *opt, const char *mount, int handle, int ignore);

 int sceFsInitCreatePfsSaveDataOpt(CreateOpt *opt);
 int sceFsCreatePfsSaveDataImage(CreateOpt *opt, const char *path, int x, uint64_t size, uint8_t *key);
 /* sceFsCreatePprPfsSaveDataImage - loaded via dlsym at runtime */
 /* PPR creation generates/seals its own key; there is no key output argument. */
 PprCreateFn g_pprCreate = NULL;
 int sceFsUfsAllocateSaveData(int fd, uint64_t size, int flags, void *operation_control);

 int sceUserServiceInitialize(void*);
 int sceUserServiceGetForegroundUser(int *user_id);
 int sceSystemServiceGetAppIdOfRunningBigApp(void);
 void sceLncUtilGetAppTitleId(unsigned int app_id, char *title_id);

 /* Registry manager — for reading account ID */
 int sceRegMgrGetBin(int, void*, size_t);
 int sceRegMgrGetStr(int, char*, size_t);
 int sceRegMgrGetInt(int, int*);
 int sceUserServiceGetUserName(int, char*, size_t);

 typedef struct { char unused[45]; char message[3075]; } notify_request_t;
 int sceKernelSendNotificationRequest(int, notify_request_t*, size_t, int);

 /* OpenPsId — 16-byte device-unique identifier used in PARAMS HMAC */
 typedef struct { uint8_t id[16]; } SceKernelOpenPsId;
 int sceKernelGetOpenPsId(SceKernelOpenPsId *id);
 int sceKernelGetOpenPsIdForSystem(SceKernelOpenPsId *id);

 int sceNetInit(void);
 int sceNetPoolCreate(const char *name, int size, int flags);

 /* ── Constants ──────────────────────────────────────────────────── */
 #define PORT            8082
 #define INSTANCE_HANDOVER_WAIT_MS (120u * 1000u)
 #define MOUNT_BASE      "/data/save_mnt"
 #define BUF_SIZE        (512 * 1024)
 #define MAX_REQ         8192
 #define MAX_PATH_LEN    1024
 #define CLOUD_CONFIG_PATH "/data/flan-saves/cloud.json"
 #define CLOUD_QUEUE_DIR "/data/flan-saves/cloud_queue"
 /* Install Everything from a Computer: the backup the computer sent (.zip while it comes in), unpacked into save
  * folders the save list reads like a USB drive's PS5/FLAN-SAVES; cleared once installed */
 #define PC_IMPORT_DIR   "/data/flan-saves/from-computer"
 #define PC_IMPORT_ZIP   "/data/flan-saves/from-computer.zip"
 #define BACKUP_TMP_DIR "/data/flan-saves/tmp"
 #define BACKUP_DEFAULT_LOCAL_DIR "/data/flan-saves/backups"
 #define BACKUP_DEFAULT_USB_DIR "/mnt/usb0/flan-saves-backups"
 #define CLOUD_MAX_TITLES 64

 /* Mutex for state-mutating operations (mount/unmount/scan) */
 pthread_mutex_t g_mtx = PTHREAD_MUTEX_INITIALIZER;
 garlic_transfer_control_t g_transfer = GARLIC_TRANSFER_INITIALIZER;
 /* CMP shutdown state and pause helpers: CMP/lifecycle.c. */

 /* Separate mutex for cloud job/status state */
 static pthread_mutex_t g_cloud_mtx = PTHREAD_MUTEX_INITIALIZER;

 /* The log (CMP/flanlog.c): the newest lines in memory and a capped file in /data/flan-saves/logs. Every printf in
  * this file goes to it too. */
 void logprintf(const char *fmt, ...) {
     char tmp[2048] = {0};
     va_list ap;
     va_start(ap, fmt);
     int n = vsnprintf(tmp, sizeof(tmp), fmt, ap);
     va_end(ap);
     if (n <= 0) return;
     if ((size_t)n >= sizeof(tmp)) { n = (int)sizeof(tmp) - 1; tmp[n - 1] = '\n'; }   /* cut lines still end their line */
     fputs(tmp, stdout);
     flanlog_write(tmp, (size_t)n);
 }
 #define printf(...) logprintf(__VA_ARGS__)

 /* ── Save entry ─────────────────────────────────────────────────── */
 typedef struct {
     char path[MAX_PATH_LEN];     /* full path to save image file */
     char title_id[32];           /* e.g. PPSA01234 */
     char save_name[256];         /* save file name (varies per game) */
     char dir_name[256];          /* for mount point naming */
     char user_id[16];            /* hex user id e.g. "10000000" */
     int is_ps4;                  /* 1 if PS4 save (byte 0x0 == 0x01) */
     int is_backup;               /* 1 if backup save (sdimg_sce_bu_) */
     int is_usb;                  /* 1 if save is on USB */
     char owner[16];              /* a USB export: the user it was exported from (its info.txt), "" when not known */
 } save_entry_t;

 static save_entry_t *g_saves = NULL;
 static int g_save_count = 0;
 static int g_save_cap = 0;

 static save_entry_t *save_alloc(void) {
     if (g_save_count >= g_save_cap) {
         int newcap = g_save_cap ? g_save_cap * 2 : 64;
         save_entry_t *p = realloc(g_saves, newcap * sizeof(save_entry_t));
         if (!p) return NULL;
         g_saves = p;
         g_save_cap = newcap;
     }
     save_entry_t *s = &g_saves[g_save_count++];
     memset(s, 0, sizeof *s);
     return s;
 }
 char g_mounted_path[MAX_PATH_LEN] = {0};
 char g_mount_point[MAX_PATH_LEN] = {0};
 int g_mounted = 0;
 static int g_mounted_idx = -1;
 static int g_mount_discard_changes = 0;
 static char g_mount_error[512] = {0};
 char g_local_copy[MAX_PATH_LEN] = {0};
 static uint8_t g_sealed_key[96] = {0};
 static int g_enc_ps4 = 0;
 static char g_encrypted_name[256] = {0};
 int g_owner_mount_active = 0;
 static int g_image_fresh = 0;

 /* Protected PS5PARAM cache and validation live in CMP/ps5param.c. */
 /* the save a kept copy (mount_copy keep=1) was made from: a copy never goes back over it unchanged */
 static char g_copy_src[MAX_PATH_LEN];

 /* the first USB drive Flan Saves can write to (/mnt/usbN), or -1 */
 static int writable_usb(void) {
     for (int u = 0; u < 8; u++) {
         char m[32], probe[48];
         struct stat ust;
         snprintf(m, sizeof(m), "/mnt/usb%d", u);
         if (stat(m, &ust) != 0 || !S_ISDIR(ust.st_mode)) continue;
         snprintf(probe, sizeof(probe), "/mnt/usb%d/.flan-probe", u);
         int fd = open(probe, O_CREAT | O_WRONLY | O_TRUNC, 0644);
         if (fd >= 0) { close(fd); unlink(probe); return u; }
     }
     return -1;
 }

 /* ── Server-side editor buffer ─────────────────────────────────── */
 static char g_ed_image[MAX_PATH_LEN];
 static char  g_ed_name[512] = {0};   /* file path relative to mount */
 static char *g_ed_buf = NULL;        /* file contents in memory */
 static size_t g_ed_size = 0;         /* buffer size */
 static int   g_ed_dirty = 0;        /* has unsaved edits */

 /* ── Title name lookup from app.db ──────────────────────────────── */
 typedef struct {
     char title_id[32];
     char title_name[256];
 } title_entry_t;

 static title_entry_t *g_titles = NULL;
 static int g_title_count = 0;
 static int g_title_cap = 0;
 static void lt_remember(const char *tid, const char *name);

 static void load_app_db(void) {
     const char *db_path = "/system_data/priv/mms/app.db";
     sqlite3 *db = NULL;
     if (sqlite3_open_v2(db_path, &db, SQLITE_OPEN_READONLY, NULL) != SQLITE_OK) {
         printf("[Flan Saves] Cannot open app.db: %s\n", sqlite3_errmsg(db));
         if (db) sqlite3_close(db);
         return;
     }
     sqlite3_stmt *stmt = NULL;
     const char *sql = "SELECT titleId, titleName FROM tbl_contentinfo WHERE titleName IS NOT NULL";
     if (sqlite3_prepare_v2(db, sql, -1, &stmt, NULL) != SQLITE_OK) {
         printf("[Flan Saves] SQL error: %s\n", sqlite3_errmsg(db));
         sqlite3_close(db);
         return;
     }
     while (sqlite3_step(stmt) == SQLITE_ROW) {
         const char *tid = (const char *)sqlite3_column_text(stmt, 0);
         const char *tname = (const char *)sqlite3_column_text(stmt, 1);
         if (!tid || !tname) continue;
         if (g_title_count >= g_title_cap) {
             int newcap = g_title_cap ? g_title_cap * 2 : 64;
             title_entry_t *p = realloc(g_titles, newcap * sizeof(title_entry_t));
             if (!p) break;
             g_titles = p;
             g_title_cap = newcap;
         }
         title_entry_t *t = &g_titles[g_title_count++];
         strncpy(t->title_id, tid, sizeof(t->title_id) - 1);
         strncpy(t->title_name, tname, sizeof(t->title_name) - 1);
         lt_remember(t->title_id, t->title_name);       /* so its saves keep the name once the game is deleted */
     }
     sqlite3_finalize(stmt);
     sqlite3_close(db);
     printf("[Flan Saves] Loaded %d title names from app.db\n", g_title_count);
 }

 static const char *lookup_title(const char *title_id) {
     for (int i = 0; i < g_title_count; i++) {
         if (strcmp(g_titles[i].title_id, title_id) == 0)
             return g_titles[i].title_name;
     }
     return NULL;
 }

 /* ── Names for titles app.db doesn't know (a save of a game that isn't installed, an imported PS4 save): learned
  *    from the saves' own param.sfo and the system's save database, kept in /data/flan-saves/title_names.txt ── */
 #define LT_MAX 512
 static struct { char tid[16]; char name[128]; } g_lt[LT_MAX];
 static int g_nlt = -1;                               /* -1: not read yet */
 static pthread_mutex_t g_lt_mtx = PTHREAD_MUTEX_INITIALIZER;

 static void lt_load_locked(void) {
     g_nlt = 0;
     FILE *f = fopen("/data/flan-saves/title_names.txt", "r");
     if (!f) return;
     char line[200];
     while (g_nlt < LT_MAX && fgets(line, sizeof(line), f)) {
         char *tab = strchr(line, '\t');
         if (!tab) continue;
         *tab = 0;
         char *nl = strpbrk(tab + 1, "\r\n");
         if (nl) *nl = 0;
         if (!line[0] || !tab[1]) continue;
         snprintf(g_lt[g_nlt].tid, sizeof(g_lt[0].tid), "%s", line);
         snprintf(g_lt[g_nlt].name, sizeof(g_lt[0].name), "%s", tab + 1);
         g_nlt++;
     }
     fclose(f);
 }

 /* what some games call every save ("Save Data"): not the game's name */
 static int lt_generic(const char *name) {
     static const char *const G[] = {"save data", "savedata", "saved data", "save", "saves", "game data", "system data",
                                     "data", "autosave", "auto save", "save file", "user data", "profile"};
     char low[64];
     size_t w = 0;
     for (const char *c = name; c && *c && w + 1 < sizeof(low); c++) low[w++] = (char)(*c >= 'A' && *c <= 'Z' ? *c + 32 : *c);
     while (w && low[w - 1] == ' ') w--;
     low[w] = 0;
     for (size_t i = 0; i < sizeof G / sizeof G[0]; i++) if (!strcmp(low, G[i])) return 1;
     return 0;
 }

 static const char *lt_get(const char *tid) {
     const char *r = NULL;
     pthread_mutex_lock(&g_lt_mtx);
     if (g_nlt < 0) lt_load_locked();
     for (int i = 0; i < g_nlt; i++) if (!strcmp(g_lt[i].tid, tid) && !lt_generic(g_lt[i].name)) r = g_lt[i].name;   /* the latest */
     pthread_mutex_unlock(&g_lt_mtx);
     return r;
 }

 /* a name learned for tid; written down once (app.db's names always come first) */
 static void lt_put(const char *tid, const char *name) {
     if (!tid || !tid[0] || !name || !name[0] || lookup_title(tid) || lt_generic(name)) return;
     char clean[128];
     size_t w = 0;
     for (const char *c = name; *c && w + 1 < sizeof(clean); c++) clean[w++] = (*c == '\t' || *c == '\n' || *c == '\r') ? ' ' : *c;
     clean[w] = 0;
     while (w && clean[w - 1] == ' ') clean[--w] = 0;
     if (!clean[0]) return;
     pthread_mutex_lock(&g_lt_mtx);
     if (g_nlt < 0) lt_load_locked();
     int have = 0;
     for (int i = 0; i < g_nlt && !have; i++) have = !strcmp(g_lt[i].tid, tid) && !lt_generic(g_lt[i].name);
     if (!have && g_nlt < LT_MAX) {
         snprintf(g_lt[g_nlt].tid, sizeof(g_lt[0].tid), "%s", tid);
         snprintf(g_lt[g_nlt].name, sizeof(g_lt[0].name), "%s", clean);
         g_nlt++;
         mkdir("/data/flan-saves", 0777);
         FILE *f = fopen("/data/flan-saves/title_names.txt", "a");
         if (f) { fprintf(f, "%s\t%s\n", tid, clean); fclose(f); }
     }
     pthread_mutex_unlock(&g_lt_mtx);
 }

 /* a name app.db gives an installed game, written down for when the game is deleted (its saves stay, app.db forgets
  * it). Only game title ids (4 letters, 5 digits; not the system's NPXS apps), once per name. */
 static void lt_remember(const char *tid, const char *name) {
     if (!tid || strlen(tid) != 9 || !strncmp(tid, "NPXS", 4) || !name || !name[0] || lt_generic(name)) return;
     for (int i = 0; i < 9; i++) if (i < 4 ? (tid[i] < 'A' || tid[i] > 'Z') : (tid[i] < '0' || tid[i] > '9')) return;
     char clean[128];
     size_t w = 0;
     for (const char *c = name; *c && w + 1 < sizeof(clean); c++) clean[w++] = (*c == '\t' || *c == '\n' || *c == '\r') ? ' ' : *c;
     clean[w] = 0;
     while (w && clean[w - 1] == ' ') clean[--w] = 0;
     if (!clean[0]) return;
     pthread_mutex_lock(&g_lt_mtx);
     if (g_nlt < 0) lt_load_locked();
     int at = -1;
     for (int i = 0; i < g_nlt; i++) if (!strcmp(g_lt[i].tid, tid)) at = i;      /* the latest, as lt_get reads it */
     if ((at < 0 || strcmp(g_lt[at].name, clean)) && g_nlt < LT_MAX) {
         snprintf(g_lt[g_nlt].tid, sizeof(g_lt[0].tid), "%s", tid);
         snprintf(g_lt[g_nlt].name, sizeof(g_lt[0].name), "%s", clean);
         g_nlt++;
         mkdir("/data/flan-saves", 0777);
         FILE *f = fopen("/data/flan-saves/title_names.txt", "a");
         if (f) { fprintf(f, "%s\t%s\n", tid, clean); fclose(f); }
     }
     pthread_mutex_unlock(&g_lt_mtx);
 }

 /* games Flan Saves edits, named even when the game was deleted before this version wrote its name down, and games
  * whose saves don't carry their name (their save title is "Save Data") */
 static const struct { const char *tid, *name; } KNOWN_TITLES[] = {
     {"PPSA02269", "Armored Core VI Fires of Rubicon"}, {"PPSA06774", "Armored Core VI Fires of Rubicon"},
     {"PPSA18605", "Ready Or Not"}, {"PPSA09663", "Dragon's Dogma 2"},
     {"PPSA01547", "Grand Theft Auto VI"}, {"PPSA29660", "Grand Theft Auto VI"}, {"PPSA38500", "Grand Theft Auto VI"},
 };

 /* ── Every PS4 and PS5 game's name: titles.pak (save-editor/tools/make_titles.py, from the PlayStation Store's
  *    list), shipped next to the app. One name per Title ID, the same whether the game is installed or not. ── */
 static unsigned char *g_tp = NULL;                  /* the whole file */
 static unsigned g_tp_count = 0, g_tp_pool = 0;
 static int g_tp_tried = 0;
 static pthread_mutex_t g_tp_mtx = PTHREAD_MUTEX_INITIALIZER;

 static unsigned tp_u32(const unsigned char *p) { return p[0] | p[1] << 8 | p[2] << 16 | (unsigned)p[3] << 24; }

 static void tp_load_locked(void) {
     g_tp_tried = 1;
     FILE *f = fopen("/data/homebrew/PPSA99801/titles.pak", "rb");
     if (!f) return;
     unsigned char h[16];
     long size = -1;
     if (fread(h, 1, 16, f) == 16 && !memcmp(h, "FLTP", 4) && tp_u32(h + 4) == 1 && fseek(f, 0, SEEK_END) == 0) size = ftell(f);
     unsigned count = tp_u32(h + 8), pool = tp_u32(h + 12);
     if (size < 16 || count > 1000000 || pool > (64u << 20) || (unsigned long)size != 16ul + 12ul * count + pool) { fclose(f); return; }
     unsigned char *b = malloc((size_t)size + 1);
     if (b && fseek(f, 0, SEEK_SET) == 0 && fread(b, 1, (size_t)size, f) == (size_t)size) {
         b[size] = 0;
         g_tp = b;
         g_tp_count = count;
         g_tp_pool = pool;
         logprintf("[Flan Saves] %u game names\n", count);
     } else free(b);
     fclose(f);
 }

 /* the game's name for a Title ID ("PPSA01547", "CUSA00419"), NULL when the list hasn't got it */
 static const char *tp_name(const char *tid) {
     if (!tid || strlen(tid) < 9) return NULL;
     unsigned prefix = !strncmp(tid, "CUSA", 4) ? 0 : !strncmp(tid, "PPSA", 4) ? 1 : 2, number = 0;
     if (prefix > 1) return NULL;
     for (int i = 4; i < 9; i++) { if (tid[i] < '0' || tid[i] > '9') return NULL; number = number * 10 + (unsigned)(tid[i] - '0'); }
     const unsigned key = prefix << 20 | number;
     pthread_mutex_lock(&g_tp_mtx);
     if (!g_tp_tried) tp_load_locked();
     pthread_mutex_unlock(&g_tp_mtx);
     if (!g_tp) return NULL;
     unsigned lo = 0, hi = g_tp_count;
     while (lo < hi) {
         unsigned mid = (lo + hi) / 2;
         if (tp_u32(g_tp + 16 + 12 * mid) < key) lo = mid + 1; else hi = mid;
     }
     if (lo >= g_tp_count || tp_u32(g_tp + 16 + 12 * lo) != key) return NULL;
     unsigned off = tp_u32(g_tp + 16 + 12 * lo + 8) >> 8;
     if (off >= g_tp_pool) return NULL;
     const char *n = (const char *)g_tp + 16 + 12 * g_tp_count + off;
     return n[0] ? n : NULL;
 }

 static const char *title_name_for(const char *tid) {
     const char *t = tp_name(tid);                   /* the standard name first */
     if (t) return t;
     t = lookup_title(tid);
     if (t && *t) return t;
     t = lt_get(tid);
     if (t && *t) return t;
     for (size_t i = 0; tid && i < sizeof KNOWN_TITLES / sizeof KNOWN_TITLES[0]; i++) if (!strcmp(KNOWN_TITLES[i].tid, tid)) return KNOWN_TITLES[i].name;
     return NULL;
 }

 /* the system's save database of a user: the title each game gave its saves, for games app.db doesn't name */
 static void lt_learn_savedata(const char *uid_hex) {
     const char *db_types[] = {"savedata_prospero", "savedata"};
     for (int dt = 0; dt < 2; dt++) {
         char db_path[MAX_PATH_LEN];
         snprintf(db_path, sizeof(db_path), "/system_data/%s/%s/db/user/savedata.db", db_types[dt], uid_hex);
         sqlite3 *db = NULL;
         if (sqlite3_open_v2(db_path, &db, SQLITE_OPEN_READONLY, NULL) != SQLITE_OK) { if (db) sqlite3_close(db); continue; }
         sqlite3_stmt *st = NULL;
         if (sqlite3_prepare_v2(db, "SELECT title_id, main_title FROM savedata WHERE main_title IS NOT NULL AND main_title != ''", -1, &st, NULL) == SQLITE_OK) {
             while (sqlite3_step(st) == SQLITE_ROW) {
                 const char *tid = (const char *)sqlite3_column_text(st, 0);
                 const char *mt = (const char *)sqlite3_column_text(st, 1);
                 if (tid && mt && !lookup_title(tid) && !lt_get(tid)) lt_put(tid, mt);
             }
         }
         if (st) sqlite3_finalize(st);
         sqlite3_close(db);
     }
 }

 /* ── Users: name and Account ID ─────────────────────────────────── */
 /* The registry keeps up to 16 profiles: each one's user ID, name and PSN Account ID. */
 #define REG_USER_ID(i)   (125829376 + (i) * 65536)
 #define REG_USER_NAME(i) (125829632 + (i) * 65536)
 #define REG_USER_AID(i)  (125830400 + (i) * 65536)

 /* A user's name and PSN Account ID: username.dat (written once the user has signed in on the console), the user
  * service, and the registry's profile with that user ID (or, when the registry has no user IDs, that name).
  * *aid is 0 for a user not signed in to PSN. 0 = the user's profile was found, 2 = found but its Account ID couldn't
  * be read, 1 = only a name, -1 = nothing. */
 static int user_profile(const char *uid_hex, char name[17], uint64_t *aid) {
     char upath[MAX_PATH_LEN];
     memset(name, 0, 17);
     *aid = 0;
     snprintf(upath, sizeof(upath), "/user/home/%s/username.dat", uid_hex);
     int fd = open(upath, O_RDONLY);
     if (fd >= 0) {
         if (read(fd, name, 16) < 0) name[0] = 0;
         name[16] = 0;
         close(fd);
     }
     char *endp = NULL;
     unsigned long uid = strtoul(uid_hex, &endp, 16);
     if (!name[0] && endp && !*endp && uid) {
         char un[32] = {0};
         if (sceUserServiceGetUserName((int)uid, un, sizeof un) == 0 && un[0]) snprintf(name, 17, "%s", un);
     }
     int slot = -1, by_name = -1, names = 0, ids = 0;
     for (int i = 0; i < 16; i++) {
         int v = 0;
         if (sceRegMgrGetInt(REG_USER_ID(i), &v) == 0 && v) {
             ids++;
             if (slot < 0 && uid && (unsigned long)(uint32_t)v == uid) slot = i;
         }
         char reg_name[32] = {0};
         if (name[0] && sceRegMgrGetStr(REG_USER_NAME(i), reg_name, sizeof(reg_name)) == 0 && reg_name[0] &&
             !strcmp(name, reg_name)) { if (by_name < 0) by_name = i; names++; }
     }
     /* by name only when the registry keeps no user IDs: otherwise a same-named profile could be someone else's */
     if (slot < 0 && names == 1 && !ids) slot = by_name;
     if (slot < 0) return name[0] ? 1 : -1;
     if (!name[0]) {
         char reg_name[32] = {0};
         if (sceRegMgrGetStr(REG_USER_NAME(slot), reg_name, sizeof(reg_name)) == 0) snprintf(name, 17, "%s", reg_name);
     }
     uint64_t a = 0;
     int aid_read = sceRegMgrGetBin(REG_USER_AID(slot), &a, sizeof(a)) == 0;
     if (aid_read) *aid = a;
     /* once per user and Account ID: this runs for every list */
     static char logged[16][48];
     char key[48];
     snprintf(key, sizeof key, "%s=%d/%llx", uid_hex, slot, (unsigned long long)*aid);
     int seen = 0, free_slot = -1;
     for (int k = 0; k < 16; k++) {
         if (!strcmp(logged[k], key)) seen = 1;
         if (!logged[k][0] && free_slot < 0) free_slot = k;
     }
     if (!seen) {
         printf("[Flan Saves] Registry: user '%s' = account %d, aid=%llx\n", name, slot + 1, (unsigned long long)*aid);
         if (free_slot >= 0) snprintf(logged[free_slot], sizeof logged[free_slot], "%s", key);
     }
     return aid_read ? 0 : 2;
 }

 /* the user's PSN Account ID: -1 when the user isn't signed in to PSN or isn't found */
 static int get_account_id_for_user(const char *uid_hex, uint64_t *account_id) {
     char name[17];
     uint64_t aid = 0;
     if (user_profile(uid_hex, name, &aid) != 0 || !aid) return -1;
     *account_id = aid;
     return 0;
 }

 /* CMP Encrypt/Resign account selection lives in CMP/accounts.c. */

 /* ── Notification ───────────────────────────────────────────────── */
 void notify(const char *fmt, ...) {
     notify_request_t req;
     memset(&req, 0, sizeof(req));
     va_list a; va_start(a, fmt);
     vsnprintf(req.message, sizeof(req.message), fmt, a);
     va_end(a);
     sceKernelSendNotificationRequest(0, &req, sizeof(req), 0);
     printf("[Flan Saves] %s\n", req.message);
 }

 /* ── Cloud backup config/status ────────────────────────────────── */
 typedef struct {
     char host[256];
     int port;
     char user[128];
     char pass[128];
     char remote_path[512];
     int use_tls;
 } cloud_ftp_config_t;

 typedef struct {
     char type[32];
     char project_id[128];
     char private_key_id[128];
     char private_key[4096];
     char client_email[256];
     char client_id[256];
     char auth_uri[256];
     char token_uri[256];
     char auth_provider_x509_cert_url[256];
     char client_x509_cert_url[512];
     char universe_domain[128];
 } cloud_service_account_t;

 typedef struct {
     char mode[32];
     char auth_mode[32];
     char folder_id[256];
     char client_id[256];
     char client_secret[256];
     char refresh_token[512];
     char access_token[2048];
     cloud_service_account_t service_account;
 } cloud_drive_config_t;

 typedef struct {
     int enabled;
     int poll_seconds;
     int settle_seconds;
     int queue_for_browser_drive;
     int decrypted;
 } cloud_auto_config_t;

 typedef struct {
     int enabled;
     char path[MAX_PATH_LEN];
 } cloud_file_target_t;

 typedef struct {
     cloud_file_target_t local;
     cloud_file_target_t usb;
     int ftp_enabled;
     int drive_enabled;
 } cloud_targets_config_t;

 typedef struct {
     int enabled;
     char provider[32];
     char watch_titles[CLOUD_MAX_TITLES][32];
     int watch_title_count;
     cloud_ftp_config_t ftp;
     cloud_drive_config_t drive;
     cloud_auto_config_t auto_backup;
     cloud_targets_config_t targets;
 } cloud_config_t;

 typedef struct {
     int running;
     int last_ok;
     int progress;
     char active[128];
     char last_error[256];
     char last_remote[512];
 } cloud_state_t;

 static cloud_state_t g_cloud_state = {0};
 static int g_net_ready = 0;
 static volatile sig_atomic_t g_resume_pending = 0;
 static volatile sig_atomic_t g_resume_signal = 0;

 static void handle_sigcont(int sig) {
     (void)sig;
     g_resume_signal = 1;
 }

 static const char *json_skip_ws(const char *p) {
     while (p && *p && isspace((unsigned char)*p)) p++;
     return p;
 }

 static const char *json_find_key(const char *json, const char *key) {
     char pat[64];
     snprintf(pat, sizeof(pat), "\"%s\"", key);
     const char *p = strstr(json, pat);
     if (!p) return NULL;
     p += strlen(pat);
     p = json_skip_ws(p);
     if (!p || *p != ':') return NULL;
     return json_skip_ws(p + 1);
 }

 static int json_parse_string(const char *p, char *out, size_t out_sz) {
     if (!p || *p != '"' || out_sz == 0) return -1;
     p++;
     size_t n = 0;
     while (*p && *p != '"') {
         char c = *p++;
         if (c == '\\' && *p) {
             c = *p++;
             if (c == 'n') c = '\n';
             else if (c == 'r') c = '\r';
             else if (c == 't') c = '\t';
         }
         if (n + 1 < out_sz) out[n++] = c;
     }
     out[n] = 0;
     return *p == '"' ? 0 : -1;
 }

 static int json_get_string(const char *json, const char *key, char *out, size_t out_sz) {
     const char *p = json_find_key(json, key);
     return json_parse_string(p, out, out_sz);
 }

 static int json_get_bool_default(const char *json, const char *key, int def) {
     const char *p = json_find_key(json, key);
     if (!p) return def;
     if (strncmp(p, "true", 4) == 0) return 1;
     if (strncmp(p, "false", 5) == 0) return 0;
     return def;
 }

 static int json_get_int_default(const char *json, const char *key, int def) {
     const char *p = json_find_key(json, key);
     if (!p) return def;
     return (int)strtol(p, NULL, 10);
 }

 static int json_get_object_string(const char *json, const char *obj, const char *key,
                                   char *out, size_t out_sz) {
     const char *p = json_find_key(json, obj);
     if (!p || *p != '{') return -1;
     return json_get_string(p, key, out, out_sz);
 }

 static int json_get_object_bool_default(const char *json, const char *obj,
                                         const char *key, int def) {
     const char *p = json_find_key(json, obj);
     if (!p || *p != '{') return def;
     return json_get_bool_default(p, key, def);
 }

 static int json_get_object_int_default(const char *json, const char *obj,
                                        const char *key, int def) {
     const char *p = json_find_key(json, obj);
     if (!p || *p != '{') return def;
     return json_get_int_default(p, key, def);
 }

 static void cloud_read_ftp_fields(const char *json, cloud_ftp_config_t *ftp) {
     if (json_get_object_string(json, "ftp", "host", ftp->host, sizeof(ftp->host)) != 0)
         json_get_string(json, "host", ftp->host, sizeof(ftp->host));
     ftp->port = json_get_object_int_default(json, "ftp", "port",
                                             json_get_int_default(json, "port", ftp->port));
     if (json_get_object_string(json, "ftp", "user", ftp->user, sizeof(ftp->user)) != 0)
         json_get_string(json, "user", ftp->user, sizeof(ftp->user));
     if (json_get_object_string(json, "ftp", "pass", ftp->pass, sizeof(ftp->pass)) != 0)
         json_get_string(json, "pass", ftp->pass, sizeof(ftp->pass));
     if (json_get_object_string(json, "ftp", "remote_path", ftp->remote_path, sizeof(ftp->remote_path)) != 0)
         json_get_string(json, "remote_path", ftp->remote_path, sizeof(ftp->remote_path));
     ftp->use_tls = json_get_object_bool_default(json, "ftp", "use_tls",
                                                 json_get_bool_default(json, "use_tls", ftp->use_tls));
 }

 static void cloud_read_drive_fields(const char *json, cloud_drive_config_t *drive) {
     if (json_get_object_string(json, "google_drive", "mode", drive->mode, sizeof(drive->mode)) != 0)
         json_get_string(json, "mode", drive->mode, sizeof(drive->mode));
     if (json_get_object_string(json, "google_drive", "auth_mode", drive->auth_mode, sizeof(drive->auth_mode)) != 0)
         json_get_string(json, "auth_mode", drive->auth_mode, sizeof(drive->auth_mode));
     if (json_get_object_string(json, "google_drive", "folder_id", drive->folder_id, sizeof(drive->folder_id)) != 0)
         json_get_string(json, "folder_id", drive->folder_id, sizeof(drive->folder_id));
     if (json_get_object_string(json, "google_drive", "client_id", drive->client_id, sizeof(drive->client_id)) != 0)
         json_get_string(json, "client_id", drive->client_id, sizeof(drive->client_id));
     if (json_get_object_string(json, "google_drive", "client_secret", drive->client_secret, sizeof(drive->client_secret)) != 0)
         json_get_string(json, "client_secret", drive->client_secret, sizeof(drive->client_secret));
     if (json_get_object_string(json, "google_drive", "refresh_token", drive->refresh_token, sizeof(drive->refresh_token)) != 0)
         json_get_string(json, "refresh_token", drive->refresh_token, sizeof(drive->refresh_token));
     if (json_get_object_string(json, "google_drive", "access_token", drive->access_token, sizeof(drive->access_token)) != 0)
         json_get_string(json, "access_token", drive->access_token, sizeof(drive->access_token));
 }

 static void cloud_read_backup_targets(const char *json, cloud_config_t *cfg) {
     const char *targets = json_find_key(json, "backup_targets");
     if (!targets || *targets != '{') {
         cfg->targets.ftp_enabled = (strcmp(cfg->provider, "ftp") == 0);
         cfg->targets.drive_enabled = (strcmp(cfg->provider, "google_drive") == 0);
         return;
     }
     cfg->targets.local.enabled = json_get_object_bool_default(targets, "local", "enabled", cfg->targets.local.enabled);
     if (json_get_object_string(targets, "local", "path", cfg->targets.local.path, sizeof(cfg->targets.local.path)) != 0 &&
         json_get_object_string(targets, "local", "folder", cfg->targets.local.path, sizeof(cfg->targets.local.path)) != 0) {
         /* Keep default local path. */
     }
     cfg->targets.usb.enabled = json_get_object_bool_default(targets, "usb", "enabled", cfg->targets.usb.enabled);
     if (json_get_object_string(targets, "usb", "path", cfg->targets.usb.path, sizeof(cfg->targets.usb.path)) != 0 &&
         json_get_object_string(targets, "usb", "folder", cfg->targets.usb.path, sizeof(cfg->targets.usb.path)) != 0) {
         /* Keep default USB path. */
     }
     cfg->targets.ftp_enabled = json_get_object_bool_default(targets, "ftp", "enabled", cfg->targets.ftp_enabled);
     cfg->targets.drive_enabled = json_get_object_bool_default(targets, "google_drive", "enabled", cfg->targets.drive_enabled);
 }

 static int json_get_watch_titles(const char *json, cloud_config_t *cfg) {
     const char *p = json_find_key(json, "watch_titles");
     if (!p || *p != '[') return 0;
     p++;
     while (*p && *p != ']' && cfg->watch_title_count < CLOUD_MAX_TITLES) {
         p = json_skip_ws(p);
         if (*p == '"') {
             if (json_parse_string(p, cfg->watch_titles[cfg->watch_title_count],
                                   sizeof(cfg->watch_titles[0])) == 0) {
                 cfg->watch_title_count++;
             }
             p++;
             while (*p && *p != '"') {
                 if (*p == '\\' && p[1]) p++;
                 p++;
             }
             if (*p == '"') p++;
         }
         while (*p && *p != ',' && *p != ']') p++;
         if (*p == ',') p++;
     }
     return 0;
 }

 static int is_redacted_secret(const char *s) {
     if (!s || !s[0]) return 1;
     return strcmp(s, "********") == 0 || strcmp(s, "__KEEP__") == 0;
 }

 static void json_escape(const char *in, char *out, size_t out_sz) {
     size_t n = 0;
     if (!out_sz) return;
     for (const unsigned char *p = (const unsigned char *)in; p && *p && n + 1 < out_sz; p++) {
         if ((*p == '"' || *p == '\\') && n + 2 < out_sz) {
             out[n++] = '\\';
             out[n++] = (char)*p;
         } else if (*p == '\n' && n + 2 < out_sz) {
             out[n++] = '\\';
             out[n++] = 'n';
         } else if (*p == '\r' && n + 2 < out_sz) {
             out[n++] = '\\';
             out[n++] = 'r';
         } else if (*p == '\t' && n + 2 < out_sz) {
             out[n++] = '\\';
             out[n++] = 't';
         } else if (*p >= 0x20) {
             out[n++] = (char)*p;
         }
     }
     out[n] = 0;
 }

 static int read_file_limited(const char *path, char **out, size_t max_len) {
     *out = NULL;
     int fd = open(path, O_RDONLY);
     if (fd < 0) return -1;
     struct stat st;
     if (fstat(fd, &st) < 0 || st.st_size <= 0 || (size_t)st.st_size > max_len) {
         close(fd);
         return -2;
     }
     char *buf = malloc((size_t)st.st_size + 1);
     if (!buf) { close(fd); return -3; }
     size_t got = 0;
     while (got < (size_t)st.st_size) {
         ssize_t r = read(fd, buf + got, (size_t)st.st_size - got);
         if (r <= 0) break;
         got += r;
     }
     close(fd);
     buf[got] = 0;
     *out = buf;
     return got == (size_t)st.st_size ? 0 : -4;
 }

 static int cloud_load_config(cloud_config_t *cfg, char *err, size_t err_sz) {
     memset(cfg, 0, sizeof(*cfg));
     snprintf(cfg->provider, sizeof(cfg->provider), "ftp");
     cfg->ftp.port = 21;
     snprintf(cfg->ftp.remote_path, sizeof(cfg->ftp.remote_path), "/");
     snprintf(cfg->drive.mode, sizeof(cfg->drive.mode), "browser");
     snprintf(cfg->drive.service_account.type, sizeof(cfg->drive.service_account.type), "service_account");
     snprintf(cfg->drive.service_account.token_uri, sizeof(cfg->drive.service_account.token_uri), "https://oauth2.googleapis.com/token");
     snprintf(cfg->drive.service_account.universe_domain, sizeof(cfg->drive.service_account.universe_domain), "googleapis.com");
     cfg->auto_backup.poll_seconds = 5;
     cfg->auto_backup.settle_seconds = 15;
     cfg->auto_backup.queue_for_browser_drive = 1;
    snprintf(cfg->targets.local.path, sizeof(cfg->targets.local.path), BACKUP_DEFAULT_LOCAL_DIR);
    snprintf(cfg->targets.usb.path, sizeof(cfg->targets.usb.path), BACKUP_DEFAULT_USB_DIR);

     char *json = NULL;
     int rr = read_file_limited(CLOUD_CONFIG_PATH, &json, 64 * 1024);
     if (rr < 0) {
         snprintf(err, err_sz, "Cannot read %s", CLOUD_CONFIG_PATH);
         return -1;
     }

     cfg->enabled = json_get_bool_default(json, "enabled", 0);
     json_get_string(json, "provider", cfg->provider, sizeof(cfg->provider));
     cfg->targets.ftp_enabled = (strcmp(cfg->provider, "ftp") == 0);
     cfg->targets.drive_enabled = (strcmp(cfg->provider, "google_drive") == 0);
     json_get_watch_titles(json, cfg);
     cloud_read_ftp_fields(json, &cfg->ftp);
     cloud_read_drive_fields(json, &cfg->drive);
     cloud_read_backup_targets(json, cfg);
     json_get_object_string(json, "service_account", "type", cfg->drive.service_account.type, sizeof(cfg->drive.service_account.type));
     json_get_object_string(json, "service_account", "project_id", cfg->drive.service_account.project_id, sizeof(cfg->drive.service_account.project_id));
     json_get_object_string(json, "service_account", "private_key_id", cfg->drive.service_account.private_key_id, sizeof(cfg->drive.service_account.private_key_id));
     json_get_object_string(json, "service_account", "private_key", cfg->drive.service_account.private_key, sizeof(cfg->drive.service_account.private_key));
     json_get_object_string(json, "service_account", "client_email", cfg->drive.service_account.client_email, sizeof(cfg->drive.service_account.client_email));
     json_get_object_string(json, "service_account", "client_id", cfg->drive.service_account.client_id, sizeof(cfg->drive.service_account.client_id));
     json_get_object_string(json, "service_account", "auth_uri", cfg->drive.service_account.auth_uri, sizeof(cfg->drive.service_account.auth_uri));
     json_get_object_string(json, "service_account", "token_uri", cfg->drive.service_account.token_uri, sizeof(cfg->drive.service_account.token_uri));
     json_get_object_string(json, "service_account", "auth_provider_x509_cert_url", cfg->drive.service_account.auth_provider_x509_cert_url, sizeof(cfg->drive.service_account.auth_provider_x509_cert_url));
     json_get_object_string(json, "service_account", "client_x509_cert_url", cfg->drive.service_account.client_x509_cert_url, sizeof(cfg->drive.service_account.client_x509_cert_url));
     json_get_object_string(json, "service_account", "universe_domain", cfg->drive.service_account.universe_domain, sizeof(cfg->drive.service_account.universe_domain));
     cfg->auto_backup.enabled = json_get_object_bool_default(json, "auto_backup", "enabled",
         json_get_bool_default(json, "auto_enabled", 0));
     cfg->auto_backup.poll_seconds = json_get_object_int_default(json, "auto_backup", "poll_seconds",
         json_get_int_default(json, "poll_seconds", cfg->auto_backup.poll_seconds));
     cfg->auto_backup.settle_seconds = json_get_object_int_default(json, "auto_backup", "settle_seconds",
         json_get_int_default(json, "settle_seconds", cfg->auto_backup.settle_seconds));
     cfg->auto_backup.decrypted = json_get_object_bool_default(json, "auto_backup", "decrypted", 0);
     cfg->auto_backup.queue_for_browser_drive = json_get_object_bool_default(json, "auto_backup", "queue_for_browser_drive",
         json_get_bool_default(json, "queue_for_browser_drive", cfg->auto_backup.queue_for_browser_drive));
     free(json);

     if (!cfg->enabled) return 0;
     if (strcmp(cfg->provider, "google_drive") != 0)
         snprintf(cfg->provider, sizeof(cfg->provider), "ftp");
     if (cfg->targets.ftp_enabled) {
         if (cfg->ftp.use_tls) {
             snprintf(err, err_sz, "FTP TLS is not supported in Phase 1");
             return -2;
         }
         if (!cfg->ftp.host[0] || !cfg->ftp.user[0] || !cfg->ftp.pass[0]) {
             snprintf(err, err_sz, "FTP host/user/pass are required");
             return -3;
         }
         if (cfg->ftp.port <= 0 || cfg->ftp.port > 65535) {
             snprintf(err, err_sz, "Invalid FTP port");
             return -4;
         }
     }
     if (cfg->targets.drive_enabled || strcmp(cfg->provider, "google_drive") == 0) {
         if (strcmp(cfg->drive.mode, "direct") != 0)
             snprintf(cfg->drive.mode, sizeof(cfg->drive.mode), "browser");
     }
     if (!cfg->ftp.remote_path[0])
         snprintf(cfg->ftp.remote_path, sizeof(cfg->ftp.remote_path), "/");
     if (!cfg->targets.local.path[0])
        snprintf(cfg->targets.local.path, sizeof(cfg->targets.local.path), BACKUP_DEFAULT_LOCAL_DIR);
     if (!cfg->targets.usb.path[0])
        snprintf(cfg->targets.usb.path, sizeof(cfg->targets.usb.path), BACKUP_DEFAULT_USB_DIR);
     if (cfg->auto_backup.poll_seconds < 2) cfg->auto_backup.poll_seconds = 2;
     if (cfg->auto_backup.settle_seconds < 3) cfg->auto_backup.settle_seconds = 3;
     return 0;
 }

 static int cloud_title_is_watched(const cloud_config_t *cfg, const char *title_id) {
     if (cfg->watch_title_count == 0) return 1;
     for (int i = 0; i < cfg->watch_title_count; i++)
         if (strcmp(cfg->watch_titles[i], title_id) == 0) return 1;
     return 0;
 }

 static int cloud_config_to_json(const cloud_config_t *cfg, char *out, size_t out_sz, int redact) {
     char provider[64], ftp_host[512], ftp_user[256], ftp_pass[256], ftp_path[1024];
     char drive_mode[64], auth_mode[64], folder_id[512], client_id[512], client_secret[512], refresh_token[1024], access_token[4096];
     char local_path[2048], usb_path[2048];
     char sa_type[80], sa_project[256], sa_key_id[256], sa_key[8192], sa_email[512], sa_client_id[512];
     char sa_auth_uri[512], sa_token_uri[512], sa_auth_cert[512], sa_client_cert[1024], sa_universe[256];
     json_escape(cfg->provider, provider, sizeof(provider));
     json_escape(cfg->ftp.host, ftp_host, sizeof(ftp_host));
     json_escape(cfg->ftp.user, ftp_user, sizeof(ftp_user));
     json_escape(redact && cfg->ftp.pass[0] ? "********" : cfg->ftp.pass, ftp_pass, sizeof(ftp_pass));
     json_escape(cfg->ftp.remote_path, ftp_path, sizeof(ftp_path));
     json_escape(cfg->drive.mode, drive_mode, sizeof(drive_mode));
     json_escape(cfg->drive.auth_mode, auth_mode, sizeof(auth_mode));
     json_escape(cfg->drive.folder_id, folder_id, sizeof(folder_id));
     json_escape(cfg->drive.client_id, client_id, sizeof(client_id));
     json_escape(redact && cfg->drive.client_secret[0] ? "********" : cfg->drive.client_secret,
                 client_secret, sizeof(client_secret));
     json_escape(redact && cfg->drive.refresh_token[0] ? "********" : cfg->drive.refresh_token,
                 refresh_token, sizeof(refresh_token));
     json_escape(redact && cfg->drive.access_token[0] ? "********" : cfg->drive.access_token,
                 access_token, sizeof(access_token));
     json_escape(cfg->targets.local.path, local_path, sizeof(local_path));
     json_escape(cfg->targets.usb.path, usb_path, sizeof(usb_path));
     json_escape(cfg->drive.service_account.type, sa_type, sizeof(sa_type));
     json_escape(cfg->drive.service_account.project_id, sa_project, sizeof(sa_project));
     json_escape(cfg->drive.service_account.private_key_id, sa_key_id, sizeof(sa_key_id));
     json_escape(redact && cfg->drive.service_account.private_key[0] ? "********" : cfg->drive.service_account.private_key,
                 sa_key, sizeof(sa_key));
     json_escape(cfg->drive.service_account.client_email, sa_email, sizeof(sa_email));
     json_escape(cfg->drive.service_account.client_id, sa_client_id, sizeof(sa_client_id));
     json_escape(cfg->drive.service_account.auth_uri, sa_auth_uri, sizeof(sa_auth_uri));
     json_escape(cfg->drive.service_account.token_uri, sa_token_uri, sizeof(sa_token_uri));
     json_escape(cfg->drive.service_account.auth_provider_x509_cert_url, sa_auth_cert, sizeof(sa_auth_cert));
     json_escape(cfg->drive.service_account.client_x509_cert_url, sa_client_cert, sizeof(sa_client_cert));
     json_escape(cfg->drive.service_account.universe_domain, sa_universe, sizeof(sa_universe));

     int pos = snprintf(out, out_sz,
         "{\n"
         "  \"enabled\": %s,\n"
         "  \"provider\": \"%s\",\n"
         "  \"watch_titles\": [",
         cfg->enabled ? "true" : "false", provider);
     for (int i = 0; i < cfg->watch_title_count && pos > 0 && pos < (int)out_sz; i++) {
         char tid[80];
         json_escape(cfg->watch_titles[i], tid, sizeof(tid));
         pos += snprintf(out + pos, out_sz - pos, "%s\"%s\"", i ? ", " : "", tid);
     }
     if (pos < 0 || pos >= (int)out_sz) return -1;
     pos += snprintf(out + pos, out_sz - pos,
         "],\n"
         "  \"ftp\": {\n"
         "    \"host\": \"%s\",\n"
         "    \"port\": %d,\n"
         "    \"user\": \"%s\",\n"
         "    \"pass\": \"%s\",\n"
         "    \"remote_path\": \"%s\",\n"
         "    \"use_tls\": %s\n"
         "  },\n"
         "  \"auto_backup\": {\n"
         "    \"enabled\": %s,\n"
         "    \"auto_enabled\": %s,\n"
         "    \"poll_seconds\": %d,\n"
         "    \"settle_seconds\": %d,\n"
         "    \"decrypted\": %s,\n"
         "    \"queue_for_browser_drive\": %s\n"
         "  },\n"
         "  \"backup_targets\": {\n"
         "    \"local\": { \"enabled\": %s, \"path\": \"%s\" },\n"
         "    \"usb\": { \"enabled\": %s, \"path\": \"%s\" },\n"
         "    \"ftp\": { \"enabled\": %s },\n"
         "    \"google_drive\": { \"enabled\": %s }\n"
         "  },\n"
         "  \"google_drive\": {\n"
         "    \"mode\": \"%s\",\n"
         "    \"auth_mode\": \"%s\",\n"
         "    \"folder_id\": \"%s\",\n"
         "    \"client_id\": \"%s\",\n"
         "    \"client_secret\": \"%s\",\n"
         "    \"refresh_token\": \"%s\",\n"
         "    \"access_token\": \"%s\",\n"
         "    \"service_account\": {\n"
         "      \"type\": \"%s\",\n"
         "      \"project_id\": \"%s\",\n"
         "      \"private_key_id\": \"%s\",\n"
         "      \"private_key\": \"%s\",\n"
         "      \"client_email\": \"%s\",\n"
         "      \"client_id\": \"%s\",\n"
         "      \"auth_uri\": \"%s\",\n"
         "      \"token_uri\": \"%s\",\n"
         "      \"auth_provider_x509_cert_url\": \"%s\",\n"
         "      \"client_x509_cert_url\": \"%s\",\n"
         "      \"universe_domain\": \"%s\"\n"
         "    }\n"
         "  }\n"
         "}\n",
         ftp_host, cfg->ftp.port, ftp_user, ftp_pass, ftp_path,
         cfg->ftp.use_tls ? "true" : "false",
         cfg->auto_backup.enabled ? "true" : "false",
         cfg->auto_backup.enabled ? "true" : "false",
         cfg->auto_backup.poll_seconds,
         cfg->auto_backup.settle_seconds,
         cfg->auto_backup.decrypted ? "true" : "false",
         cfg->auto_backup.queue_for_browser_drive ? "true" : "false",
         cfg->targets.local.enabled ? "true" : "false", local_path,
         cfg->targets.usb.enabled ? "true" : "false", usb_path,
         cfg->targets.ftp_enabled ? "true" : "false",
         cfg->targets.drive_enabled ? "true" : "false",
         drive_mode, auth_mode, folder_id, client_id, client_secret, refresh_token, access_token,
         sa_type, sa_project, sa_key_id, sa_key, sa_email, sa_client_id,
         sa_auth_uri, sa_token_uri, sa_auth_cert, sa_client_cert, sa_universe);
     return (pos > 0 && pos < (int)out_sz) ? 0 : -1;
 }

 static void cloud_merge_secrets(cloud_config_t *dst, const cloud_config_t *old_cfg) {
     if (old_cfg) {
         if (is_redacted_secret(dst->ftp.pass))
             snprintf(dst->ftp.pass, sizeof(dst->ftp.pass), "%s", old_cfg->ftp.pass);
         if (is_redacted_secret(dst->drive.client_secret))
             snprintf(dst->drive.client_secret, sizeof(dst->drive.client_secret), "%s", old_cfg->drive.client_secret);
         if (is_redacted_secret(dst->drive.refresh_token))
             snprintf(dst->drive.refresh_token, sizeof(dst->drive.refresh_token), "%s", old_cfg->drive.refresh_token);
         if (is_redacted_secret(dst->drive.access_token))
             snprintf(dst->drive.access_token, sizeof(dst->drive.access_token), "%s", old_cfg->drive.access_token);
         if (is_redacted_secret(dst->drive.service_account.private_key))
             snprintf(dst->drive.service_account.private_key, sizeof(dst->drive.service_account.private_key), "%s", old_cfg->drive.service_account.private_key);
     }
 }

 static int cloud_parse_config_text(const char *json, cloud_config_t *cfg, char *err, size_t err_sz) {
     memset(cfg, 0, sizeof(*cfg));
     snprintf(cfg->provider, sizeof(cfg->provider), "ftp");
     snprintf(cfg->drive.mode, sizeof(cfg->drive.mode), "browser");
     snprintf(cfg->drive.service_account.type, sizeof(cfg->drive.service_account.type), "service_account");
     snprintf(cfg->drive.service_account.token_uri, sizeof(cfg->drive.service_account.token_uri), "https://oauth2.googleapis.com/token");
     snprintf(cfg->drive.service_account.universe_domain, sizeof(cfg->drive.service_account.universe_domain), "googleapis.com");
     cfg->ftp.port = 21;
     snprintf(cfg->ftp.remote_path, sizeof(cfg->ftp.remote_path), "/");
     cfg->auto_backup.poll_seconds = 5;
     cfg->auto_backup.settle_seconds = 15;
     cfg->auto_backup.queue_for_browser_drive = 1;
    snprintf(cfg->targets.local.path, sizeof(cfg->targets.local.path), BACKUP_DEFAULT_LOCAL_DIR);
    snprintf(cfg->targets.usb.path, sizeof(cfg->targets.usb.path), BACKUP_DEFAULT_USB_DIR);

     cfg->enabled = json_get_bool_default(json, "enabled", 0);
     json_get_string(json, "provider", cfg->provider, sizeof(cfg->provider));
     cfg->targets.ftp_enabled = (strcmp(cfg->provider, "ftp") == 0);
     cfg->targets.drive_enabled = (strcmp(cfg->provider, "google_drive") == 0);
     json_get_watch_titles(json, cfg);
     cloud_read_ftp_fields(json, &cfg->ftp);
     cloud_read_drive_fields(json, &cfg->drive);
     cloud_read_backup_targets(json, cfg);
     json_get_object_string(json, "service_account", "type", cfg->drive.service_account.type, sizeof(cfg->drive.service_account.type));
     json_get_object_string(json, "service_account", "project_id", cfg->drive.service_account.project_id, sizeof(cfg->drive.service_account.project_id));
     json_get_object_string(json, "service_account", "private_key_id", cfg->drive.service_account.private_key_id, sizeof(cfg->drive.service_account.private_key_id));
     json_get_object_string(json, "service_account", "private_key", cfg->drive.service_account.private_key, sizeof(cfg->drive.service_account.private_key));
     json_get_object_string(json, "service_account", "client_email", cfg->drive.service_account.client_email, sizeof(cfg->drive.service_account.client_email));
     json_get_object_string(json, "service_account", "client_id", cfg->drive.service_account.client_id, sizeof(cfg->drive.service_account.client_id));
     json_get_object_string(json, "service_account", "auth_uri", cfg->drive.service_account.auth_uri, sizeof(cfg->drive.service_account.auth_uri));
     json_get_object_string(json, "service_account", "token_uri", cfg->drive.service_account.token_uri, sizeof(cfg->drive.service_account.token_uri));
     json_get_object_string(json, "service_account", "auth_provider_x509_cert_url", cfg->drive.service_account.auth_provider_x509_cert_url, sizeof(cfg->drive.service_account.auth_provider_x509_cert_url));
     json_get_object_string(json, "service_account", "client_x509_cert_url", cfg->drive.service_account.client_x509_cert_url, sizeof(cfg->drive.service_account.client_x509_cert_url));
     json_get_object_string(json, "service_account", "universe_domain", cfg->drive.service_account.universe_domain, sizeof(cfg->drive.service_account.universe_domain));
     cfg->auto_backup.enabled = json_get_object_bool_default(json, "auto_backup", "enabled",
         json_get_bool_default(json, "auto_enabled", 0));
     cfg->auto_backup.poll_seconds = json_get_object_int_default(json, "auto_backup", "poll_seconds",
         json_get_int_default(json, "poll_seconds", cfg->auto_backup.poll_seconds));
     cfg->auto_backup.settle_seconds = json_get_object_int_default(json, "auto_backup", "settle_seconds",
         json_get_int_default(json, "settle_seconds", cfg->auto_backup.settle_seconds));
     cfg->auto_backup.decrypted = json_get_object_bool_default(json, "auto_backup", "decrypted", 0);
     cfg->auto_backup.queue_for_browser_drive = json_get_object_bool_default(json, "auto_backup", "queue_for_browser_drive",
         json_get_bool_default(json, "queue_for_browser_drive", cfg->auto_backup.queue_for_browser_drive));

     if (strcmp(cfg->provider, "google_drive") != 0)
         snprintf(cfg->provider, sizeof(cfg->provider), "ftp");
     if (strcmp(cfg->drive.mode, "direct") != 0)
         snprintf(cfg->drive.mode, sizeof(cfg->drive.mode), "browser");
     if (cfg->targets.ftp_enabled && (cfg->ftp.port <= 0 || cfg->ftp.port > 65535)) {
         snprintf(err, err_sz, "Invalid FTP port");
         return -1;
     }
     if (!cfg->ftp.remote_path[0])
         snprintf(cfg->ftp.remote_path, sizeof(cfg->ftp.remote_path), "/");
     if (!cfg->targets.local.path[0])
        snprintf(cfg->targets.local.path, sizeof(cfg->targets.local.path), BACKUP_DEFAULT_LOCAL_DIR);
     if (!cfg->targets.usb.path[0])
        snprintf(cfg->targets.usb.path, sizeof(cfg->targets.usb.path), BACKUP_DEFAULT_USB_DIR);
     if (cfg->auto_backup.poll_seconds < 2) cfg->auto_backup.poll_seconds = 2;
     if (cfg->auto_backup.settle_seconds < 3) cfg->auto_backup.settle_seconds = 3;
     return 0;
 }

 static int cloud_save_config(const cloud_config_t *cfg, char *err, size_t err_sz) {
     mkdir("/data", 0777);
     mkdir("/data/flan-saves", 0777);
     char json[32768];
     if (cloud_config_to_json(cfg, json, sizeof(json), 0) < 0) {
         snprintf(err, err_sz, "Config is too large");
         return -1;
     }
     int fd = open(CLOUD_CONFIG_PATH, O_CREAT | O_WRONLY | O_TRUNC, 0600);
     if (fd < 0) {
         snprintf(err, err_sz, "Cannot write %s", CLOUD_CONFIG_PATH);
         return -1;
     }
     size_t len = strlen(json), off = 0;
     while (off < len) {
         ssize_t wr = write(fd, json + off, len - off);
         if (wr <= 0) { close(fd); snprintf(err, err_sz, "Config write failed"); return -1; }
         off += wr;
     }
     close(fd);
     return 0;
 }

 static int cloud_reserve_job(const char *active,char *error,size_t cap) {
     pthread_mutex_lock(&g_cloud_mtx);
     if(g_cloud_state.running||garlic_lifecycle_stopping()){
         pthread_mutex_unlock(&g_cloud_mtx);
         snprintf(error,cap,"Cloud upload already running or Flan Saves is shutting down");return -1;
     }
     g_cloud_state.running = 1;
     g_cloud_state.progress = 0;
     g_cloud_state.last_ok = 0;
     g_cloud_state.last_error[0] = 0;
     snprintf(g_cloud_state.active, sizeof(g_cloud_state.active), "%s", active ? active : "Cloud upload");
     pthread_mutex_unlock(&g_cloud_mtx);return 0;
 }

 static void cloud_set_progress(int progress, const char *remote) {
     pthread_mutex_lock(&g_cloud_mtx);
     g_cloud_state.progress = progress;
     if (remote && remote[0])
         snprintf(g_cloud_state.last_remote, sizeof(g_cloud_state.last_remote), "%s", remote);
     pthread_mutex_unlock(&g_cloud_mtx);
 }

static void cloud_set_step(int progress, const char *active, const char *remote) {
    pthread_mutex_lock(&g_cloud_mtx);
    g_cloud_state.progress = progress;
    if (active && active[0])
        snprintf(g_cloud_state.active, sizeof(g_cloud_state.active), "%s", active);
    if (remote && remote[0])
        snprintf(g_cloud_state.last_remote, sizeof(g_cloud_state.last_remote), "%s", remote);
    pthread_mutex_unlock(&g_cloud_mtx);
}

 static void cloud_set_done(int ok, const char *message, const char *remote) {
     pthread_mutex_lock(&g_cloud_mtx);
     g_cloud_state.running = 0;
     g_cloud_state.progress = ok ? 100 : g_cloud_state.progress;
     g_cloud_state.last_ok = ok;
     if (ok) {
         g_cloud_state.last_error[0] = 0;
     } else {
         snprintf(g_cloud_state.last_error, sizeof(g_cloud_state.last_error), "%s",
                  message ? message : "Cloud upload failed");
     }
     if (remote && remote[0])
         snprintf(g_cloud_state.last_remote, sizeof(g_cloud_state.last_remote), "%s", remote);
     pthread_mutex_unlock(&g_cloud_mtx);
 }

 static void url_param_decode(const char *src, char *dst, size_t dst_sz) {
     size_t n = 0;
     if (!dst_sz) return;
     while (src && *src && *src != '&' && n + 1 < dst_sz) {
         if (*src == '%' && src[1] && src[2]) {
             char hex[3] = {src[1], src[2], 0};
             dst[n++] = (char)strtol(hex, NULL, 16);
             src += 3;
         } else if (*src == '+') {
             dst[n++] = ' ';
             src++;
         } else {
             dst[n++] = *src++;
         }
     }
     dst[n] = 0;
 }

 static void sanitize_filename(char *s) {
     for (char *p = s; p && *p; p++) {
         if (*p == '/' || *p == '\\' || *p == ':' || *p == '*' || *p == '?' ||
             *p == '"' || *p == '<' || *p == '>' || *p == '|' ||
             *p == '\r' || *p == '\n') {
             *p = '_';
         }
     }
 }

 /* ── Minimal passive FTP client ────────────────────────────────── */
 typedef struct {
     int ctrl;
     char last[512];
     char ctrl_host[64]; /* peer IP of control connection (for PASV NAT fix) */
 } ftp_client_t;

 static int send_all_fd(int fd, const void *buf, size_t len) {
     const char *p = (const char *)buf;
     while (len > 0) {
         ssize_t n = send(fd, p, len, 0);
         if (n < 0 && errno == EINTR) continue;
         if (n <= 0) return -1;
         p += n;
         len -= (size_t)n;
     }
     return 0;
 }

 static int net_init_once(void) {
     if (g_net_ready) return 0;
     if (sceNetInit() != 0) return -1;
     if (sceNetPoolCreate("flan_net", 128 * 1024, 0) < 0) return -2;
     g_net_ready = 1;
     return 0;
 }

 static int tcp_connect_host(const char *host, int port, char *err, size_t err_sz) {
     if (!g_net_ready) {
         int nr = net_init_once();
         if (nr < 0) {
             snprintf(err, err_sz, "PS5 network init failed (%d); outbound FTP needs sceNetInit", nr);
             return -1;
         }
     }

     int fd = socket(AF_INET, SOCK_STREAM, 0);
     if (fd < 0) {
         snprintf(err, err_sz, "socket failed: %s", strerror(errno));
         return -1;
     }

     struct sockaddr_in addr;
     memset(&addr, 0, sizeof(addr));
     addr.sin_family = AF_INET;
     addr.sin_port = htons((uint16_t)port);
     addr.sin_addr.s_addr = inet_addr(host);
     if (addr.sin_addr.s_addr == INADDR_NONE) {
         struct hostent *he = gethostbyname(host);
         if (!he || !he->h_addr_list || !he->h_addr_list[0]) {
             snprintf(err, err_sz, "Cannot resolve FTP host %s", host);
             close(fd);
             return -1;
         }
         memcpy(&addr.sin_addr, he->h_addr_list[0], sizeof(addr.sin_addr));
     }

     int flags = fcntl(fd, F_GETFL, 0);
     if (flags >= 0) fcntl(fd, F_SETFL, flags | O_NONBLOCK);

     int cr = connect(fd, (struct sockaddr *)&addr, sizeof(addr));
     if (cr < 0 && errno != EINPROGRESS) {
         snprintf(err, err_sz, "connect to %s:%d failed: %s", host, port, strerror(errno));
         close(fd);
         return -1;
     }
     if (cr != 0) {
         fd_set wfds;
         FD_ZERO(&wfds);
         FD_SET(fd, &wfds);
         struct timeval tv = { .tv_sec = 30, .tv_usec = 0 };
         if (select(fd + 1, NULL, &wfds, NULL, &tv) <= 0) {
             snprintf(err, err_sz, "connect to %s:%d timed out after 30s", host, port);
             close(fd);
             return -1;
         }
         int soerr = 0;
         socklen_t slen = sizeof(soerr);
         getsockopt(fd, SOL_SOCKET, SO_ERROR, &soerr, &slen);
         if (soerr != 0) {
             snprintf(err, err_sz, "connect to %s:%d failed: %s", host, port, strerror(soerr));
             close(fd);
             return -1;
         }
     }
     if (flags >= 0) fcntl(fd, F_SETFL, flags);
     return fd;
 }

 static int ftp_read_line(int fd, char *line, size_t line_sz) {
     size_t n = 0;
     while (n + 1 < line_sz) {
         char c;
         ssize_t r = recv(fd, &c, 1, 0);
         if (r < 0 && errno == EINTR) continue;
         if (r <= 0) return -1;
         line[n++] = c;
         if (c == '\n') break;
     }
     line[n] = 0;
     return (int)n;
 }

 static int ftp_read_response(ftp_client_t *ftp) {
     char line[512];
     int code = -1, multiline = 0;
     char first_code[4] = {0};

     while (ftp_read_line(ftp->ctrl, line, sizeof(line)) > 0) {
         snprintf(ftp->last, sizeof(ftp->last), "%s", line);
         if (isdigit((unsigned char)line[0]) &&
             isdigit((unsigned char)line[1]) &&
             isdigit((unsigned char)line[2])) {
             if (code < 0) {
                 code = atoi(line);
                 memcpy(first_code, line, 3);
                 first_code[3] = 0;
                 multiline = (line[3] == '-');
                 if (!multiline) return code;
             } else if (multiline && strncmp(line, first_code, 3) == 0 && line[3] == ' ') {
                 return code;
             }
         }
     }
     return -1;
 }

 static int ftp_cmd(ftp_client_t *ftp, const char *cmd, char *err, size_t err_sz) {
     char line[768];
     int n = snprintf(line, sizeof(line), "%s\r\n", cmd);
     if (n <= 0 || n >= (int)sizeof(line) || send_all_fd(ftp->ctrl, line, (size_t)n) < 0) {
         snprintf(err, err_sz, "FTP command send failed");
         return -1;
     }
     int code = ftp_read_response(ftp);
     if (code < 0) snprintf(err, err_sz, "FTP response read failed");
     return code;
 }

 static int ftp_arg_has_crlf(const char *arg) {
     if (!arg) return 0;
     for (const char *p = arg; *p; p++)
         if (*p == '\r' || *p == '\n') return 1;
     return 0;
 }

 static int ftp_cmd_arg(ftp_client_t *ftp, const char *verb, const char *arg,
                        char *err, size_t err_sz) {
     if (ftp_arg_has_crlf(arg)) {
         snprintf(err, err_sz, "FTP command argument contains CR/LF");
         return -1;
     }
     if (send_all_fd(ftp->ctrl, verb, strlen(verb)) < 0 ||
         send_all_fd(ftp->ctrl, " ", 1) < 0 ||
         send_all_fd(ftp->ctrl, arg ? arg : "", strlen(arg ? arg : "")) < 0 ||
         send_all_fd(ftp->ctrl, "\r\n", 2) < 0) {
         snprintf(err, err_sz, "FTP command send failed");
         return -1;
     }
     int code = ftp_read_response(ftp);
     if (code < 0) snprintf(err, err_sz, "FTP response read failed");
     return code;
 }

 static int ftp_connect_login(ftp_client_t *ftp, const cloud_ftp_config_t *cfg,
                              char *err, size_t err_sz) {
     memset(ftp, 0, sizeof(*ftp));
     ftp->ctrl = -1;

     ftp->ctrl = tcp_connect_host(cfg->host, cfg->port, err, err_sz);
     if (ftp->ctrl < 0) return -1;

     int code = ftp_read_response(ftp);
     if (code != 220) {
         snprintf(err, err_sz, "FTP greeting failed: %.120s", ftp->last);
         close(ftp->ctrl); ftp->ctrl = -1;
         return -1;
     }

     code = ftp_cmd_arg(ftp, "USER", cfg->user, err, err_sz);
     if (code == 331) {
         code = ftp_cmd_arg(ftp, "PASS", cfg->pass, err, err_sz);
     }
     if (code != 230) {
         snprintf(err, err_sz, "FTP login failed: %.120s (password length %zu)",
                  ftp->last, strlen(cfg->pass));
         close(ftp->ctrl); ftp->ctrl = -1;
         return -1;
     }

     code = ftp_cmd(ftp, "TYPE I", err, err_sz);
     if (code != 200) {
         snprintf(err, err_sz, "FTP binary mode failed: %.120s", ftp->last);
         close(ftp->ctrl); ftp->ctrl = -1;
         return -1;
     }

     struct sockaddr_in peer;
     socklen_t plen = sizeof(peer);
     if (getpeername(ftp->ctrl, (struct sockaddr *)&peer, &plen) == 0)
         inet_ntop(AF_INET, &peer.sin_addr, ftp->ctrl_host, sizeof(ftp->ctrl_host));
     else
         snprintf(ftp->ctrl_host, sizeof(ftp->ctrl_host), "%s", cfg->host);
     return 0;
 }

 static void ftp_close(ftp_client_t *ftp) {
     if (ftp->ctrl >= 0) {
         char err[64];
         ftp_cmd(ftp, "QUIT", err, sizeof(err));
         close(ftp->ctrl);
         ftp->ctrl = -1;
     }
 }

 static void ftp_clean_segment(char *seg) {
     for (char *p = seg; *p; p++) {
         if (*p == '\r' || *p == '\n') *p = '_';
     }
 }

 static int ftp_cwd_mkdirs(ftp_client_t *ftp, const char *path, char *err, size_t err_sz) {
     char tmp[512];
     snprintf(tmp, sizeof(tmp), "%s", path && path[0] ? path : "/");

     if (tmp[0] == '/') {
         int code = ftp_cmd(ftp, "CWD /", err, err_sz);
         if (code >= 400) {
             snprintf(err, err_sz, "FTP CWD / failed: %.120s", ftp->last);
             return -1;
         }
     }

     char *p = tmp;
     while (*p == '/') p++;
     while (*p) {
         char *slash = strchr(p, '/');
         if (slash) *slash = 0;
         if (p[0]) {
             ftp_clean_segment(p);
             char cmd[600];
             snprintf(cmd, sizeof(cmd), "CWD %s", p);
             int code = ftp_cmd(ftp, cmd, err, err_sz);
             if (code >= 400) {
                 snprintf(cmd, sizeof(cmd), "MKD %s", p);
                 code = ftp_cmd(ftp, cmd, err, err_sz);
                 if (code >= 400 && code != 550) {
                     snprintf(err, err_sz, "FTP MKD failed: %.120s", ftp->last);
                     return -1;
                 }
                 snprintf(cmd, sizeof(cmd), "CWD %s", p);
                 code = ftp_cmd(ftp, cmd, err, err_sz);
                 if (code >= 400) {
                     snprintf(err, err_sz, "FTP CWD failed: %.120s", ftp->last);
                     return -1;
                 }
             }
         }
         if (!slash) break;
         p = slash + 1;
         while (*p == '/') p++;
     }
     return 0;
 }

 static int ftp_pasv_connect(ftp_client_t *ftp, char *err, size_t err_sz) {
     int code = ftp_cmd(ftp, "PASV", err, err_sz);
     if (code != 227) {
         snprintf(err, err_sz, "FTP PASV failed: %.120s", ftp->last);
         return -1;
     }

     int h1, h2, h3, h4, p1, p2;
     char *lp = strchr(ftp->last, '(');
     if (!lp || sscanf(lp, "(%d,%d,%d,%d,%d,%d)", &h1, &h2, &h3, &h4, &p1, &p2) != 6) {
         snprintf(err, err_sz, "Cannot parse FTP PASV response");
         return -1;
     }
     char pasv_host[64];
     snprintf(pasv_host, sizeof(pasv_host), "%d.%d.%d.%d", h1, h2, h3, h4);
     int port = p1 * 256 + p2;

     /* Many local FTP servers advertise 127.0.0.1 or a WAN IP in PASV; use the
      * control peer address for the data connection when they differ. */
     const char *data_host = pasv_host;
     if (ftp->ctrl_host[0] &&
         (strcmp(pasv_host, "127.0.0.1") == 0 ||
          strcmp(pasv_host, "0.0.0.0") == 0 ||
          strcmp(pasv_host, ftp->ctrl_host) != 0)) {
         data_host = ftp->ctrl_host;
     }
     return tcp_connect_host(data_host, port, err, err_sz);
 }

 static int ftp_begin_stor(ftp_client_t *ftp, const char *remote_name,
                           char *err, size_t err_sz) {
     int data = ftp_pasv_connect(ftp, err, err_sz);
     if (data < 0) return -1;

     char safe_name[256];
     snprintf(safe_name, sizeof(safe_name), "%s", remote_name);
     ftp_clean_segment(safe_name);

     char cmd[384];
     snprintf(cmd, sizeof(cmd), "STOR %s", safe_name);
     int code = ftp_cmd(ftp, cmd, err, err_sz);
     if (code != 125 && code != 150) {
         snprintf(err, err_sz, "FTP STOR failed: %.120s", ftp->last);
         close(data);
         return -1;
     }
     return data;
 }

 static int ftp_finish_stor(ftp_client_t *ftp, int data_sock, char *err, size_t err_sz) {
     close(data_sock);
     int code = ftp_read_response(ftp);
     if (code != 226 && code != 250) {
         snprintf(err, err_sz, "FTP upload failed: %.120s", ftp->last);
         return -1;
     }
     return 0;
 }

 /* ── Save discovery ─────────────────────────────────────────────── */
 /* What the save list couldn't read, written to the log when it differs from the last list: a save that doesn't show
  * up then has its reason in /api/log. */
 static char g_scan_notes[2048];
 static size_t g_scan_notes_len;
 static uint32_t g_scan_notes_last;
 static void scan_note(const char *fmt, const char *path, int err) {
     if (g_scan_notes_len >= sizeof(g_scan_notes) - 1) return;
     int n = snprintf(g_scan_notes + g_scan_notes_len, sizeof(g_scan_notes) - g_scan_notes_len, fmt, path, err ? strerror(err) : "");
     if (n > 0) g_scan_notes_len = g_scan_notes_len + (size_t)n < sizeof(g_scan_notes) ? g_scan_notes_len + (size_t)n
                                                                                      : sizeof(g_scan_notes) - 1;
 }

 static void scan_title_dir(const char *title_path, const char *title_id, const char *uid) {
     DIR *d = opendir(title_path);
     if (!d) { scan_note("[Flan Saves] save list: can't open %s (%s)\n", title_path, errno); return; }

     /* Check if this is a PS4 savedata dir (contains sdimg_ files) */
     int is_ps4 = (strstr(title_path, "/savedata/") != NULL &&
                   strstr(title_path, "/savedata_prospero/") == NULL);

     struct dirent *ent;
     while ((ent = readdir(d))) {
         if (ent->d_name[0] == '.') continue;

         /* Skip .bin sealed key companions, and a .flan-new a copy that never finished left */
         int len = strlen(ent->d_name);
         if (len > 4 && strcmp(ent->d_name + len - 4, ".bin") == 0) continue;
         if (len > 9 && strcmp(ent->d_name + len - 9, ".flan-new") == 0) continue;

         /* For PS4 dirs, only pick up sdimg_ files */
         if (is_ps4 && strncmp(ent->d_name, "sdimg_", 6) != 0) continue;

         char filepath[MAX_PATH_LEN];
         snprintf(filepath, sizeof(filepath), "%s/%s", title_path, ent->d_name);

         struct stat st;
         if (stat(filepath, &st) != 0) { scan_note("[Flan Saves] save list: can't read %s (%s)\n", filepath, errno); continue; }
         if (S_ISDIR(st.st_mode)) { scan_note("[Flan Saves] save list: %s is a folder, not a save image%s\n", filepath, 0); continue; }
         if (S_ISREG(st.st_mode)) {
             save_entry_t *s = save_alloc();
             if (!s) break;
             snprintf(s->path, sizeof(s->path), "%s", filepath);
             snprintf(s->title_id, sizeof(s->title_id), "%s", title_id);
             snprintf(s->save_name, sizeof(s->save_name), "%s", ent->d_name);
             snprintf(s->dir_name, sizeof(s->dir_name), "%s_%s", title_id, ent->d_name);
             s->is_backup = (strncmp(ent->d_name, "sdimg_sce_bu_", 13) == 0);
             snprintf(s->user_id, sizeof(s->user_id), "%s", uid);
             s->is_usb = 0;
             /* Detect PS4 by byte 0x0 */
             s->is_ps4 = 0;
             int hfd = open(filepath, O_RDONLY);
             if (hfd >= 0) {
                 uint8_t hdr;
                 if (pread(hfd, &hdr, 1, 0) == 1 && hdr == 0x01) s->is_ps4 = 1;
                 close(hfd);
             }
             /* Old imports could leave a PS4 image in savedata_prospero
              * without its key. Prefer the complete re-import in savedata,
              * keeping the old file untouched instead of listing it twice. */
             if (!is_ps4 && s->is_ps4 && strncmp(ent->d_name, "sdimg_", 6) == 0) {
                 char correct_image[MAX_PATH_LEN], correct_key[MAX_PATH_LEN];
                 struct stat image_st, key_st;
                 snprintf(correct_image, sizeof(correct_image), "/user/home/%s/savedata/%s/%s", uid, title_id, ent->d_name);
                 snprintf(correct_key, sizeof(correct_key), "/user/home/%s/savedata/%s/%s.bin", uid, title_id, ent->d_name + 6);
                 if (stat(correct_image, &image_st) == 0 && S_ISREG(image_st.st_mode) &&
                     stat(correct_key, &key_st) == 0 && S_ISREG(key_st.st_mode) && key_st.st_size >= 96) {
                     uint8_t header = 0;
                     int correct_fd = open(correct_image, O_RDONLY);
                     int valid = correct_fd >= 0 && pread(correct_fd, &header, 1, 0) == 1 && header == 0x01;
                     if (correct_fd >= 0) close(correct_fd);
                     if (valid) {
                         logprintf("[Flan Saves] Ignoring misplaced PS4 duplicate: %s (complete copy in savedata)\n", filepath);
                         g_save_count--;
                     }
                 }
             }
         }
     }
     closedir(d);
 }

 static void scan_savedata_prospero(const char *prospero_path, const char *uid) {
     DIR *d = opendir(prospero_path);
     if (!d) {
         if (errno != ENOENT) scan_note("[Flan Saves] save list: can't open %s (%s)\n", prospero_path, errno);
         return;
     }

     struct dirent *ent;
     while ((ent = readdir(d))) {
         if (ent->d_name[0] == '.') continue;

         char title_path[MAX_PATH_LEN];
         snprintf(title_path, sizeof(title_path), "%s/%s", prospero_path, ent->d_name);

         struct stat st;
         if (stat(title_path, &st) == 0 && S_ISDIR(st.st_mode))
             scan_title_dir(title_path, ent->d_name, uid);
     }
     closedir(d);
 }

 /* ── SFO types (parser defined later) ──────────────────────────── */
 typedef struct sfo_info {
     char title_id[16];
     char dir_name[64];
     char main_title[128];
     char sub_title[128];
     char detail[256];
     char game_title_id[16];
     uint32_t user_param;
     uint32_t list_param;
     int has_list_param;
     uint64_t blocks, system_blocks;
     uint64_t account_id;
     uint32_t user_id;
     uint32_t aid_offset;
     uint32_t uid_offset;
     char format[4];
 } sfo_info_t;
 /* Community SFOs may omit FORMAT or use "ob" (Apollo CUSA10812).
  * Keep the title's platform instead of treating every non-"obs" value as PS5. */
 static int sfo_is_ps4(const sfo_info_t *sfo, int fallback) {
     if (strncmp(sfo->title_id, "CUSA", 4) == 0) return 1;
     if (strncmp(sfo->title_id, "PPSA", 4) == 0) return 0;
     if (strcmp(sfo->format, "obs") == 0 || strcmp(sfo->format, "ob") == 0) return 1;
     if (strcmp(sfo->format, "ppr") == 0) return 0;
     return fallback;
 }
 static int parse_sfo(const char *path, sfo_info_t *info);

 static void scan_usb_saves(const char *garlic_path) {
     DIR *d = opendir(garlic_path);
     if (!d) return;
     struct dirent *ent;
     while ((ent = readdir(d))) {
         if (ent->d_name[0] == '.') continue;
         char title_path[MAX_PATH_LEN];
         snprintf(title_path, sizeof(title_path), "%s/%s", garlic_path, ent->d_name);
         struct stat st;
         if (stat(title_path, &st) < 0 || !S_ISDIR(st.st_mode)) continue;

         DIR *td = opendir(title_path);
         if (!td) continue;
         struct dirent *se;
         while ((se = readdir(td))) {
             if (se->d_name[0] == '.') continue;
             int len = strlen(se->d_name);
             if (len > 4 && strcmp(se->d_name + len - 4, ".bin") == 0) continue;

             char filepath[MAX_PATH_LEN];
             snprintf(filepath, sizeof(filepath), "%s/%s", title_path, se->d_name);
             struct stat fst;
             if (stat(filepath, &fst) < 0) continue;
             if (!S_ISREG(fst.st_mode) && !S_ISDIR(fst.st_mode)) continue;

             save_entry_t *s = save_alloc();
             if (!s) break;
             snprintf(s->path, sizeof(s->path), "%s", filepath);
             snprintf(s->title_id, sizeof(s->title_id), "%s", ent->d_name);
             snprintf(s->save_name, sizeof(s->save_name), "%s", se->d_name);
             snprintf(s->dir_name, sizeof(s->dir_name), "%s_%s", ent->d_name, se->d_name);
             s->is_backup = (strncmp(se->d_name, "sdimg_sce_bu_", 13) == 0);
             s->user_id[0] = 0;
             s->is_usb = 1;
             s->is_ps4 = 0;
             if (S_ISREG(fst.st_mode)) {
                 /* Encrypted image: PS4 if byte 0x0 == 0x01 */
                 int hfd = open(filepath, O_RDONLY);
                 if (hfd >= 0) {
                     uint8_t hdr;
                     if (pread(hfd, &hdr, 1, 0) == 1 && hdr == 0x01) s->is_ps4 = 1;
                     close(hfd);
                 }
             } else if (S_ISDIR(fst.st_mode)) {
                 /* Decrypted folder: check FORMAT in param.sfo — "obs"=PS4, "ppr"=PS5 */
                 char sfo[MAX_PATH_LEN];
                 snprintf(sfo, sizeof(sfo), "%s/sce_sys/param.sfo", filepath);
                 sfo_info_t sfo_info;
                 if (parse_sfo(sfo, &sfo_info) == 0 && sfo_is_ps4(&sfo_info, 0))
                     s->is_ps4 = 1;
             }
         }
         closedir(td);
     }
     closedir(d);
 }

 /* expect=<hex> in a request names the save the caller listed at idx: "TITLE/save" (the app) or the save's path (the
  * web UI). A game making a save, an import, or a USB drive connected or removed moves the list. A path finds the save
  * where it is now; a TITLE/save that isn't at idx any more is refused, so a request never reaches another save.
  * 1 = refused (the reply is sent), 0 = go on with *idx. */
 void http_json(int sock, const char *json);
 static int expect_refused(int sock, const char *url, int *idx) {
     const char *ex = strstr(url, "expect=");
     if (!ex || *idx < 0 || *idx >= g_save_count) return 0;
     char want[MAX_PATH_LEN] = {0}, have[320];
     int wn = 0;
     for (const char *h = ex + 7; wn < (int)sizeof(want) - 1 && isxdigit((unsigned char)h[0]) && isxdigit((unsigned char)h[1]); h += 2) {
         char hx[3] = {h[0], h[1], 0};
         want[wn++] = (char)strtol(hx, NULL, 16);
     }
     if (want[0] == '/') {
         if (!strcmp(g_saves[*idx].path, want)) return 0;
         for (int i = 0; i < g_save_count; i++)
             if (!strcmp(g_saves[i].path, want)) { *idx = i; return 0; }
     } else {
         const save_entry_t *s = &g_saves[*idx];
         snprintf(have, sizeof(have), "%s/%s", s->title_id, s->save_name);
         /* the app keeps 95 bytes of a save name: a longer name is checked as far as it goes */
         size_t wl = strlen(want);
         if (strncmp(want, have, wl) == 0 && (strlen(have) == wl || wl >= 100)) return 0;
     }
     http_json(sock, "{\"error\":\"The list of saves changed (a game saved, or a USB drive was connected or removed). Go back to the list, refresh it and try again.\"}");
     return 1;
 }

 /* An edit carries expect= for the save the caller opened. The app and the web UI share one open save: when the
  * other one opened another save in between, the edit is refused instead of going into that save. */
 static int mounted_refused(int sock, const char *url) {
     if (!strstr(url, "expect=")) return 0;
     int i = g_mounted_idx;
     if (!g_mounted || i < 0 || i >= g_save_count) {
         http_json(sock, "{\"error\":\"The save isn't open any more. Open it again and make the change again.\"}");
         return 1;
     }
     if (expect_refused(sock, url, &i)) return 1;
     if (i != g_mounted_idx) {
         http_json(sock, "{\"error\":\"Another save was opened in the meantime (from the web UI or the app). Open this save again and make the change again.\"}");
         return 1;
     }
     return 0;
 }

 /* 4 capital letters and 5 digits, like PPSA01547 */
 static int is_title_id_text(const char *t) {
     for (int i = 0; i < 9; i++) {
         if (i < 4 ? (t[i] < 'A' || t[i] > 'Z') : (t[i] < '0' || t[i] > '9')) return 0;
     }
     return 1;
 }

 /* /mnt/usbK/PS5/FLAN-SAVES/<TITLE>_<save>_.../ as Flan Saves writes it: Export to USB keeps the image in encrypted/,
  * a copy for another account keeps it in the folder itself. Each sdimg_ image there is a save that can be installed. */
 static void scan_flan_usb(const char *base) {
     DIR *d = opendir(base);
     if (!d) return;
     struct dirent *ent;
     while ((ent = readdir(d))) {
         size_t el = strlen(ent->d_name);
         if (ent->d_name[0] == '.' || el < 10 || !is_title_id_text(ent->d_name) || ent->d_name[9] != '_' ||
             (el > 9 && !strcmp(ent->d_name + el - 9, ".flan-new")))
             continue;
         /* the user it was exported from: info.txt's "Owner user:   name (10000000)" */
         char owner[16] = {0}, ipath[MAX_PATH_LEN];
         if (snprintf(ipath, sizeof ipath, "%s/%s/info.txt", base, ent->d_name) < (int)sizeof ipath) {
             FILE *inf = fopen(ipath, "r");
             char line[256];
             while (inf && fgets(line, sizeof line, inf)) {
                 if (strncmp(line, "Owner user:", 11)) continue;
                 char *open_p = strrchr(line, '('), *close_p = open_p ? strchr(open_p, ')') : NULL;
                 if (open_p && close_p && close_p - open_p - 1 > 0 && close_p - open_p - 1 < (long)sizeof owner) {
                     int good = 1;
                     for (char *c = open_p + 1; c < close_p; c++) good &= isxdigit((unsigned char)*c) != 0;
                     if (good) snprintf(owner, sizeof owner, "%.*s", (int)(close_p - open_p - 1), open_p + 1);
                 }
                 break;
             }
             if (inf) fclose(inf);
         }
         for (int sub = 0; sub < 2; sub++) {
             char folder[MAX_PATH_LEN];
             if (snprintf(folder, sizeof(folder), "%s/%s%s", base, ent->d_name, sub ? "/encrypted" : "") >= (int)sizeof(folder))
                 continue;
             DIR *fd = opendir(folder);
             if (!fd) continue;
             struct dirent *fe;
             while ((fe = readdir(fd))) {
                 if (strncmp(fe->d_name, "sdimg_", 6) != 0 || !fe->d_name[6]) continue;
                 char filepath[MAX_PATH_LEN];
                 if (snprintf(filepath, sizeof(filepath), "%s/%s", folder, fe->d_name) >= (int)sizeof(filepath)) continue;
                 struct stat fst;
                 if (stat(filepath, &fst) < 0 || !S_ISREG(fst.st_mode)) continue;
                 save_entry_t *s = save_alloc();
                 if (!s) { closedir(fd); closedir(d); return; }
                 snprintf(s->path, sizeof(s->path), "%s", filepath);
                 snprintf(s->title_id, sizeof(s->title_id), "%.9s", ent->d_name);
                 snprintf(s->save_name, sizeof(s->save_name), "%s", fe->d_name);
                 snprintf(s->dir_name, sizeof(s->dir_name), "%s_%s", s->title_id, fe->d_name);
                 s->is_backup = 0;
                 s->user_id[0] = 0;
                 s->is_usb = 1;
                 s->is_ps4 = 0;
                 snprintf(s->owner, sizeof s->owner, "%s", owner);
                 int hfd = open(filepath, O_RDONLY);
                 if (hfd >= 0) {
                     uint8_t hdr;
                     if (pread(hfd, &hdr, 1, 0) == 1 && hdr == 0x01) s->is_ps4 = 1;
                     close(hfd);
                 }
             }
             closedir(fd);
         }
     }
     closedir(d);
 }

 static void delete_recursive(const char *path);
 /* ── One-file sharing: an Export to USB folder as one .zip, and a .zip put in PS5/FLAN-SAVES unpacked into a folder ──
  * The .zip holds <folder>/encrypted/..., <folder>/decrypted/... and <folder>/info.txt, stored (not compressed: a save
  * image doesn't compress). Any zip tool's .zip of such a folder is read too (stored or deflated). */
 static uint32_t sz_crc_update(uint32_t crc, const uint8_t *p, size_t n) {
     static uint32_t table[256];
     if (!table[1]) for (uint32_t i = 0; i < 256; i++) { uint32_t c = i; for (int k = 0; k < 8; k++) c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1))); table[i] = c; }
     crc = ~crc;
     while (n--) crc = table[(crc ^ *p++) & 0xff] ^ (crc >> 8);
     return ~crc;
 }

 typedef struct { char path[MAX_PATH_LEN]; char name[400]; uint32_t crc, size, off; } sz_entry;

 static int sz_collect(const char *dir, const char *rel, sz_entry *e, int n, int cap, int depth, int *dropped) {
     if (depth > 12) { ++*dropped; return n; }
     DIR *d = opendir(dir);
     if (!d) { ++*dropped; return n; }
     struct dirent *de;
     while ((de = readdir(d))) {
         if (de->d_name[0] == '.' && (!de->d_name[1] || (de->d_name[1] == '.' && !de->d_name[2]))) continue;
         char full[MAX_PATH_LEN], r[400];
         if (snprintf(full, sizeof full, "%s/%s", dir, de->d_name) >= (int)sizeof full) { ++*dropped; continue; }
         if (snprintf(r, sizeof r, "%s/%s", rel, de->d_name) >= (int)sizeof r) { ++*dropped; continue; }
         struct stat st;
         if (stat(full, &st) < 0) { ++*dropped; continue; }
         if (S_ISDIR(st.st_mode)) n = sz_collect(full, r, e, n, cap, depth + 1, dropped);
         else if (!S_ISREG(st.st_mode)) continue;
         else if (n >= cap || st.st_size >= 0xFFFFFFFFLL) ++*dropped;
         else {
             snprintf(e[n].path, sizeof e[n].path, "%s", full);
             snprintf(e[n].name, sizeof e[n].name, "%s", r);
             e[n].size = (uint32_t)st.st_size;
             n++;
         }
     }
     closedir(d);
     return n;
 }

 static int sz_put(int fd, const void *p, size_t n) {
     const uint8_t *b = p;
     while (n) { ssize_t w = write(fd, b, n); if (w < 0 && errno == EINTR) continue; if (w <= 0) return -1; b += w; n -= (size_t)w; }
     return 0;
 }
 static void sz_le16(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
 static void sz_le32(uint8_t *p, uint32_t v) { for (int i = 0; i < 4; i++) p[i] = (uint8_t)(v >> (8 * i)); }

 /* dir (an export folder) as zip_path, entries named <leaf of dir>/... */
 static int share_zip_write(const char *dir, const char *zip_path) {
     const char *leaf = strrchr(dir, '/');
     leaf = leaf ? leaf + 1 : dir;
     enum { CAP = 512 };
     sz_entry *e = calloc(CAP, sizeof *e);
     uint8_t *buf = malloc(BUF_SIZE);
     if (!e || !buf) { free(e); free(buf); return -1; }
     int dropped = 0;
     int n = sz_collect(dir, leaf, e, 0, CAP, 0, &dropped);
     /* every file goes in, and the save itself is one of them: the folder is deleted after */
     char want[400];
     snprintf(want, sizeof want, "%s/encrypted/sdimg_", leaf);
     int has_image = 0;
     for (int i = 0; i < n; i++) has_image |= !strncmp(e[i].name, want, strlen(want));
     if (dropped || !has_image) {
         logprintf("[Flan Saves] share: %d file(s) can't go in one file%s\n", dropped, has_image ? "" : ", and the save isn't in the folder");
         free(e); free(buf);
         errno = dropped ? EFBIG : ENOENT;
         return -1;
     }
     char tmp[MAX_PATH_LEN];
     snprintf(tmp, sizeof tmp, "%s.flan-new", zip_path);
     int out = open(tmp, O_CREAT | O_WRONLY | O_TRUNC, 0644);
     int ok = out >= 0 && n > 0;
     uint64_t off = 0;
     for (int i = 0; ok && i < n; i++) {
         /* the CRC first, so the header holds it (no data descriptor: every reader takes that) */
         int in = open(e[i].path, O_RDONLY);
         if (in < 0) { ok = 0; break; }
         uint32_t crc = 0;
         ssize_t r;
         while ((r = read(in, buf, BUF_SIZE)) > 0) crc = sz_crc_update(crc, buf, (size_t)r);
         e[i].crc = crc;
         if (off > 0xFFFFFFF0ULL) { close(in); ok = 0; break; }
         e[i].off = (uint32_t)off;
         uint8_t h[30] = {0};
         size_t nl = strlen(e[i].name);
         sz_le32(h, 0x04034b50); sz_le16(h + 4, 20); sz_le32(h + 14, crc); sz_le32(h + 18, e[i].size); sz_le32(h + 22, e[i].size);
         sz_le16(h + 26, (uint32_t)nl);
         ok = sz_put(out, h, 30) == 0 && sz_put(out, e[i].name, nl) == 0 && lseek(in, 0, SEEK_SET) == 0;
         uint64_t copied = 0;
         while (ok && (r = read(in, buf, BUF_SIZE)) > 0) { ok = sz_put(out, buf, (size_t)r) == 0; copied += (uint64_t)r; }
         close(in);
         ok = ok && copied == e[i].size;
         off += 30 + nl + e[i].size;
     }
     uint64_t cd_off = off;
     for (int i = 0; ok && i < n; i++) {
         uint8_t c[46] = {0};
         size_t nl = strlen(e[i].name);
         sz_le32(c, 0x02014b50); sz_le16(c + 4, 20); sz_le16(c + 6, 20); sz_le32(c + 16, e[i].crc);
         sz_le32(c + 20, e[i].size); sz_le32(c + 24, e[i].size); sz_le16(c + 28, (uint32_t)nl); sz_le32(c + 42, e[i].off);
         ok = sz_put(out, c, 46) == 0 && sz_put(out, e[i].name, nl) == 0;
         off += 46 + nl;
     }
     if (ok) {
         uint8_t z[22] = {0};
         sz_le32(z, 0x06054b50); sz_le16(z + 8, (uint32_t)n); sz_le16(z + 10, (uint32_t)n);
         sz_le32(z + 12, (uint32_t)(off - cd_off)); sz_le32(z + 16, (uint32_t)cd_off);
         ok = off <= 0xFFFFFFFFULL && sz_put(out, z, 22) == 0;
     }
     if (out >= 0 && close(out) < 0) ok = 0;
     if (ok && rename(tmp, zip_path) != 0 && !(unlink(zip_path) == 0 && rename(tmp, zip_path) == 0)) ok = 0;
     if (!ok) unlink(tmp);
     free(e);
     free(buf);
     return ok ? n : -1;
 }

 typedef struct { int fd; uint32_t crc; uint64_t n, cap; } sz_sink;
 static int sz_inflate_out(const void *p, int len, void *user) {
     sz_sink *k = user;
     if (len < 0 || k->n + (uint64_t)len > k->cap) return 0;      /* more than the entry says it holds */
     k->crc = sz_crc_update(k->crc, p, (size_t)len);
     k->n += (uint64_t)len;
     return sz_put(k->fd, p, (size_t)len) == 0;
 }

 /* a name in a zip that stays inside the folder it is unpacked into */
 static int sz_name_safe(const char *s) {
     if (!s[0] || s[0] == '/' || strchr(s, '\\') || strchr(s, ':')) return 0;
     for (const char *p = s; *p; ) {
         const char *q = strchr(p, '/');
         size_t l = q ? (size_t)(q - p) : strlen(p);
         if ((l == 1 && p[0] == '.') || (l == 2 && p[0] == '.' && p[1] == '.')) return 0;
         if (!q) break;
         p = q + 1;
     }
     return 1;
 }

 /* zip_path unpacked into base/<folder> (made as <folder>.flan-new, then renamed). The folder is the zip's name without
  * .zip, or the one folder inside it; it must start with a Title ID and an underscore, as Export to USB names them.
  * 1 unpacked, 0 already there or not an export, -1 broken */
 static int share_zip_unpack(const char *base, const char *zip_path, const char *zip_leaf) {
     char folder[256] = {0};
     size_t zl = strlen(zip_leaf);
     if (zl > 4 && zl - 4 < sizeof folder) { memcpy(folder, zip_leaf, zl - 4); folder[zl - 4] = 0; }
     char dest[MAX_PATH_LEN];
     struct stat st;
     if (folder[0] && is_title_id_text(folder) && folder[9] == '_') {
         snprintf(dest, sizeof dest, "%s/%s", base, folder);
         if (stat(dest, &st) == 0) return 0;
     }
     int fd = open(zip_path, O_RDONLY);
     if (fd < 0) return -1;
     off_t zsize = lseek(fd, 0, SEEK_END);
     /* the end of central directory record, within the last 64 KB */
     size_t tail = zsize < 65558 ? (size_t)zsize : 65558;
     uint8_t *t = malloc(tail ? tail : 1);
     int rc = -1;
     if (!t || pread(fd, t, tail, zsize - (off_t)tail) != (ssize_t)tail) goto out;
     long eo = -1;
     for (long i = (long)tail - 22; i >= 0 && eo < 0; i--) if (t[i] == 0x50 && t[i + 1] == 0x4b && t[i + 2] == 5 && t[i + 3] == 6) eo = i;
     if (eo < 0) goto out;
     uint32_t count = (uint32_t)(t[eo + 10] | t[eo + 11] << 8);
     uint32_t cd_size = (uint32_t)t[eo + 12] | (uint32_t)t[eo + 13] << 8 | (uint32_t)t[eo + 14] << 16 | (uint32_t)t[eo + 15] << 24;
     uint32_t cd_off = (uint32_t)t[eo + 16] | (uint32_t)t[eo + 17] << 8 | (uint32_t)t[eo + 18] << 16 | (uint32_t)t[eo + 19] << 24;
     if (!count || cd_size > 64u * 1024 * 1024 || (off_t)cd_off + cd_size > zsize) goto out;
     uint8_t *cd = malloc(cd_size);
     if (!cd || pread(fd, cd, cd_size, cd_off) != (ssize_t)cd_size) { free(cd); goto out; }
     /* the one top folder, when every name is under it */
     char top[256] = {0};
     int one_top = 1;
     for (uint32_t i = 0, p = 0; i < count && p + 46 <= cd_size; i++) {
         uint32_t nl = (uint32_t)(cd[p + 28] | cd[p + 29] << 8), xl = (uint32_t)(cd[p + 30] | cd[p + 31] << 8), cl = (uint32_t)(cd[p + 32] | cd[p + 33] << 8);
         if (p + 46 + nl > cd_size) break;
         const char *nm = (const char *)cd + p + 46;
         const char *sl = memchr(nm, '/', nl);
         size_t tl = sl ? (size_t)(sl - nm) : 0;
         if (!sl || tl >= sizeof top) one_top = 0;
         else if (!top[0]) { memcpy(top, nm, tl); top[tl] = 0; }
         else if (strlen(top) != tl || memcmp(top, nm, tl)) one_top = 0;
         p += 46 + nl + xl + cl;
     }
     if (!(folder[0] && is_title_id_text(folder) && folder[9] == '_')) {
         if (!one_top || !is_title_id_text(top) || top[9] != '_') { free(cd); rc = 0; goto out; }
         snprintf(folder, sizeof folder, "%s", top);
         snprintf(dest, sizeof dest, "%s/%s", base, folder);
         if (stat(dest, &st) == 0) { free(cd); rc = 0; goto out; }
     }
     char tmpdir[MAX_PATH_LEN];
     snprintf(tmpdir, sizeof tmpdir, "%s.flan-new", dest);
     delete_recursive(tmpdir);
     rmdir(tmpdir);
     if (mkdir(tmpdir, 0777) < 0 && errno != EEXIST) { free(cd); goto out; }
     uint8_t *buf = malloc(BUF_SIZE);
     int ok = buf != NULL, files = 0, has_image = 0;
     for (uint32_t i = 0, p = 0; ok && i < count; i++) {
         if (p + 46 > cd_size) { ok = 0; break; }
         uint32_t method = (uint32_t)(cd[p + 10] | cd[p + 11] << 8);
         uint32_t crc = (uint32_t)cd[p + 16] | (uint32_t)cd[p + 17] << 8 | (uint32_t)cd[p + 18] << 16 | (uint32_t)cd[p + 19] << 24;
         uint32_t csz = (uint32_t)cd[p + 20] | (uint32_t)cd[p + 21] << 8 | (uint32_t)cd[p + 22] << 16 | (uint32_t)cd[p + 23] << 24;
         uint32_t usz = (uint32_t)cd[p + 24] | (uint32_t)cd[p + 25] << 8 | (uint32_t)cd[p + 26] << 16 | (uint32_t)cd[p + 27] << 24;
         uint32_t nl = (uint32_t)(cd[p + 28] | cd[p + 29] << 8), xl = (uint32_t)(cd[p + 30] | cd[p + 31] << 8), cl = (uint32_t)(cd[p + 32] | cd[p + 33] << 8);
         uint32_t lho = (uint32_t)cd[p + 42] | (uint32_t)cd[p + 43] << 8 | (uint32_t)cd[p + 44] << 16 | (uint32_t)cd[p + 45] << 24;
         if (p + 46 + nl > cd_size || nl >= 400) { ok = 0; break; }
         char name[400];
         memcpy(name, cd + p + 46, nl);
         name[nl] = 0;
         p += 46 + nl + xl + cl;
         const char *rel = name;
         if (one_top && top[0]) rel = name + strlen(top) + 1;
         if (!rel[0] || rel[strlen(rel) - 1] == '/') continue;                     /* a folder entry */
         if (!sz_name_safe(rel) || (method != 0 && method != 8)) { ok = 0; break; }
         uint8_t lh[30];
         if (pread(fd, lh, 30, lho) != 30 || lh[0] != 0x50 || lh[1] != 0x4b || lh[2] != 3 || lh[3] != 4) { ok = 0; break; }
         off_t data = (off_t)lho + 30 + (lh[26] | lh[27] << 8) + (lh[28] | lh[29] << 8);
         if (data + (off_t)csz > zsize) { ok = 0; break; }
         char out_path[MAX_PATH_LEN];
         if (snprintf(out_path, sizeof out_path, "%s/%s", tmpdir, rel) >= (int)sizeof out_path) { ok = 0; break; }
         /* its folders */
         for (char *c = out_path + strlen(tmpdir) + 1; *c; c++) if (*c == '/') { *c = 0; mkdir(out_path, 0777); *c = '/'; }
         int of = open(out_path, O_CREAT | O_WRONLY | O_TRUNC, 0644);
         if (of < 0) { ok = 0; break; }
         if (method == 0) {
             uint32_t left = csz, c2 = 0;
             off_t at = data;
             while (ok && left) {
                 size_t k = left < BUF_SIZE ? left : BUF_SIZE;
                 if (pread(fd, buf, k, at) != (ssize_t)k) ok = 0;
                 else { c2 = sz_crc_update(c2, buf, k); ok = sz_put(of, buf, k) == 0; at += (off_t)k; left -= (uint32_t)k; }
             }
             ok = ok && csz == usz && c2 == crc;
         } else {
             uint8_t *z = csz <= 512u * 1024 * 1024 ? malloc(csz ? csz : 1) : NULL;
             size_t consumed = csz;
             sz_sink sink = { of, 0, 0, usz };
             ok = z && pread(fd, z, csz, data) == (ssize_t)csz && tinfl_decompress_mem_to_callback(z, &consumed, sz_inflate_out, &sink, 0) &&
                  consumed == csz && sink.n == usz && sink.crc == crc;
             free(z);
         }
         if (close(of) < 0) ok = 0;
         files++;
         if (!strncmp(rel, "encrypted/sdimg_", 16)) has_image = 1;
     }
     free(buf);
     free(cd);
     if (ok && files && has_image && rename(tmpdir, dest) == 0) {
         rc = 1;
         logprintf("[Flan Saves] unpacked %s (%d files) into %s\n", zip_leaf, files, folder);
     } else {
         delete_recursive(tmpdir);
         rmdir(tmpdir);
         logprintf("[Flan Saves] couldn't unpack %s: %s\n", zip_leaf, !has_image && ok ? "no encrypted/sdimg_ save in it" : "a damaged or unsupported .zip");
         rc = !has_image && ok ? 0 : -1;
     }
 out:
     free(t);
     close(fd);
     return rc;
 }

 /* the .zip files put in PS5/FLAN-SAVES: each unpacked once (a broken one is tried once per run) */
 static void share_unpack_all(const char *base) {
     static char tried[32][128];
     static int ntried;
     DIR *d = opendir(base);
     if (!d) return;
     struct dirent *e;
     while ((e = readdir(d))) {
         size_t l = strlen(e->d_name);
         if (e->d_name[0] == '.' || l < 5 || strcasecmp(e->d_name + l - 4, ".zip")) continue;
         char zp[MAX_PATH_LEN], key[MAX_PATH_LEN + 24];
         snprintf(zp, sizeof zp, "%s/%s", base, e->d_name);
         struct stat zst;
         snprintf(key, sizeof key, "%lld:%s", stat(zp, &zst) == 0 ? (long long)zst.st_size : -1LL, zp);
         const char *k = key + (strlen(key) > 127 ? strlen(key) - 127 : 0);
         int seen = 0;
         for (int i = 0; i < ntried && !seen; i++) seen = !strcmp(tried[i], k);
         if (seen) continue;
         if (share_zip_unpack(base, zp, e->d_name) <= 0 && ntried < 32) {
             char folder[256];
             snprintf(folder, sizeof folder, "%.*s", (int)(l - 4), e->d_name);
             char fp[MAX_PATH_LEN];
             struct stat st;
             snprintf(fp, sizeof fp, "%s/%s", base, folder);
             if (stat(fp, &st) != 0) snprintf(tried[ntried++], sizeof tried[0], "%s", k);   /* not there: don't read it again */
         }
     }
     closedir(d);
 }

 static void scan_saves(void) {
     /* the open save keeps its place in the new list (the list can change order while it is open) */
     char was_open[MAX_PATH_LEN] = {0};
     static save_entry_t open_entry;
     if (g_mounted && g_mounted_idx >= 0 && g_mounted_idx < g_save_count) {
         snprintf(was_open, sizeof(was_open), "%s", g_saves[g_mounted_idx].path);
         open_entry = g_saves[g_mounted_idx];
     }
     g_save_count = 0;
     g_scan_notes_len = 0;
     g_scan_notes[0] = 0;

     /* /user/home/<userid>/savedata_prospero/<TitleId>/<savefile> (PS5) */
     /* /user/home/<userid>/savedata/<TitleId>/sdimg_* (PS4) */
     DIR *home = opendir("/user/home");
     if (home) {
         struct dirent *ue;
         while ((ue = readdir(home))) {
             if (ue->d_name[0] == '.') continue;
             char prospero[MAX_PATH_LEN];
             snprintf(prospero, sizeof(prospero), "/user/home/%s/savedata_prospero", ue->d_name);
             scan_savedata_prospero(prospero, ue->d_name);
             char ps4[MAX_PATH_LEN];
             snprintf(ps4, sizeof(ps4), "/user/home/%s/savedata", ue->d_name);
             scan_savedata_prospero(ps4, ue->d_name);
         }
         closedir(home);
     }

     /* /mnt/usb0-7/PS5/SAVEDATA/GARLIC/<TitleId>/<savefile> */
     for (int u = 0; u < 8; u++) {
         char usb_path[MAX_PATH_LEN];
         snprintf(usb_path, sizeof(usb_path), "/mnt/usb%d/PS5/SAVEDATA/GARLIC", u);
         scan_usb_saves(usb_path);
         snprintf(usb_path, sizeof(usb_path), "/mnt/usb%d/PS5/FLAN-SAVES", u);
         share_unpack_all(usb_path);
         scan_flan_usb(usb_path);
     }
     scan_flan_usb(PC_IMPORT_DIR);

     if (was_open[0]) {
         int found = -1;
         for (int i = 0; i < g_save_count && found < 0; i++) if (!strcmp(g_saves[i].path, was_open)) found = i;
         if (found >= 0) g_mounted_idx = found;
         else {
             /* gone from its place (a game deleted it, a USB drive was pulled): it stays in the list while it is open, so
              * what the open save is never points at another save */
             logprintf("[Flan Saves] the open save %s is no longer in the save list; kept in it until it is closed\n", was_open);
             save_entry_t *s = save_alloc();
             if (!s && g_save_count > 0) s = &g_saves[g_save_count - 1];   /* the list is full: it takes the last place */
             if (s) { *s = open_entry; g_mounted_idx = (int)(s - g_saves); }
         }
     }

     uint32_t h = 2166136261u;
     for (size_t i = 0; i < g_scan_notes_len; i++) h = (h ^ (uint8_t)g_scan_notes[i]) * 16777619u;
     if (h != g_scan_notes_last) {
         g_scan_notes_last = h;
         if (g_scan_notes_len) logprintf("%s", g_scan_notes);
     }
 }

 /* ── Recursive delete helper ────────────────────────────────────── */
 static void delete_recursive(const char *path) {
     DIR *d = opendir(path);
     if (!d) return;
     struct dirent *ent;
     while ((ent = readdir(d))) {
         if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) continue;
         char fp[MAX_PATH_LEN];
         snprintf(fp, sizeof(fp), "%s/%s", path, ent->d_name);
         struct stat st;
         if (stat(fp, &st) < 0) continue;
         if (S_ISDIR(st.st_mode)) {
             delete_recursive(fp);
             rmdir(fp);
         } else {
             unlink(fp);
         }
     }
     closedir(d);
 }

 /* ── Copy file helper ───────────────────────────────────────────── */
 /* dst lands at 0777 so files copied into a mounted PFS pass the game's
  * 0777 verification at save load. 0755 (or 0775 with default umask 022)
  * mounts + PPR-authenticates cleanly but the game flags the save as
  * corrupted — see garlic-worker v1.1.6. fchmod after open is defensive
  * against a future umask that would clear world-write bits. */
 static int copy_file(const char *src, const char *dst) {
     int sfd = open(src, O_RDONLY);
     if (sfd < 0) return -1;
     int dfd = open(dst, O_CREAT | O_WRONLY | O_TRUNC, 0777);
     if (dfd < 0) { int saved_errno = errno; close(sfd); errno = saved_errno; return -2; }
     fchmod(dfd, 0777);
     char *buf = malloc(BUF_SIZE);
     if (!buf) { close(sfd); close(dfd); errno = ENOMEM; return -3; }
     int result = 0, saved_errno = 0;
     for (;;) {
         ssize_t n = read(sfd, buf, BUF_SIZE);
         if (n < 0 && errno == EINTR) continue;
         if (n < 0) { result = -4; saved_errno = errno; break; }
         if (n == 0) break;
         ssize_t offset = 0;
         while (offset < n) {
             ssize_t written = write(dfd, buf + offset, (size_t)(n - offset));
             if (written < 0 && errno == EINTR) continue;
             if (written <= 0) {
                 result = -5; saved_errno = written < 0 ? errno : EIO;
                 break;
             }
             offset += written;
         }
         if (result < 0) break;
     }
     free(buf);
     close(sfd);
     if (close(dfd) < 0 && result == 0) { result = -5; saved_errno = errno; }
     if (result < 0) errno = saved_errno;
     return result;
 }

 /* Puts src in place of dst in one step: src is copied next to dst as dst.flan-new, given dst's mode and owner, then
  * renamed over it. A copy that stops halfway (a full disk, a removed drive, the console turned off) leaves dst as it
  * was, never half written. */
 static void recursive_mkdir(const char *path);
 /* a save put in a user's folder gets the modes the console gives its own saves (file -rw-------, folder drwx------):
  * saves left -rw-r--r-- in a drwxrwxrwx folder were followed by a console stuck at "Please wait" on the next boot */
 static void save_perms(const char *file) {
     chmod(file, 0600);
     char dir[1024];
     snprintf(dir, sizeof dir, "%s", file);
     char *sl = strrchr(dir, '/');
     if (sl && sl != dir) { *sl = 0; chmod(dir, 0700); }
 }
 static int replace_file(const char *src, const char *dst) {
     char tmp[MAX_PATH_LEN];
     if (snprintf(tmp, sizeof(tmp), "%s.flan-new", dst) >= (int)sizeof(tmp)) { errno = ENAMETOOLONG; return -1; }
     struct stat old;
     int had = stat(dst, &old) == 0;
     if (copy_file(src, tmp) < 0) { int e = errno; unlink(tmp); errno = e; return -1; }
     if (had) {
         chmod(tmp, old.st_mode & 07777);
         chown(tmp, old.st_uid, old.st_gid);
     }
     if (rename(tmp, dst) < 0) {
         /* some USB file systems won't rename over a file: remove it, then rename. The copy is kept if dst is gone.
          * Not when the failure says the file is in use, the disk is full or read-only, or the folder is gone. */
         int e = errno;
         int gone = 0;
         if (had && e != EBUSY && e != ENOSPC && e != EROFS && e != ENOENT && e != ENAMETOOLONG && e != EIO && unlink(dst) == 0) {
             gone = 1;
             if (rename(tmp, dst) == 0 || copy_file(tmp, dst) == 0) { unlink(tmp); sync(); return 0; }
         }
         if (!gone) unlink(tmp);
         else logprintf("[Flan Saves] replace_file: %s couldn't be put in place; the copy is kept as %s\n", dst, tmp);
         errno = e;
         return -2;
     }
     sync();
     return 0;
 }

 /* ── Recursive directory copy ───────────────────────────────────── */
 static int copy_dir_recursive_impl(const char *src, const char *dst, int skip_sidecar) {
     if (mkdir(dst,0777) < 0 && errno != EEXIST) return -1;
     DIR *d=opendir(src);
     if (!d) return -1;
     int result=0;
     struct dirent *ent;
     while ((ent=readdir(d))) {
         if (ent->d_name[0] == '.' || (skip_sidecar && chives_is_sidecar(ent->d_name))) continue;
         char sp[MAX_PATH_LEN],dp[MAX_PATH_LEN];
         if (snprintf(sp,sizeof(sp),"%s/%s",src,ent->d_name) >= (int)sizeof(sp) ||
             snprintf(dp,sizeof(dp),"%s/%s",dst,ent->d_name) >= (int)sizeof(dp)) { result=-1; break; }
         struct stat st;
         if (stat(sp,&st) < 0 ||
             (S_ISDIR(st.st_mode) ? copy_dir_recursive_impl(sp,dp,0) : copy_file(sp,dp)) < 0) {
             result=-1; break;
         }
     }
     closedir(d);
     return result;
 }
 static int copy_dir_recursive(const char *src, const char *dst) {
     return copy_dir_recursive_impl(src,dst,0);
 }

 static uid_t pfs_owner_for_path(const char *relpath) {
     const char *base = strrchr(relpath,'/');
     base = base ? base + 1 : relpath;
     if (!strcmp(base,"memory.dat") ||
         (!strncmp(relpath,"sce_sys",7) && (relpath[7] == '/' || !relpath[7])))
         return 0;
     return 1;
 }

 static void pfs_chown_parents(const char *dest, const char *name, uid_t owner) {
     char path[MAX_PATH_LEN];
     if (snprintf(path,sizeof(path),"%s/%s",dest,name) >= (int)sizeof(path)) return;
     for (char *p = path + strlen(dest) + 1; *p; p++) {
         if (*p != '/') continue;
         *p = 0;
         mkdir(path,0777);
         chown(path,owner,0);
         *p = '/';
     }
 }

 /* ── Base64 encode/decode ───────────────────────────────────────── */
 static const char b64_table[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

 static int b64_encode(const uint8_t *in, size_t len, char *out, size_t out_sz) {
     size_t needed = 4 * ((len + 2) / 3) + 1;
     if (out_sz < needed) return -1;
     char *p = out;
     for (size_t i = 0; i < len; i += 3) {
         uint32_t v = (uint32_t)in[i] << 16;
         if (i + 1 < len) v |= (uint32_t)in[i+1] << 8;
         if (i + 2 < len) v |= (uint32_t)in[i+2];
         *p++ = b64_table[(v >> 18) & 0x3F];
         *p++ = b64_table[(v >> 12) & 0x3F];
         *p++ = (i + 1 < len) ? b64_table[(v >> 6) & 0x3F] : '=';
         *p++ = (i + 2 < len) ? b64_table[v & 0x3F] : '=';
     }
     *p = 0;
     return (int)(p - out);
 }

 static int b64_decode_char(char c) {
     if (c >= 'A' && c <= 'Z') return c - 'A';
     if (c >= 'a' && c <= 'z') return c - 'a' + 26;
     if (c >= '0' && c <= '9') return c - '0' + 52;
     if (c == '+') return 62;
     if (c == '/') return 63;
     return -1;
 }

 static int b64_decode(const char *in, size_t in_len, uint8_t *out, size_t out_sz) {
     size_t j = 0;
     for (size_t i = 0; i + 3 < in_len; i += 4) {
         if (in[i] == '=' || in[i] == 0) break;
         int a = b64_decode_char(in[i]);
         int b = b64_decode_char(in[i+1]);
         int c = (in[i+2] != '=') ? b64_decode_char(in[i+2]) : 0;
         int d = (in[i+3] != '=') ? b64_decode_char(in[i+3]) : 0;
         if (a < 0 || b < 0) break;
         if (j < out_sz) out[j++] = (a << 2) | (b >> 4);
         if (in[i+2] != '=' && j < out_sz) out[j++] = ((b & 0xF) << 4) | (c >> 2);
         if (in[i+3] != '=' && j < out_sz) out[j++] = ((c & 3) << 6) | d;
     }
     return (int)j;
 }

 /* ── Mount / unmount ────────────────────────────────────────────── */
 /* Protected metadata I/O lives in CMP/ps5param.c. */

 static int mount_save(int idx) {
     g_mount_error[0] = 0;
     g_mount_discard_changes = 0;
     if (g_mounted) return -1;
     ps5param_clear_cache(); g_image_fresh = 0;
     if (idx < 0 || idx >= g_save_count) return -2;

     save_entry_t *s = &g_saves[idx];
     const char *bname = strrchr(s->path, '/');
     bname = bname ? bname + 1 : s->path;

     /* Detect PS4 vs PS5 by reading byte 0 of image (0x01=PS4, 0x02=PS5) */
     int is_ps4 = 0;
     {
         int hfd = open(s->path, O_RDONLY);
         if (hfd >= 0) {
             uint8_t hdr;
             if (pread(hfd, &hdr, 1, 0) == 1 && hdr == 0x01) is_ps4 = 1;
             close(hfd);
         }
     }
     logprintf("[Flan Saves] mount: %s detected as %s\n", bname, is_ps4 ? "PS4" : "PS5");

     /* Elevate credentials */
     kernel_set_ucred_authid(getpid(), 0x4800000000000010ULL);
     uint8_t ucaps[16];
     kernel_get_ucred_caps(getpid(), ucaps);
     ucaps[7] |= 0x40;
     kernel_set_ucred_caps(getpid(), ucaps);
     setuid(0);

     /*
      * If save is NOT on /data/, copy there first.
      * Direct mount from savedata_prospero causes EPIPE.
      */
     const char *mount_src = s->path;
     g_local_copy[0] = 0;
     int is_on_data = (strncmp(s->path, "/data/", 6) == 0);

     if (!is_on_data) {
         snprintf(g_local_copy, sizeof(g_local_copy), "/data/save_files/%s", s->save_name);
         logprintf("[Flan Saves] Copying %s -> %s\n", s->path, g_local_copy);
         mkdir("/data/save_files", 0777);
         if (copy_file(s->path, g_local_copy) < 0) {
             logprintf("[Flan Saves] Copy failed (errno %d: %s)\n", errno, strerror(errno));
             return -3;
         }
         chmod(g_local_copy, 0755);
         mount_src = g_local_copy;

         /* For PS4 saves, also copy the .bin sealed key */
         if (is_ps4 && strncmp(bname, "sdimg_", 6) == 0) {
             const char *savename = bname + 6;
             char src_dir[MAX_PATH_LEN], src_bin[MAX_PATH_LEN], dst_bin[MAX_PATH_LEN];
             strncpy(src_dir, s->path, sizeof(src_dir) - 1);
             src_dir[sizeof(src_dir) - 1] = 0;
             char *sl = strrchr(src_dir, '/');
             if (sl) *(sl + 1) = 0;
             snprintf(src_bin, sizeof(src_bin), "%s%s.bin", src_dir, savename);
             snprintf(dst_bin, sizeof(dst_bin), "/data/save_files/%s.bin", savename);
             if (copy_file(src_bin, dst_bin) < 0) {
                 int copy_errno = errno;
                 snprintf(g_mount_error, sizeof(g_mount_error),
                          "Cannot copy PS4 key for %.80s/%.80s (errno=%d). Check the installed .bin companion.",
                          s->title_id, savename, copy_errno);
                 logprintf("[Flan Saves] %s Source: %s Destination: %s\n", g_mount_error, src_bin, dst_bin);
                 /* Never try a leftover key belonging to another title/slot. */
                 unlink(dst_bin);
                 unlink(g_local_copy);
                 g_local_copy[0] = 0;
                 return -4;
             }
             chmod(dst_bin, 0755);
             logprintf("[Flan Saves] Copied .bin key %s -> %s\n", src_bin, dst_bin);
         }
     }

     /* Heap-allocate ioctl buffer — ioctl can corrupt stack beyond bounds */
     uint8_t *data = malloc(0x100);
     if (!data) return -10;
     memset(data, 0, 0x100);

     uint8_t decrypted_key[0x20];
     memset(decrypted_key, 0, sizeof(decrypted_key));
     int key_ok = 0;

     if (is_ps4) {
         /* PS4: read sealed key from companion .bin file */
         const char *savename = bname + 6;
         char dir[MAX_PATH_LEN];
         strncpy(dir, mount_src, sizeof(dir) - 1);
         dir[sizeof(dir) - 1] = 0;
         char *slash = strrchr(dir, '/');
         if (slash) *(slash + 1) = 0; else dir[0] = 0;

         char bin_path[MAX_PATH_LEN];
         snprintf(bin_path, sizeof(bin_path), "%s%s.bin", dir, savename);

         int fd = open(bin_path, O_RDONLY);
         if (fd < 0) {
             snprintf(g_mount_error, sizeof(g_mount_error),
                      "Cannot open PS4 .bin key (errno=%d). Re-import the save with its companion key.", errno);
             logprintf("[Flan Saves] mount: cannot open sealed key %s (errno=%d)\n", bin_path, errno);
             free(data);
             return -4;
         }
         int r = read(fd, data, 0x60);
         close(fd);
         if (r != 0x60) {
             snprintf(g_mount_error, sizeof(g_mount_error), "PS4 .bin key is incomplete: read %d of 96 bytes", r);
             logprintf("[Flan Saves] mount: short read on .bin (%d)\n", r);
             free(data);
             return -5;
         }
         logprintf("[Flan Saves] mount: PS4 sealed key from %s (keyset=%d)\n",
                bin_path, (data[9] << 8) | data[8]);

         /* Decrypt PS4 sealed key via pfsmgr */
         int pfsmgr = open("/dev/pfsmgr", O_RDWR);
         if (pfsmgr >= 0) {
             int ret = ioctl(pfsmgr, 0xc0845302, data);
             close(pfsmgr);
             if (ret >= 0) {
                 memcpy(decrypted_key, data + 0x60, 0x20);
                 key_ok = 1;
                 logprintf("[Flan Saves] mount: PS4 key decrypted OK\n");
             } else {
                 logprintf("[Flan Saves] mount: PS4 key decrypt failed (ret=%d)\n", ret);
             }
         } else {
             logprintf("[Flan Saves] mount: cannot open /dev/pfsmgr\n");
         }
     } else {
         /* PS5: read key from offset 0x800 in image */
         int fd = open(mount_src, O_RDONLY);
         if (fd < 0) {
             logprintf("[Flan Saves] mount: cannot open %s (errno=%d)\n", mount_src, errno);
             free(data); return -4;
         }
         int ret = pread(fd, data, 0x60, 0x800);
         close(fd);
         if (ret != 0x60) {
             logprintf("[Flan Saves] mount: short read key from %s (%d)\n", mount_src, ret);
             free(data); return -5;
         }
         logprintf("[Flan Saves] mount: PS5 key from %s (keyset=%d)\n",
                mount_src, (data[9] << 8) | data[8]);

         int pfsmgr = open("/dev/pfsmgr", O_RDWR);
         if (pfsmgr < 0) {
             logprintf("[Flan Saves] mount: cannot open /dev/pfsmgr (errno=%d)\n", errno);
             free(data); return -6;
         }
         ret = ioctl(pfsmgr, 0xc0845302, data);
         close(pfsmgr);
         if (ret >= 0) {
             memcpy(decrypted_key, data + 0x60, 0x20);
             key_ok = 1;
             logprintf("[Flan Saves] mount: PS5 key decrypted OK\n");
         } else {
             logprintf("[Flan Saves] mount: PS5 key decrypt failed (ret=%d, errno=%d)\n", ret, errno);
         }
     }

     free(data);

     if (!key_ok) {
         logprintf("[Flan Saves] mount: key decryption failed for %s\n", mount_src);
     }

     snprintf(g_mount_point, sizeof(g_mount_point), "/data/mount_sd");
     mkdir(g_mount_point, 0777);

     MountOpt mopt;
     memset(&mopt, 0, sizeof(mopt));
     sceFsInitMountSaveDataOpt(&mopt);
     mopt.budgetid = "system";

     /* PS5: recover the real param.sfo from the header blob before mounting */
     if (!is_ps4) {
         ps5param_capture_for_image(mount_src);
         save_key_cache_image(mount_src);
     }

     signal(SIGPIPE, SIG_DFL);
     int ret = sceFsMountSaveData(&mopt, mount_src, g_mount_point, decrypted_key);
     signal(SIGPIPE, SIG_IGN);

     if (ret >= 0) {
         logprintf("[Flan Saves] Mounted OK (handle=%d, key_ok=%d)\n", ret, key_ok);
         snprintf(g_mounted_path, sizeof(g_mounted_path), "%s", s->path);
         snprintf(g_encrypted_name, sizeof(g_encrypted_name), "%s", s->save_name);
         g_mounted = 1;
         g_mounted_idx = idx;
         return 0;
     }
     snprintf(g_mount_error, sizeof(g_mount_error),
              "sceFsMountSaveData failed: %d (0x%x), %s, key_decrypted=%s, errno=%d",
              ret, ret, is_ps4 ? "PS4" : "PS5", key_ok ? "yes" : "no", errno);
     ps5param_clear_cache();
     logprintf("[Flan Saves] Mount failed (0x%x, key_ok=%d, errno=%d: %s)\n", ret, key_ok, errno, strerror(errno));
     return ret;
 }

 static char g_unsaved_copy[MAX_PATH_LEN];   /* where the last changes that couldn't be written back are */
 int unmount_save(void) {
     if (!g_mounted) return -1;

     UmountOpt uopt;
     memset(&uopt, 0, sizeof(uopt));
     sceFsInitUmountSaveDataOpt(&uopt);
     int ret = sceFsUmountSaveData(&uopt, g_mount_point, 0, 0);
     if (ret < 0) {
         logprintf("[Flan Saves] Native save unmount failed: 0x%x\n",ret);
         return ret;
     }
     sync();

     /* Read-only backup mounts discard the temporary image instead of copying it back. */
     int copy_back_failed = 0;
     if (g_local_copy[0] && g_mounted_path[0]) {
         if (!g_mount_discard_changes) {
             printf("[Flan Saves] Copying back %s -> %s\n", g_local_copy, g_mounted_path);
             if (replace_file(g_local_copy, g_mounted_path) < 0) {
                 /* the save is left as it was before; the changed copy is kept where it can be found */
                 char keep[MAX_PATH_LEN];
                 recursive_mkdir("/data/flan-saves/unsaved");
                 const char *leaf = strrchr(g_mounted_path, '/');
                 snprintf(keep, sizeof(keep), "/data/flan-saves/unsaved/%s.%ld", leaf ? leaf + 1 : "save", (long)time(NULL));
                 int e = errno;
                 int kept = rename(g_local_copy, keep) == 0 || copy_file(g_local_copy, keep) == 0;
                 if (!kept) snprintf(keep, sizeof(keep), "%s", g_local_copy);   /* left where it is rather than lost */
                 logprintf("[Flan Saves] Could not write the changes back to %s (errno %d); the save is as it was, the changed copy is %s\n",
                           g_mounted_path, e, keep);
                 snprintf(g_unsaved_copy, sizeof(g_unsaved_copy), "%s", keep);
                 snprintf(g_mount_error, sizeof(g_mount_error), "The changes to the save that was open couldn't be written back, "
                          "so that save is as it was before. The changed copy is %s.", keep);
                 copy_back_failed = 1;
                 if (!kept) g_local_copy[0] = 0;
             }
         }
         if (g_local_copy[0]) unlink(g_local_copy);
     }

     g_mounted = 0;
     g_mounted_idx = -1;
     g_mount_discard_changes = 0;
     g_mounted_path[0] = 0;
     g_mount_point[0] = 0;
     g_local_copy[0] = 0;
     ps5param_clear_cache(); g_image_fresh = 0;
     return copy_back_failed ? -20 : 0;
 }

 /* ── Mount by path (for uploaded files already on /data/) ──────── */
 int mount_by_path_at_checked(const char *path, const char *mount_point,
                                     int track, int require_key) {
     if (require_key) g_mount_error[0] = 0;
     if (track && g_mounted && unmount_save() < 0) return -12;
     if (track) { ps5param_clear_cache(); g_image_fresh = 0; }

     const char *bname = strrchr(path, '/');
     bname = bname ? bname + 1 : path;

     /* Detect PS4 vs PS5 by reading byte 0 (0x01=PS4, 0x02=PS5) */
     int is_ps4 = 0;
     {
         int hfd = open(path, O_RDONLY);
         if (hfd >= 0) {
             uint8_t hdr;
             if (pread(hfd, &hdr, 1, 0) == 1 && hdr == 0x01) is_ps4 = 1;
             close(hfd);
         }
     }
     if (track) g_enc_ps4 = is_ps4;
     logprintf("[Flan Saves] mount_by_path: %s detected as %s\n", bname, is_ps4 ? "PS4" : "PS5");

     kernel_set_ucred_authid(getpid(), 0x4800000000000010ULL);
     uint8_t caps[16];
     kernel_get_ucred_caps(getpid(), caps);
     caps[7] |= 0x40;
     kernel_set_ucred_caps(getpid(), caps);
     setuid(0);

     /* Heap-allocate ioctl buffer — ioctl can corrupt stack beyond bounds */
     uint8_t *data = malloc(0x100);
     if (!data) return -10;
     memset(data, 0, 0x100);

     uint8_t decrypted_key[0x20];
     memset(decrypted_key, 0, sizeof(decrypted_key));
     int key_ok = 0;

     if (is_ps4) {
         /* PS4: read sealed key from companion .bin file */
         const char *savename = bname + 6;
         char dir[MAX_PATH_LEN];
         strncpy(dir, path, sizeof(dir) - 1);
         dir[sizeof(dir) - 1] = 0;
         char *slash = strrchr(dir, '/');
         if (slash) *(slash + 1) = 0; else dir[0] = 0;

         char bin_path[MAX_PATH_LEN];
         snprintf(bin_path, sizeof(bin_path), "%s%s.bin", dir, savename);

         int fd = open(bin_path, O_RDONLY);
         if (fd < 0) {
             logprintf("[Flan Saves] mount: cannot open sealed key %s\n", bin_path);
             free(data);
             return -1;
         }
         int r = read(fd, data, 0x60);
         close(fd);
         if (r != 0x60) {
             logprintf("[Flan Saves] mount: short read on .bin (%d)\n", r);
             free(data);
             return -2;
         }
         logprintf("[Flan Saves] mount: PS4 sealed key from %s (keyset=%d)\n",
                bin_path, (data[9] << 8) | data[8]);

         /* Decrypt PS4 sealed key via pfsmgr */
         int pfsmgr = open("/dev/pfsmgr", O_RDWR);
         if (pfsmgr >= 0) {
             int ret = ioctl(pfsmgr, 0xc0845302, data);
             close(pfsmgr);
             if (ret >= 0) {
                 memcpy(decrypted_key, data + 0x60, 0x20);
                 key_ok = 1;
                 logprintf("[Flan Saves] mount: PS4 key decrypted OK\n");
             } else {
                 logprintf("[Flan Saves] mount: PS4 key decrypt failed (ret=%d)\n", ret);
             }
         } else {
             logprintf("[Flan Saves] mount: cannot open /dev/pfsmgr\n");
         }
     } else {
         /* PS5: read key from offset 0x800 in image */
         int fd = open(path, O_RDONLY);
         if (fd < 0) {
             if (require_key) snprintf(g_mount_error,sizeof(g_mount_error),"Cannot open new PS5 image for sealed-key recovery (errno=%d)",errno);
             free(data); return -1;
         }
         int ret = pread(fd, data, 0x60, 0x800);
         close(fd);
         if (ret != 0x60) {
             if (require_key) snprintf(g_mount_error,sizeof(g_mount_error),"Cannot read the generated PS5 sealed key at image offset 0x800");
             free(data); return -2;
         }

         int pfsmgr = open("/dev/pfsmgr", 2);
         if (pfsmgr < 0) {
             if (require_key) snprintf(g_mount_error,sizeof(g_mount_error),"Cannot open pfsmgr for new PS5 key recovery (errno=%d)",errno);
             free(data); return -3;
         }
         ret = ioctl(pfsmgr, 0xc0845302, data);
         int key_errno = errno;
         close(pfsmgr);
         if (ret >= 0) {
             memcpy(decrypted_key, data + 0x60, 0x20);
             key_ok = 1;
             if (require_key) logprintf("[Flan Saves] Generated PS5 sealed key recovered; using recovered image key\n");
         } else if (require_key) {
             snprintf(g_mount_error,sizeof(g_mount_error),"New PS5 image key recovery failed: pfsmgr ret=%d errno=%d",ret,key_errno);
         }
     }

     free(data);

     if (!key_ok) {
         logprintf("[Flan Saves] mount: key decryption failed for %s\n", path);
         if (require_key) {
             if (!g_mount_error[0]) snprintf(g_mount_error,sizeof(g_mount_error),"Generated PS5 image key recovery failed; zero-key fallback blocked");
             return -11;
         }
         /* Try mounting with zeroed key anyway */
     }

     mkdir(mount_point, 0777);

     MountOpt mopt;
     memset(&mopt, 0, sizeof(mopt));
     sceFsInitMountSaveDataOpt(&mopt);
     mopt.budgetid = "system";

     /* PS5: recover the real param.sfo from the header blob before mounting */
     if (track && !is_ps4) {
         ps5param_capture_for_image(path);
         save_key_cache_image(path);
     }

     signal(SIGPIPE, SIG_DFL);
     int ret = sceFsMountSaveData(&mopt, path, mount_point, decrypted_key);
     signal(SIGPIPE, SIG_IGN);

     if (ret >= 0) {
         logprintf("[Flan Saves] mount: mounted %s (handle=%d, key_ok=%d)\n", path, ret, key_ok);
         if (track) {
             snprintf(g_mount_point, sizeof(g_mount_point), "%s", mount_point);
             snprintf(g_mounted_path, sizeof(g_mounted_path), "%s", path);
             g_local_copy[0] = 0;
             g_mounted_idx = -1;
             g_mounted = 1;
             g_image_fresh = require_key != 0;
         }
         return 0;
     }
     if (track) ps5param_clear_cache();
     logprintf("[Flan Saves] mount: failed 0x%x (key_ok=%d)\n", ret, key_ok);
     return ret;
 }

 static int mount_by_path_at(const char *path, const char *mount_point, int track) {
     return mount_by_path_at_checked(path,mount_point,track,0);
 }

 static int mount_by_path(const char *path) {
     return mount_by_path_at(path, "/data/mount_sd", 1);
 }

 /* ── SFO parser ────────────────────────────────────────────────── */
 /* Parse an SFO already in memory (e.g. recovered from the PS5PARAM blob). */
 static int parse_sfo_mem(const uint8_t *buf, size_t size, sfo_info_t *info) {
     memset(info, 0, sizeof(*info));
     if (!buf || size < 20) return -1;

     /* Check if all zeros (corrupted) */
     int all_zero = 1;
     size_t check_len = size < 256 ? size : 256;
     for (size_t i = 0; i < check_len; i++) {
         if (buf[i] != 0) { all_zero = 0; break; }
     }
     if (all_zero) return -2;

     /* Check magic PSF\0 */
     if (buf[0] != 0x00 || buf[1] != 0x50 || buf[2] != 0x53 || buf[3] != 0x46)
         return -1;

     uint32_t key_off, data_off, n_entries;
     memcpy(&key_off, buf + 8, 4);
     memcpy(&data_off, buf + 12, 4);
     memcpy(&n_entries, buf + 16, 4);
     if (n_entries > (size - 20) / 16 || key_off >= size || data_off > size)
         return -1;

     for (uint32_t i = 0; i < n_entries; i++) {
         const uint8_t *idx = buf + 20 + i * 16;
         uint16_t koff;
         uint32_t param_len, doff;
         memcpy(&koff, idx, 2);
         memcpy(&param_len, idx + 4, 4);
         memcpy(&doff, idx + 12, 4);

         uint64_t key_pos = (uint64_t)key_off + koff;
         uint64_t val_pos = (uint64_t)data_off + doff;
         if (key_pos >= size || val_pos >= size) continue;

         size_t key_avail = size - (size_t)key_pos;
         const char *key = (const char *)(buf + key_pos);
         if (strnlen(key, key_avail) == key_avail) continue;

         size_t val_avail = size - (size_t)val_pos;
         uint32_t n = param_len <= val_avail ? param_len : (uint32_t)val_avail;
         const uint8_t *val = buf + val_pos;

         if (strcmp(key, "TITLE_ID") == 0)
             snprintf(info->title_id, sizeof(info->title_id), "%.*s", (int)n, (char*)val);
         else if (strcmp(key, "SAVEDATA_DIRECTORY") == 0)
             snprintf(info->dir_name, sizeof(info->dir_name), "%.*s", (int)n, (char*)val);
         else if (strcmp(key, "MAINTITLE") == 0 || strcmp(key, "TITLE") == 0)
             snprintf(info->main_title, sizeof(info->main_title), "%.*s", (int)n, (char*)val);
         else if (strcmp(key, "SUBTITLE") == 0)
             snprintf(info->sub_title, sizeof(info->sub_title), "%.*s", (int)n, (char*)val);
         else if (strcmp(key, "DETAIL") == 0)
             snprintf(info->detail, sizeof(info->detail), "%.*s", (int)n, (char*)val);
         else if (strcmp(key, "SAVEDATA_BLOCKS") == 0 && n >= 4)
             memcpy(&info->blocks, val, n >= 8 ? 8 : 4);
         else if (strcmp(key, "SYSTEM_BLOCKS") == 0 && n >= 4)
             memcpy(&info->system_blocks, val, n >= 8 ? 8 : 4);
         else if (strcmp(key, "PARAMS") == 0 || strcmp(key, "USER_PARAM") == 0) {
             if (n >= 4) memcpy(&info->user_param, val, 4);
         }
         else if (strcmp(key, "ACCOUNT_ID") == 0 && n >= 8)
             memcpy(&info->account_id, val, 8);
         else if (strcmp(key, "USER_ID") == 0 && n >= 4)
             memcpy(&info->user_id, val, 4);
         else if (strcmp(key, "FORMAT") == 0)
             snprintf(info->format, sizeof(info->format), "%.*s", (int)n, (char*)val);
         else if (strcmp(key, "SAVEDATA_LIST_PARAM") == 0 && n >= 4) {
             memcpy(&info->list_param, val, 4);
             info->has_list_param = 1;
         }
         else if (strcmp(key, "CATEGORY") == 0) {
             /* game_title_id from CATEGORY not needed, use title_id */
         }
     }
     /* Fall back to the legacy PARAMS field only when the SFO has no
      * SAVEDATA_LIST_PARAM entry. Slot 0 is a valid value, so presence must
      * be tracked separately. */
     if (!info->has_list_param)
         info->list_param = info->user_param;

     /* Default game_title_id to title_id */
     if (!info->game_title_id[0])
         strncpy(info->game_title_id, info->title_id, sizeof(info->game_title_id) - 1);

     return 0;
 }

 static int parse_sfo(const char *path, sfo_info_t *info) {
     memset(info, 0, sizeof(*info));
     int fd = open(path, O_RDONLY);
     if (fd < 0) return -1;

     struct stat st;
     if (fstat(fd, &st) < 0 || st.st_size < 20) { close(fd); return -1; }

     uint8_t *buf = malloc(st.st_size);
     if (!buf) { close(fd); return -1; }
     if (read(fd, buf, st.st_size) != st.st_size) { free(buf); close(fd); return -1; }
     close(fd);

     int ret = parse_sfo_mem(buf, st.st_size, info);
     free(buf);
     return ret;
 }


 /* CMP normal native image-key handling lives in CMP/native_key.c. */

 /* chives.json is host-side round-trip metadata, never a game-save file. */
 int chives_read_image(const char *image, chives_geometry_t *g) {
     uint8_t header[0x370];
     struct stat st;
     int fd = open(image, O_RDONLY);
     if (fd < 0) return -1;
     int ok = fstat(fd, &st) == 0 && st.st_size >= (off_t)sizeof(header) &&
         pread(fd, header, sizeof(header), 0) == (ssize_t)sizeof(header) &&
         chives_from_header(header, sizeof(header), (uint64_t)st.st_size, g) == 0;
     close(fd);
     return ok ? 0 : -1;
 }
 void chives_escape(const char *in, char *out, size_t cap) {
     size_t n = 0;
     while (*in && n + 2 < cap) {
         unsigned char c = (unsigned char)*in++;
         if (c == '"' || c == '\\') out[n++] = '\\';
         if (c >= 32) out[n++] = (char)c;
     }
     out[n] = 0;
 }
 static uint64_t chives_sfo_blocks_mem(const uint8_t *buf, size_t size, const char *field) {
     if (!sfo_bytes_valid(buf, size)) return 0;
     uint32_t keys, data, count;
     memcpy(&keys, buf + 8, 4); memcpy(&data, buf + 12, 4); memcpy(&count, buf + 16, 4);
     for (uint32_t i = 0; i < count; i++) {
         const uint8_t *e = buf + 20 + 16 * i;
         uint16_t k; uint32_t n, d;
         memcpy(&k, e, 2); memcpy(&n, e + 4, 4); memcpy(&d, e + 12, 4);
         if (!strcmp((const char *)buf + keys + k, field)) {
             if (n >= 8) return chives_le64(buf + data + d);
             if (n >= 4) return chives_le32(buf + data + d);
         }
     }
     return 0;
 }
 static uint64_t chives_sfo_blocks(const char *path, const char *field) {
     int fd = open(path, O_RDONLY);
     off_t pos;
     uint8_t b[8];
     uint64_t v = 0;
     if (fd < 0) return 0;
     if (sfo_field_offset(fd, field, 0, 8, &pos) == 0 && pread(fd,b,8,pos) == 8)
         v = chives_le64(b);
     else if (sfo_field_offset(fd, field, 0, 4, &pos) == 0 && pread(fd,b,4,pos) == 4)
         v = chives_le32(b);
     close(fd);
     return v;
 }
 static int chives_export_json(const char *image, const char *mount,
                                char *json, size_t cap) {
     /* PS4 round-tripping stays on the original path: its allocation layout
      * has not been validated with this PS5 fix's real-image fixtures. */
     uint8_t version[8];
     int vfd=open(image,O_RDONLY);
     if (vfd < 0) return -1;
     ssize_t vn=pread(vfd,version,sizeof(version),0);
     close(vfd);
     if (vn != (ssize_t)sizeof(version)) return -1;
     if (chives_le64(version) == 1) return 0;
     chives_geometry_t g;
     if (chives_read_image(image, &g) < 0) return -1;
     char path[MAX_PATH_LEN], title[96], directory[768], format[96], name[512];
     sfo_info_t sfo = {0};
     snprintf(path,sizeof(path),"%s/sce_sys/param.sfo",mount);
     int real_sfo = ps5param_cached_for_mount(mount) && !strcmp(image, ps5param_cache_image());
     if (real_sfo) parse_sfo_mem(ps5param_cache_data(), ps5param_cache_size(), &sfo);
     else parse_sfo(path,&sfo);
     uint64_t saved_blocks = real_sfo ? chives_sfo_blocks_mem(ps5param_cache_data(),
         ps5param_cache_size(),"SAVEDATA_BLOCKS") : chives_sfo_blocks(path,"SAVEDATA_BLOCKS");
     uint64_t system_blocks = real_sfo ? chives_sfo_blocks_mem(ps5param_cache_data(),
         ps5param_cache_size(),"SYSTEM_BLOCKS") : chives_sfo_blocks(path,"SYSTEM_BLOCKS");
     chives_escape(sfo.title_id,title,sizeof(title));
     chives_escape(sfo.dir_name,directory,sizeof(directory));
     chives_escape(sfo.format,format,sizeof(format));
     chives_escape(g_encrypted_name,name,sizeof(name));
     garlic_key_capture_t candidate;
     char crypto[GARLIC_KEY_JSON_BYTES] = {0};
     int key_available = 0;
     if (g_mounted) {
         key_available = save_key_cached_image(image,&candidate,&g.original_image_size_bytes);
     } else key_available = save_key_capture_image(image, &candidate, NULL) == 0;
     if (key_available && garlic_key_crypto_json(&candidate, crypto, sizeof(crypto)) < 0) {
         garlic_key_wipe(&candidate, sizeof(candidate)); return -1;
     }
     garlic_key_wipe(&candidate, sizeof(candidate));
     int n = snprintf(json,cap,
         "{\n  \"schema_version\": 1,\n  \"platform\": \"%s\",\n"
         "  \"title_id\": \"%s\",\n  \"save_directory\": \"%s\",\n"
         "  \"save_format\": \"%s\",\n  \"encrypted_name\": \"%s\",\n"
         "  \"original_image_size_bytes\": %llu,\n"
         "  \"pfs\": {\n    \"version\": %llu,\n    \"block_size_bytes\": %u,\n"
         "    \"block_count\": %llu,\n    \"mode_raw\": %u,\n    \"backup_header_count\": %u, \"fs_ext\": %u\n  },\n"
         "  \"sfo\": {\"savedata_blocks\": %llu, \"system_blocks\": %llu}%s%s\n}\n",
         g.is_ps4 ? "PS4" : "PS5",title,directory,format,name,
         (unsigned long long)g.original_image_size_bytes,(unsigned long long)g.version,
         g.block_size_bytes,(unsigned long long)g.block_count,(unsigned)g.mode_raw,
         g.backup_header_count,g.fs_ext,(unsigned long long)saved_blocks,
         (unsigned long long)system_blocks, crypto[0] ? ",\n  \"crypto\": " : "", crypto);
     garlic_key_wipe(crypto, sizeof(crypto));
     return n > 0 && (size_t)n < cap ? n : -1;
 }
 static int chives_write_export(const char *image,const char *mount,const char *dest) {
     char json[3072],path[MAX_PATH_LEN];
     int n = chives_export_json(image,mount,json,sizeof(json));
     if (n < 0) return -1;
     if (!n) return 0;
     snprintf(path,sizeof(path),"%s/chives.json",dest);
     int fd = open(path,O_WRONLY|O_CREAT|O_TRUNC,0600);
     if (fd < 0) return -1;
     int ok = write(fd,json,(size_t)n) == n;
     if (close(fd) < 0) ok = 0;
     return ok ? 0 : -1;
 }
 static int chives_read_file(const char *base,chives_geometry_t *g) {
     char path[MAX_PATH_LEN],json[CHIVES_MAX_JSON+1];
     snprintf(path,sizeof(path),"%s/chives.json",base);
     int fd = open(path,O_RDONLY);
     if (fd < 0) return errno == ENOENT ? 0 : -1;
     struct stat st;
     int ok = fstat(fd,&st) == 0 && st.st_size > 0 && st.st_size <= CHIVES_MAX_JSON;
     ssize_t n = ok ? read(fd,json,(size_t)st.st_size) : -1;
     close(fd);
     return ok && n == st.st_size && chives_parse(json,(size_t)n,g) == 0 ? 1 : -1;
 }
 int chives_verify_created(const char *image,const chives_geometry_t *expected) {
     chives_geometry_t actual;
     if (chives_read_image(image,&actual) < 0) return -1;
     logprintf("[Flan Saves] Created PFS: version=%llu block=%u blocks=%llu mode=0x%x backup=%u\n",
               (unsigned long long)actual.version,actual.block_size_bytes,
               (unsigned long long)actual.block_count,(unsigned)actual.mode_raw,
               actual.backup_header_count);
     if (actual.version != expected->version ||
         actual.block_size_bytes != expected->block_size_bytes ||
         actual.block_count != expected->block_count ||
         (expected->has_fs_ext && (!actual.has_fs_ext || actual.fs_ext != expected->fs_ext))) {
         logprintf("[Flan Saves] Formatter did not preserve requested PFS geometry\n");
         return -1;
     }
     return 0;
 }
 static void chives_apply_opt(CreateOpt *opt,const chives_geometry_t *g) {
     /* mode_raw and backup_header_count are diagnostic data; they are not
      * interchangeable with formatter option flags. */
     opt->blockSize = (int)g->block_size_bytes;
 }

 /* CMP native creation/conversion and source provenance: CMP/pfs_rebuild.c. */

 /* Prefer an exact PS4 template, then try the user's other local saves.
  * Read a disposable image copy on a separate mount; never write the donor. */
 static int patch_local_sfo_owner(const char *path, const uint8_t account[8],
                                  uint32_t uid, int is_ps4) {
     if (!is_ps4) return patch_sfo_account(path, account, &uid);
     if (g_owner_mount_active) return -1;
     sfo_info_t incoming;
     if (parse_sfo(path, &incoming) < 0) return -1;
     uint8_t params[1024];
     const char *image = "/data/save_files/sdimg__owner_template";
     const char *key = "/data/save_files/_owner_template.bin";
     const char *point = "/data/mount_owner";
     for (int pass = 0; pass < 3; pass++) {
     for (int i = 0; i < g_save_count; i++) {
         const save_entry_t *save = &g_saves[i];
         const char *dir = save->save_name;
         if (strncmp(dir, "sdimg_", 6) == 0) dir += 6;
         int same_title = strcmp(save->title_id, incoming.title_id) == 0;
         int rank = same_title ? (strcmp(dir, incoming.dir_name) == 0 ? 0 : 1) : 2;
         if (!save->is_ps4 || save->is_usb || save->is_backup || rank != pass ||
             (uint32_t)strtoul(save->user_id, NULL, 16) != uid) continue;
         char key_src[MAX_PATH_LEN];
         snprintf(key_src, sizeof(key_src), "%s", save->path);
         char *base = strrchr(key_src, '/');
         if (!base) continue;
         snprintf(base + 1, sizeof(key_src) - (size_t)(base + 1 - key_src), "%s.bin", dir);
         mkdir("/data/save_files", 0777);
         if (copy_file(save->path, image) < 0 || copy_file(key_src, key) < 0) {
             unlink(image); unlink(key); continue;
         }
         if (mount_by_path_at(image, point, 0) < 0) {
             unlink(image); unlink(key); continue;
         }
         g_owner_mount_active = 1;
         char template_sfo[MAX_PATH_LEN];
         snprintf(template_sfo, sizeof(template_sfo), "%s/sce_sys/param.sfo", point);
         sfo_info_t donor;
         int valid = parse_sfo(template_sfo, &donor) == 0 &&
             strcmp(donor.title_id, save->title_id) == 0 &&
             strcmp(donor.dir_name, dir) == 0 &&
             sfo_read_owner_params(template_sfo, account, uid, params) == 0;
         UmountOpt opt;
         memset(&opt, 0, sizeof(opt));
         sceFsInitUmountSaveDataOpt(&opt);
         if (sceFsUmountSaveData(&opt, point, 0, 0) < 0) return -1;
         g_owner_mount_active = 0;
         unlink(image); unlink(key);
         if (!valid) continue;
         int patched = pass == 0 ? patch_sfo_owner_params(path, account, uid, params) :
                                   patch_sfo_owner_identity(path, account, uid, params);
         if (patched < 0) return -1;
         logprintf("[Flan Saves] PS4 ownership %s from local %s/%s for user %x\n",
                   pass == 0 ? "restored" : "partially recovered (unverified)",
                   donor.title_id, donor.dir_name, uid);
         return pass == 0 ? 0 : 1;
     }
     }
     logprintf("[Flan Saves] No local PS4 ownership template for %s/%s and user %x\n",
               incoming.title_id, incoming.dir_name, uid);
     return -2;
 }

 /* Import is best effort: unavailable ownership metadata is a warning, not
  * a reason to cancel copying the save. Normal mount/copy errors still fail. */
 static int patch_import_sfo_owner(const char *path, uint64_t original_aid,
                                   const char *uid_hex, uint32_t uid, int is_ps4,
                                   uint64_t *local_aid) {
     if (get_account_id_for_user(uid_hex, local_aid) < 0) {
         char name[17];
         uint64_t none = 0;
         /* a user not signed in to PSN: the copy is that user's, with no Account ID, as the user's own saves are */
         if (user_profile(uid_hex, name, &none) == 0 && !none) {
             *local_aid = 0;
             if (patch_sfo_account(path, (const uint8_t *)local_aid, &uid) == 0) return 5;
         }
         *local_aid = original_aid;
         return 4;
     }
     int result = patch_local_sfo_owner(path, (const uint8_t *)local_aid, uid, is_ps4);
     if (result >= 0) return result;
     if (patch_sfo_account(path, (const uint8_t *)local_aid, &uid) == 0) return 2;
     /* Try the account alone if a user field is absent. */
     if (patch_sfo_account(path, (const uint8_t *)local_aid, NULL) == 0) return 2;
     *local_aid = original_aid;
     sfo_info_t actual;
     if (parse_sfo(path, &actual) == 0) *local_aid = actual.account_id;
     return 3;
 }

 static const char *import_owner_warning(int result) {
     switch (result) {
         case 1: return "Owner identity recovered from another local save. Full ownership could not be verified; the game may report corrupt data.";
         case 2: return "Full ownership metadata unavailable. Imported with basic account/user changes only; the game may report corrupt data.";
         case 3: return "Ownership changes could not be verified. Imported anyway; the game may report corrupt data.";
         case 4: return "Selected user Account ID could not be read. Imported with original ownership; the game may report corrupt data.";
         case 5: return "That user isn't signed in to PSN, so the copy has no Account ID, like that user's own saves. If the game says it's corrupted, sign the user in to PSN and copy it again.";
         default: return "";
     }
 }

 /* Per-user PARAMS HMAC cache.
  * The HMAC at PARAMS offset 0x08 (32 bytes) is identical across all saves
  * for the same user — we cache it from any valid param.sfo we encounter. */
 static uint8_t g_params_hmac[32] = {0};
 static int g_params_hmac_valid = 0;
 /* the HMAC belongs to one user: each user's own, so a save made for another user never gets this user's */
 static struct { uint32_t uid; uint8_t hmac[32]; } g_user_hmacs[16];
 static int g_user_hmac_count = 0;
 static void params_hmac_store(uint32_t uid, const uint8_t hmac[32]) {
     if (!uid) return;
     for (int i = 0; i < g_user_hmac_count; i++)
         if (g_user_hmacs[i].uid == uid) { memcpy(g_user_hmacs[i].hmac, hmac, 32); return; }
     if (g_user_hmac_count >= 16) return;
     g_user_hmacs[g_user_hmac_count].uid = uid;
     memcpy(g_user_hmacs[g_user_hmac_count++].hmac, hmac, 32);
 }
 static const uint8_t *params_hmac_for(uint32_t uid) {
     for (int i = 0; i < g_user_hmac_count; i++)
         if (g_user_hmacs[i].uid == uid) return g_user_hmacs[i].hmac;
     return NULL;
 }
 static int parse_sfo_mem(const uint8_t *buf, size_t size, sfo_info_t *info);

 /* Try to extract and cache the PARAMS HMAC from a mounted save's param.sfo */
 static void cache_params_hmac(const char *sfo_path) {
     sfo_info_t owner;
     uint32_t owner_uid = parse_sfo(sfo_path, &owner) == 0 ? owner.user_id : 0;
     if (g_params_hmac_valid && (!owner_uid || params_hmac_for(owner_uid))) return;
     int fd = open(sfo_path, O_RDONLY);
     if (fd < 0) return;
     uint8_t hdr[20];
     if (read(fd, hdr, 20) != 20) { close(fd); return; }
     if (hdr[0] != 0 || hdr[1] != 'P' || hdr[2] != 'S' || hdr[3] != 'F') { close(fd); return; }
     uint32_t koff, doff, nent;
     memcpy(&koff, hdr + 8, 4);
     memcpy(&doff, hdr + 12, 4);
     memcpy(&nent, hdr + 16, 4);
     for (uint32_t i = 0; i < nent; i++) {
         uint8_t idx[16];
         pread(fd, idx, 16, 20 + i * 16);
         uint16_t ko; memcpy(&ko, idx, 2);
         char kname[32] = {0};
         pread(fd, kname, 31, koff + ko);
         if (strcmp(kname, "PARAMS") == 0) {
             uint32_t d_off;
             memcpy(&d_off, idx + 12, 4);
             uint8_t candidate[32];
             pread(fd, candidate, 32, doff + d_off + 0x08);
             int valid = 0;
             for (int b = 0; b < 32; b++)
                 if (candidate[b]) { valid = 1; break; }
             if (valid) {
                 if (!g_params_hmac_valid) memcpy(g_params_hmac, candidate, 32);
                 g_params_hmac_valid = 1;
                 params_hmac_store(owner_uid, candidate);
                 logprintf("[Flan Saves] Cached PARAMS HMAC: %02x%02x%02x%02x...\n",
                           candidate[0], candidate[1], candidate[2], candidate[3]);
             }
             break;
         }
     }
     close(fd);
 }

 /* In-memory variant: PS5PARAM blobs are parsed without touching the PFS. */
 static void cache_params_hmac_mem(const uint8_t *buf, size_t size) {
     if (!buf || size < 20) return;
     sfo_info_t owner;
     uint32_t owner_uid = parse_sfo_mem(buf, size, &owner) == 0 ? owner.user_id : 0;
     if (g_params_hmac_valid && (!owner_uid || params_hmac_for(owner_uid))) return;
     if (buf[0] != 0 || buf[1] != 'P' || buf[2] != 'S' || buf[3] != 'F') return;
     uint32_t koff, doff, nent;
     memcpy(&koff, buf + 8, 4);
     memcpy(&doff, buf + 12, 4);
     memcpy(&nent, buf + 16, 4);
     if (nent > (size - 20) / 16 || koff >= size || doff >= size) return;
     for (uint32_t i = 0; i < nent; i++) {
         const uint8_t *idx = buf + 20 + i * 16;
         uint16_t ko;
         uint32_t d_off, plen;
         memcpy(&ko, idx, 2);
         memcpy(&plen, idx + 4, 4);
         memcpy(&d_off, idx + 12, 4);
         uint64_t kpos = (uint64_t)koff + ko;
         if (kpos >= size) continue;
         if (strnlen((const char *)(buf + kpos), size - (size_t)kpos) == size - (size_t)kpos)
             continue;
         if (strcmp((const char *)(buf + kpos), "PARAMS") != 0) continue;
         uint64_t vpos = (uint64_t)doff + d_off + 0x08;
         if (plen < 0x28 || vpos + 32 > size) break;
         const uint8_t *candidate = buf + vpos;
         int valid = 0;
         for (int b = 0; b < 32; b++)
             if (candidate[b]) { valid = 1; break; }
         if (valid) {
             if (!g_params_hmac_valid) memcpy(g_params_hmac, candidate, 32);
             g_params_hmac_valid = 1;
             params_hmac_store(owner_uid, candidate);
             logprintf("[Flan Saves] Cached PARAMS HMAC from blob: %02x%02x%02x%02x...\n",
                       candidate[0], candidate[1], candidate[2], candidate[3]);
         }
         break;
     }
 }

 /* Write an SFO buffer to a path (used to restore the real metadata into a
  * freshly mounted PFS so the rest of the pipeline sees the correct values). */
 static int install_sfo_file(const char *path, const uint8_t *buf, uint32_t len) {
     if (!path || !sfo_bytes_valid(buf, len)) return -1;
     int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0777);
     if (fd < 0) return -1;
     garlic_upload_t u = {.expected=len, .received=len, .crc=UINT32_C(0xffffffff)};
     uint8_t check[4096];
     garlic_upload_write(fd, buf, len, &u);
     if (garlic_upload_finish(fd, path, &u, check, sizeof(check)) < 0) return -1;
     logprintf("[Flan Saves] Installed real param.sfo (%u B) -> %s\n", len, path);
     return 0;
 }

 /* Read the entire physical SFO, never a truncated prefix or cached pre-edit
  * metadata. Finalization uses this after ownership edits and before unmount. */
 int read_sfo_file(const char *path, uint8_t *buf, uint32_t cap) {
     int fd = open(path, O_RDONLY);
     if (fd < 0) return -1;
     struct stat st;
     int ok = fstat(fd, &st) == 0 && S_ISREG(st.st_mode) &&
         st.st_size >= 20 && (uint64_t)st.st_size <= cap;
     size_t total = 0, size = ok ? (size_t)st.st_size : 0;
     while (ok && total < size) {
         ssize_t n = read(fd, buf + total, size - total);
         if (n < 0 && errno == EINTR) continue;
         if (n <= 0) { ok = 0; break; }
         total += (size_t)n;
     }
     if (close(fd) < 0) ok = 0;
     int valid = ok && sfo_bytes_valid(buf, total);
     if (!valid)
         logprintf("[Flan Saves] read_sfo_file failed: path=%s ok=%d bytes=%zu sfo_valid=%d\n",
                   path, ok, total, total ? sfo_bytes_valid(buf, total) : 0);
     return valid ? (int)total : -1;
 }

 /* A cached SFO belongs only to the currently tracked image and its canonical
  * metadata path. Other saves, PS4 donor mounts and small buffers cannot reuse it. */
 static int read_effective_param_sfo(const char *sfo_path, uint8_t *buf,
                                     uint32_t bufsize, int *from_blob) {
     if (from_blob) *from_blob = 0;
     if (!sfo_path || !buf) return -1;
     char expected[MAX_PATH_LEN];
     snprintf(expected, sizeof(expected), "%s/sce_sys/param.sfo", g_mount_point);
     if (!strcmp(sfo_path, expected) && ps5param_cached_for_mount(g_mount_point)) {
         if (ps5param_cache_size() > bufsize) return -1;
         memcpy(buf, ps5param_cache_data(), ps5param_cache_size());
         if (from_blob) *from_blob = 1;
         return (int)ps5param_cache_size();
     }
     return read_sfo_file(sfo_path, buf, bufsize);
 }

 /* CMP layout-aware PS5 metadata finalization: CMP/pfs_rebuild.c. */

 /* Measure the selected mount before unmounting; parent /data or another
  * filesystem's free space must never be used as this save's allocation. */
 static int save_payload_bytes(const char *base, uint64_t *total, unsigned depth) {
     if (depth > 64) return -1;
     DIR *dir = opendir(base); if (!dir) return -1;
     struct dirent *ent; int result = 0;
     while ((ent = readdir(dir))) {
         if (!strcmp(ent->d_name,".") || !strcmp(ent->d_name,"..")) continue;
         if (!depth && chives_is_sidecar(ent->d_name)) continue;
         char path[MAX_PATH_LEN]; struct stat st;
         int n = snprintf(path,sizeof(path),"%s/%s",base,ent->d_name);
         if (n < 0 || (size_t)n >= sizeof(path) || lstat(path,&st) < 0) { result=-1; break; }
         if (S_ISDIR(st.st_mode)) {
             if (save_payload_bytes(path,total,depth+1) < 0) { result=-1; break; }
         } else if (S_ISREG(st.st_mode)) {
             if (st.st_size < 0 || (uint64_t)st.st_size > UINT64_MAX - *total) { result=-1; break; }
             *total += (uint64_t)st.st_size;
         }
     }
     closedir(dir); return result;
 }
 static int capture_save_usage(const sfo_info_t *sfo, garlic_save_usage_t *usage) {
     if (!g_mounted || !g_mount_point[0]) return -1;
     uint64_t payload = 0, capacity = 0, unit = 0, blocks = 0, free_blocks = 0;
     if (save_payload_bytes(g_mount_point,&payload,0) < 0) return -1;
     struct statfs fs;
     if (statfs(g_mount_point,&fs) == 0 && !strcmp(fs.f_mntonname,g_mount_point) &&
         fs.f_bsize && fs.f_blocks && fs.f_bfree <= fs.f_blocks &&
         fs.f_blocks <= UINT64_MAX / fs.f_bsize) {
         unit=fs.f_bsize; blocks=fs.f_blocks; free_blocks=fs.f_bfree;
     }
     const char *image = g_local_copy[0] ? g_local_copy : g_mounted_path;
     chives_geometry_t geometry;
     if (image[0] && chives_read_image(image,&geometry) == 0)
         capacity=geometry.block_count*geometry.block_size_bytes;
     logprintf("[Flan Saves] Save usage input: sfo_blocks=%llu fs_unit=%llu fs_blocks=%llu fs_free=%llu payload=%llu capacity=%llu\n",
        (unsigned long long)sfo->blocks,(unsigned long long)unit,(unsigned long long)blocks,
        (unsigned long long)free_blocks,(unsigned long long)payload,(unsigned long long)capacity);
    if (garlic_save_usage(sfo->blocks,sfo->system_blocks,unit,blocks,free_blocks,payload,capacity,usage) < 0) return -1;
     logprintf("[Flan Saves] Save usage: blocks=%llu free=%llu occupied_KiB=%llu system_blocks=%llu (%s)\n",
         (unsigned long long)usage->blocks,(unsigned long long)usage->free_blocks,
         (unsigned long long)usage->size_kib,(unsigned long long)usage->system_blocks,
         usage->estimated ? "payload estimate" : "mounted filesystem");
     return 0;
 }

 /* Locate a real param.sfo anywhere under an extracted upload (the zip may be
  * rooted at <title_id>/<save_name>/).  Root-level sce_sys is checked first. */
 static int find_real_sfo(const char *base, char *out, size_t outsz, int depth) {
     if (!base || depth > 4) return -1;
     char p[MAX_PATH_LEN];
     snprintf(p, sizeof(p), "%s/sce_sys/param.sfo", base);
     int fd = open(p, O_RDONLY);
     if (fd >= 0) {
         struct stat st;
         if (fstat(fd, &st) == 0 && st.st_size >= 20 && st.st_size <= 0x8000) {
             uint8_t *b = malloc((size_t)st.st_size);
             if (b) {
                 ssize_t rn = read(fd, b, (size_t)st.st_size);
                 int ok = (rn == st.st_size && sfo_bytes_valid(b, (size_t)rn));
                 free(b);
                 if (ok) {
                     close(fd);
                     snprintf(out, outsz, "%s", p);
                     return 0;
                 }
             }
         }
         close(fd);
     }
     DIR *d = opendir(base);
     if (!d) return -1;
     struct dirent *e;
     int found = -1;
     while ((e = readdir(d))) {
         if (e->d_name[0] == '.') continue;
         char sub[MAX_PATH_LEN];
         snprintf(sub, sizeof(sub), "%s/%s", base, e->d_name);
         struct stat st;
         if (stat(sub, &st) == 0 && S_ISDIR(st.st_mode)) {
             if (find_real_sfo(sub, out, outsz, depth + 1) == 0) { found = 0; break; }
         }
     }
     closedir(d);
     return found;
 }

 static int mount_nested_save_image(const char *tmp,const char *mount) {
     char nested[MAX_PATH_LEN];
     snprintf(nested,sizeof(nested),"%s/save",mount);
     int fd=open(nested,O_RDONLY);
     if (fd < 0) return -1;
     uint8_t header[0x370];
     struct stat st;
     ssize_t got=fstat(fd,&st) == 0 && st.st_size >= (off_t)sizeof(header) ?
         read(fd,header,sizeof(header)) : -1;
     close(fd);
     chives_geometry_t geometry;
     if (got != (ssize_t)sizeof(header) ||
         chives_from_header(header,sizeof(header),(uint64_t)st.st_size,&geometry) < 0 ||
         geometry.is_ps4 || geometry.block_count*geometry.block_size_bytes != (uint64_t)st.st_size)
         return -1;
     const char *copy="/data/save_files/_tmp_nested";
     unlink(copy);
     if (copy_file(nested,copy) < 0) { unlink(copy); return -1; }
     sync();
     if (unmount_save() < 0 || rename(copy,tmp) < 0) { unlink(copy); return -1; }
     int ret=mount_by_path(tmp);
     if (ret >= 0)
         logprintf("[Flan Saves] Imported nested PS5 save image from outer container\n");
     return ret;
 }

 /* ── Generate minimal param.sfo ────────────────────────────────── */
 static int generate_sfo(const char *path, const char *title_id, const char *dir_name,
                         const char *main_title, const char *sub_title,
                         uint64_t account_id, uint64_t blocks, uint64_t system_blocks,
                         uint32_t user_id, const char *game_title_id, int is_ps4,
                         const uint8_t *params_hmac) {
     /*
      * SFO format: header + index entries + key table + data table
      * All 15 standard PS5 save entries, matching real console output.
      * fmt: 0x0004 = raw binary, 0x0204 = utf8 string, 0x0404 = uint32
      */
     #define SFO_MAX 4096
     uint8_t buf[SFO_MAX];
     memset(buf, 0, sizeof(buf));

     const char *keys[] = {
         "ACCOUNT_ID", "ATTRIBUTE", "CATEGORY", "DETAIL", "FORMAT",
         "LINEAGE_ID", "MAINTITLE", "PARAMS", "SAVEDATA_BLOCKS",
         "SAVEDATA_DIRECTORY", "SAVEDATA_LIST_PARAM", "SAVEDATA_REVISION",
         "SUBTITLE", "SYSTEM_BLOCKS", "TITLE_ID"
     };
     int nkeys = 15;

     /* Calculate offsets */
     uint32_t key_off = 20 + nkeys * 16;
     uint32_t key_total = 0;
     for (int i = 0; i < nkeys; i++)
         key_total += strlen(keys[i]) + 1;
     uint32_t data_off = key_off + key_total;
     if (data_off % 4) data_off += 4 - (data_off % 4);

     /* Header */
     buf[0] = 0x00; buf[1] = 0x50; buf[2] = 0x53; buf[3] = 0x46;
     buf[4] = 0x01; buf[5] = 0x01;
     memcpy(buf + 8, &key_off, 4);
     memcpy(buf + 12, &data_off, 4);
     uint32_t ne = nkeys;
     memcpy(buf + 16, &ne, 4);

     /* Build key table */
     uint32_t kpos = 0;
     for (int i = 0; i < nkeys; i++) {
         size_t kl = strlen(keys[i]) + 1;
         memcpy(buf + key_off + kpos, keys[i], kl);
         kpos += kl;
     }

     const char *fmt_str = is_ps4 ? "obs" : "ppr";

     /* Build index + data */
     uint32_t dpos = 0;
     kpos = 0;
     for (int i = 0; i < nkeys; i++) {
         uint8_t *idx = buf + 20 + i * 16;
         uint16_t ko = kpos;
         memcpy(idx, &ko, 2);

         uint32_t param_len = 0, param_max = 0;
         uint16_t param_fmt = 0x0204;

         if (strcmp(keys[i], "ACCOUNT_ID") == 0) {
             param_fmt = 0x0004; param_len = 8; param_max = 8;
             memcpy(buf + data_off + dpos, &account_id, 8);
         } else if (strcmp(keys[i], "ATTRIBUTE") == 0) {
             param_fmt = 0x0404; param_len = 4; param_max = 4;
         } else if (strcmp(keys[i], "CATEGORY") == 0) {
             param_len = 3; param_max = 4;
             memcpy(buf + data_off + dpos, "sd", 3);
         } else if (strcmp(keys[i], "DETAIL") == 0) {
             param_len = 1; param_max = 1024;
         } else if (strcmp(keys[i], "FORMAT") == 0) {
             param_len = 3; param_max = 4;
             memcpy(buf + data_off + dpos, fmt_str, 3);
         } else if (strcmp(keys[i], "LINEAGE_ID") == 0) {
             param_fmt = 0x0004; param_len = 16; param_max = 16;
         } else if (strcmp(keys[i], "MAINTITLE") == 0) {
             const char *t = main_title && main_title[0] ? main_title : title_id;
             param_len = strlen(t) + 1; param_max = 128;
             if (param_len > param_max) param_len = param_max;
             memcpy(buf + data_off + dpos, t, param_len);
         } else if (strcmp(keys[i], "PARAMS") == 0) {
             param_fmt = 0x0004; param_len = 1024; param_max = 1024;
             /* PARAMS internal structure (psdevwiki + RE):
              * 0x00: reserved (0), 0x04: user_id, 0x08: HMAC (32B, needs key),
              * 0x28: flags (1), 0x2C: title_id (12B), 0x38: game_title_id (12B),
              * 0x54: unknown (2) */
             uint8_t *p = buf + data_off + dpos;
             uint32_t uid = user_id;
             memcpy(p + 0x04, &uid, 4);
             if (params_hmac) memcpy(p + 0x08, params_hmac, 32);
             uint32_t flags = 1;
             memcpy(p + 0x28, &flags, 4);
             strncpy((char *)(p + 0x2C), title_id, 12);
             const char *gtid = game_title_id && game_title_id[0] ? game_title_id : title_id;
             strncpy((char *)(p + 0x38), gtid, 12);
             uint32_t unk2 = 2;
             memcpy(p + 0x54, &unk2, 4);
         } else if (strcmp(keys[i], "SAVEDATA_BLOCKS") == 0) {
             param_fmt = 0x0004; param_len = 8; param_max = 8;
             memcpy(buf + data_off + dpos, &blocks, 8);
         } else if (strcmp(keys[i], "SAVEDATA_DIRECTORY") == 0) {
             const char *d = dir_name && dir_name[0] ? dir_name : "savedata0";
             param_len = strlen(d) + 1; param_max = 32;
             if (param_len > param_max) param_len = param_max;
             memcpy(buf + data_off + dpos, d, param_len);
         } else if (strcmp(keys[i], "SAVEDATA_LIST_PARAM") == 0) {
             param_fmt = 0x0404; param_len = 4; param_max = 4;
         } else if (strcmp(keys[i], "SAVEDATA_REVISION") == 0) {
             param_fmt = 0x0004; param_len = 16; param_max = 16;
         } else if (strcmp(keys[i], "SUBTITLE") == 0) {
             const char *st = sub_title && sub_title[0] ? sub_title : "";
             param_len = strlen(st) + 1; param_max = 128;
             if (param_len > param_max) param_len = param_max;
             memcpy(buf + data_off + dpos, st, param_len);
         } else if (strcmp(keys[i], "SYSTEM_BLOCKS") == 0) {
             param_fmt = 0x0004; param_len = 8; param_max = 8;
             memcpy(buf + data_off + dpos, &system_blocks, 8);
         } else if (strcmp(keys[i], "TITLE_ID") == 0) {
             param_len = strlen(title_id) + 1; param_max = 12;
             if (param_len > param_max) param_len = param_max;
             memcpy(buf + data_off + dpos, title_id, param_len);
         }

         memcpy(idx + 2, &param_fmt, 2);
         memcpy(idx + 4, &param_len, 4);
         memcpy(idx + 8, &param_max, 4);
         memcpy(idx + 12, &dpos, 4);
         dpos += param_max;
         kpos += strlen(keys[i]) + 1;
     }

     uint32_t total = data_off + dpos;
     int fd = open(path, O_CREAT | O_WRONLY | O_TRUNC, 0777);
     if (fd < 0) return -1;
     write(fd, buf, total);
     close(fd);
     logprintf("[Flan Saves] Generated param.sfo: %s (title=%s dir=%s fmt=%s)\n",
               path, title_id, dir_name, fmt_str);
     return 0;
 }

 /* ── Recursive mkdir helper ────────────────────────────────────── */
 static void recursive_mkdir(const char *path) {
     char tmp[MAX_PATH_LEN];
     snprintf(tmp, sizeof(tmp), "%s", path);
     for (char *p = tmp + 1; *p; p++) {
         if (*p == '/') {
             *p = 0;
             mkdir(tmp, 0777);
             *p = '/';
         }
     }
     mkdir(tmp, 0777);
 }

 /* ── CRC32 ─────────────────────────────────────────────────────── */
 static uint32_t crc_tab[256];
 static void init_crc(void) {
     for (uint32_t i = 0; i < 256; i++) {
         uint32_t c = i;
         for (int j = 0; j < 8; j++) c = (c >> 1) ^ (c & 1 ? 0xEDB88320 : 0);
         crc_tab[i] = c;
     }
 }
 static uint32_t calc_crc(const uint8_t *buf, size_t len) {
     uint32_t c = 0xFFFFFFFF;
     for (size_t i = 0; i < len; i++) c = crc_tab[(c ^ buf[i]) & 0xFF] ^ (c >> 8);
     return c ^ 0xFFFFFFFF;
 }

 /* ── Zip streaming (download) ──────────────────────────────────── */
 typedef struct { char name[512]; uint32_t crc; uint32_t size; uint32_t offset; } zip_entry_t;
 #define MAX_ZIP_ENTRIES 4096

 static void collect_files(const char *base, const char *prefix,
                           zip_entry_t *entries, int *count) {
     char dirpath[MAX_PATH_LEN];
     if (prefix[0])
         snprintf(dirpath, sizeof(dirpath), "%s/%s", base, prefix);
     else
         snprintf(dirpath, sizeof(dirpath), "%s", base);

     DIR *d = opendir(dirpath);
     if (!d) return;

     struct dirent *ent;
     while ((ent = readdir(d)) && *count < MAX_ZIP_ENTRIES) {
         if (ent->d_name[0] == '.') continue;
         char relpath[MAX_PATH_LEN];
         if (prefix[0])
             snprintf(relpath, sizeof(relpath), "%s/%s", prefix, ent->d_name);
         else
             snprintf(relpath, sizeof(relpath), "%s", ent->d_name);
         char fullpath[MAX_PATH_LEN];
         snprintf(fullpath, sizeof(fullpath), "%s/%s", base, relpath);
         struct stat st;
         if (stat(fullpath, &st) < 0) continue;
         if (S_ISDIR(st.st_mode)) {
             collect_files(base, relpath, entries, count);
         } else if (S_ISREG(st.st_mode)) {
             zip_entry_t *e = &entries[*count];
             snprintf(e->name, sizeof(e->name), "%s", relpath);
             e->size = (uint32_t)st.st_size;
             e->crc = 0;
             e->offset = 0;
             (*count)++;
         }
     }
     closedir(d);
 }

 /* A closed/aborted browser socket must stop output promptly; retry partial
  * sends rather than silently dropping the rest of a large buffer. */
 static int save_socket_send(int sock,const void *data,size_t size) {
     const unsigned char *p=data;
     while(size){
         ssize_t n=send(sock,p,size,0);
         if(n<0&&errno==EINTR)continue;
         if(n<=0)return -1;
         p+=(size_t)n;size-=(size_t)n;
     }
     return 0;
 }

 static void zip_send(int sock, const char *base, const char *metadata, const char *root) {
     zip_entry_t *entries = malloc((MAX_ZIP_ENTRIES + 5) * sizeof(zip_entry_t));
     if (!entries) return;
     int count = 0;
     collect_files(base, "", entries, &count);
     size_t root_len = root && root[0] ? strlen(root) : 0;
     if (root_len) {
         for (int i = 0; i < count; i++) {
             char relative[MAX_PATH_LEN];
             snprintf(relative,sizeof(relative),"%s",entries[i].name);
             snprintf(entries[i].name,sizeof(entries[i].name),"%s/%s",root,relative);
         }
     }
     int real_sfo = ps5param_cached_for_mount(base);
     if (real_sfo) {
         int found = 0;
         for (int i = 0; i < count; i++) {
             const char *relative = root_len ? entries[i].name + root_len + 1 : entries[i].name;
             if (ps5param_is_sfo_name(relative)) found = 1;
         }
         if (!found) {
             memset(&entries[count], 0, sizeof(entries[count]));
             snprintf(entries[count].name, sizeof(entries[count].name),
                      root_len ? "%s/sce_sys/param.sfo" : "sce_sys/param.sfo", root);
             entries[count++].size = ps5param_cache_size();
         }
     }
     if (metadata) {
         for (int i = 0; i < count; i++) {
             const char *relative = root_len ? entries[i].name + root_len + 1 : entries[i].name;
             if (chives_is_sidecar(relative)) entries[i--] = entries[--count];
         }
         memset(&entries[count],0,sizeof(entries[count]));
         snprintf(entries[count].name,sizeof(entries[count].name),"chives.json");
         entries[count++].size = (uint32_t)strlen(metadata);
     }

     uint8_t original_key[32] = {0};
     char original_size[32] = {0};
     char original_image[MAX_PATH_LEN] = {0};
     if (real_sfo) {
         const char *image = g_local_copy[0] ? g_local_copy : g_mounted_path;
         struct stat st;
         garlic_key_capture_t candidate;
         uint64_t image_size = 0;
         int key_result = stat(image,&st) == 0 ? save_key_capture_image(image,&candidate,&image_size) : -1;
         if (!key_result || key_result == GARLIC_KEY_ERR_EMPTY) {
             snprintf(original_image,sizeof(original_image),"%s",image);
             snprintf(original_size,sizeof(original_size),"%lld",(long long)st.st_size);
             for (int i = 0; i < 32; i++) {
                 char hex[3] = {candidate.unwrapped_key_hex[i*2],candidate.unwrapped_key_hex[i*2+1],0};
                 original_key[i] = (uint8_t)strtol(hex,NULL,16);
             }
             garlic_key_wipe(&candidate,sizeof(candidate));
             memset(&entries[count],0,sizeof(entries[count]));
             snprintf(entries[count].name,sizeof(entries[count].name),"PS5IMAGE");
             entries[count++].size = (uint32_t)st.st_size;
             memset(&entries[count],0,sizeof(entries[count]));
             snprintf(entries[count].name,sizeof(entries[count].name),"PS5KEY");
             entries[count++].size = sizeof(original_key);
             memset(&entries[count],0,sizeof(entries[count]));
             snprintf(entries[count].name,sizeof(entries[count].name),"PS5PARAM_SIZE");
             entries[count++].size = (uint32_t)strlen(original_size);
         } else {
             logprintf("[Flan Saves] CoW sidecar key capture failed: %d image=%s\n",key_result,image);
         }
     }

     uint32_t offset = 0;
     for (int i = 0; i < count; i++) {
         zip_entry_t *e = &entries[i];
         e->offset = offset;
         uint16_t nlen = strlen(e->name);
         int virtual_metadata = metadata && chives_is_sidecar(e->name);
         int cow_image = original_image[0] && !strcmp(e->name,"PS5IMAGE");
         int cow_key = original_image[0] && !strcmp(e->name,"PS5KEY");
         int cow_size = original_image[0] && !strcmp(e->name,"PS5PARAM_SIZE");
         const char *relative = root_len && !virtual_metadata && !cow_image && !cow_key && !cow_size
             ? e->name + root_len + 1 : e->name;

         char fullpath[MAX_PATH_LEN];
         if (cow_image) snprintf(fullpath,sizeof(fullpath),"%s",original_image);
         else snprintf(fullpath, sizeof(fullpath), "%s/%s", base, relative);
         int virtual_sfo = real_sfo && ps5param_is_sfo_name(relative);
         int fd = -1;
         uint8_t *fdata = NULL;
         if(virtual_metadata){
             fdata=malloc(e->size);if(fdata)memcpy(fdata,metadata,e->size);
         }else if(virtual_sfo){
             e->size=ps5param_cache_size();
             fdata=malloc(e->size);if(fdata)memcpy(fdata,ps5param_cache_data(),e->size);
         }else if(cow_key){
             fdata=malloc(sizeof(original_key));
             if(fdata)memcpy(fdata,original_key,sizeof(original_key));
         }else if(cow_size){
             e->size=(uint32_t)strlen(original_size);
             fdata=malloc(e->size);if(fdata)memcpy(fdata,original_size,e->size);
         }else{
             fd=open(fullpath,O_RDONLY);
             if(fd>=0&&e->size>0){fdata=malloc(e->size);if(fdata){ssize_t nread=read(fd,fdata,e->size);(void)nread;}close(fd);}
             else if(fd>=0)close(fd);
         }
         if (e->size && !fdata) goto zip_done;
         e->crc = fdata ? calc_crc(fdata, e->size) : 0;

         uint8_t lh[30]; memset(lh, 0, 30);
         lh[0]=0x50; lh[1]=0x4b; lh[2]=0x03; lh[3]=0x04;
         lh[4]=20;
         memcpy(lh+14, &e->crc, 4);
         memcpy(lh+18, &e->size, 4);
         memcpy(lh+22, &e->size, 4);
         memcpy(lh+26, &nlen, 2);
         if(save_socket_send(sock,lh,30)<0||save_socket_send(sock,e->name,nlen)<0||
            (fdata&&save_socket_send(sock,fdata,e->size)<0)) {free(fdata);goto zip_done;}
         free(fdata);
         offset += 30 + nlen + e->size;
     }

     uint32_t cd_offset = offset;
     for (int i = 0; i < count; i++) {
         zip_entry_t *e = &entries[i];
         uint16_t nlen = strlen(e->name);
         uint8_t cd[46]; memset(cd, 0, 46);
         cd[0]=0x50; cd[1]=0x4b; cd[2]=0x01; cd[3]=0x02;
         cd[4]=20; cd[6]=20;
         memcpy(cd+16, &e->crc, 4);
         memcpy(cd+20, &e->size, 4);
         memcpy(cd+24, &e->size, 4);
         memcpy(cd+28, &nlen, 2);
         memcpy(cd+42, &e->offset, 4);
         if(save_socket_send(sock,cd,46)<0||save_socket_send(sock,e->name,nlen)<0)goto zip_done;
         offset += 46 + nlen;
     }
     uint32_t cd_size = offset - cd_offset;

     uint8_t ecd[22]; memset(ecd, 0, 22);
     ecd[0]=0x50; ecd[1]=0x4b; ecd[2]=0x05; ecd[3]=0x06;
     uint16_t cnt16 = (uint16_t)count;
     memcpy(ecd+8, &cnt16, 2);
     memcpy(ecd+10, &cnt16, 2);
     memcpy(ecd+12, &cd_size, 4);
     memcpy(ecd+16, &cd_offset, 4);
     save_socket_send(sock,ecd,22);
 zip_done:
     garlic_key_wipe(original_key,sizeof(original_key));
     free(entries);
 }

 /* ── Zip streaming for specific files by path ──────────────────── */
 typedef struct { const char *path; const char *name; } zip_file_t;

 typedef int (*zip_write_fn)(void *ctx, const void *buf, size_t len);
 typedef struct {
     zip_write_fn write;
     void *ctx;
     uint64_t bytes;
 } zip_sink_t;

 static int socket_zip_write(void *ctx, const void *buf, size_t len) {
     int sock = *(int *)ctx;
     return send_all_fd(sock, buf, len);
 }

 typedef struct {
     uint8_t *data;
     size_t len;
     size_t cap;
 } mem_buf_t;

 static int mem_zip_write(void *ctx, const void *buf, size_t len) {
     mem_buf_t *m = (mem_buf_t *)ctx;
     if (m->len + len > m->cap) {
         size_t newcap = m->cap ? m->cap * 2 : 1024 * 1024;
         while (newcap < m->len + len) newcap *= 2;
         uint8_t *p = realloc(m->data, newcap);
         if (!p) return -1;
         m->data = p;
         m->cap = newcap;
     }
     memcpy(m->data + m->len, buf, len);
     m->len += len;
     return 0;
 }

 static int zip_sink_write(zip_sink_t *sink, const void *buf, size_t len) {
     if (!sink || !sink->write) return -1;
     if (len == 0) return 0;
     if (sink->write(sink->ctx, buf, len) < 0) return -1;
     sink->bytes += len;
     return 0;
 }

 static int zip_write_files(zip_sink_t *sink, const zip_file_t *files, int nfiles, char *iobuf) {
     zip_entry_t *entries = malloc(nfiles * sizeof(zip_entry_t));
     if (!entries) return -1;

     uint32_t offset = 0;
     for (int i = 0; i < nfiles; i++) {
         zip_entry_t *e = &entries[i];
         snprintf(e->name, sizeof(e->name), "%s", files[i].name);

         struct stat st;
         if (stat(files[i].path, &st) < 0) { e->size = 0; e->crc = 0; e->offset = offset; continue; }
         e->size = (uint32_t)st.st_size;
         e->offset = offset;

         int fd = open(files[i].path, O_RDONLY);
         if (fd < 0) { e->crc = 0; continue; }

         /* Stream: compute CRC while sending */
         uint16_t nlen = strlen(e->name);
         /* Send local header with CRC=0, will use data descriptor */
         uint8_t lh[30]; memset(lh, 0, 30);
         lh[0]=0x50; lh[1]=0x4b; lh[2]=0x03; lh[3]=0x04;
         lh[4]=20;
         lh[6]=0x08; /* flag: data descriptor follows — CRC+sizes must be 0 */
         memcpy(lh+26, &nlen, 2);
         if (zip_sink_write(sink, lh, 30) < 0 ||
             zip_sink_write(sink, e->name, nlen) < 0) {
             close(fd);
             free(entries);
             return -1;
         }

         uint32_t crc = 0xFFFFFFFF;
         char *buf = iobuf;
         ssize_t nr;
         while ((nr = read(fd, buf, BUF_SIZE)) > 0) {
             for (ssize_t j = 0; j < nr; j++) {
                 crc ^= (uint8_t)buf[j];
                 for (int k = 0; k < 8; k++)
                     crc = (crc >> 1) ^ (0xEDB88320 & (-(crc & 1)));
             }
             if (zip_sink_write(sink, buf, (size_t)nr) < 0) {
                 close(fd);
                 free(entries);
                 return -1;
             }
         }
         close(fd);
         crc ^= 0xFFFFFFFF;
         e->crc = crc;

         /* Data descriptor */
         uint8_t dd[16];
         dd[0]=0x50; dd[1]=0x4b; dd[2]=0x07; dd[3]=0x08;
         memcpy(dd+4, &e->crc, 4);
         memcpy(dd+8, &e->size, 4);
         memcpy(dd+12, &e->size, 4);
         if (zip_sink_write(sink, dd, 16) < 0) {
             free(entries);
             return -1;
         }

         offset += 30 + nlen + e->size + 16;
     }

     uint32_t cd_offset = offset;
     for (int i = 0; i < nfiles; i++) {
         zip_entry_t *e = &entries[i];
         uint16_t nlen = strlen(e->name);
         uint8_t cd[46]; memset(cd, 0, 46);
         cd[0]=0x50; cd[1]=0x4b; cd[2]=0x01; cd[3]=0x02;
         cd[4]=20; cd[6]=20;
         memcpy(cd+16, &e->crc, 4);
         memcpy(cd+20, &e->size, 4);
         memcpy(cd+24, &e->size, 4);
         memcpy(cd+28, &nlen, 2);
         memcpy(cd+42, &e->offset, 4);
         if (zip_sink_write(sink, cd, 46) < 0 ||
             zip_sink_write(sink, e->name, nlen) < 0) {
             free(entries);
             return -1;
         }
         offset += 46 + nlen;
     }
     uint32_t cd_size = offset - cd_offset;

     uint8_t ecd[22]; memset(ecd, 0, 22);
     ecd[0]=0x50; ecd[1]=0x4b; ecd[2]=0x05; ecd[3]=0x06;
     uint16_t cnt16 = (uint16_t)nfiles;
     memcpy(ecd+8, &cnt16, 2);
     memcpy(ecd+10, &cnt16, 2);
     memcpy(ecd+12, &cd_size, 4);
     memcpy(ecd+16, &cd_offset, 4);
     if (zip_sink_write(sink, ecd, 22) < 0) {
         free(entries);
         return -1;
     }
     free(entries);
     return 0;
 }

 static void zip_send_files(int sock, const zip_file_t *files, int nfiles, char *iobuf) {
     zip_sink_t sink;
     sink.write = socket_zip_write;
     sink.ctx = &sock;
     sink.bytes = 0;
     zip_write_files(&sink, files, nfiles, iobuf);
 }

 typedef struct {
     int is_title;
     int auto_job;
     save_entry_t save;
     char title_id[32];
    char user_id[16];
 } cloud_job_args_t;

 static int cloud_start_job(cloud_job_args_t *job, char *err, size_t err_sz);

 static int file_zip_write(void *ctx, const void *buf, size_t len) {
     int fd = *(int *)ctx;
     const char *p = (const char *)buf;
     size_t off = 0;
     while (off < len) {
         ssize_t wr = write(fd, p + off, len - off);
         if (wr <= 0) return -1;
         off += (size_t)wr;
     }
     return 0;
 }

 static void cloud_timestamp(char *out, size_t out_sz) {
     time_t now = time(NULL);
     struct tm tmv;
     memset(&tmv, 0, sizeof(tmv));
     localtime_r(&now, &tmv);
     snprintf(out, out_sz, "%04d%02d%02d-%02d%02d%02d",
              tmv.tm_year + 1900, tmv.tm_mon + 1, tmv.tm_mday,
              tmv.tm_hour, tmv.tm_min, tmv.tm_sec);
 }

 static void cloud_remote_dir(const cloud_config_t *cfg, const char *title_id,
                              const char *user_id, char *out, size_t out_sz) {
     const char *uid = (user_id && user_id[0]) ? user_id : "system";
     char base[512];
     snprintf(base, sizeof(base), "%s", cfg->ftp.remote_path[0] ? cfg->ftp.remote_path : "/");
     size_t len = strlen(base);
     while (len > 1 && base[len - 1] == '/') base[--len] = 0;
     snprintf(out, out_sz, "%s/%s/%s", base, title_id, uid);
 }

 static void cloud_backup_file_dir(const char *base_path, const char *title_id,
                                   const char *user_id, char *out, size_t out_sz) {
     const char *uid = (user_id && user_id[0]) ? user_id : "all";
     char base[MAX_PATH_LEN];
    snprintf(base, sizeof(base), "%s", base_path && base_path[0] ? base_path : BACKUP_DEFAULT_LOCAL_DIR);
     size_t len = strlen(base);
     while (len > 1 && base[len - 1] == '/') base[--len] = 0;
     snprintf(out, out_sz, "%s/%s/%s", base, title_id, uid);
 }

static int cloud_stage_zip_file(const char *filename, const zip_file_t *files, int nfiles,
                                char *iobuf, char *out_path, size_t out_path_sz,
                                char *err, size_t err_sz) {
    mkdir("/data", 0777);
    mkdir("/data/flan-saves", 0777);
    mkdir(BACKUP_TMP_DIR, 0777);
    char final_path[MAX_PATH_LEN], tmp_path[MAX_PATH_LEN];
    snprintf(final_path, sizeof(final_path), "%s/%s", BACKUP_TMP_DIR, filename);
    snprintf(tmp_path, sizeof(tmp_path), "%s.tmp", final_path);

    int fd = open(tmp_path, O_CREAT | O_WRONLY | O_TRUNC, 0600);
    if (fd < 0) {
        snprintf(err, err_sz, "Cannot create staging ZIP: %s", tmp_path);
        return -1;
    }

    zip_sink_t sink;
    sink.write = file_zip_write;
    sink.ctx = &fd;
    sink.bytes = 0;
    int zr = zip_write_files(&sink, files, nfiles, iobuf);
    if (zr < 0) {
        close(fd);
        unlink(tmp_path);
        snprintf(err, err_sz, "Failed while writing staging ZIP");
        return -1;
    }
    fsync(fd);
    close(fd);
    if (rename(tmp_path, final_path) < 0) {
        unlink(tmp_path);
        snprintf(err, err_sz, "Failed to finalize staging ZIP");
        return -1;
    }
    snprintf(out_path, out_path_sz, "%s", final_path);
    return 0;
}

static int cloud_copy_file_atomic(const char *src, const char *dst, char *err, size_t err_sz) {
    char tmp[MAX_PATH_LEN];
    snprintf(tmp, sizeof(tmp), "%s.tmp", dst);
    if (copy_file(src, tmp) < 0) {
        unlink(tmp);
        snprintf(err, err_sz, "Failed to copy backup file");
        return -1;
    }
    if (rename(tmp, dst) < 0) {
        unlink(tmp);
        snprintf(err, err_sz, "Failed to finalize backup file");
        return -1;
    }
    return 0;
}

static int cloud_copy_staged_zip_target(const char *stage_path, const char *base_path,
                                        const char *title_id, const char *user_id,
                                        const char *filename, char *out_path, size_t out_path_sz,
                                        char *err, size_t err_sz) {
    if (!base_path || !base_path[0]) {
        snprintf(err, err_sz, "Backup folder is not configured");
        return -1;
    }
    char dir[MAX_PATH_LEN];
    cloud_backup_file_dir(base_path, title_id, user_id, dir, sizeof(dir));
    recursive_mkdir(dir);
    char final_path[MAX_PATH_LEN];
    snprintf(final_path, sizeof(final_path), "%s/%s", dir, filename);
    if (cloud_copy_file_atomic(stage_path, final_path, err, err_sz) < 0) return -1;
    if (out_path && out_path_sz)
        snprintf(out_path, out_path_sz, "%s", final_path);
    return 0;
}

static int cloud_queue_staged_zip(const char *stage_path, const char *filename,
                                  char *err, size_t err_sz) {
    mkdir("/data", 0777);
    mkdir("/data/flan-saves", 0777);
    mkdir(CLOUD_QUEUE_DIR, 0777);
    char path[MAX_PATH_LEN];
    snprintf(path, sizeof(path), "%s/%s", CLOUD_QUEUE_DIR, filename);
    return cloud_copy_file_atomic(stage_path, path, err, err_sz);
}

static int cloud_upload_zip_file(const cloud_config_t *cfg, const char *remote_dir,
                                 const char *remote_name, const char *stage_path,
                                 char *iobuf, char *err, size_t err_sz) {
    ftp_client_t ftp;
    if (ftp_connect_login(&ftp, &cfg->ftp, err, err_sz) < 0) return -1;
    if (ftp_cwd_mkdirs(&ftp, remote_dir, err, err_sz) < 0) {
        ftp_close(&ftp);
        return -1;
    }
    int data_sock = ftp_begin_stor(&ftp, remote_name, err, err_sz);
    if (data_sock < 0) {
        ftp_close(&ftp);
        return -1;
    }
    int fd = open(stage_path, O_RDONLY);
    if (fd < 0) {
        close(data_sock);
        ftp_close(&ftp);
        snprintf(err, err_sz, "Cannot read staging ZIP");
        return -1;
    }
    ssize_t nr;
    while ((nr = read(fd, iobuf, BUF_SIZE)) > 0) {
        if (send_all_fd(data_sock, iobuf, (size_t)nr) < 0) {
            close(fd);
            close(data_sock);
            ftp_close(&ftp);
            snprintf(err, err_sz, "Failed while streaming staged ZIP to FTP");
            return -1;
        }
    }
    close(fd);
    if (nr < 0) {
        close(data_sock);
        ftp_close(&ftp);
        snprintf(err, err_sz, "Failed to read staging ZIP");
        return -1;
    }
    if (ftp_finish_stor(&ftp, data_sock, err, err_sz) < 0) {
        ftp_close(&ftp);
        return -1;
    }
    ftp_close(&ftp);
    return 0;
}

 static int cloud_build_single_files(const save_entry_t *s, zip_file_t *files,
                                     char names[][512], char *bin_path,
                                     int *nfiles) {
     *nfiles = 0;
     struct stat st;
     if (stat(s->path, &st) < 0 || !S_ISREG(st.st_mode)) return -1;

     snprintf(names[*nfiles], 512, "%s/%s", s->title_id, s->save_name);
     files[*nfiles].path = s->path;
     files[*nfiles].name = names[*nfiles];
     (*nfiles)++;

     if (s->is_ps4 && strncmp(s->save_name, "sdimg_", 6) == 0) {
         const char *savename = s->save_name + 6;
         char dir[MAX_PATH_LEN];
         strncpy(dir, s->path, sizeof(dir) - 1);
         dir[sizeof(dir) - 1] = 0;
         char *sl = strrchr(dir, '/');
         if (sl) *(sl + 1) = 0;
         snprintf(bin_path, MAX_PATH_LEN, "%s%s.bin", dir, savename);
         if (stat(bin_path, &st) == 0 && S_ISREG(st.st_mode)) {
             snprintf(names[*nfiles], 512, "%s/%s.bin", s->title_id, savename);
             files[*nfiles].path = bin_path;
             files[*nfiles].name = names[*nfiles];
             (*nfiles)++;
         }
     }
     return 0;
 }

 static int save_matches_profile(const save_entry_t *save, const char *uid) {
    return !uid || !uid[0] || strcmp(save->user_id, uid) == 0;
}

static void request_profile_uid(const char *url, char *uid, size_t uid_sz) {
    uid[0] = 0;
    const char *value = strstr(url, "uid=");
    if (value) url_param_decode(value + 4, uid, uid_sz);
}

static int cloud_collect_title_files(const char *title_id, const char *uid, zip_file_t **out_files,
                                      char ***out_names, char ***out_allocs,
                                      int *out_nfiles, int *out_nallocs,
                                      char *err, size_t err_sz) {
     *out_files = NULL;
     *out_names = NULL;
     *out_allocs = NULL;
     *out_nfiles = 0;
     *out_nallocs = 0;

     zip_file_t *zfiles = malloc(g_save_count * 2 * sizeof(zip_file_t));
     char **names = malloc(g_save_count * 2 * sizeof(char *));
     char **allocs = malloc(g_save_count * sizeof(char *));
     if (!zfiles || !names || !allocs) {
         free(zfiles); free(names); free(allocs);
         snprintf(err, err_sz, "Out of memory");
         return -1;
     }

     int nfiles = 0, nallocs = 0;
     for (int i = 0; i < g_save_count; i++) {
         if (strcmp(g_saves[i].title_id, title_id) != 0 || g_saves[i].is_usb ||
            !save_matches_profile(&g_saves[i], uid)) continue;
         struct stat fst;
         if (stat(g_saves[i].path, &fst) < 0 || !S_ISREG(fst.st_mode)) continue;

         names[nfiles] = malloc(512);
         if (!names[nfiles]) continue;
         if (uid[0])
            snprintf(names[nfiles], 512, "%s/%s", title_id, g_saves[i].save_name);
        else
            snprintf(names[nfiles], 512, "%s/%s/%s", title_id, g_saves[i].user_id, g_saves[i].save_name);
         zfiles[nfiles].path = g_saves[i].path;
         zfiles[nfiles].name = names[nfiles];
         nfiles++;

         if (g_saves[i].is_ps4 && strncmp(g_saves[i].save_name, "sdimg_", 6) == 0) {
             const char *savename = g_saves[i].save_name + 6;
             char dir[MAX_PATH_LEN];
             strncpy(dir, g_saves[i].path, sizeof(dir) - 1);
             dir[sizeof(dir) - 1] = 0;
             char *sl = strrchr(dir, '/');
             if (sl) *(sl + 1) = 0;
             char *bin_path = malloc(MAX_PATH_LEN);
             if (!bin_path) continue;
             snprintf(bin_path, MAX_PATH_LEN, "%s%s.bin", dir, savename);
             if (stat(bin_path, &fst) == 0 && S_ISREG(fst.st_mode)) {
                 names[nfiles] = malloc(512);
                 if (!names[nfiles]) { free(bin_path); continue; }
                 if (uid[0])
                    snprintf(names[nfiles], 512, "%s/%s.bin", title_id, savename);
                else
                    snprintf(names[nfiles], 512, "%s/%s/%s.bin", title_id, g_saves[i].user_id, savename);
                 zfiles[nfiles].path = bin_path;
                 zfiles[nfiles].name = names[nfiles];
                 allocs[nallocs++] = bin_path;
                 nfiles++;
             } else {
                 free(bin_path);
             }
         }
     }

     if (nfiles == 0) {
         free(zfiles); free(names); free(allocs);
         snprintf(err, err_sz, "No system saves found for this title");
         return -1;
     }

     *out_files = zfiles;
     *out_names = names;
     *out_allocs = allocs;
     *out_nfiles = nfiles;
     *out_nallocs = nallocs;
     return 0;
 }

 static void cloud_free_title_files(char **names, char **allocs, int nfiles, int nallocs,
                                    zip_file_t *zfiles);

 static int cloud_collect_title_files_decrypted(const char *title_id, const char *uid, zip_file_t **out_files,
                                                char ***out_names, char ***out_allocs,
                                                int *out_nfiles, int *out_nallocs,
                                                char *stage_root, size_t stage_root_sz,
                                                char *err, size_t err_sz) {
     *out_files = NULL;
     *out_names = NULL;
     *out_allocs = NULL;
     *out_nfiles = 0;
     *out_nallocs = 0;
     size_t capacity = (size_t)g_save_count * 2 + MAX_ZIP_ENTRIES;
     zip_file_t *zfiles = calloc(capacity, sizeof(zip_file_t));
     char **names = calloc(capacity, sizeof(char *));
     char **allocs = calloc(capacity, sizeof(char *));
     if (!zfiles || !names || !allocs) {
         free(zfiles); free(names); free(allocs);
         snprintf(err, err_sz, "Out of memory");
         return -1;
     }
     snprintf(stage_root, stage_root_sz, "/data/flan-saves/tmp/dec-auto/%s", title_id);
     delete_recursive(stage_root);
     recursive_mkdir(stage_root);
     int nfiles = 0, nallocs = 0;
     for (int i = 0; i < g_save_count; i++) {
         if (strcmp(g_saves[i].title_id, title_id) != 0 || g_saves[i].is_usb ||
            !save_matches_profile(&g_saves[i], uid)) continue;
         if (g_mounted) unmount_save();
         if (mount_save(i) < 0) {
             snprintf(err, err_sz, "Cannot mount %s for decrypted backup", g_saves[i].save_name);
             goto fail;
         }
         g_mount_discard_changes = 1;
         char save_dir[MAX_PATH_LEN];
         if (uid[0])
            snprintf(save_dir, sizeof(save_dir), "%s/%s", stage_root, g_saves[i].save_name);
        else
            snprintf(save_dir, sizeof(save_dir), "%s/%s/%s", stage_root, g_saves[i].user_id, g_saves[i].save_name);
         if (copy_dir_recursive_impl(g_mount_point, save_dir, 1) < 0) {
             unmount_save();
             snprintf(err, err_sz, "Cannot export decrypted files for %s", g_saves[i].save_name);
             goto fail;
         }
         if (ps5param_cached_for_mount(g_mount_point)) {
             char sfo_path[MAX_PATH_LEN];
             snprintf(sfo_path, sizeof(sfo_path), "%s/sce_sys/param.sfo", save_dir);
             if (ps5param_write_sfo(sfo_path, ps5param_cache_data(), ps5param_cache_size()) < 0) {
                 unmount_save();
                 snprintf(err, err_sz, "Cannot restore param.sfo for %s", g_saves[i].save_name);
                 goto fail;
             }
         }
         char metadata[3072];
         int metadata_len = chives_export_json(g_local_copy[0] ? g_local_copy : g_mounted_path,
                                               g_mount_point, metadata, sizeof(metadata));
         if (metadata_len < 0) {
             unmount_save();
             snprintf(err, err_sz, "Cannot read original PFS geometry for %s", g_saves[i].save_name);
             goto fail;
         }
         if (metadata_len > 0) {
             char metadata_path[MAX_PATH_LEN];
             snprintf(metadata_path, sizeof(metadata_path), "%s/chives.json", save_dir);
             int fd = open(metadata_path, O_CREAT | O_WRONLY | O_TRUNC, 0777);
             if (fd < 0 || write(fd, metadata, (size_t)metadata_len) != metadata_len) {
                 if (fd >= 0) close(fd);
                 unmount_save();
                 snprintf(err, err_sz, "Cannot write chives.json for %s", g_saves[i].save_name);
                 goto fail;
             }
             close(fd);
         }
         zip_entry_t *tmp_entries = malloc(MAX_ZIP_ENTRIES * sizeof(zip_entry_t));
         if (!tmp_entries) {
             unmount_save();
             snprintf(err, err_sz, "Out of memory");
             goto fail;
         }
         int tmp_count = 0;
         collect_files(save_dir, "", tmp_entries, &tmp_count);
         for (int f = 0; f < tmp_count; f++) {
             if (nfiles >= (int)capacity) {
                 free(tmp_entries);
                 unmount_save();
                 snprintf(err, err_sz, "Too many files for decrypted backup");
                 goto fail;
             }
             names[nfiles] = malloc(512);
             if (!names[nfiles]) {
                 free(tmp_entries);
                 unmount_save();
                 snprintf(err, err_sz, "Out of memory");
                 goto fail;
             }
             if (uid[0])
                snprintf(names[nfiles], 512, "%s/%s/%s", title_id, g_saves[i].save_name, tmp_entries[f].name);
            else
                snprintf(names[nfiles], 512, "%s/%s/%s/%s", title_id, g_saves[i].user_id, g_saves[i].save_name, tmp_entries[f].name);
             char full_path[MAX_PATH_LEN];
             snprintf(full_path, sizeof(full_path), "%s/%s", save_dir, tmp_entries[f].name);
             zfiles[nfiles].path = strdup(full_path);
             if (!zfiles[nfiles].path) {
                 free(names[nfiles]);
                 free(tmp_entries);
                 unmount_save();
                 snprintf(err, err_sz, "Out of memory");
                 goto fail;
             }
             zfiles[nfiles].name = names[nfiles];
             allocs[nallocs++] = (char *)zfiles[nfiles].path;
             nfiles++;
         }
         free(tmp_entries);
         unmount_save();
     }
     if (g_mounted) unmount_save();
     if (nfiles == 0) {
         snprintf(err, err_sz, "No system saves found for this title");
         goto fail;
     }
     *out_files = zfiles;
     *out_names = names;
     *out_allocs = allocs;
     *out_nfiles = nfiles;
     *out_nallocs = nallocs;
     return 0;
 fail:
     if (g_mounted) unmount_save();
     cloud_free_title_files(names, allocs, nfiles, nallocs, zfiles);
     delete_recursive(stage_root);
     return -1;
 }

 static void cloud_free_title_files(char **names, char **allocs, int nfiles, int nallocs,
                                    zip_file_t *zfiles) {
     if (names) for (int i = 0; i < nfiles; i++) free(names[i]);
     if (allocs) for (int i = 0; i < nallocs; i++) free(allocs[i]);
     free(names);
     free(allocs);
     free(zfiles);
 }

 static int cloud_zip_files_to_memory(const zip_file_t *files, int nfiles, char *iobuf,
                                      mem_buf_t *out, char *err, size_t err_sz) {
     memset(out, 0, sizeof(*out));
     zip_sink_t sink;
     sink.write = mem_zip_write;
     sink.ctx = out;
     sink.bytes = 0;
     if (zip_write_files(&sink, files, nfiles, iobuf) < 0) {
         free(out->data);
         memset(out, 0, sizeof(*out));
         snprintf(err, err_sz, "Failed to package backup ZIP");
         return -1;
     }
     return 0;
 }

 static int cloud_package_single(int idx, char *iobuf, mem_buf_t *out,
                                 char *filename, size_t filename_sz,
                                 char *err, size_t err_sz) {
     scan_saves();
     if (idx < 0 || idx >= g_save_count || g_saves[idx].is_usb) {
         snprintf(err, err_sz, "Invalid system save index");
         return -1;
     }
     save_entry_t *s = &g_saves[idx];
     zip_file_t files[2];
     char names[2][512];
     char bin_path[MAX_PATH_LEN] = {0};
     int nfiles = 0;
     if (cloud_build_single_files(s, files, names, bin_path, &nfiles) < 0) {
         snprintf(err, err_sz, "Cannot read save file");
         return -1;
     }
     char stamp[32], safe_save[128];
     cloud_timestamp(stamp, sizeof(stamp));
     snprintf(safe_save, sizeof(safe_save), "%s", s->save_name);
     sanitize_filename(safe_save);
     snprintf(filename, filename_sz, "%s_%s_%s_enc.zip", stamp, s->title_id, safe_save);
     sanitize_filename(filename);
     return cloud_zip_files_to_memory(files, nfiles, iobuf, out, err, err_sz);
 }

 static int cloud_package_title(const char *title_id, const char *uid, char *iobuf, mem_buf_t *out,
                                char *filename, size_t filename_sz,
                                char *err, size_t err_sz) {
     scan_saves();
     zip_file_t *zfiles = NULL;
     char **names = NULL, **allocs = NULL;
     int nfiles = 0, nallocs = 0;
     if (cloud_collect_title_files(title_id, uid, &zfiles, &names, &allocs,
                                   &nfiles, &nallocs, err, err_sz) < 0) {
         return -1;
     }
     char stamp[32];
     cloud_timestamp(stamp, sizeof(stamp));
     snprintf(filename, filename_sz, "%s_%s_all_enc.zip", stamp, title_id);
     sanitize_filename(filename);
     int ret = cloud_zip_files_to_memory(zfiles, nfiles, iobuf, out, err, err_sz);
     cloud_free_title_files(names, allocs, nfiles, nallocs, zfiles);
     return ret;
 }

 typedef struct {
     char title_id[32];
     uint64_t sig;
 } auto_snapshot_t;

 typedef struct {
     int watcher_running;
     int lnc_available;
     int lnc_saw_title;
     int fallback_mode;
     char current_title[32];
     char last_closed[32];
     char last_result[256];
     time_t last_event;
 } auto_state_t;

 static pthread_mutex_t g_auto_mtx = PTHREAD_MUTEX_INITIALIZER;
 static auto_state_t g_auto_state = {0};
 static auto_snapshot_t g_auto_snaps[CLOUD_MAX_TITLES];
 static int g_auto_snap_count = 0;

 static int g_lnc_saw_title = 0;

 static void auto_set_result(const char *title_id, const char *fmt, ...) {
     pthread_mutex_lock(&g_auto_mtx);
     if (title_id) snprintf(g_auto_state.last_closed, sizeof(g_auto_state.last_closed), "%s", title_id);
     g_auto_state.last_event = time(NULL);
     va_list ap;
     va_start(ap, fmt);
     vsnprintf(g_auto_state.last_result, sizeof(g_auto_state.last_result), fmt, ap);
     va_end(ap);
     pthread_mutex_unlock(&g_auto_mtx);
 }

 static int auto_title_id_valid(const char *title_id) {
    if (!title_id || strlen(title_id) != 9) return 0;
    if (strncmp(title_id, "PPSA", 4) != 0 && strncmp(title_id, "CUSA", 4) != 0) return 0;
    return strspn(title_id + 4, "0123456789") == 5;
}

static void auto_save_title_id(const char *running, char *save_id, size_t save_sz) {
    save_id[0] = 0;
    if (strncmp(running, "PPSA", 4) == 0) {
        char path[MAX_PATH_LEN];
        snprintf(path, sizeof(path), "/system_data/priv/appmeta/%s/param.json", running);
        int fd = open(path, O_RDONLY);
        if (fd >= 0) {
            struct stat st;
            if (fstat(fd, &st) == 0 && st.st_size > 0 && st.st_size <= 1024 * 1024) {
                char *text = malloc((size_t)st.st_size + 1);
                if (text) {
                    ssize_t got = read(fd, text, st.st_size);
                    if (got == st.st_size) {
                        text[got] = 0;
                        json_get_string(text, "titleIdForSharing", save_id, save_sz);
                    }
                    free(text);
                }
            }
            close(fd);
        }
    } else if (strncmp(running, "CUSA", 4) == 0) {
        char path[MAX_PATH_LEN];
        snprintf(path, sizeof(path), "/system_data/priv/appmeta/%s/param.sfo", running);
        int fd = open(path, O_RDONLY);
        if (fd >= 0) {
            off_t offset;
            if (sfo_field_offset(fd, "INSTALL_DIR_SAVEDATA", 0, 9, &offset) == 0 &&
                pread(fd, save_id, 9, offset) == 9)
                save_id[9] = 0;
            close(fd);
        }
    }
    if (!auto_title_id_valid(save_id))
        snprintf(save_id, save_sz, "%s", running);
}

static int auto_get_running_title(char *title_id, size_t title_sz, int *out_app_id) {
     title_id[0] = 0;
     if (out_app_id) *out_app_id = 0;
     int app_id = sceSystemServiceGetAppIdOfRunningBigApp();
     if (app_id <= 0) return 0;
     char tid[16] = {0};
     sceLncUtilGetAppTitleId((unsigned int)app_id, tid);
     if (!tid[0]) return 0;
     snprintf(title_id, title_sz, "%s", tid);
     if (out_app_id) *out_app_id = app_id;
     return 1;
 }

 /* 1 when the game whose saves have this Title ID is running (its own Title ID, or the one it shares saves under):
 * it can write its save at any time, over changes made here */
static int save_title_running(const char *tid) {
    char running[32] = {0}, shared[32] = {0};
    if (!auto_get_running_title(running, sizeof(running), NULL)) return 0;
    if (!strcmp(running, tid)) return 1;
    auto_save_title_id(running, shared, sizeof(shared));
    return shared[0] && !strcmp(shared, tid);
}

static auto_snapshot_t *auto_snapshot_for(const char *title_id) {
     for (int i = 0; i < g_auto_snap_count; i++)
         if (strcmp(g_auto_snaps[i].title_id, title_id) == 0) return &g_auto_snaps[i];
     if (g_auto_snap_count >= CLOUD_MAX_TITLES) return NULL;
     auto_snapshot_t *s = &g_auto_snaps[g_auto_snap_count++];
     memset(s, 0, sizeof(*s));
     snprintf(s->title_id, sizeof(s->title_id), "%s", title_id);
     return s;
 }

 static uint64_t auto_title_signature(const char *title_id) {
     uint64_t sig = 1469598103934665603ULL;
     for (int i = 0; i < g_save_count; i++) {
         save_entry_t *s = &g_saves[i];
         if (s->is_usb || strcmp(s->title_id, title_id) != 0) continue;
         struct stat st;
         if (stat(s->path, &st) < 0) continue;
         const unsigned char *p = (const unsigned char *)s->save_name;
         while (*p) { sig ^= *p++; sig *= 1099511628211ULL; }
         p = (const unsigned char *)s->user_id;
         while (*p) { sig ^= *p++; sig *= 1099511628211ULL; }
         sig ^= (uint64_t)st.st_size; sig *= 1099511628211ULL;
         sig ^= (uint64_t)st.st_mtime; sig *= 1099511628211ULL;
     }
     return sig;
 }

 static int cloud_queue_count(void) {
     int count = 0;
     DIR *d = opendir(CLOUD_QUEUE_DIR);
     if (!d) return 0;
     struct dirent *ent;
     while ((ent = readdir(d))) {
         size_t len = strlen(ent->d_name);
         if (len > 4 && strcmp(ent->d_name + len - 4, ".zip") == 0) count++;
     }
     closedir(d);
     return count;
 }

 static int auto_trigger_title(const char *title_id, const cloud_config_t *cfg) {
     if(garlic_lifecycle_stopping())return -1;
     char err[256] = {0};
     if (!cloud_title_is_watched(cfg, title_id)) return 0;
     if (cfg->targets.local.enabled || cfg->targets.usb.enabled || cfg->targets.ftp_enabled ||
         (cfg->targets.drive_enabled && cfg->auto_backup.queue_for_browser_drive &&
          strcmp(cfg->drive.mode, "browser") == 0)) {
         cloud_job_args_t *job = calloc(1, sizeof(*job));
         if (!job) { auto_set_result(title_id, "Auto backup failed: out of memory"); return -1; }
         job->is_title = 1;
         job->auto_job = 1;
         snprintf(job->title_id, sizeof(job->title_id), "%s", title_id);
         if (cloud_start_job(job, err, sizeof(err)) < 0) {
             free(job);
             auto_set_result(title_id, "Auto backup failed: %s", err);
             return -1;
         }
         auto_set_result(title_id, "Auto backup started");
         return 0;
     }
     auto_set_result(title_id, "Auto backup skipped: no enabled backup targets");
     return 0;
 }

 static void auto_snapshot_title_locked(const char *title_id) {
     auto_snapshot_t *snap = auto_snapshot_for(title_id);
     if (!snap) return;
     snap->sig = auto_title_signature(title_id);
 }

 static void auto_on_title_closed(const char *closed, const cloud_config_t *cfg) {
     auto_set_result(closed, "Detected title close; waiting %ds for save settle",
                     cfg->auto_backup.settle_seconds);
     logprintf("[Flan Saves] Auto: title closed %s, settling %ds\n",
               closed, cfg->auto_backup.settle_seconds);
     if(garlic_lifecycle_pause((unsigned)cfg->auto_backup.settle_seconds))return;
     pthread_mutex_lock(&g_mtx);
     if(garlic_lifecycle_stopping()){pthread_mutex_unlock(&g_mtx);return;}
     scan_saves();
     auto_snapshot_t *snap = auto_snapshot_for(closed);
     uint64_t sig = auto_title_signature(closed);
     int changed = (!snap || sig != snap->sig);
     if (snap) snap->sig = sig;
     pthread_mutex_unlock(&g_mtx);
     if (changed) {
         logprintf("[Flan Saves] Auto: saves changed for %s, uploading\n", closed);
         auto_trigger_title(closed, cfg);
     } else {
         auto_set_result(closed, "No save changes detected after close");
         logprintf("[Flan Saves] Auto: no save changes for %s\n", closed);
     }
 }

 static void *auto_watcher_thread(void *arg) {
     (void)arg;
     char last_running[32] = {0};
     int last_app_id = 0;
     pthread_mutex_lock(&g_auto_mtx);
     g_auto_state.watcher_running = 1;
     g_auto_state.lnc_available = 1;
     g_auto_state.fallback_mode = 0;
     pthread_mutex_unlock(&g_auto_mtx);

     while (!garlic_lifecycle_stopping()) {
         if (g_resume_pending) {
             g_resume_pending = 0;
             pthread_mutex_lock(&g_mtx);
             if(garlic_lifecycle_stopping()){pthread_mutex_unlock(&g_mtx);break;}
             scan_saves();
             pthread_mutex_unlock(&g_mtx);
             auto_set_result(NULL, "Console resumed; rescanned saves");
             logprintf("[Flan Saves] Auto: console resumed, rescanned saves\n");
         }

         cloud_config_t cfg;
         char err[256] = {0};
         if (cloud_load_config(&cfg, err, sizeof(err)) == 0 && cfg.enabled && cfg.auto_backup.enabled) {
             char running[32] = {0};
             int app_id = 0;
             int has_running = auto_get_running_title(running, sizeof(running), &app_id);
             char app_title[32];
            snprintf(app_title, sizeof(app_title), "%s", running);
            if (has_running) {
                auto_save_title_id(running, running, sizeof(running));
                if (strcmp(app_title, running) != 0)
                    logprintf("[Flan Saves] Auto: mapped app %s to save title %s\n", app_title, running);
            }
            int watched = has_running && (cloud_title_is_watched(&cfg, running) ||
                                          cloud_title_is_watched(&cfg, app_title));

             pthread_mutex_lock(&g_auto_mtx);
             snprintf(g_auto_state.current_title, sizeof(g_auto_state.current_title),
                      "%s", has_running ? running : "");
             if (watched) {
                 g_lnc_saw_title = 1;
                 g_auto_state.lnc_saw_title = 1;
             }
             pthread_mutex_unlock(&g_auto_mtx);

             if (watched) {
                 if (strcmp(last_running, running) != 0 || last_app_id != app_id) {
                     pthread_mutex_lock(&g_mtx);
                     if(garlic_lifecycle_stopping()){pthread_mutex_unlock(&g_mtx);break;}
                     scan_saves();
                     auto_snapshot_title_locked(running);
                     pthread_mutex_unlock(&g_mtx);
                     snprintf(last_running, sizeof(last_running), "%s", running);
                     last_app_id = app_id;
                     auto_set_result(running, "Watching running title %s", running);
                     logprintf("[Flan Saves] Auto: watching %s (app 0x%x)\n", running, app_id);
                 }
             } else if (last_running[0] && (!has_running || app_id != last_app_id)) {
                 char closed[32];
                 snprintf(closed, sizeof(closed), "%s", last_running);
                 last_running[0] = 0;
                 last_app_id = 0;
                 auto_on_title_closed(closed, &cfg);
             }
             if(garlic_lifecycle_pause((unsigned)cfg.auto_backup.poll_seconds))break;
         } else {
             pthread_mutex_lock(&g_auto_mtx);
             g_auto_state.current_title[0] = 0;
             if (err[0]) snprintf(g_auto_state.last_result, sizeof(g_auto_state.last_result), "%s", err);
             pthread_mutex_unlock(&g_auto_mtx);
             if(garlic_lifecycle_pause(5))break;
         }
     }
     return NULL;
 }

 static void *garlic_lifecycle_watcher(void *arg) {
     void *result=auto_watcher_thread(arg);garlic_lifecycle_set_watcher_active(0);return result;
 }
 static void start_auto_watcher(void) {
     pthread_t tid;
     pthread_attr_t attr;
     pthread_attr_init(&attr);
     pthread_attr_setstacksize(&attr, 2 * 1024 * 1024);
     garlic_lifecycle_set_watcher_active(1);
     if (pthread_create(&tid, &attr, garlic_lifecycle_watcher, NULL) == 0) pthread_detach(tid);
     else garlic_lifecycle_set_watcher_active(0);
     pthread_attr_destroy(&attr);
 }

 static void *cloud_upload_thread(void *arg) {
     cloud_job_args_t *job = (cloud_job_args_t *)arg;
     char err[256] = {0};
     char remote_dir[768] = {0};
     char remote_name[256] = {0};
     char remote_full[1024] = {0};
     cloud_config_t cfg;

     if (cloud_load_config(&cfg, err, sizeof(err)) < 0) {
         cloud_set_done(0, err, NULL);
         free(job);
         return NULL;
     }
     if (!cfg.enabled) {
         cloud_set_done(0, "Cloud backup is disabled in config", NULL);
         free(job);
         return NULL;
     }
     char *iobuf = malloc(BUF_SIZE);
     if (!iobuf) {
         cloud_set_done(0, "Out of memory", NULL);
         free(job);
         return NULL;
     }

     pthread_mutex_lock(&g_mtx);
     if (g_mounted) unmount_save();
     scan_saves();
     cloud_set_progress(10, NULL);

     int ret = -1;
     int mtx_locked = 1;
     zip_file_t *upload_files = NULL;
     int upload_nfiles = 0;
     zip_file_t *zfiles = NULL;
     char **names = NULL, **allocs = NULL;
     int nfiles = 0, nallocs = 0;
     char **path_copies = NULL;
     int path_copy_count = 0;
     zip_file_t files[2];
     char file_names[2][512];
     char bin_path[MAX_PATH_LEN] = {0};

     int decrypted_auto = job->auto_job && cfg.auto_backup.decrypted;
     char stage_root[MAX_PATH_LEN] = {0};
     if (job->is_title) {
         if (!cloud_title_is_watched(&cfg, job->title_id)) {
             snprintf(err, sizeof(err), "Title %s is not in watch_titles", job->title_id);
         } else {
             int collected = decrypted_auto
                 ? cloud_collect_title_files_decrypted(job->title_id, job->user_id, &zfiles, &names, &allocs,
                                                       &nfiles, &nallocs, stage_root, sizeof(stage_root), err, sizeof(err))
                 : cloud_collect_title_files(job->title_id, job->user_id, &zfiles, &names, &allocs,
                                             &nfiles, &nallocs, err, sizeof(err));
             if (collected == 0) {
                 char stamp[32];
                 cloud_timestamp(stamp, sizeof(stamp));
                 cloud_remote_dir(&cfg, job->title_id, "all", remote_dir, sizeof(remote_dir));
                 snprintf(remote_name, sizeof(remote_name), "%s_%s_all_%s.zip", stamp, job->title_id,
                          decrypted_auto ? "dec" : "enc");
                 sanitize_filename(remote_name);
                 snprintf(remote_full, sizeof(remote_full), "%s/%s", remote_dir, remote_name);
                 cloud_set_progress(25, remote_full);
                 path_copies = calloc((size_t)nfiles, sizeof(char *));
                 if (!path_copies) {
                     snprintf(err, sizeof(err), "Out of memory");
                 } else {
                     for (int i = 0; i < nfiles; i++) {
                         path_copies[i] = strdup(zfiles[i].path);
                         if (!path_copies[i]) {
                             snprintf(err, sizeof(err), "Out of memory");
                             break;
                         }
                         zfiles[i].path = path_copies[i];
                     }
                     if (!err[0]) {
                         upload_files = zfiles;
                         upload_nfiles = nfiles;
                         path_copy_count = nfiles;
                     }
                 }
             }
         }
     } else {
         save_entry_t *s = NULL;
         for (int i = 0; i < g_save_count; i++) {
             if (!g_saves[i].is_usb &&
                 strcmp(g_saves[i].path, job->save.path) == 0 &&
                 strcmp(g_saves[i].title_id, job->save.title_id) == 0) {
                 s = &g_saves[i];
                 break;
             }
         }
         if (!s) {
             snprintf(err, sizeof(err), "Save no longer exists");
         } else if (!cloud_title_is_watched(&cfg, s->title_id)) {
             snprintf(err, sizeof(err), "Title %s is not in watch_titles", s->title_id);
         } else if (cloud_build_single_files(&job->save, files, file_names, bin_path, &nfiles) == 0) {
             char stamp[32], safe_save[128];
             cloud_timestamp(stamp, sizeof(stamp));
             snprintf(safe_save, sizeof(safe_save), "%s", s->save_name);
             sanitize_filename(safe_save);
             cloud_remote_dir(&cfg, s->title_id, s->user_id, remote_dir, sizeof(remote_dir));
             snprintf(remote_name, sizeof(remote_name), "%s_%s_%s_enc.zip",
                      stamp, s->title_id, safe_save);
             sanitize_filename(remote_name);
             snprintf(remote_full, sizeof(remote_full), "%s/%s", remote_dir, remote_name);
             cloud_set_progress(25, remote_full);
             upload_files = files;
             upload_nfiles = nfiles;
         } else {
             snprintf(err, sizeof(err), "Cannot read save file");
         }
     }

     if (mtx_locked) {
         pthread_mutex_unlock(&g_mtx);
         mtx_locked = 0;
     }

    int final_success_count = 0, final_target_count = 0;
    if (upload_files && upload_nfiles > 0 && !err[0]) {
        int success_count = 0, fail_count = 0, target_done = 0;
        int target_total = 0;
        char target_path[MAX_PATH_LEN] = {0};
        char stage_path[MAX_PATH_LEN] = {0};
        char all_paths[1024] = {0};
        char target_err[256] = {0};
        char step_msg[128] = {0};
        const char *target_title = job->is_title ? job->title_id : job->save.title_id;
        const char *target_user = job->is_title ? "all" : job->save.user_id;
        int drive_queue_enabled = job->auto_job && cfg.targets.drive_enabled &&
                                  cfg.auto_backup.queue_for_browser_drive &&
                                  job->is_title && strcmp(cfg.drive.mode, "browser") == 0;

        if (cfg.targets.local.enabled) target_total++;
        if (cfg.targets.usb.enabled) target_total++;
        if (cfg.targets.ftp_enabled) target_total++;
        if (drive_queue_enabled) target_total++;
        final_target_count = target_total;

        if (target_total <= 0) {
            snprintf(err, sizeof(err), "No backup targets are enabled");
            ret = -1;
        } else {
            cloud_set_step(30, "Packaging backup ZIP", remote_full);
            if (cloud_stage_zip_file(remote_name, upload_files, upload_nfiles, iobuf,
                                     stage_path, sizeof(stage_path), err, sizeof(err)) < 0) {
                ret = -1;
            }
        }

        if (stage_path[0] && cfg.targets.local.enabled) {
            target_err[0] = 0;
            target_done++;
            int ok = cloud_copy_staged_zip_target(stage_path, cfg.targets.local.path,
                                                  target_title, target_user, remote_name,
                                                  target_path, sizeof(target_path),
                                                  target_err, sizeof(target_err)) == 0;
            if (ok) {
                success_count++;
                snprintf(all_paths + strlen(all_paths), sizeof(all_paths) - strlen(all_paths),
                         "%slocal:%s", all_paths[0] ? "; " : "", target_path);
            } else {
                fail_count++;
                snprintf(err + strlen(err), sizeof(err) - strlen(err), "%slocal: %s",
                         err[0] ? "; " : "", target_err);
            }
            snprintf(step_msg, sizeof(step_msg), "Local backup %s (%d/%d)",
                     ok ? "done" : "failed", target_done, target_total);
            cloud_set_step(35 + (target_done * 60 / target_total), step_msg,
                           ok ? target_path : remote_full);
            notify("Flan Saves: %s", step_msg);
        }

        if (stage_path[0] && cfg.targets.usb.enabled) {
            target_err[0] = 0;
            target_done++;
            int ok = cloud_copy_staged_zip_target(stage_path, cfg.targets.usb.path,
                                                  target_title, target_user, remote_name,
                                                  target_path, sizeof(target_path),
                                                  target_err, sizeof(target_err)) == 0;
            if (ok) {
                success_count++;
                snprintf(all_paths + strlen(all_paths), sizeof(all_paths) - strlen(all_paths),
                         "%susb:%s", all_paths[0] ? "; " : "", target_path);
            } else {
                fail_count++;
                snprintf(err + strlen(err), sizeof(err) - strlen(err), "%susb: %s",
                         err[0] ? "; " : "", target_err);
            }
            snprintf(step_msg, sizeof(step_msg), "USB backup %s (%d/%d)",
                     ok ? "done" : "failed", target_done, target_total);
            cloud_set_step(35 + (target_done * 60 / target_total), step_msg,
                           ok ? target_path : remote_full);
            notify("Flan Saves: %s", step_msg);
        }

        if (stage_path[0] && cfg.targets.ftp_enabled) {
            target_err[0] = 0;
            target_done++;
            int ok = cloud_upload_zip_file(&cfg, remote_dir, remote_name, stage_path,
                                           iobuf, target_err, sizeof(target_err)) == 0;
            if (ok) {
                success_count++;
                snprintf(all_paths + strlen(all_paths), sizeof(all_paths) - strlen(all_paths),
                         "%sftp:%s", all_paths[0] ? "; " : "", remote_full);
            } else {
                fail_count++;
                snprintf(err + strlen(err), sizeof(err) - strlen(err), "%sftp: %s",
                         err[0] ? "; " : "", target_err);
            }
            snprintf(step_msg, sizeof(step_msg), "FTP backup %s (%d/%d)",
                     ok ? "done" : "failed", target_done, target_total);
            cloud_set_step(35 + (target_done * 60 / target_total), step_msg, remote_full);
            notify("Flan Saves: %s", step_msg);
        }

        if (stage_path[0] && drive_queue_enabled) {
            target_err[0] = 0;
            target_done++;
            int ok = cloud_queue_staged_zip(stage_path, remote_name, target_err, sizeof(target_err)) == 0;
            if (ok) {
                success_count++;
                snprintf(all_paths + strlen(all_paths), sizeof(all_paths) - strlen(all_paths),
                         "%sdrive_queue:%s", all_paths[0] ? "; " : "", remote_name);
            } else {
                fail_count++;
                snprintf(err + strlen(err), sizeof(err) - strlen(err), "%sdrive_queue: %s",
                         err[0] ? "; " : "", target_err);
            }
            snprintf(step_msg, sizeof(step_msg), "Drive queue %s (%d/%d)",
                     ok ? "done" : "failed", target_done, target_total);
            cloud_set_step(35 + (target_done * 60 / target_total), step_msg, remote_name);
            notify("Flan Saves: %s", step_msg);
        }

        final_success_count = success_count;
        if (success_count > 0) {
            ret = 0;
            snprintf(remote_full, sizeof(remote_full), "%d/%d targets complete: %s",
                     success_count, target_total, all_paths);
            if (fail_count > 0)
                logprintf("[Flan Saves] Cloud backup partial failures: %s\n", err);
        } else if (target_total > 0) {
            ret = -1;
            if (!err[0]) snprintf(err, sizeof(err), "All backup targets failed");
        }
        if (stage_path[0]) unlink(stage_path);
    }

     if (path_copies) {
         for (int i = 0; i < path_copy_count; i++) free(path_copies[i]);
         free(path_copies);
     }
     if (zfiles)
         cloud_free_title_files(names, allocs, nfiles, nallocs, zfiles);
     if (decrypted_auto && stage_root[0]) delete_recursive(stage_root);
     free(iobuf);

     if (ret == 0) {
         logprintf("[Flan Saves] Cloud upload complete: %s\n", remote_full);
        if (final_target_count > 0)
            notify("Flan Saves: backup %d/%d done", final_success_count, final_target_count);
        else
            notify("Flan Saves: cloud backup complete");
         cloud_set_done(1, NULL, remote_full);
     } else {
         logprintf("[Flan Saves] Cloud upload failed: %s\n", err);
        if (final_target_count > 0)
            notify("Flan Saves: backup %d/%d done", final_success_count, final_target_count);
        else
            notify("Flan Saves: cloud backup failed");
         cloud_set_done(0, err[0] ? err : "Cloud upload failed", remote_full);
     }
     free(job);
     return NULL;
 }

 static int cloud_start_job(cloud_job_args_t *job, char *err, size_t err_sz) {
     char active[128];
     if (job->is_title)
         snprintf(active, sizeof(active), "Uploading title %s", job->title_id);
     else
         snprintf(active, sizeof(active), "Uploading %s/%s", job->save.title_id, job->save.save_name);
     if(cloud_reserve_job(active,err,err_sz)<0)return -1;

     pthread_t tid;
     pthread_attr_t attr;
     pthread_attr_init(&attr);
     pthread_attr_setstacksize(&attr, 2 * 1024 * 1024);
     if (pthread_create(&tid, &attr, cloud_upload_thread, job) != 0) {
         pthread_attr_destroy(&attr);
         cloud_set_done(0, "Failed to start cloud upload thread", NULL);
         snprintf(err, err_sz, "Failed to start cloud upload thread");
         return -1;
     }
     pthread_detach(tid);
     pthread_attr_destroy(&attr);
     return 0;
 }

 /* ── Zip extraction (upload) ────────────────────────────────────── */
 static int chives_info_geometry(const sfo_info_t *info,chives_geometry_t *g) {
     if (!info->blocks || info->system_blocks > UINT64_MAX-info->blocks) return -1;
     memset(g,0,sizeof(*g));
     g->version=2;
     g->block_size_bytes=65536;
     g->block_count=info->blocks+info->system_blocks;
     g->original_image_size_bytes=g->block_count*(uint64_t)g->block_size_bytes;
     g->backup_header_count=1;
     g->mode_raw=0x000d;
     g->has_fs_ext=1;
     g->fs_ext=info->system_blocks;
     return chives_geometry_valid(g) ? 0 : -1;
 }
 static int chives_sfo_geometry(const uint8_t *payload,size_t size,chives_geometry_t *g,
                                sfo_info_t *info) {
     return parse_sfo_mem(payload,size,info) < 0 ? -1 : chives_info_geometry(info,g);
 }
 static int chives_zip_geometry(const uint8_t *data,size_t len,chives_geometry_t *g) {
     size_t off=0,sz;
     int found=0,image_found=0,entries=0,ret;
     const uint8_t *payload;
     char name[MAX_PATH_LEN];
     chives_geometry_t image={0};
     while ((ret=chives_zip_next(data,len,&off,name,sizeof(name),&payload,&sz)) > 0) {
         entries++;
         const char *base = strrchr(name,'/');
         base = base ? base + 1 : name;
         /* Validate each entry, including files after the sidecar. */
         if (chives_is_sidecar(name)) {
             if (found || chives_parse((const char *)payload,sz,g) < 0) return -1;
             found=1;
         } else if (!strcmp(base,"PS5IMAGE")) {
             chives_geometry_t candidate;
             if (chives_from_header(payload,sz,sz,&candidate) < 0) return -1;
             if (image_found && memcmp(&image,&candidate,sizeof(image))) return -1;
             image=candidate;
             image_found=1;
         }
     }
     if (ret < 0 || !entries) return -1;
     if (found && image_found) {
         snprintf(image.encrypted_name,sizeof(image.encrypted_name),"%s",g->encrypted_name);
         if (memcmp(g,&image,sizeof(image))) return -1;
     }
     if (!found && image_found) *g=image;
     if (!found && !image_found) {
         off=0;
         while ((ret=chives_zip_next(data,len,&off,name,sizeof(name),&payload,&sz)) > 0) {
             const char *base=strrchr(name,'/');
             base=base ? base+1 : name;
             if (strcmp(base,"param.sfo")) continue;
             sfo_info_t info;
             return chives_sfo_geometry(payload,sz,g,&info) == 0 ? 1 : -1;
         }
     }
     return found || image_found;
 }
 static int chives_zip_physical_sfo(const uint8_t *data, size_t len, const chives_geometry_t *geometry) {
     size_t off = 0, size;
     const uint8_t *payload;
     char name[MAX_PATH_LEN];
     int ret;
     while ((ret = chives_zip_next(data, len, &off, name, sizeof(name), &payload, &size)) > 0) {
         const char *base = strrchr(name, '/');
         base = base ? base + 1 : name;
         if (!strcmp(base, "param.sfo") && garlic_legacy_sfo_matches(geometry, payload, size))
             return 1;
     }
     return 0;
 }

 static int chives_file_physical_sfo(const char *base, const chives_geometry_t *geometry) {
     char path[MAX_PATH_LEN];
     static uint8_t sfo[0x8000];
     snprintf(path, sizeof(path), "%s/sce_sys/param.sfo", base);
     int size = read_sfo_file(path, sfo, sizeof(sfo) - 20);
     return size > 0 && garlic_legacy_sfo_matches(geometry, sfo, size);
 }

 static int restore_legacy_sfo_from_zip(const uint8_t *data, size_t len, const char *mount) {
     char root_sfo[MAX_PATH_LEN];
     snprintf(root_sfo,sizeof(root_sfo),"%s/sce_sys/param.sfo",mount);
     int fd=open(root_sfo,O_RDONLY);
     if (fd < 0) return 0;
     int zero=1;
     uint8_t check[4096];
     ssize_t n;
     while ((n=read(fd,check,sizeof(check))) > 0)
         for (ssize_t i=0;i<n;i++) if (check[i]) { zero=0; break; }
     close(fd);
     if (!zero) return 0;

     size_t off=0,size;
     int ret;
     const uint8_t *payload;
     char name[MAX_PATH_LEN];
     const char *temp="/data/save_files/_ps5image_legacy";
     while ((ret=chives_zip_next(data,len,&off,name,sizeof(name),&payload,&size)) > 0) {
         const char *base=strrchr(name,'/');
         base=base ? base+1 : name;
         if (strcmp(base,"PS5IMAGE")) continue;
         int out=open(temp,O_CREAT|O_WRONLY|O_TRUNC,0755);
         if (out < 0) return -1;
         size_t done=0;
         while (done<size) {
             ssize_t written=write(out,payload+done,size-done);
             if (written <= 0) { close(out); unlink(temp); return -1; }
             done+=(size_t)written;
         }
         if (close(out) < 0) { unlink(temp); return -1; }
         static uint8_t sfo[0x8000];
         int sfo_size=ps5param_read_sfo(temp,sfo,sizeof(sfo));
         unlink(temp);
         return sfo_size > 0 ? install_sfo_file(root_sfo,sfo,(uint32_t)sfo_size) : -1;
     }
     return 0;
 }
 static int chives_zip_write_original_image(const uint8_t *data,size_t len,const char *path,
                                            uint64_t expected_size) {
     size_t off=0,size;
     const uint8_t *payload;
     char name[MAX_PATH_LEN];
     while (chives_zip_next(data,len,&off,name,sizeof(name),&payload,&size) > 0) {
         const char *base = strrchr(name,'/');
         base = base ? base + 1 : name;
         if (strcmp(base,"PS5IMAGE")) continue;
         if (size != expected_size) return -1;
         int fd = open(path,O_CREAT|O_WRONLY|O_TRUNC,0777);
         if (fd < 0) return -1;
         size_t done = 0;
         while (done < size) {
             ssize_t written = write(fd,payload+done,size-done);
             if (written <= 0) { close(fd); return -1; }
             done += (size_t)written;
         }
         return close(fd) < 0 ? -1 : 1;
     }
     return 0;
 }
 static int extract_zip(const char *dest, const uint8_t *data, size_t len) {
     static const char sfo_suffix[] = "sce_sys/param.sfo";
     size_t off=0,size,prefix_len=0,sfo_size=0;
     const uint8_t *payload,*sfo_payload=NULL;
     char name[MAX_PATH_LEN],prefix[MAX_PATH_LEN],sfo_name[MAX_PATH_LEN];
     int count=0,ret,sfo_entries=0,sfo_written=0;
     while ((ret=chives_zip_next(data,len,&off,name,sizeof(name),&payload,&size)) > 0) {
         size_t name_len=strlen(name),suffix_len=sizeof(sfo_suffix)-1;
         if (name_len >= suffix_len && !strcmp(name+name_len-suffix_len,sfo_suffix) &&
             (name_len == suffix_len || name[name_len-suffix_len-1] == '/')) {
             if (sfo_entries &&
                 (strcmp(name,sfo_name) || size != sfo_size || memcmp(payload,sfo_payload,size)))
                 return -1;
             if (!sfo_entries) {
                 snprintf(sfo_name,sizeof(sfo_name),"%s",name);
                 sfo_payload=payload;
                 sfo_size=size;
             }
             sfo_entries++;
             prefix_len=name_len-suffix_len;
             memcpy(prefix,name,prefix_len);
             prefix[prefix_len]=0;
         }
     }
     if (ret < 0) return -1;
     if (prefix_len)
         logprintf("[Flan Saves] Flattening uploaded save directory: %s\n",prefix);

     off=0;
     while ((ret=chives_zip_next(data,len,&off,name,sizeof(name),&payload,&size)) > 0) {
         const char *base = strrchr(name,'/');
         base = base ? base + 1 : name;
         if (chives_is_sidecar(name) || !strcmp(base,"PS5PARAM") ||
             !strcmp(base,"PS5PARAM_SIZE") || !strcmp(base,"PS5KEY") ||
             !strcmp(base,"PS5IMAGE")) continue;
         if (!size) continue;
         if (ps5param_cached_for_mount(dest) && !strcmp(name,sfo_name)) continue;
         if (sfo_entries && !strcmp(name,sfo_name) && sfo_written++) continue;
        if (prefix_len) {
             if (strncmp(name,prefix,prefix_len)) return -1;
             memmove(name,name+prefix_len,strlen(name+prefix_len)+1);
             if (!name[0]) continue;
         }
         uid_t owner = pfs_owner_for_path(name);
         char path[MAX_PATH_LEN];
         if (snprintf(path,sizeof(path),"%s/%s",dest,name) >= (int)sizeof(path)) return -1;
         pfs_chown_parents(dest,name,owner);
         if (name[strlen(name)-1] == '/') {
             chown(path,owner,0);
             continue;
         }
         int fd=open(path,O_CREAT|O_WRONLY,0777);
         if (fd < 0) return -1;
         size_t done=0;
         while (done < size) {
             ssize_t wr=write(fd,payload+done,size-done);
             if (wr <= 0) { close(fd); return -1; }
             done+=(size_t)wr;
         }
         if (fchown(fd,owner,0) < 0) { close(fd); return -1; }
         if (close(fd) < 0) return -1;
         count++;
     }
     return ret < 0 ? -1 : count;
 }

 /* ── File listing as JSON ───────────────────────────────────────── */
 static int json_list_dir(char *out, size_t max, const char *base, const char *prefix) {
     char dirpath[MAX_PATH_LEN];
     if (prefix[0])
         snprintf(dirpath, sizeof(dirpath), "%s/%s", base, prefix);
     else
         snprintf(dirpath, sizeof(dirpath), "%s", base);

     DIR *d = opendir(dirpath);
     if (!d) return 0;

     int pos = 0, first = 1;
     struct dirent *ent;
     while ((ent = readdir(d))) {
         if (ent->d_name[0] == '.') continue;
         char fullpath[MAX_PATH_LEN];
         snprintf(fullpath, sizeof(fullpath), "%s/%s", dirpath, ent->d_name);
         struct stat st;
         if (stat(fullpath, &st) < 0) continue;

         char relpath[MAX_PATH_LEN];
         if (prefix[0])
             snprintf(relpath, sizeof(relpath), "%s/%s", prefix, ent->d_name);
         else
             snprintf(relpath, sizeof(relpath), "%s", ent->d_name);

         if (!first) {
             if (out && pos < (int)max - 1) out[pos] = ',';
             pos++;
         }
         first = 0;
         pos += snprintf(out ? out + pos : NULL, out ? max - pos : 0,
             "{\"name\":\"%s\",\"dir\":%s,\"size\":%lld}",
             relpath, S_ISDIR(st.st_mode) ? "true" : "false", (long long)st.st_size);
         if (S_ISDIR(st.st_mode)) {
             if (out && pos < (int)max - 1) out[pos] = ',';
             pos++;
             int children = json_list_dir(NULL, 0, base, relpath);
            if (children > 0)
                pos += json_list_dir(out ? out + pos : NULL, out ? max - pos : 0, base, relpath);
            else
                pos--;
         }
     }
     closedir(d);
     return pos;
 }

 /* ── Robust recv (retries on EINTR) ─────────────────────────────── */
 static ssize_t recv_all(int sock, void *buf, size_t len) {
     while (1) {
         ssize_t r = recv(sock, buf, len, 0);
         if (r < 0 && errno == EINTR) continue;
         return r;
     }
 }

 static ssize_t upload_socket_receive(void *context, void *buffer, size_t size) {
     return recv_all(*(int *)context,buffer,size);
 }

 typedef struct { char *bytes; size_t size; int error; } pfs_log_snapshot_t;
 /* Read-only, non-draining snapshot. Existing payload credentials already
  * carry the capability required by kern.msgbuf on firmware 13.60. */
 static pfs_log_snapshot_t pfs_log_snapshot(void) {
     pfs_log_snapshot_t out = {0};
     size_t size = 0;
     if (sysctlbyname("kern.msgbuf",NULL,&size,NULL,0) < 0) {
         out.error = errno; return out;
     }
     if (size > 256 * 1024) { out.error = EOVERFLOW; return out; }
     size_t capacity = size ? size : 1;
     out.bytes = malloc(capacity);
     if (!out.bytes) { out.error = ENOMEM; return out; }
     out.size = capacity;
     if (sysctlbyname("kern.msgbuf",out.bytes,&out.size,NULL,0) < 0) {
         out.error = errno; free(out.bytes); out.bytes = NULL; out.size = 0;
     } else if (out.size > capacity) {
         out.error = EOVERFLOW; free(out.bytes); out.bytes = NULL; out.size = 0;
     }
     return out;
 }

 /* ── Support log ──────────────────────────────────────────────────────────────────────────────────────────────────────
  * GET /api/diag is everything needed to find why a save doesn't show up or an action fails, as plain text: the
  * console, its storage and users, every file in every save folder (also what the save list skips, and why), the save
  * databases, the other places saves can be, what is open now, and this run's and the last run's log. Personal data
  * (user IDs, Account IDs, user names, IP and e-mail addresses) is replaced before it leaves the console. It is built
  * when asked and never kept on the console; Save a Log in the app writes it to a USB drive as flan-saves-log.txt, over
  * the last one. */
 #define DIAG_MAX (3 * 1024 * 1024)
 typedef struct { char *p; size_t n, cap; int full, last; } dbuf;   /* last: the closing note, which may use the reserve */
 static void db_raw(dbuf *b, const char *s, size_t n) {
     if ((b->full && !b->last) || !n) return;
     size_t limit = b->last ? DIAG_MAX : DIAG_MAX - 4096;
     if (b->n + n + 1 > limit) { b->full = 1; return; }
     if (b->n + n + 1 > b->cap) {
         size_t nc = b->cap ? b->cap * 2 : 262144;
         while (nc < b->n + n + 1) nc *= 2;
         if (nc > DIAG_MAX) nc = DIAG_MAX;
         if (b->n + n + 1 > nc) {
             b->full = 1;
             return;
         }
         char *q = realloc(b->p, nc);
         if (!q) { b->full = 1; return; }
         b->p = q;
         b->cap = nc;
     }
     memcpy(b->p + b->n, s, n);
     b->n += n;
     b->p[b->n] = 0;
 }
 static void db_add(dbuf *b, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
 static void db_add(dbuf *b, const char *fmt, ...) {
     char tmp[2048];
     va_list ap;
     va_start(ap, fmt);
     int n = vsnprintf(tmp, sizeof tmp, fmt, ap);
     va_end(ap);
     if (n <= 0) return;
     if ((size_t)n >= sizeof tmp) n = (int)sizeof tmp - 1;
     db_raw(b, tmp, (size_t)n);
 }

 static const char *diag_size(char *out, size_t cap, unsigned long long v) {
     if (v >= 1024ULL * 1024 * 1024) snprintf(out, cap, "%.1f GB", v / 1073741824.0);
     else if (v >= 1024ULL * 1024) snprintf(out, cap, "%.1f MB", v / 1048576.0);
     else if (v >= 1024) snprintf(out, cap, "%.1f KB", v / 1024.0);
     else snprintf(out, cap, "%llu B", v);
     return out;
 }

 static const char *diag_mode(char *out, mode_t m) {
     out[0] = S_ISDIR(m) ? 'd' : S_ISREG(m) ? '-' : S_ISLNK(m) ? 'l' : '?';
     const char *rwx = "rwxrwxrwx";
     for (int i = 0; i < 9; i++) out[1 + i] = (m & (0400 >> i)) ? rwx[i] : '-';
     out[10] = 0;
     return out;
 }

 static const char *diag_time(char *out, size_t cap, time_t t) {
     struct tm tm;
     gmtime_r(&t, &tm);
     strftime(out, cap, "%Y-%m-%d %H:%M UTC", &tm);
     return out;
 }

 /* a drive or partition: free and total space, file system, read-only */
 static void diag_fs(dbuf *b, const char *path, int only_mounted) {
     struct statfs fs;
     if (statfs(path, &fs) != 0) {
         if (!only_mounted && errno != ENOENT) db_add(b, "  %-16s can't read (%s)\n", path, strerror(errno));
         return;
     }
     if (only_mounted && strcmp(fs.f_mntonname, path)) return;
     char fr[24], to[24];
     db_add(b, "  %-16s %s free of %s, %s%s%s\n", path,
            diag_size(fr, sizeof fr, (unsigned long long)fs.f_bavail * fs.f_bsize),
            diag_size(to, sizeof to, (unsigned long long)fs.f_blocks * fs.f_bsize), fs.f_fstypename,
            (fs.f_flags & MNT_RDONLY) ? ", read-only" : "",
            strcmp(fs.f_mntonname, path) ? "" : ", its own drive");
 }

 /* the files under a folder: how many and their size (depth and count capped) */
 static void diag_du(const char *path, int depth, unsigned long long *files, unsigned long long *bytes) {
     DIR *d = opendir(path);
     if (!d) return;
     struct dirent *e;
     while ((e = readdir(d)) && *files < 20000) {
         if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
         char p[MAX_PATH_LEN];
         if (snprintf(p, sizeof p, "%s/%s", path, e->d_name) >= (int)sizeof p) continue;
         struct stat st;
         if (lstat(p, &st) != 0) continue;
         if (S_ISDIR(st.st_mode)) { if (depth < 6) diag_du(p, depth + 1, files, bytes); }
         else { (*files)++; *bytes += (unsigned long long)st.st_size; }
     }
     closedir(d);
 }

 /* a folder: whether it's there, how much it holds, and its first names */
 static void diag_place(dbuf *b, const char *path, int names) {
     struct stat st;
     if (stat(path, &st) != 0) {
         if (errno != ENOENT) db_add(b, "  %s: can't read (%s)\n", path, strerror(errno));
         return;
     }
     unsigned long long files = 0, bytes = 0;
     diag_du(path, 0, &files, &bytes);
     char sz[24];
     db_add(b, "  %s: %llu file(s), %s\n", path, files, diag_size(sz, sizeof sz, bytes));
     if (!names) return;
     DIR *d = opendir(path);
     if (!d) { db_add(b, "    can't open (%s)\n", strerror(errno)); return; }
     struct dirent *e;
     int shown = 0, more = 0;
     while ((e = readdir(d))) {
         if (e->d_name[0] == '.') continue;
         if (shown >= names) { more++; continue; }
         char p[MAX_PATH_LEN];
         snprintf(p, sizeof p, "%s/%s", path, e->d_name);
         struct stat es;
         int ok = stat(p, &es) == 0;
         char sz2[24];
         db_add(b, "    %s%s%s\n", e->d_name, ok && S_ISDIR(es.st_mode) ? "/" : "",
                ok && S_ISREG(es.st_mode) ? (snprintf(sz2, sizeof sz2, "  %s", diag_size(sz, sizeof sz, (unsigned long long)es.st_size)), sz2) : "");
         shown++;
     }
     closedir(d);
     if (more) db_add(b, "    ... and %d more\n", more);
 }

 static int diag_listed(const char *path) {
     for (int i = 0; i < g_save_count; i++)
         if (!strcmp(g_saves[i].path, path)) return i;
     return -1;
 }

 static int diag_db_has(sqlite3 *db, const char *tid, const char *dir) {
     if (!db) return -1;
     sqlite3_stmt *st = NULL;
     if (sqlite3_prepare_v2(db, "SELECT 1 FROM savedata WHERE title_id=? AND dir_name=? LIMIT 1", -1, &st, NULL) != SQLITE_OK) return -1;
     sqlite3_bind_text(st, 1, tid, -1, SQLITE_STATIC);
     sqlite3_bind_text(st, 2, dir, -1, SQLITE_STATIC);
     int r = sqlite3_step(st) == SQLITE_ROW;
     sqlite3_finalize(st);
     return r;
 }

 /* one title's save folder: every entry with what the list made of it */
 static void diag_title(dbuf *b, const char *tpath, const char *tid, int ps4_dir, sqlite3 *db) {
     struct stat ts;
     char mode[12];
     if (stat(tpath, &ts) != 0) { db_add(b, "    %s: can't read (%s)\n", tid, strerror(errno)); return; }
     const char *name = !strncmp(tid, "sce_backup", 10) ? "the console's own backup folder" : title_name_for(tid);
     db_add(b, "    %s%s%s%s  [%s %u:%u]\n", tid, name ? " (" : "", name ? name : "", name ? ")" : "",
            diag_mode(mode, ts.st_mode), (unsigned)ts.st_uid, (unsigned)ts.st_gid);
     DIR *d = opendir(tpath);
     if (!d) { db_add(b, "      can't open the folder (%s): the save list skips it\n", strerror(errno)); return; }
     struct dirent *e;
     int shown = 0, more = 0;
     while ((e = readdir(d))) {
         if (e->d_name[0] == '.') continue;
         if (shown >= 80) { more++; continue; }
         shown++;
         char p[MAX_PATH_LEN];
         snprintf(p, sizeof p, "%s/%s", tpath, e->d_name);
         struct stat st;
         if (stat(p, &st) != 0) { db_add(b, "      %s: can't read (%s)\n", e->d_name, strerror(errno)); continue; }
         char sz[24], when[32], magic[24] = "";
         if (S_ISREG(st.st_mode)) {
             int fd = open(p, O_RDONLY);
             uint8_t h[4];
             if (fd >= 0) {
                 if (pread(fd, h, 4, 0) == 4) snprintf(magic, sizeof magic, " head %02x%02x%02x%02x", h[0], h[1], h[2], h[3]);
                 close(fd);
             } else snprintf(magic, sizeof magic, " (no read: %d)", errno);
         }
         const char *what;
         size_t l = strlen(e->d_name);
         if (S_ISDIR(st.st_mode)) what = "folder: not listed (a save is one image file)";
         else if (!S_ISREG(st.st_mode)) what = "not a file: not listed";
         else if (l > 4 && !strcmp(e->d_name + l - 4, ".bin")) what = "PS4 key file";
         else if (l > 9 && !strcmp(e->d_name + l - 9, ".flan-new")) what = "unfinished copy: not listed";
         else if (ps4_dir && strncmp(e->d_name, "sdimg_", 6)) what = "not sdimg_: not listed";
         else if (!strncmp(e->d_name, "sdimg_sce_bu_", 13)) what = diag_listed(p) >= 0 ? "the console's own backup, listed" : "the console's own backup, NOT LISTED";
         else what = diag_listed(p) >= 0 ? "listed" : "NOT LISTED";
         char dbs[40] = "";
         if (S_ISREG(st.st_mode) && !strncmp(e->d_name, "sdimg_", 6) && strncmp(e->d_name, "sdimg_sce_bu_", 13)) {
             int has = diag_db_has(db, tid, e->d_name + 6);
             snprintf(dbs, sizeof dbs, has < 0 ? ", no database" : has ? ", in database" : ", NOT IN DATABASE");
             if (ps4_dir) {
                 char key[MAX_PATH_LEN];
                 struct stat ks;
                 snprintf(key, sizeof key, "%s/%s.bin", tpath, e->d_name + 6);
                 if (stat(key, &ks) != 0) snprintf(dbs + strlen(dbs), sizeof dbs - strlen(dbs), ", NO KEY");
             }
         }
         db_add(b, "      %s  %s %s %u:%u %s%s  %s%s\n", e->d_name, diag_mode(mode, st.st_mode),
                diag_size(sz, sizeof sz, (unsigned long long)st.st_size), (unsigned)st.st_uid, (unsigned)st.st_gid,
                diag_time(when, sizeof when, st.st_mtime), magic, what, dbs);
     }
     closedir(d);
     if (more) db_add(b, "      ... and %d more\n", more);
     /* rows the console has without the file: the system lists them, Flan Saves can't open them */
     if (db) {
         sqlite3_stmt *st = NULL;
         if (sqlite3_prepare_v2(db, "SELECT dir_name FROM savedata WHERE title_id=?", -1, &st, NULL) == SQLITE_OK) {
             sqlite3_bind_text(st, 1, tid, -1, SQLITE_STATIC);
             while (sqlite3_step(st) == SQLITE_ROW) {
                 const char *dn = (const char *)sqlite3_column_text(st, 0);
                 if (!dn) continue;
                 char p[MAX_PATH_LEN];
                 struct stat fs;
                 snprintf(p, sizeof p, "%s/sdimg_%s", tpath, dn);
                 if (stat(p, &fs) != 0) db_add(b, "      database row %s has NO FILE\n", dn);
             }
             sqlite3_finalize(st);
         }
     }
 }

 /* one user's PS5 or PS4 saves: the folder, the database, every title */
 static void diag_user_saves(dbuf *b, const char *uid, int ps4) {
     const char *kind = ps4 ? "savedata" : "savedata_prospero";
     char base[MAX_PATH_LEN], dbp[MAX_PATH_LEN];
     snprintf(base, sizeof base, "/user/home/%s/%s", uid, kind);
     snprintf(dbp, sizeof dbp, "/system_data/%s/%s/db/user/savedata.db", kind, uid);
     sqlite3 *db = NULL;
     struct stat st;
     int have_db = stat(dbp, &st) == 0;
     if (have_db && sqlite3_open_v2(dbp, &db, SQLITE_OPEN_READONLY, NULL) != SQLITE_OK) {
         db_add(b, "  %s database: can't open (%s)\n", ps4 ? "PS4" : "PS5", db ? sqlite3_errmsg(db) : "no memory");
         if (db) sqlite3_close(db);
         db = NULL;
     }
     if (db) {
         int rows = -1, ver = -1, titles = -1;
         sqlite3_stmt *q = NULL;
         if (sqlite3_prepare_v2(db, "SELECT COUNT(*), COUNT(DISTINCT title_id) FROM savedata", -1, &q, NULL) == SQLITE_OK &&
             sqlite3_step(q) == SQLITE_ROW) { rows = sqlite3_column_int(q, 0); titles = sqlite3_column_int(q, 1); }
         if (q) sqlite3_finalize(q);
         q = NULL;
         if (sqlite3_prepare_v2(db, "PRAGMA user_version", -1, &q, NULL) == SQLITE_OK && sqlite3_step(q) == SQLITE_ROW)
             ver = sqlite3_column_int(q, 0);
         if (q) sqlite3_finalize(q);
         db_add(b, "  %s database: %d row(s), %d title(s), version %d%s\n", ps4 ? "PS4" : "PS5", rows, titles, ver,
                rows < 0 ? " (no savedata table)" : "");
     } else if (!have_db) {
         db_add(b, "  %s database: none\n", ps4 ? "PS4" : "PS5");
     }
     if (stat(base, &st) != 0) {
         db_add(b, "  %s save folder: %s\n", ps4 ? "PS4" : "PS5", errno == ENOENT ? "none" : strerror(errno));
     } else {
         char mode[12];
         db_add(b, "  %s save folder %s [%s %u:%u]\n", ps4 ? "PS4" : "PS5", base, diag_mode(mode, st.st_mode),
                (unsigned)st.st_uid, (unsigned)st.st_gid);
         DIR *d = opendir(base);
         if (!d) db_add(b, "    can't open (%s): none of these saves can be listed\n", strerror(errno));
         else {
             struct dirent *e;
             while ((e = readdir(d))) {
                 if (e->d_name[0] == '.') continue;
                 char tp[MAX_PATH_LEN];
                 snprintf(tp, sizeof tp, "%s/%s", base, e->d_name);
                 struct stat ts;
                 if (stat(tp, &ts) == 0 && !S_ISDIR(ts.st_mode)) { db_add(b, "    %s: a file where a title folder should be\n", e->d_name); continue; }
                 diag_title(b, tp, e->d_name, ps4, db);
             }
             closedir(d);
         }
     }
     /* titles in the database with no folder at all */
     if (db) {
         sqlite3_stmt *q = NULL;
         if (sqlite3_prepare_v2(db, "SELECT title_id, COUNT(*) FROM savedata GROUP BY title_id", -1, &q, NULL) == SQLITE_OK) {
             while (sqlite3_step(q) == SQLITE_ROW) {
                 const char *t = (const char *)sqlite3_column_text(q, 0);
                 if (!t) continue;
                 char tp[MAX_PATH_LEN];
                 snprintf(tp, sizeof tp, "%s/%s", base, t);
                 if (stat(tp, &st) != 0) db_add(b, "    %s: %d database row(s), NO FOLDER\n", t, sqlite3_column_int(q, 1));
             }
             sqlite3_finalize(q);
         }
         sqlite3_close(db);
     }
 }

 /* what's replaced in everything that leaves the console: user folders, Account IDs, user names */
 #define DIAG_SUBS 128   /* up to 7 per user, 16 users, and the server's two */
 static int diag_subs(flanlog_sub *subs, char store[][48]) {
     int n = 0, s = 0, user = 0;
     DIR *home = opendir("/user/home");
     if (!home) return 0;
     struct dirent *e;
     /* the cloud backup server and login, which connection errors and server replies can name */
     static cloud_config_t cc;
     static char cc_host[sizeof cc.ftp.host], cc_user[sizeof cc.ftp.user];
     char cerr[128];
     cc_host[0] = cc_user[0] = 0;
     if (cloud_load_config(&cc, cerr, sizeof cerr) == 0) {
         snprintf(cc_host, sizeof cc_host, "%s", cc.ftp.host);
         snprintf(cc_user, sizeof cc_user, "%s", cc.ftp.user);
         if (strlen(cc_host) >= 2) { subs[n].from = cc_host; subs[n].to = "<server>"; n++; }
         if (strlen(cc_user) >= 2) { subs[n].from = cc_user; subs[n].to = "<server login>"; n++; }
     }
     memset(&cc, 0, sizeof cc);
     while ((e = readdir(home)) && n + 8 <= DIAG_SUBS && s + 11 <= DIAG_SUBS * 2) {
         if (e->d_name[0] == '.') continue;
         user++;
         char *from = store[s++], *to = store[s++];
         snprintf(from, 48, "%s", e->d_name);
         snprintf(to, 48, "user%d", user);
         subs[n].from = from; subs[n].to = to; n++;
         /* the same user id in decimal, as uid= lines print it */
         char *endp = NULL;
         unsigned long uid_num = strtoul(e->d_name, &endp, 16);
         if (endp && !*endp && uid_num) {
             char *dec = store[s++];
             snprintf(dec, 48, "%lu", uid_num);
             subs[n].from = dec; subs[n].to = to; n++;
             /* and in hex without its leading zeros, as 0x%x prints it */
             char *bare = store[s++];
             snprintf(bare, 48, "%lx", uid_num);
             if (strcasecmp(bare, e->d_name) && strlen(bare) >= 4) { subs[n].from = bare; subs[n].to = to; n++; }
         }
         uint64_t aid = 0;
         if (get_account_id_for_user(e->d_name, &aid) == 0 && aid) {
             char *acct = store[s++];
             snprintf(acct, 48, "acct%d", user);
             const char *fmts[3] = {"%016llX", "%llx", "%llu"};
             for (int k = 0; k < 3; k++) {
                 char *f = store[s++];
                 snprintf(f, 48, fmts[k], (unsigned long long)aid);
                 subs[n].from = f; subs[n].to = acct; n++;
             }
         }
         char name[17] = {0};
         uint64_t paid = 0;
         user_profile(e->d_name, name, &paid);
         if (strlen(name) >= 2) {
             char *f = store[s++], *t = store[s++];
             snprintf(f, 48, "%s", name);
             snprintf(t, 48, "<name of user%d>", user);
             subs[n].from = f; subs[n].to = t; n++;
         }
     }
     closedir(home);
     return n;
 }

 static time_t g_started;

 static char *diag_build(size_t *out_len) {
     dbuf b = {0};
     char t[64], when[32];
     scan_saves();
     uint32_t fw = kernel_get_fw_version();
     db_add(&b, "Flan Saves support log\n======================\n");
     db_add(&b, "Flan Saves %s", GARLIC_VERSION);
     {
         char v[64] = {0};
         int fd = open("/data/homebrew/PPSA99801/assets/flan-saves.version", O_RDONLY);
         if (fd >= 0) { ssize_t r = read(fd, v, sizeof v - 1); close(fd); if (r > 0) v[r] = 0; }
         for (char *c = v; *c; c++) if (*c == '\n' || *c == '\r') *c = 0;
         db_add(&b, ", app %s\n", v[0] ? v : "not installed");
     }
     db_add(&b, "Firmware %x.%02x (0x%08x), %s\n", (fw >> 24) & 0xff, (fw >> 16) & 0xff, fw,
            KERNEL_ADDRESS_ALLPROC ? "known to the payload SDK" : "NOT known to the payload SDK");
     db_add(&b, "Made %s, running since %s\n", diag_time(t, sizeof t, time(NULL)), diag_time(when, sizeof when, g_started));
     {
         uint64_t au = kernel_get_ucred_authid(getpid());
         db_add(&b, "Process uid %u (kernel %u), authid 0x%08x_%08x\n", (unsigned)getuid(), (unsigned)kernel_get_ucred_uid(getpid()),
                (unsigned)(au >> 32), (unsigned)au);
     }
     int pc = flanlog_prev_clean();
     db_add(&b, "Last run: %s\n", pc < 0 ? "no log" : pc ? "stopped normally" : "ENDED WITHOUT STOPPING (a crash, the console turned off, or the payload killed)");

     db_add(&b, "\nStorage\n-------\n");
     diag_fs(&b, "/data", 0);
     diag_fs(&b, "/user", 0);
     diag_fs(&b, "/system_data", 0);
     for (int u = 0; u < 8; u++) { char p[32]; snprintf(p, sizeof p, "/mnt/usb%d", u); diag_fs(&b, p, 1); }
     for (int u = 0; u < 2; u++) { char p[32]; snprintf(p, sizeof p, "/mnt/ext%d", u); diag_fs(&b, p, 1); }

     db_add(&b, "\nUsers and their saves\n---------------------\n");
     DIR *home = opendir("/user/home");
     if (!home) db_add(&b, "/user/home can't be opened (%s): no saves can be listed\n", strerror(errno));
     else {
         struct dirent *e;
         while ((e = readdir(home))) {
             if (e->d_name[0] == '.') continue;
             char p[MAX_PATH_LEN];
             struct stat st;
             snprintf(p, sizeof p, "/user/home/%s", e->d_name);
             if (stat(p, &st) != 0 || !S_ISDIR(st.st_mode)) continue;
             uint64_t aid = 0;
             char uname[17];
             int prof = user_profile(e->d_name, uname, &aid);
             snprintf(p, sizeof p, "/user/home/%s/username.dat", e->d_name);
             int has_file = stat(p, &st) == 0;
             char aid_txt[40];
             if (aid) snprintf(aid_txt, sizeof aid_txt, "%016llX", (unsigned long long)aid);
             else snprintf(aid_txt, sizeof aid_txt, "none (a user not signed in to PSN)");
             db_add(&b, "%s: %s, %s, Account ID %s\n", e->d_name,
                    uname[0] ? (has_file ? "has a user name" : "has a user name (not in username.dat)") : "NO USER NAME",
                    prof == 0 ? "in the registry" : prof == 2 ? "in the registry (ACCOUNT ID UNREADABLE)" : "NOT FOUND IN THE REGISTRY", aid_txt);
             /* every folder in the user's home: saves kept somewhere unusual show up here */
             snprintf(p, sizeof p, "/user/home/%s", e->d_name);
             DIR *hd = opendir(p);
             if (hd) {
                 char names[1024] = "";
                 size_t at = 0;
                 struct dirent *he;
                 while ((he = readdir(hd)))
                     if (he->d_name[0] != '.' && at + strlen(he->d_name) + 3 < sizeof names)
                         at += (size_t)snprintf(names + at, sizeof names - at, "%s%s", at ? ", " : "", he->d_name);
                 closedir(hd);
                 db_add(&b, "  home folders: %s\n", names[0] ? names : "(none)");
             } else db_add(&b, "  home folder can't be opened (%s)\n", strerror(errno));
             diag_user_saves(&b, e->d_name, 0);
             diag_user_saves(&b, e->d_name, 1);
         }
         closedir(home);
     }

     db_add(&b, "\nThe save list\n-------------\n%d save(s):", g_save_count);
     {
         int shown = 0;
         for (int i = 0; i < g_save_count; i++) {
             int seen = 0;
             for (int k = 0; k < i && !seen; k++) seen = !strcmp(g_saves[k].title_id, g_saves[i].title_id) && !strcmp(g_saves[k].user_id, g_saves[i].user_id) && g_saves[k].is_usb == g_saves[i].is_usb;
             if (seen) continue;
             int c = 0;
             for (int k = i; k < g_save_count; k++) c += !strcmp(g_saves[k].title_id, g_saves[i].title_id) && !strcmp(g_saves[k].user_id, g_saves[i].user_id) && g_saves[k].is_usb == g_saves[i].is_usb;
             db_add(&b, "%s %s x%d (%s%s)", shown++ ? "," : "", g_saves[i].title_id, c, g_saves[i].is_usb ? "USB" : g_saves[i].user_id, g_saves[i].is_ps4 ? ", PS4" : "");
         }
         db_add(&b, "\n");
     }

     db_add(&b, "\nUSB drives\n----------\n");
     int any_usb = 0;
     for (int u = 0; u < 8; u++) {
         char p[64];
         snprintf(p, sizeof p, "/mnt/usb%d", u);
         struct statfs fs;
         if (statfs(p, &fs) != 0 || strcmp(fs.f_mntonname, p)) continue;
         any_usb = 1;
         db_add(&b, "%s (%s)\n", p, fs.f_fstypename);
         snprintf(p, sizeof p, "/mnt/usb%d/PS5", u); diag_place(&b, p, 20);
         snprintf(p, sizeof p, "/mnt/usb%d/PS5/SAVEDATA", u); diag_place(&b, p, 20);
         snprintf(p, sizeof p, "/mnt/usb%d/PS5/SAVEDATA/GARLIC", u); diag_place(&b, p, 40);
         snprintf(p, sizeof p, "/mnt/usb%d/PS5/FLAN-SAVES", u); diag_place(&b, p, 40);
     }
     if (!any_usb) db_add(&b, "none connected\n");

     db_add(&b, "\nFlan Saves' own folders\n-----------------------\n");
     diag_place(&b, "/data/save_files", 20);
     diag_place(&b, "/data/flan-saves/unsaved", 20);
     diag_place(&b, "/data/flan-saves/replaced", 0);
     diag_place(&b, "/data/flan-saves/game_backups", 20);
     diag_place(&b, "/data/flan-saves/backups", 0);
     diag_place(&b, "/data/flan-saves/logs", 5);
     diag_place(&b, "/data/flan-saves/catalogs", 10);
     {
         /* in /data: the folders with saves in their name (a loader that keeps saves of its own), and which known
          * loaders are there; nothing else by name */
         static const char *loaders[] = {"etaHEN", "kstuff", "shadowmount", "itemzflow", "pldmgr", "websrv", "elfldr",
                                         "elnino", "ps5-payload", "goldhen", "homebrew", NULL};
         DIR *d = opendir("/data");
         if (d) {
             char saves[800] = "", found[400] = "";
             size_t sa = 0, fa = 0;
             int others = 0;
             struct dirent *e;
             while ((e = readdir(d))) {
                 if (e->d_name[0] == '.') continue;
                 int shown = 0;
                 if (strcasestr(e->d_name, "save") && strcmp(e->d_name, "save_files") && strncmp(e->d_name, "flan-saves", 10) &&
                     strncmp(e->d_name, "garlic", 6) && sa + strlen(e->d_name) + 3 < sizeof saves) {
                     sa += (size_t)snprintf(saves + sa, sizeof saves - sa, "%s%s", sa ? ", " : "", e->d_name);
                     shown = 1;
                 }
                 for (int k = 0; loaders[k]; k++)
                     if (strcasestr(e->d_name, loaders[k]) && !strcasestr(found, loaders[k]) && fa + strlen(loaders[k]) + 3 < sizeof found) {
                         fa += (size_t)snprintf(found + fa, sizeof found - fa, "%s%s", fa ? ", " : "", loaders[k]);
                         shown = 1;
                     }
                 others += !shown;
             }
             closedir(d);
             db_add(&b, "  /data: loaders found: %s; folders with saves in the name: %s; %d other entries\n",
                    found[0] ? found : "none", saves[0] ? saves : "none", others);
         }
     }

     db_add(&b, "\nNow\n---\n");
     if (g_mounted) {
         const char *tid = g_mounted_idx >= 0 && g_mounted_idx < g_save_count ? g_saves[g_mounted_idx].title_id : "?";
         const char *sn = g_mounted_idx >= 0 && g_mounted_idx < g_save_count ? g_saves[g_mounted_idx].save_name : "?";
         db_add(&b, "Open save: %s/%s (list %d), image %s, mounted at %s%s%s\n", tid, sn, g_mounted_idx, g_mounted_path,
                g_mount_point, g_local_copy[0] ? ", working copy " : "", g_local_copy);
     } else db_add(&b, "No save open\n");
     if (g_mount_error[0]) db_add(&b, "Last mount error: %s\n", g_mount_error);
     {
         char running[32] = {0};
         int app_id = 0;
         db_add(&b, "Game running: %s\n", auto_get_running_title(running, sizeof running, &app_id) ? running : "none");
     }
     db_add(&b, "Encrypt/Decrypt job: %s\n", garlic_transfer_busy(&g_transfer) ? "active" : "none");

     static char logs[FLANLOG_RING + 1];
     size_t ln = flanlog_ring(logs, sizeof logs);
     db_add(&b, "\nLog of this run (newest last)\n-----------------------------\n");
     db_raw(&b, logs, ln);
     ln = flanlog_prev(logs, sizeof logs);
     db_add(&b, "\nLog of the last run (its end)\n-----------------------------\n");
     if (ln) db_raw(&b, logs, ln); else db_add(&b, "(none)\n");
     ln = flanlog_crashed(logs, sizeof logs);
     if (ln) {
         db_add(&b, "\nLog of the newest earlier run that ended without stopping (its end)\n"
                    "--------------------------------------------------------------------\n");
         db_raw(&b, logs, ln);
     }
     if (b.full) { b.last = 1; db_add(&b, "\n(cut: the log reached its size limit)\n"); }

     if (!b.p) return NULL;
     flanlog_sub subs[DIAG_SUBS];
     static char store[DIAG_SUBS * 2][48];
     int ns = diag_subs(subs, store);
     size_t oc = b.n * 3 + 65536;           /* room for the longer stand-ins (a short name becomes <name of userN>) */
     char *out = malloc(oc);
     if (!out) { free(b.p); return NULL; }
     *out_len = flanlog_redact(b.p, b.n, out, oc, subs, ns);
     free(b.p);
     return out;
 }

 /* the console's address on the home network, for "open http://<it>:8082/api/diag" (shown, never logged) */
 static int diag_lan_ip(char *out, size_t cap) {
     int s = socket(AF_INET, SOCK_DGRAM, 0);
     if (s < 0) return -1;
     struct sockaddr_in to = {0};
     to.sin_family = AF_INET;
     to.sin_port = htons(53);
     to.sin_addr.s_addr = htonl(0x08080808);
     struct sockaddr_in me = {0};
     socklen_t ml = sizeof me;
     int ok = connect(s, (struct sockaddr *)&to, sizeof to) == 0 && getsockname(s, (struct sockaddr *)&me, &ml) == 0 &&
              me.sin_addr.s_addr != 0;
     close(s);
     if (!ok) return -1;
     inet_ntop(AF_INET, &me.sin_addr, out, (socklen_t)cap);
     return 0;
 }

 /* the log sent out: redacted the same way */
 static char *diag_log_text(size_t *out_len) {
     static char ring[FLANLOG_RING + 1];
     size_t n = flanlog_ring(ring, sizeof ring);
     flanlog_sub subs[DIAG_SUBS];
     static char store[DIAG_SUBS * 2][48];
     int ns = diag_subs(subs, store);
     size_t oc = n * 3 + 65536;
     char *out = malloc(oc);
     if (!out) return NULL;
     *out_len = flanlog_redact(ring, n, out, oc, subs, ns);
     return out;
 }

 /* ── Requests in the log ──────────────────────────────────────────────────────────────────────────────────────────────
  * Each request the handler runs is written to the log when it's done: what was asked (an expect= decoded), the answer
  * (ok, or the error the user saw with errno), how long it took and which save was open. Polling requests only when
  * they fail. */
 typedef struct {
     int active;
     pthread_t thread;
     char line[640];
     char error[360];
     char status[48];
     int err_no;
     long bytes;
     struct timespec t0;
 } req_log_t;
 static req_log_t g_req;

 static int req_quiet(const char *method, const char *url) {
     static const char *quiet[] = {"/api/status", "/api/log", "/api/diag", "/api/icon", "/api/gta6/status", "/api/cloud/",
                                   "/api/users", "/api/save_meta", "/api/db_titles", "/api/file_exists", "/api/editor/status",
                                   "/api/captures", "/api/usb_list", "/api/saves", "/api/files", "/api/gta6/snapshots", "/api/log/",
                                   NULL};
     if (strcmp(method, "GET") && strcmp(method, "POST")) return 1;
     if (strncmp(url, "/api/", 5)) return 1;   /* the web page and its files */
     for (int i = 0; quiet[i]; i++) {
         size_t l = strlen(quiet[i]);
         if (!strncmp(url, quiet[i], l) && (quiet[i][l - 1] == '/' || url[l] == 0 || url[l] == '?')) return 1;
     }
     return 0;
 }

 static long g_edit_time, g_edit_last;   /* one time for every backup a request makes, so its files stay one edit */
 static void req_begin(const char *method, const char *url) {
     memset(&g_req, 0, sizeof g_req);
     g_edit_time = 0;
     g_req.thread = pthread_self();
     clock_gettime(CLOCK_MONOTONIC, &g_req.t0);
     /* the request as text, with expect= turned back into the save it names */
     size_t at = (size_t)snprintf(g_req.line, sizeof g_req.line, "%s ", method);
     const char *u = url;
     while (*u && at < sizeof g_req.line - 1) {
         if (!strncmp(u, "expect=", 7)) {
             at += (size_t)snprintf(g_req.line + at, sizeof g_req.line - at, "expect=");
             u += 7;
             const char *h = u;
             while (isxdigit((unsigned char)h[0]) && isxdigit((unsigned char)h[1]) && at < sizeof g_req.line - 1) {
                 char c = (char)strtol((char[3]){h[0], h[1], 0}, NULL, 16);
                 g_req.line[at++] = (c >= 0x20 && c < 0x7f) ? c : '?';
                 h += 2;
             }
             u = h;
             continue;
         }
         g_req.line[at++] = *u++;
     }
     if (at >= sizeof g_req.line) at = sizeof g_req.line - 1;
     g_req.line[at] = 0;
     g_req.active = req_quiet(method, url) ? 1 : 2;
     flanlog_context(g_req.line);
     errno = 0;
 }

 /* http_send: the answer of the request this thread runs */
 static void req_answer(const char *status_line, const char *body, int body_len) {
     if (!g_req.active || !pthread_equal(g_req.thread, pthread_self())) return;
     g_req.bytes += body_len > 0 ? body_len : 0;
     if (strncmp(status_line, "2", 1) && !g_req.status[0]) snprintf(g_req.status, sizeof g_req.status, "%s", status_line);
     if (body && body_len > 10 && !g_req.error[0]) {
         const char *e = NULL;
         if (!strncmp(body, "{\"error\":\"", 10)) e = body + 10;
         else if (body_len < 4096) {
             /* the body may not end in a NUL: searched within its length */
             for (int i = 0; i + 9 <= body_len && !e; i++) if (!memcmp(body + i, "\"error\":\"", 9)) e = body + i + 9;
         }
         if (e) {
             size_t i = 0;
             while (e < body + body_len && *e != '"' && i < sizeof g_req.error - 1) {
                 if (*e == '\\' && e + 1 < body + body_len) e++;
                 g_req.error[i++] = *e++;
             }
             g_req.error[i] = 0;
             g_req.err_no = errno;
         }
     }
 }

 static void req_end(void) {
     if (!g_req.active) return;
     int loud = g_req.active == 2 || g_req.error[0] || g_req.status[0];
     if (loud) {
         struct timespec t1;
         clock_gettime(CLOCK_MONOTONIC, &t1);
         long ms = (long)((t1.tv_sec - g_req.t0.tv_sec) * 1000 + (t1.tv_nsec - g_req.t0.tv_nsec) / 1000000);
         char open_save[400] = "";
         if (g_mounted && g_mounted_idx >= 0 && g_mounted_idx < g_save_count)
             snprintf(open_save, sizeof open_save, " [open: %s %s/%s]", g_saves[g_mounted_idx].is_usb ? "USB" : g_saves[g_mounted_idx].user_id,
                      g_saves[g_mounted_idx].title_id, g_saves[g_mounted_idx].save_name);
         char sz[24];
         if (g_req.error[0] || g_req.status[0]) {
             char en[96] = "";
             /* errno is only a hint (a call before the error may have set it): the ones about storage and access */
             static const int telling[] = {ENOSPC, EACCES, EPERM, EROFS, EIO, ENOENT, EEXIST, EBUSY, ENAMETOOLONG, EFBIG,
                                           ENOMEM, EDQUOT, EXDEV, ENOTDIR, EISDIR, ENXIO, ENODEV, 0};
             for (int k = 0; telling[k]; k++)
                 if (g_req.err_no == telling[k])
                     snprintf(en, sizeof en, " (last system error: %s)", strerror(g_req.err_no));
             logprintf("[req] %s -> FAILED %s\"%s\"%s, %ld ms%s\n", g_req.line, g_req.status, g_req.error, en, ms, open_save);
         } else {
             logprintf("[req] %s -> ok, %ld ms, %s%s\n", g_req.line, ms, diag_size(sz, sizeof sz, (unsigned long long)g_req.bytes), open_save);
         }
     }
     g_req.active = 0;
     flanlog_context("");
 }

 /* an edit's request body, to see what was asked when an edit goes wrong (the start of it) */
 static void req_body(const char *body, size_t len) {
     char tmp[700];
     size_t n = len < sizeof tmp - 1 ? len : sizeof tmp - 1;
     for (size_t i = 0; i < n; i++) tmp[i] = (body[i] == '\n' || body[i] == '\r') ? ' ' : body[i];
     tmp[n] = 0;
     logprintf("[req] body (%zu bytes): %s%s\n", len, tmp, len > n ? " ..." : "");
 }

 /* ── HTTP helpers ───────────────────────────────────────────────── */
 static void http_send(int sock, const char *status_line, const char *content_type,
                       const char *body, int body_len) {
     req_answer(status_line, body, body_len);
     char hdr[1024];
     int hlen = snprintf(hdr, sizeof(hdr),
         "HTTP/1.1 %s\r\n"
         "Content-Type: %s\r\n"
         "Content-Length: %d\r\n"
         "Access-Control-Allow-Origin: *\r\n"
         "Access-Control-Allow-Methods: GET, POST, OPTIONS\r\n"
         "Access-Control-Allow-Headers: Content-Type, X-Flan-Transfer\r\n"
         "Connection: close\r\n"
         "\r\n",
         status_line, content_type, body_len);
     send(sock, hdr, hlen, 0);
     if (body && body_len > 0) {
         int off = 0;
         while (off < body_len) {
             int chunk = body_len - off;
             if (chunk > 262144) chunk = 262144;
             ssize_t s = send(sock, body + off, chunk, 0);
             if (s <= 0) break;
             off += s;
         }
     }
 }

 void http_json(int sock, const char *json) {
     http_send(sock, "200 OK", "application/json", json, strlen(json));
 }
 static void http_ps5param_failure(int sock) {
     char message[768], escaped[1536], json[1664];
     snprintf(message,sizeof(message),"%s; output was not published or installed",
              ps5param_error()[0] ? ps5param_error() : "PS5PARAM finalization failed");
     json_escape(message,escaped,sizeof(escaped));
     snprintf(json,sizeof(json),"{\"error\":\"%s\"}",escaped);
     http_json(sock,json);
 }


 static int read_request_body(int sock, char *req, int n, char *iobuf,
                              char **out, size_t *out_len, char *err, size_t err_sz) {
     *out = NULL;
     *out_len = 0;
     size_t clen = 0;
     char *cl = strcasestr(req, "Content-Length:");
     if (cl) clen = strtoul(cl + 15, NULL, 10);
     if (clen == 0 || clen > 64 * 1024) {
         snprintf(err, err_sz, "Invalid settings body size");
         return -1;
     }
     char *body_start = strstr(req, "\r\n\r\n");
     if (!body_start) {
         snprintf(err, err_sz, "Bad request");
         return -1;
     }
     body_start += 4;
     size_t body_in_buf = n - (body_start - req);
     if (body_in_buf > clen) body_in_buf = clen;
     char *body = malloc(clen + 1);
     if (!body) {
         snprintf(err, err_sz, "Out of memory");
         return -1;
     }
     memcpy(body, body_start, body_in_buf);
     size_t got = body_in_buf;
     while (got < clen) {
         size_t want = BUF_SIZE < (clen - got) ? BUF_SIZE : (clen - got);
         ssize_t r = recv_all(sock, iobuf, want);
         if (r <= 0) break;
         memcpy(body + got, iobuf, r);
         got += r;
     }
     body[got] = 0;
     *out = body;
     *out_len = got;
     if (got != clen) {
         snprintf(err, err_sz, "Request body was incomplete");
         return -1;
     }
     return 0;
 }

 static void cloud_send_settings(int sock) {
     cloud_config_t cfg;
     char err[256] = {0};
     int ok = (cloud_load_config(&cfg, err, sizeof(err)) == 0);
     if (!ok) {
         memset(&cfg, 0, sizeof(cfg));
         snprintf(cfg.provider, sizeof(cfg.provider), "ftp");
         snprintf(cfg.drive.mode, sizeof(cfg.drive.mode), "browser");
         cfg.ftp.port = 21;
         snprintf(cfg.ftp.remote_path, sizeof(cfg.ftp.remote_path), "/");
         char *raw = NULL;
         if (read_file_limited(CLOUD_CONFIG_PATH, &raw, 64 * 1024) == 0) {
             char parse_err[128] = {0};
             cloud_parse_config_text(raw, &cfg, parse_err, sizeof(parse_err));
             free(raw);
         }
     }
     char cfg_json[32768], err_esc[512], json[34000];
     cloud_config_to_json(&cfg, cfg_json, sizeof(cfg_json), 1);
     json_escape(err, err_esc, sizeof(err_esc));
     snprintf(json, sizeof(json),
         "{\"ok\":true,\"exists\":%s,\"config_error\":\"%s\","
         "\"direct_drive_supported\":false,\"config\":%s}",
         ok ? "true" : "false", err_esc, cfg_json);
     http_json(sock, json);
 }

 static void cloud_send_oauth_settings(int sock) {
     cloud_config_t cfg;
     char err[256] = {0};
     if (cloud_load_config(&cfg, err, sizeof(err)) < 0) {
         char eesc[512], json[768];
         json_escape(err, eesc, sizeof(eesc));
         snprintf(json, sizeof(json), "{\"error\":\"%s\"}", eesc);
         http_json(sock, json);
         return;
     }
     char client_id[1024], client_secret[1024], refresh_token[2048], access_token[4096];
     json_escape(cfg.drive.client_id, client_id, sizeof(client_id));
     json_escape(cfg.drive.client_secret, client_secret, sizeof(client_secret));
     json_escape(cfg.drive.refresh_token, refresh_token, sizeof(refresh_token));
     json_escape(cfg.drive.access_token, access_token, sizeof(access_token));
     char json[16384];
     snprintf(json, sizeof(json),
         "{\"client_id\":\"%s\",\"client_secret\":\"%s\",\"refresh_token\":\"%s\",\"access_token\":\"%s\"}",
         client_id, client_secret, refresh_token, access_token);
     http_json(sock, json);
 }

 static void cloud_handle_settings_post(int sock, char *iobuf, char *req, int n) {
     char err[256] = {0};
     char *body = NULL;
     size_t body_len = 0;
     if (read_request_body(sock, req, n, iobuf, &body, &body_len, err, sizeof(err)) < 0) {
         char eesc[512], json[768];
         json_escape(err, eesc, sizeof(eesc));
         snprintf(json, sizeof(json), "{\"error\":\"%s\"}", eesc);
         http_json(sock, json);
         free(body);
         return;
     }

     cloud_config_t cfg, old_cfg;
     char old_err[128];
     cloud_config_t *oldp = NULL;
     if (cloud_load_config(&old_cfg, old_err, sizeof(old_err)) == 0) oldp = &old_cfg;
     if (cloud_parse_config_text(body, &cfg, err, sizeof(err)) < 0) {
         char eesc[512], json[768];
         json_escape(err, eesc, sizeof(eesc));
         snprintf(json, sizeof(json), "{\"error\":\"%s\"}", eesc);
         http_json(sock, json);
         free(body);
         return;
     }
     cloud_merge_secrets(&cfg, oldp);
     if (cloud_save_config(&cfg, err, sizeof(err)) < 0) {
         char eesc[512], json[768];
         json_escape(err, eesc, sizeof(eesc));
         snprintf(json, sizeof(json), "{\"error\":\"%s\"}", eesc);
         http_json(sock, json);
         free(body);
         return;
     }
     free(body);
     http_json(sock, "{\"ok\":true}");
 }

 static void cloud_send_package_response(int sock, const char *filename, const mem_buf_t *pkg) {
     char hdr[1024];
     int hlen = snprintf(hdr, sizeof(hdr),
         "HTTP/1.1 200 OK\r\n"
         "Content-Type: application/zip\r\n"
         "Content-Disposition: attachment; filename=\"%s\"\r\n"
         "Content-Length: %zu\r\n"
         "Access-Control-Allow-Origin: *\r\n"
         "Access-Control-Expose-Headers: Content-Disposition\r\n"
         "Connection: close\r\n\r\n",
         filename, pkg->len);
     send(sock, hdr, hlen, 0);
     send_all_fd(sock, pkg->data, pkg->len);
 }

 static void cloud_send_status(int sock) {
     cloud_config_t cfg;
     char cfg_err[256] = {0};
     int cfg_ok = (cloud_load_config(&cfg, cfg_err, sizeof(cfg_err)) == 0);

     cloud_state_t st;
     pthread_mutex_lock(&g_cloud_mtx);
     st = g_cloud_state;
     pthread_mutex_unlock(&g_cloud_mtx);

     char provider[64], mode[64], host[512], remote[1024], active[256], last_err[512], last_path[1024], cfg_err_esc[512];
     json_escape(cfg_ok ? cfg.provider : "", provider, sizeof(provider));
     json_escape(cfg_ok ? cfg.drive.mode : "", mode, sizeof(mode));
     json_escape(cfg_ok ? cfg.ftp.host : "", host, sizeof(host));
     json_escape(cfg_ok ? cfg.ftp.remote_path : "", remote, sizeof(remote));
     json_escape(st.active, active, sizeof(active));
     json_escape(st.last_error, last_err, sizeof(last_err));
     json_escape(st.last_remote, last_path, sizeof(last_path));
     json_escape(cfg_err, cfg_err_esc, sizeof(cfg_err_esc));

     char json[3072];
     snprintf(json, sizeof(json),
         "{\"config_ok\":%s,\"enabled\":%s,\"provider\":\"%s\",\"drive_mode\":\"%s\","
         "\"host\":\"%s\",\"port\":%d,"
         "\"remote_path\":\"%s\",\"use_tls\":%s,\"watch_count\":%d,"
         "\"direct_drive_supported\":false,"
         "\"running\":%s,\"progress\":%d,\"active\":\"%s\","
         "\"last_ok\":%s,\"last_error\":\"%s\",\"last_remote\":\"%s\","
         "\"config_error\":\"%s\"}",
         cfg_ok ? "true" : "false",
         (cfg_ok && cfg.enabled) ? "true" : "false",
         provider,
         mode,
         host,
         cfg_ok ? cfg.ftp.port : 0,
         remote,
         (cfg_ok && cfg.ftp.use_tls) ? "true" : "false",
         cfg_ok ? cfg.watch_title_count : 0,
         st.running ? "true" : "false",
         st.progress,
         active,
         st.last_ok ? "true" : "false",
         last_err,
         last_path,
         cfg_err_esc);
     http_json(sock, json);
 }

 static void cloud_send_test_ftp(int sock) {
     cloud_config_t cfg;
     char err[512] = {0};
     if (net_init_once() < 0) {
         http_json(sock, "{\"ok\":false,\"stage\":\"net\",\"error\":\"PS5 network init (sceNetInit) failed\"}");
         return;
     }
     if (cloud_load_config(&cfg, err, sizeof(err)) < 0) {
         char eesc[512], json[768];
         json_escape(err, eesc, sizeof(eesc));
         snprintf(json, sizeof(json), "{\"ok\":false,\"stage\":\"config\",\"error\":\"%s\"}", eesc);
         http_json(sock, json);
         return;
     }
     if (!cfg.enabled) {
         http_json(sock, "{\"ok\":false,\"stage\":\"config\",\"error\":\"Cloud backup is disabled\"}");
         return;
     }
     if (!cfg.targets.ftp_enabled) {
         http_json(sock, "{\"ok\":false,\"stage\":\"config\",\"error\":\"FTP backup target is not enabled\"}");
         return;
     }

     ftp_client_t ftp;
     if (ftp_connect_login(&ftp, &cfg.ftp, err, sizeof(err)) < 0) {
         char eesc[512], json[768];
         json_escape(err, eesc, sizeof(eesc));
         snprintf(json, sizeof(json),
             "{\"ok\":false,\"stage\":\"control\",\"host\":\"%s\",\"port\":%d,\"error\":\"%s\"}",
             cfg.ftp.host, cfg.ftp.port, eesc);
         http_json(sock, json);
         return;
     }

     int data = ftp_pasv_connect(&ftp, err, sizeof(err));
     if (data < 0) {
         ftp_close(&ftp);
         char eesc[512], json[768];
         json_escape(err, eesc, sizeof(eesc));
         snprintf(json, sizeof(json),
             "{\"ok\":false,\"stage\":\"passive\",\"host\":\"%s\",\"port\":%d,\"error\":\"%s\"}",
             cfg.ftp.host, cfg.ftp.port, eesc);
         http_json(sock, json);
         return;
     }
     close(data);
     ftp_close(&ftp);

     char json[512];
     snprintf(json, sizeof(json),
         "{\"ok\":true,\"host\":\"%s\",\"port\":%d,\"message\":\"FTP control login and passive data port OK\"}",
         cfg.ftp.host, cfg.ftp.port);
     http_json(sock, json);
 }

 static void cloud_send_auto_status(int sock) {
     auto_state_t st;
     pthread_mutex_lock(&g_auto_mtx);
     st = g_auto_state;
     pthread_mutex_unlock(&g_auto_mtx);

     cloud_config_t cfg;
     char cfg_err[256] = {0};
     int cfg_ok = (cloud_load_config(&cfg, cfg_err, sizeof(cfg_err)) == 0);

     char cur[80], closed[80], result[512], cfg_err_esc[256];
     json_escape(st.current_title, cur, sizeof(cur));
     json_escape(st.last_closed, closed, sizeof(closed));
     json_escape(st.last_result, result, sizeof(result));
     json_escape(cfg_err, cfg_err_esc, sizeof(cfg_err_esc));
     char json[1536];
     snprintf(json, sizeof(json),
         "{\"watcher_running\":%s,\"lnc_available\":%s,\"lnc_saw_title\":%s,\"fallback_mode\":%s,"
         "\"cloud_enabled\":%s,\"auto_enabled\":%s,\"config_error\":\"%s\","
         "\"current_title\":\"%s\",\"last_closed\":\"%s\",\"last_result\":\"%s\","
         "\"last_event\":%lld,\"pending_count\":%d}",
         st.watcher_running ? "true" : "false",
         st.lnc_available ? "true" : "false",
         st.lnc_saw_title ? "true" : "false",
         st.fallback_mode ? "true" : "false",
         (cfg_ok && cfg.enabled) ? "true" : "false",
         (cfg_ok && cfg.auto_backup.enabled) ? "true" : "false",
         cfg_err_esc,
         cur, closed, result, (long long)st.last_event, cloud_queue_count());
     http_json(sock, json);
 }

 static int safe_queue_id(const char *id) {
     if (!id || !id[0]) return 0;
     for (const char *p = id; *p; p++) {
         if (*p == '/' || *p == '\\' || *p == '.' || *p == ':' || *p == '\r' || *p == '\n')
             return 0;
     }
     return 1;
 }

 static void cloud_send_queue(int sock) {
     DIR *d = opendir(CLOUD_QUEUE_DIR);
     char *json = malloc(64 * 1024);
     if (!json) { http_json(sock, "{\"error\":\"Out of memory\"}"); return; }
     int pos = snprintf(json, 64 * 1024, "{\"queue\":[");
     int first = 1;
     if (d) {
         struct dirent *ent;
         while ((ent = readdir(d)) && pos < 63000) {
             size_t len = strlen(ent->d_name);
             if (len <= 4 || strcmp(ent->d_name + len - 4, ".zip") != 0) continue;
             char path[MAX_PATH_LEN];
             snprintf(path, sizeof(path), "%s/%s", CLOUD_QUEUE_DIR, ent->d_name);
             struct stat st;
             if (stat(path, &st) < 0) continue;
             char id[256], escid[512];
             snprintf(id, sizeof(id), "%.*s", (int)(len - 4), ent->d_name);
             json_escape(id, escid, sizeof(escid));
             pos += snprintf(json + pos, 64 * 1024 - pos,
                 "%s{\"id\":\"%s\",\"filename\":\"%s\",\"size\":%lld,\"mtime\":%lld}",
                 first ? "" : ",", escid, escid, (long long)st.st_size, (long long)st.st_mtime);
             first = 0;
         }
         closedir(d);
     }
     snprintf(json + pos, 64 * 1024 - pos, "]}");
     http_json(sock, json);
     free(json);
 }

 static void cloud_queue_download(int sock, const char *id) {
     if (!safe_queue_id(id)) { http_json(sock, "{\"error\":\"Invalid id\"}"); return; }
     char path[MAX_PATH_LEN], filename[300];
     snprintf(filename, sizeof(filename), "%s.zip", id);
     snprintf(path, sizeof(path), "%s/%s", CLOUD_QUEUE_DIR, filename);
     struct stat st;
     if (stat(path, &st) < 0 || !S_ISREG(st.st_mode)) { http_json(sock, "{\"error\":\"Queue item not found\"}"); return; }
     int fd = open(path, O_RDONLY);
     if (fd < 0) { http_json(sock, "{\"error\":\"Cannot read queue item\"}"); return; }
     char hdr[1024];
     int hlen = snprintf(hdr, sizeof(hdr),
         "HTTP/1.1 200 OK\r\n"
         "Content-Type: application/zip\r\n"
         "Content-Disposition: attachment; filename=\"%s\"\r\n"
         "Content-Length: %lld\r\n"
         "Access-Control-Allow-Origin: *\r\n"
         "Access-Control-Expose-Headers: Content-Disposition\r\n"
         "Connection: close\r\n\r\n",
         filename, (long long)st.st_size);
     send(sock, hdr, hlen, 0);
     char *buf = malloc(BUF_SIZE);
     if (buf) {
         ssize_t nr;
         while ((nr = read(fd, buf, BUF_SIZE)) > 0) {
             if (send_all_fd(sock, buf, nr) < 0) break;
         }
         free(buf);
     }
     close(fd);
 }

 static void cloud_queue_done(int sock, const char *id) {
     if (!safe_queue_id(id)) { http_json(sock, "{\"error\":\"Invalid id\"}"); return; }
     char path[MAX_PATH_LEN];
     snprintf(path, sizeof(path), "%s/%s.zip", CLOUD_QUEUE_DIR, id);
     if (unlink(path) < 0) { http_json(sock, "{\"error\":\"Queue delete failed\"}"); return; }
     http_json(sock, "{\"ok\":true}");
 }

 /* ── Embedded Web UI (generated from src/ui.html via xxd -i) ──── */
 #include "ui.h"
 #include "pc.h"

 /* ── Request handler ────────────────────────────────────────────── */
 static void handle_request_inner(int sock, char *iobuf, char *req, int n);

 static void cloud_begin_upload_title(int sock, const char *url) {
     char tid[64] = {0};
     char mode[16] = "enc";
     char *tp = strstr(url, "id=");
     if (tp) url_param_decode(tp + 3, tid, sizeof(tid));
     char *mp = strstr(url, "mode=");
     if (mp) url_param_decode(mp + 5, mode, sizeof(mode));
     if (!tid[0]) { http_json(sock, "{\"error\":\"Missing id\"}"); return; }
     if (strcmp(mode, "enc") != 0) {
         http_json(sock, "{\"error\":\"Only encrypted cloud backups are supported in Phase 1\"}");
         return;
     }

     cloud_job_args_t *job = calloc(1, sizeof(*job));
     if (!job) { http_json(sock, "{\"error\":\"Out of memory\"}"); return; }
     job->is_title = 1;
     snprintf(job->title_id, sizeof(job->title_id), "%s", tid);
    request_profile_uid(url, job->user_id, sizeof(job->user_id));

     char err[256] = {0};
     if (cloud_start_job(job, err, sizeof(err)) < 0) {
         free(job);
         char eesc[512], json[768];
         json_escape(err, eesc, sizeof(eesc));
         snprintf(json, sizeof(json), "{\"error\":\"%s\"}", eesc);
         http_json(sock, json);
         return;
     }
     http_json(sock, "{\"ok\":true}");
 }

 static void cloud_begin_upload_save(int sock, const char *url) {
     int idx = -1;
     char mode[16] = "enc";
     char *p = strstr(url, "idx=");
     if (p) idx = atoi(p + 4);
     char *mp = strstr(url, "mode=");
     if (mp) url_param_decode(mp + 5, mode, sizeof(mode));
     if (strcmp(mode, "enc") != 0) {
         http_json(sock, "{\"error\":\"Only encrypted cloud backups are supported in Phase 1\"}");
         return;
     }

     save_entry_t save;
     memset(&save, 0, sizeof(save));
     pthread_mutex_lock(&g_mtx);
     scan_saves();
     if (idx < 0 || idx >= g_save_count || g_saves[idx].is_usb) {
         pthread_mutex_unlock(&g_mtx);
         http_json(sock, "{\"error\":\"Invalid system save index\"}");
         return;
     }
     save = g_saves[idx];
     pthread_mutex_unlock(&g_mtx);

     cloud_job_args_t *job = calloc(1, sizeof(*job));
     if (!job) { http_json(sock, "{\"error\":\"Out of memory\"}"); return; }
     job->is_title = 0;
     job->save = save;

     char err[256] = {0};
     if (cloud_start_job(job, err, sizeof(err)) < 0) {
         free(job);
         char eesc[512], json[768];
         json_escape(err, eesc, sizeof(eesc));
         snprintf(json, sizeof(json), "{\"error\":\"%s\"}", eesc);
         http_json(sock, json);
         return;
     }
     http_json(sock, "{\"ok\":true}");
 }

 /* Thread entry — receives socket fd via malloc'd int */
 /* Discard only browser Encrypt/Decrypt scratch files. Called with g_mtx.
  * Native unmount failure keeps the image and job blocked for an explicit retry. */

 /* CMP shutdown HTTP hooks: CMP/lifecycle.c. */
 static int discard_web_transfer(const char *base, char *error, size_t cap) {
     static const char *names[]={"_tmp_key.bin","_tmp_dec.bin","sdimg__tmp_dec",
                                "_tmp_dec","_tmp_enc.bin","_tmp_enc"};
     int owned=0;char path[MAX_PATH_LEN];
     for(size_t i=0;i<sizeof(names)/sizeof(*names);i++){
         if(snprintf(path,sizeof(path),"%s/%s",base,names[i])>=(int)sizeof(path))return -1;
         if(g_mounted&&!strcmp(g_mounted_path,path))owned=1;
     }
     if(owned&&(g_local_copy[0]||unmount_save()<0)){
         snprintf(error,cap,"Temporary save could not be unmounted; it was retained. Retry Cancel cleanup.");return -1;
     }
     for(size_t i=0;i<sizeof(names)/sizeof(*names);i++){
         snprintf(path,sizeof(path),"%s/%s",base,names[i]);
         if(unlink(path)<0&&errno!=ENOENT){snprintf(error,cap,"Temporary file cleanup failed: errno=%d. Retry Cancel cleanup.",errno);return -1;}
     }
     return 0;
 }

 /* Called under g_mtx after socket shutdown, once this job owns cleanup. */
 int cleanup_web_transfer_job(garlic_transfer_control_t *control, uint64_t id,
                                      const char *base, char *error, size_t cap) {
     if (!garlic_transfer_cleanup_allowed(control,id)) {
         snprintf(error,cap,"Cancelled transfer was already replaced; current output was left intact");
         return -1;
     }
     return discard_web_transfer(base,error,cap);
 }

 /* Receive a complete uploaded image/key before any mount. Incomplete socket
  * input and partial writes cannot be promoted to a valid decrypted image. */
 static int receive_web_image(int sock,int fd,const char *path,const void *initial,
                              size_t initial_size,size_t expected,void *iobuf) {
     garlic_upload_t progress={.expected=expected,.crc=UINT32_C(0xffffffff),.actual_size=-1};
     garlic_upload_receive(fd,initial,initial_size,&progress,iobuf,BUF_SIZE,upload_socket_receive,&sock);
     if(garlic_upload_finish(fd,path,&progress,iobuf,BUF_SIZE)<0){
         char message[512],escaped[1024],json[1280];
         snprintf(message,sizeof(message),"Upload %s failed: errno=%d; received=%zu/%zu written=%zu/%zu",
                  progress.stage,progress.error,progress.received,progress.expected,progress.written,progress.expected);
         logprintf("[Flan Saves] %s\n",message);chives_escape(message,escaped,sizeof(escaped));
         snprintf(json,sizeof(json),"{\"error\":\"%s\"}",escaped);unlink(path);http_json(sock,json);return -1;
     }
     return 0;
 }

 /* ── Back Up Everything to a Computer ─────────────────────────────────────────────────────────────────────────────────
  * A computer opens http://<console>:8082/pc, names itself and keeps the page open: the page asks /api/pc/poll (a long
  * wait each time, so a hidden browser tab still asks). The app (or the page) starts a backup for one computer; the
  * page then downloads /api/pc/zip: every save on the console, each as Export to USB lays one out (PS5/FLAN-SAVES/
  * <TITLE>_<save>_<user>_<time>/encrypted/... and info.txt), so the .zip unzipped onto a USB drive installs again with
  * Install Everything from USB. These routes run without the request lock: the app asks how far it got while the
  * .zip is sent. */
 #include "CMP/pc_backup.h"
 #define PC_MAX 8
 typedef struct { char id[24]; char name[48]; time_t seen; int waiting; } pc_comp;
 enum { PC_IDLE, PC_ASKED, PC_RUNNING, PC_DONE, PC_FAILED, PC_STOPPED, PC_UNPACKING };
 static const char *const PC_STATE[] = {"idle", "asked", "running", "done", "failed", "stopped", "unpacking"};
 static struct {
     pc_comp c[PC_MAX];
     int state, total, done, skipped, changed, cancel;
     int kind;                                   /* 0 a backup to the computer, 1 a backup from it (install) */
     char job_for[24], job_name[48], token[24], current[160], file[128], error[200];
     time_t asked_at;
     uint64_t sent, size;
 } g_pc;
 static pthread_mutex_t g_pc_mtx = PTHREAD_MUTEX_INITIALIZER;

 static int pc_id_ok(const char *id) {
     size_t l = strlen(id);
     if (l < 6 || l > 20) return 0;
     for (const char *c = id; *c; c++) if (!isalnum((unsigned char)*c)) return 0;
     return 1;
 }
 /* a name the page sent: printable, no quotes or markup, at most 40 bytes (cut at a whole character) */
 static void pc_clean_name(const char *in, char *out, size_t cap) {
     size_t k = 0;
     for (const char *c = in; *c && k + 1 < cap && k < 40; c++) {
         unsigned char u = (unsigned char)*c;
         if (u < 0x20 || u == 0x7f || strchr("\"\\<>`", u)) continue;
         out[k++] = (char)u;
     }
     while (k > 0 && ((unsigned char)out[k - 1] & 0xC0) == 0x80) k--;      /* a cut character */
     if (k > 0 && ((unsigned char)out[k - 1] & 0xC0) == 0xC0) k--;
     while (k > 0 && out[k - 1] == ' ') k--;
     out[k] = 0;
     if (!out[0]) snprintf(out, cap, "Computer");
 }
 static pc_comp *pc_find(const char *id, int add) {
     pc_comp *old = NULL;
     for (int i = 0; i < PC_MAX; i++) {
         if (!strcmp(g_pc.c[i].id, id)) return &g_pc.c[i];
         if (!old || g_pc.c[i].seen < old->seen) old = &g_pc.c[i];
     }
     if (!add || !old || old->waiting) return NULL;
     memset(old, 0, sizeof *old);
     snprintf(old->id, sizeof old->id, "%s", id);
     return old;
 }
 static int pc_connected(const pc_comp *c, time_t now) { return c->id[0] && (c->waiting > 0 || now - c->seen < 20); }
 /* a backup asked for that the computer never started */
 static void pc_expire(time_t now) {
     /* a backup from the computer waits for someone to pick the file */
     if (g_pc.state == PC_ASKED && now - g_pc.asked_at > (g_pc.kind ? 300 : 60)) {
         g_pc.state = PC_FAILED;
         snprintf(g_pc.error, sizeof g_pc.error, g_pc.kind ? "No backup came from the computer. Choose the backup on the Flan Saves page there, then try again."
                                                           : "The computer didn't start the download. Check that the Flan Saves page is open on it, then try again.");
     }
 }
 static void pc_status_json(gj_buf *o) {
     char e1[200], e2[320], e3[260], e4[420];
     json_escape(g_pc.job_name, e1, sizeof e1);
     json_escape(g_pc.current, e2, sizeof e2);
     json_escape(g_pc.file, e3, sizeof e3);
     json_escape(g_pc.error, e4, sizeof e4);
     gj_buf_printf(o, "{\"kind\":\"%s\",\"state\":\"%s\",\"computer\":\"%s\",\"computer_id\":\"%s\",\"total\":%d,\"done\":%d,\"skipped\":%d,\"changed\":%d,"
                   "\"sent\":%llu,\"size\":%llu,\"current\":\"%s\",\"file\":\"%s\",\"why\":\"%s\"}",
                   g_pc.kind ? "import" : "backup", PC_STATE[g_pc.state], e1, g_pc.job_for, g_pc.total, g_pc.done, g_pc.skipped, g_pc.changed,
                   (unsigned long long)g_pc.sent, (unsigned long long)g_pc.size, e2, e3, e4);
 }
 static void pc_param(const char *url, const char *key, char *out, size_t cap) {
     out[0] = 0;
     const char *q = strchr(url, '?');
     for (const char *p = q; p && *p; p = strchr(p + 1, '&')) {
         size_t kl = strlen(key);
         if (!strncmp(p + 1, key, kl) && p[1 + kl] == '=') { url_param_decode(p + 2 + kl, out, cap); return; }
     }
 }
 static long pc_utc_offset(void) {
     time_t now = time(NULL), local = 0;
     int tzb[4] = {0}, dst = 0;
     int (*conv)(time_t, time_t *, void *, int *) = (int (*)(time_t, time_t *, void *, int *))dlsym(RTLD_DEFAULT, "sceKernelConvertUtcToLocaltime");
     if (conv && conv(now, &local, tzb, &dst) == 0) {
         long d = (long)(local - now);
         if (d >= -14 * 3600 && d <= 14 * 3600 && d % 900 == 0) return d;
     }
     return 0;
 }

 /* the .zip: what it holds, made under the request lock (the save list), sent without it */
 typedef struct { pcz_entry *e; size_t n, cap; int *save_of; char **labels; int nsaves; } pc_plan;
 static int pc_plan_add(pc_plan *P, char *name, char *path, char *text, uint64_t size, int save) {
     if (P->n == P->cap) {
         size_t nc = P->cap ? P->cap * 2 : 64;
         pcz_entry *ne = realloc(P->e, nc * sizeof *ne);
         if (!ne) return -1;
         P->e = ne;
         int *ns = realloc(P->save_of, nc * sizeof *ns);
         if (!ns) return -1;
         P->save_of = ns;
         P->cap = nc;
     }
     P->e[P->n].name = name;
     P->e[P->n].path = path;
     P->e[P->n].text = text;
     P->e[P->n].size = size;
     P->save_of[P->n] = save;
     P->n++;
     return 0;
 }
 static void pc_plan_free(pc_plan *P) {
     for (size_t i = 0; i < P->n; i++) { free((void *)P->e[i].name); free((void *)P->e[i].path); free((void *)P->e[i].text); }
     for (int i = 0; i < P->nsaves; i++) free(P->labels[i]);
     free(P->e);
     free(P->save_of);
     free(P->labels);
     memset(P, 0, sizeof *P);
 }
 static int pc_make_plan(pc_plan *P, struct tm *lt, int *skipped) {
     memset(P, 0, sizeof *P);
     *skipped = 0;
     char stamp[20], skipped_list[2048] = "";
     snprintf(stamp, sizeof stamp, "%04d%02d%02d-%02d%02d%02d", lt->tm_year + 1900, lt->tm_mon + 1, lt->tm_mday, lt->tm_hour, lt->tm_min, lt->tm_sec);
     struct { char uid[16]; char name[17]; } users[16];
     int nusers = 0;
     P->labels = calloc((size_t)(g_save_count + 1), sizeof *P->labels);
     if (!P->labels) return -1;
     /* the read-me first: it is added at the end, then moved to the front */
     for (int i = 0; i < g_save_count; i++) {
         const save_entry_t *s = &g_saves[i];
         if (s->is_usb || s->is_backup || strncmp(s->save_name, "sdimg_", 6) || !s->user_id[0]) continue;
         const char *tname = title_name_for(s->title_id);
         if (save_title_running(s->title_id)) {
             size_t l = strlen(skipped_list);
             snprintf(skipped_list + l, sizeof skipped_list - l, "  %s (%s), %s\n", tname ? tname : s->title_id, s->title_id, s->save_name + 6);
             (*skipped)++;
             continue;
         }
         struct stat st;
         if (stat(s->path, &st) != 0 || !S_ISREG(st.st_mode)) continue;
         const char *uname = "";
         for (int u = 0; u < nusers; u++) if (!strcmp(users[u].uid, s->user_id)) uname = users[u].name;
         if (!uname[0] && nusers < 16) {
             uint64_t aid = 0;
             snprintf(users[nusers].uid, sizeof users[nusers].uid, "%s", s->user_id);
             users[nusers].name[0] = 0;
             user_profile(s->user_id, users[nusers].name, &aid);
             uname = users[nusers].name;
             nusers++;
         }
         const char *sname = s->save_name + 6;
         char folder[400];
         snprintf(folder, sizeof folder, "PS5/FLAN-SAVES/%s_%s_%s_%s", s->title_id, sname, s->user_id, stamp);
         for (char *c = folder + 15; *c; c++) if (strchr(":*?\"<>|\\", *c) || (unsigned char)*c < 0x20) *c = '_';
         int si = P->nsaves;
         char lab[200];
         snprintf(lab, sizeof lab, "%s \xC2\xB7 %s", tname ? tname : s->title_id, sname);
         P->labels[P->nsaves++] = strdup(lab);
         char *nm = malloc(strlen(folder) + 300), *ph = strdup(s->path);
         if (!nm || !ph) { free(nm); free(ph); return -1; }
         const char *leaf = strrchr(s->path, '/');
         snprintf(nm, strlen(folder) + 300, "%s/encrypted/%s", folder, leaf ? leaf + 1 : s->save_name);
         if (pc_plan_add(P, nm, ph, NULL, (uint64_t)st.st_size, si) < 0) return -1;
         if (s->is_ps4) {
             char key[MAX_PATH_LEN];
             struct stat kst;
             snprintf(key, sizeof key, "%.*s/%s.bin", leaf ? (int)(leaf - s->path) : 0, s->path, sname);
             if (stat(key, &kst) == 0 && S_ISREG(kst.st_mode)) {
                 char *kn = malloc(strlen(folder) + 300), *kp = strdup(key);
                 if (!kn || !kp) { free(kn); free(kp); return -1; }
                 snprintf(kn, strlen(folder) + 300, "%s/encrypted/%s.bin", folder, sname);
                 if (pc_plan_add(P, kn, kp, NULL, (uint64_t)kst.st_size, si) < 0) return -1;
             }
         }
         /* info.txt as Export to USB writes it (the owner line is what Install Everything reads) */
         char *info = malloc(1024), *in = malloc(strlen(folder) + 16);
         if (!info || !in) { free(info); free(in); return -1; }
         uint32_t fw = kernel_get_fw_version();
         snprintf(info, 1024,
                  "Flan Saves %s export\n\nTitle ID:         %s\nGame:             %s\nSave:             %s\nSave type:        %s\n"
                  "Save size:        %lld bytes\nOwner user:       %s (%s)\nFirmware:         %x.%02x\n"
                  "Exported:         %04d-%02d-%02d %02d:%02d:%02d (console time)\nEncrypted copy:   yes\nDecrypted files:  no\n",
                  GARLIC_VERSION, s->title_id, tname ? tname : "", s->save_name, s->is_ps4 ? "PS4" : "PS5", (long long)st.st_size,
                  uname, s->user_id, (fw >> 24) & 0xff, (fw >> 16) & 0xff, lt->tm_year + 1900, lt->tm_mon + 1, lt->tm_mday,
                  lt->tm_hour, lt->tm_min, lt->tm_sec);
         snprintf(in, strlen(folder) + 16, "%s/info.txt", folder);
         if (pc_plan_add(P, in, NULL, info, strlen(info), si) < 0) return -1;
     }
     char *readme = malloc(4096);
     char *rn = strdup("Flan Saves backup - read me.txt");
     if (!readme || !rn) { free(readme); free(rn); return -1; }
     snprintf(readme, 4096,
              "Flan Saves backup, %04d-%02d-%02d %02d:%02d (console time), %d saves.\r\n\r\n"
              "Put saves back on a PS5:\r\n"
              "1. Unzip this file onto a USB drive formatted exFAT, so the drive has a PS5 folder with FLAN-SAVES in it.\r\n"
              "2. Connect the drive to the PS5 and open Flan Saves.\r\n"
              "3. On the home screen, press Options and choose Install Everything from USB, then pick the user.\r\n"
              "   Or open a game's save from the USB drive and choose Install on This Console.\r\n"
              "%s%s",
              lt->tm_year + 1900, lt->tm_mon + 1, lt->tm_mday, lt->tm_hour, lt->tm_min, P->nsaves,
              *skipped ? "\r\nLeft out because the game was running (close it and back up again):\r\n" : "", skipped_list);
     if (pc_plan_add(P, rn, NULL, readme, strlen(readme), -1) < 0) return -1;
     /* the read-me to the front */
     pcz_entry last = P->e[P->n - 1];
     int lso = P->save_of[P->n - 1];
     memmove(P->e + 1, P->e, (P->n - 1) * sizeof *P->e);
     memmove(P->save_of + 1, P->save_of, (P->n - 1) * sizeof *P->save_of);
     P->e[0] = last;
     P->save_of[0] = lso;
     return 0;
 }
 typedef struct { int sock; pc_plan *P; } pc_send_ctx;
 static int pc_send(void *ctx, const void *p, size_t len) { return send_all_fd(((pc_send_ctx *)ctx)->sock, p, len); }
 static int pc_step(void *ctx, size_t index, uint64_t sent) {
     pc_send_ctx *c = ctx;
     pthread_mutex_lock(&g_pc_mtx);
     g_pc.sent = sent;
     if (index < c->P->n) {
         int si = c->P->save_of[index];
         if (si >= 0) {
             g_pc.done = si;
             snprintf(g_pc.current, sizeof g_pc.current, "%s", c->P->labels[si] ? c->P->labels[si] : "");
         }
     } else g_pc.done = c->P->nsaves;
     int stop = g_pc.cancel;
     pthread_mutex_unlock(&g_pc_mtx);
     return stop;
 }
 static void pc_send_zip(int sock, const char *token) {
     pthread_mutex_lock(&g_pc_mtx);
     int ok = g_pc.state == PC_ASKED && !g_pc.kind && token[0] && !strcmp(token, g_pc.token);
     if (ok) { g_pc.state = PC_RUNNING; g_pc.cancel = 0; g_pc.sent = 0; g_pc.done = 0; g_pc.current[0] = 0; }
     pthread_mutex_unlock(&g_pc_mtx);
     if (!ok) { { static const char m[] = "This backup isn't waiting to be downloaded. Start it again on the PS5."; http_send(sock, "404 Not Found", "text/plain", m, sizeof m - 1); } return; }
     pid_t rpid = getpid();
     kernel_set_ucred_uid(rpid, 0);
     kernel_set_ucred_authid(rpid, 0x4800000000000010ULL);
     time_t now = time(NULL) + pc_utc_offset();
     struct tm lt;
     gmtime_r(&now, &lt);
     pc_plan P;
     int skipped = 0;
     pthread_mutex_lock(&g_mtx);
     scan_saves();
     int prc = pc_make_plan(&P, &lt, &skipped);
     pthread_mutex_unlock(&g_mtx);
     if (prc < 0 || !P.nsaves) {
         pthread_mutex_lock(&g_pc_mtx);
         g_pc.state = PC_FAILED;
         snprintf(g_pc.error, sizeof g_pc.error, prc < 0 ? "Out of memory" : skipped ? "Every game with saves is running. Close the game, then back up again." : "There are no saves on this console to back up.");
         pthread_mutex_unlock(&g_pc_mtx);
         http_send(sock, "409 Conflict", "text/plain", "Nothing to back up.", 19);
         pc_plan_free(&P);
         return;
     }
     uint64_t total = pcz_total(P.e, P.n);
     char fname[96];
     snprintf(fname, sizeof fname, "Flan Saves Backup %04d-%02d-%02d %02d%02d.zip", lt.tm_year + 1900, lt.tm_mon + 1, lt.tm_mday, lt.tm_hour, lt.tm_min);
     pthread_mutex_lock(&g_pc_mtx);
     g_pc.total = P.nsaves;
     g_pc.skipped = skipped;
     g_pc.size = total;
     snprintf(g_pc.file, sizeof g_pc.file, "%s", fname);
     pthread_mutex_unlock(&g_pc_mtx);
     struct timeval tmo = {180, 0};   /* the browser may hold the download while it asks to keep the file */
     setsockopt(sock, SOL_SOCKET, SO_SNDTIMEO, &tmo, sizeof tmo);
     char hdr[512];
     int hl = snprintf(hdr, sizeof hdr, "HTTP/1.1 200 OK\r\nContent-Type: application/zip\r\nContent-Length: %llu\r\n"
                       "Content-Disposition: attachment; filename=\"%s\"\r\nCache-Control: no-store\r\nConnection: close\r\n\r\n",
                       (unsigned long long)total, fname);
     pc_send_ctx ctx = {sock, &P};
     int changed = 0;
     int rc = send_all_fd(sock, hdr, (size_t)hl) == 0 ? pcz_stream(P.e, P.n, (uint16_t)((lt.tm_hour << 11) | (lt.tm_min << 5) | (lt.tm_sec / 2)),
                                                                      (uint16_t)(((lt.tm_year - 80) << 9) | ((lt.tm_mon + 1) << 5) | lt.tm_mday),
                                                                      pc_send, pc_step, &ctx, &changed)
                                                         : -1;
     pthread_mutex_lock(&g_pc_mtx);
     g_pc.changed = changed;
     g_pc.state = rc == 0 ? PC_DONE : rc == -2 ? PC_STOPPED : PC_FAILED;
     if (rc == -1) snprintf(g_pc.error, sizeof g_pc.error, "The download stopped before it finished (the page was closed, or the network dropped). Try again.");
     int nsaves = P.nsaves;
     pthread_mutex_unlock(&g_pc_mtx);
     logprintf("[Flan Saves] back up to a computer: %s, %d saves, %llu bytes, %d left out, %d changed while sent\n",
               rc == 0 ? "done" : rc == -2 ? "stopped" : "failed", nsaves, (unsigned long long)total, skipped, changed);
     pc_plan_free(&P);
 }

 static void pc_import_clear(void) {
     delete_recursive(PC_IMPORT_DIR);
     rmdir(PC_IMPORT_DIR);
     unlink(PC_IMPORT_ZIP);
 }
 static int pc_unpack_step(void *ctx, uint64_t done, uint64_t total) {
     (void)ctx;
     pthread_mutex_lock(&g_pc_mtx);
     g_pc.sent = done;
     g_pc.size = total;
     int stop = g_pc.cancel;
     pthread_mutex_unlock(&g_pc_mtx);
     return stop;
 }
 static void pc_import_fail(int sock, int state, const char *why) {
     pc_import_clear();                          /* before the state says it's over, so a new import can't be cleared */
     pthread_mutex_lock(&g_pc_mtx);
     g_pc.state = state;
     snprintf(g_pc.error, sizeof g_pc.error, "%s", why);
     pthread_mutex_unlock(&g_pc_mtx);
     char esc[600], json[700];
     json_escape(state == PC_STOPPED ? "The PS5 stopped it." : why, esc, sizeof esc);
     snprintf(json, sizeof json, "{\"error\":\"%s\"}", esc);
     http_json(sock, json);
     logprintf("[Flan Saves] install from a computer: %s: %s\n", state == PC_STOPPED ? "stopped" : "failed", why);
 }
 /* POST /api/pc/upload?token=&name=: the backup the page sends (raw body), saved, then unpacked into PC_IMPORT_DIR */
 static void pc_receive_upload(int sock, const char *url, const char *req, int n) {
     char token[32], fname[128];
     pc_param(url, "token", token, sizeof token);
     pc_param(url, "name", fname, sizeof fname);
     pthread_mutex_lock(&g_pc_mtx);
     int ok = g_pc.state == PC_ASKED && g_pc.kind && token[0] && !strcmp(token, g_pc.token);
     if (ok) {
         g_pc.state = PC_RUNNING; g_pc.cancel = 0; g_pc.sent = 0; g_pc.size = 0; g_pc.current[0] = 0;
         pc_clean_name(fname, g_pc.file, sizeof g_pc.file);
     }
     pthread_mutex_unlock(&g_pc_mtx);
     if (!ok) { http_json(sock, "{\"error\":\"The PS5 isn't waiting for a backup. Start Install Everything from a Computer on the PS5 again.\"}"); return; }
     const char *cl = strcasestr(req, "Content-Length:");
     long long len = cl ? strtoll(cl + 15, NULL, 10) : -1;
     const char *body = strstr(req, "\r\n\r\n");
     size_t initial = body ? (size_t)(n - (body + 4 - req)) : 0;
     if (len <= 0 || len > (64LL << 30)) { pc_import_fail(sock, PC_FAILED, "The browser didn't send the file's size. Try another browser."); return; }
     if (initial > (size_t)len) initial = (size_t)len;
     pid_t rpid = getpid();
     kernel_set_ucred_uid(rpid, 0);
     kernel_set_ucred_authid(rpid, 0x4800000000000010ULL);
     pc_import_clear();
     mkdir("/data/flan-saves", 0777);
     struct statfs sf;
     if (statfs("/data", &sf) == 0) {
         unsigned long long freeb = (unsigned long long)sf.f_bavail * (unsigned long long)sf.f_bsize;
         if (freeb < (unsigned long long)len * 2 + (64ull << 20)) {
             char why[200];
             snprintf(why, sizeof why, "There isn't enough free space on the console for this backup: it needs %llu MB, and %llu MB are free.",
                      ((unsigned long long)len * 2 + (64ull << 20)) >> 20, freeb >> 20);
             pc_import_fail(sock, PC_FAILED, why);
             return;
         }
     }
     pthread_mutex_lock(&g_pc_mtx);
     g_pc.size = (uint64_t)len;
     pthread_mutex_unlock(&g_pc_mtx);
     int fd = open(PC_IMPORT_ZIP, O_CREAT | O_TRUNC | O_WRONLY, 0644);
     uint8_t *buf = malloc(BUF_SIZE);
     if (fd < 0 || !buf) { if (fd >= 0) close(fd); free(buf); pc_import_fail(sock, PC_FAILED, "Couldn't make room for the backup on the console."); return; }
     struct timeval tmo = {60, 0};
     setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &tmo, sizeof tmo);
     long long got = 0;
     int werr = 0, stopped = 0;
     if (initial) { werr = sz_put(fd, body + 4, initial) != 0; got = (long long)initial; }
     while (!werr && got < len) {
         size_t want = (size_t)(len - got < BUF_SIZE ? len - got : BUF_SIZE);
         ssize_t r = recv(sock, buf, want, 0);
         if (r < 0 && errno == EINTR) continue;
         if (r <= 0) break;
         if (sz_put(fd, buf, (size_t)r) != 0) { werr = 1; break; }
         got += r;
         pthread_mutex_lock(&g_pc_mtx);
         g_pc.sent = (uint64_t)got;
         stopped = g_pc.cancel;
         pthread_mutex_unlock(&g_pc_mtx);
         if (stopped) break;
     }
     free(buf);
     if (close(fd) < 0) werr = 1;
     if (stopped) { pc_import_fail(sock, PC_STOPPED, "The backup was stopped."); return; }
     if (werr) { pc_import_fail(sock, PC_FAILED, "Couldn't save the backup on the console: its storage may be full."); return; }
     if (got < len) { pc_import_fail(sock, PC_FAILED, "The backup stopped coming in before it finished (the page was closed, or the network dropped). Try again."); return; }
     pthread_mutex_lock(&g_pc_mtx);
     g_pc.state = PC_UNPACKING; g_pc.sent = 0; g_pc.size = 0;
     pthread_mutex_unlock(&g_pc_mtx);
     int folders = 0;
     char err[300], why[400];
     /* what it may unpack: the room left now (the .zip is still there), less some for everything else */
     uint64_t room = UINT64_MAX;
     if (statfs("/data", &sf) == 0) {
         unsigned long long freeb = (unsigned long long)sf.f_bavail * (unsigned long long)sf.f_bsize;
         room = freeb > (256ull << 20) ? freeb - (256ull << 20) : 0;
     }
     int rc = pcz_unpack(PC_IMPORT_ZIP, PC_IMPORT_DIR, room, pc_unpack_step, NULL, &folders, err, sizeof err);
     unlink(PC_IMPORT_ZIP);
     if (rc == -2) { pc_import_fail(sock, PC_STOPPED, "The backup was stopped."); return; }
     if (rc < 0) { snprintf(why, sizeof why, "Couldn't read the backup: %s.", err); pc_import_fail(sock, PC_FAILED, why); return; }
     pthread_mutex_lock(&g_pc_mtx);
     g_pc.state = PC_DONE;
     g_pc.total = folders;
     pthread_mutex_unlock(&g_pc_mtx);
     char json[96];
     snprintf(json, sizeof json, "{\"ok\":true,\"saves\":%d}", folders);
     http_json(sock, json);
     logprintf("[Flan Saves] install from a computer: received %lld bytes, %d saves\n", len, folders);
 }

 /* the /api/pc/ routes: 1 = answered */
 static int pc_route(int sock, const char *method, const char *url, const char *req, int req_len) {
     if (!strcmp(method, "POST") && !strncmp(url, "/api/pc/upload?", 15)) {
         pc_receive_upload(sock, url, req, req_len);
         return 1;
     }
     if (strcmp(method, "GET")) return 0;
     char id[32], name[128], token[32];
     if (!strncmp(url, "/api/pc/zip?", 12)) {
         pc_param(url, "token", token, sizeof token);
         pc_send_zip(sock, token);
         return 1;
     }
     gj_buf o;
     gj_buf_init(&o);
     time_t now = time(NULL);
     if (!strncmp(url, "/api/pc/poll?", 13)) {
         pc_param(url, "id", id, sizeof id);
         pc_param(url, "name", name, sizeof name);
         char clean[48];
         pc_clean_name(name, clean, sizeof clean);
         if (!pc_id_ok(id)) { http_json(sock, "{\"error\":\"bad id\"}"); gj_buf_free(&o); return 1; }
         pthread_mutex_lock(&g_pc_mtx);
         pc_comp *c = pc_find(id, 1);
         if (c) { snprintf(c->name, sizeof c->name, "%s", clean); c->seen = now; c->waiting++; }
         pthread_mutex_unlock(&g_pc_mtx);
         if (!c) { http_json(sock, "{\"error\":\"Too many computers are connected\"}"); gj_buf_free(&o); return 1; }
         /* wait up to 20 s for a backup for this computer */
         int waited = 0, have = 0;
         char tok[24] = "";
         char wait[8];
         pc_param(url, "wait", wait, sizeof wait);
         for (;;) {
             pthread_mutex_lock(&g_pc_mtx);
             pc_expire(time(NULL));
             have = g_pc.state == PC_ASKED && !strcmp(g_pc.job_for, id);
             if (have) snprintf(tok, sizeof tok, "%s", g_pc.token);
             pthread_mutex_unlock(&g_pc_mtx);
             if (have || wait[0] != '1' || waited >= 80 || garlic_lifecycle_stopping()) break;
             usleep(250000);
             waited++;
         }
         pthread_mutex_lock(&g_pc_mtx);
         c = pc_find(id, 0);
         if (c) { c->waiting--; c->seen = time(NULL); }
         gj_buf_printf(&o, "{\"ok\":true,\"job\":%s%s%s,\"status\":", have ? "\"" : "", have ? tok : "null", have ? "\"" : "");
         pc_status_json(&o);
         gj_buf_puts(&o, "}");
         pthread_mutex_unlock(&g_pc_mtx);
     } else if (!strcmp(url, "/api/pc/computers") || !strncmp(url, "/api/pc/computers?", 18)) {
         char ip[64] = "";
         if (diag_lan_ip(ip, sizeof ip) < 0) ip[0] = 0;
         pthread_mutex_lock(&g_pc_mtx);
         pc_expire(now);
         gj_buf_printf(&o, "{\"ok\":true,\"address\":\"%s%s%s\",\"computers\":[", ip[0] ? "http://" : "", ip, ip[0] ? ":8082/pc" : "");
         int k = 0;
         for (int i = 0; i < PC_MAX; i++) {
             if (!pc_connected(&g_pc.c[i], now)) continue;
             char en[120];
             json_escape(g_pc.c[i].name, en, sizeof en);
             gj_buf_printf(&o, "%s{\"id\":\"%s\",\"name\":\"%s\"}", k++ ? "," : "", g_pc.c[i].id, en);
         }
         gj_buf_puts(&o, "],\"status\":");
         pc_status_json(&o);
         gj_buf_puts(&o, "}");
         pthread_mutex_unlock(&g_pc_mtx);
     } else if (!strncmp(url, "/api/pc/start?", 14)) {
         pc_param(url, "id", id, sizeof id);
         char kind[16];
         pc_param(url, "kind", kind, sizeof kind);
         const int import = !strcmp(kind, "import");
         pthread_mutex_lock(&g_pc_mtx);
         pc_expire(now);
         pc_comp *c = pc_id_ok(id) ? pc_find(id, 0) : NULL;
         if (g_pc.state == PC_ASKED || g_pc.state == PC_RUNNING || g_pc.state == PC_UNPACKING) gj_buf_puts(&o, "{\"error\":\"A backup is running already.\"}");
         else if (!c || !pc_connected(c, now)) gj_buf_puts(&o, "{\"error\":\"That computer isn't connected. Open the Flan Saves page on it again.\"}");
         else {
             uint8_t r[8];
             arc4random_buf(r, sizeof r);
             snprintf(g_pc.token, sizeof g_pc.token, "%02x%02x%02x%02x%02x%02x%02x%02x", r[0], r[1], r[2], r[3], r[4], r[5], r[6], r[7]);
             snprintf(g_pc.job_for, sizeof g_pc.job_for, "%s", c->id);
             snprintf(g_pc.job_name, sizeof g_pc.job_name, "%s", c->name);
             g_pc.state = PC_ASKED;
             g_pc.kind = import;
             g_pc.asked_at = now;
             g_pc.total = g_pc.done = g_pc.skipped = g_pc.changed = g_pc.cancel = 0;
             g_pc.sent = g_pc.size = 0;
             g_pc.current[0] = g_pc.file[0] = g_pc.error[0] = 0;
             gj_buf_puts(&o, "{\"ok\":true}");
         }
         pthread_mutex_unlock(&g_pc_mtx);
     } else if (!strcmp(url, "/api/pc/status")) {
         pthread_mutex_lock(&g_pc_mtx);
         pc_expire(now);
         gj_buf_puts(&o, "{\"ok\":true,\"status\":");
         pc_status_json(&o);
         gj_buf_puts(&o, "}");
         pthread_mutex_unlock(&g_pc_mtx);
     } else if (!strcmp(url, "/api/pc/import_clear")) {
         pthread_mutex_lock(&g_pc_mtx);
         int busy = g_pc.state == PC_RUNNING || g_pc.state == PC_UNPACKING || (g_pc.state == PC_ASKED && g_pc.kind);
         pthread_mutex_unlock(&g_pc_mtx);
         if (!busy) pc_import_clear();
         gj_buf_puts(&o, busy ? "{\"error\":\"A backup is coming in.\"}" : "{\"ok\":true}");
     } else if (!strcmp(url, "/api/pc/cancel")) {
         pthread_mutex_lock(&g_pc_mtx);
         g_pc.cancel = 1;
         if (g_pc.state == PC_ASKED) g_pc.state = PC_STOPPED;
         pthread_mutex_unlock(&g_pc_mtx);
         gj_buf_puts(&o, "{\"ok\":true}");
     } else {
         gj_buf_free(&o);
         return 0;
     }
     http_json(sock, o.data ? o.data : "{\"error\":\"Out of memory\"}");
     gj_buf_free(&o);
     return 1;
 }

 void *request_thread(void *arg) {
     int sock = *(int *)arg;
     free(arg);

     int rcvbuf = 1024 * 1024;
     setsockopt(sock, SOL_SOCKET, SO_RCVBUF, &rcvbuf, sizeof(rcvbuf));
     setsockopt(sock, SOL_SOCKET, SO_SNDBUF, &rcvbuf, sizeof(rcvbuf));
     setsockopt(sock, IPPROTO_TCP, TCP_NODELAY, &(int){1}, sizeof(int));

     struct timeval idle_timeout={15,0};
     setsockopt(sock,SOL_SOCKET,SO_RCVTIMEO,&idle_timeout,sizeof(idle_timeout));
     setsockopt(sock,SOL_SOCKET,SO_SNDTIMEO,&idle_timeout,sizeof(idle_timeout));
     char req[MAX_REQ];
     int n=0;
     /* A transfer header can cross TCP packets; do not mistake it for an
      * untagged request or start a partial-header upload. */
     while(n<(int)sizeof(req)-1){
         ssize_t got=recv(sock,req+n,sizeof(req)-1-(size_t)n,0);
         if(got<0&&errno==EINTR)continue;
         if(got<=0){close(sock);return NULL;}
         n+=(int)got;req[n]=0;if(strstr(req,"\r\n\r\n"))break;
     }
     if(!strstr(req,"\r\n\r\n")){close(sock);return NULL;}

     /* Serve static HTML without lock */
     char method[8] = {0}, url[2048] = {0};
     sscanf(req, "%7s %2047s", method, url);
     if(garlic_lifecycle_http(sock,method,url,req,(size_t)n))return NULL;

     if (strcmp(method, "OPTIONS") == 0) {
         http_send(sock, "204 No Content", "text/plain", NULL, 0);
         close(sock);
         return NULL;
     }
     if (strcmp(method, "GET") == 0 && (strcmp(url, "/") == 0 || strcmp(url, "/index.html") == 0)) {
         http_send(sock, "200 OK", "text/html", (const char *)src_ui_html, src_ui_html_len);
         close(sock);
         return NULL;
     }
     /* Back Up Everything to a Computer: its page and its routes, without the request lock */
     if (strcmp(method, "GET") == 0 && (strcmp(url, "/pc") == 0 || strcmp(url, "/pc/") == 0 || strncmp(url, "/pc?", 4) == 0)) {
         http_send(sock, "200 OK", "text/html; charset=utf-8", (const char *)src_pc_html, src_pc_html_len);
         close(sock);
         return NULL;
     }
     if (!strncmp(url, "/api/pc/", 8) && pc_route(sock, method, url, req, n)) { close(sock); return NULL; }
     /* Favicon — return 404 immediately without lock */
     if (strcmp(method, "GET") == 0 && strcmp(url, "/favicon.ico") == 0) {
         http_send(sock, "404 Not Found", "text/plain", "", 0);
         close(sock);
         return NULL;
     }
     /* Only /api/ requests should proceed — reject anything else without lock */
     if (strncmp(url, "/api/", 5) != 0) {
         http_send(sock, "404 Not Found", "text/plain", "Not found", 9);
         close(sock);
         return NULL;
     }

     /* Tagged jobs, including stale or malformed IDs, must be checked before
      * any native or read-only fast path can bypass their job restrictions. */
     uint64_t early_job_id = 0;
     if (garlic_transfer_header(req,(size_t)n,&early_job_id) != 0) goto mounted_file_request;

     /* Read-only file download — no lock needed */
     /* Read-only access to screenshots and recordings: GET /api/captures lists them, /api/capture?path= downloads one */
     if (strcmp(method, "GET") == 0 && (strcmp(url, "/api/captures") == 0 || strncmp(url, "/api/capture?", 13) == 0)) {
         pid_t cpid = getpid();
         kernel_set_ucred_uid(cpid, 0);
         kernel_set_ucred_authid(cpid, 0x4800000000000010ULL);
         if (url[12] == 's') {
             size_t cap = 1 << 20, len = 0;
             char *out = malloc(cap);
             if (!out) { http_json(sock, "{\"error\":\"no memory\"}"); close(sock); return NULL; }
             len += snprintf(out + len, cap - len, "{\"ok\":true,\"files\":[");
             const char *roots[] = {"/user/av_contents", "/system_data/priv/av_contents", "/user/data/av_contents"};
             char stack[64][MAX_PATH_LEN];
             int depth[64], top = 0, first = 1;
             for (int r = 0; r < 3; ++r) { snprintf(stack[top], MAX_PATH_LEN, "%s", roots[r]); depth[top++] = 0; }
             while (top > 0 && len + 1200 < cap) {
                 char dir[MAX_PATH_LEN]; int d = depth[--top];
                 snprintf(dir, sizeof dir, "%s", stack[top]);
                 DIR *dp = opendir(dir);
                 if (!dp) continue;
                 struct dirent *de;
                 while ((de = readdir(dp)) && len + 1200 < cap) {
                     int bad = de->d_name[0] == '.' || strpbrk(de->d_name, "\"\\") != NULL;
                     for (const char *c = de->d_name; !bad && *c; c++) bad = (unsigned char)*c < 0x20;
                     if (bad) continue;
                     char full[MAX_PATH_LEN];
                     snprintf(full, sizeof full, "%s/%s", dir, de->d_name);
                     struct stat st;
                     if (lstat(full, &st) < 0) continue;
                     if (S_ISDIR(st.st_mode)) { if (d < 6 && top < 64) { snprintf(stack[top], MAX_PATH_LEN, "%s", full); depth[top++] = d + 1; } continue; }
                     if (!S_ISREG(st.st_mode)) continue;
                     len += snprintf(out + len, cap - len, "%s{\"path\":\"%s\",\"size\":%lld,\"mtime\":%lld}", first ? "" : ",", full, (long long)st.st_size, (long long)st.st_mtime);
                     first = 0;
                 }
                 closedir(dp);
             }
             len += snprintf(out + len, cap - len, "]}");
             http_json(sock, out);
             free(out);
             close(sock);
             return NULL;
         }
         char cpath[MAX_PATH_LEN] = {0};
         char *np = strstr(url, "path=");
         if (np) {
             char *r = np + 5, *w = cpath;
             while (*r && *r != '&' && w < cpath + sizeof cpath - 1) {
                 if (*r == '%' && r[1] && r[2]) { char hex[3] = {r[1], r[2], 0}; *w++ = (char)strtol(hex, NULL, 16); r += 3; }
                 else *w++ = *r++;
             }
         }
         if ((strncmp(cpath, "/user/av_contents/", 18) && strncmp(cpath, "/system_data/priv/av_contents/", 30) && strncmp(cpath, "/user/data/av_contents/", 23)) || strstr(cpath, "..")) {
             http_json(sock, "{\"error\":\"not a capture\"}"); close(sock); return NULL;
         }
         struct stat cst;
         int cfd = lstat(cpath, &cst) == 0 && S_ISREG(cst.st_mode) ? open(cpath, O_RDONLY | O_NOFOLLOW) : -1;
         if (cfd < 0) { http_json(sock, "{\"error\":\"File not found\"}"); close(sock); return NULL; }
         char chdr[512];
         int chl = snprintf(chdr, sizeof chdr, "HTTP/1.1 200 OK\r\nContent-Type: application/octet-stream\r\nContent-Length: %lld\r\nConnection: close\r\n\r\n", (long long)cst.st_size);
         send(sock, chdr, chl, 0);
         char *cbuf = malloc(BUF_SIZE);
         if (cbuf) {
             ssize_t nr;
             while ((nr = read(cfd, cbuf, BUF_SIZE)) > 0) {
                 ssize_t off = 0;
                 while (off < nr) { ssize_t k = send(sock, cbuf + off, nr - off, 0); if (k <= 0) goto cap_done; off += k; }
             }
             cap_done:
             free(cbuf);
         }
         close(cfd);
         close(sock);
         return NULL;
     }
     if (strcmp(method, "GET") == 0 && strncmp(url, "/api/download_file", 18) == 0) {
         if (!g_mounted) { http_json(sock, "{\"error\":\"No save mounted\"}"); close(sock); return NULL; }
         char fname[512] = {0};
         char *np = strstr(url, "name=");
         if (np) {
             strncpy(fname, np + 5, sizeof(fname) - 1);
             char *r = fname, *w = fname;
             while (*r && *r != '&') {
                 if (*r == '%' && r[1] && r[2]) {
                     char hex[3] = {r[1], r[2], 0};
                     *w++ = (char)strtol(hex, NULL, 16);
                     r += 3;
                 } else { *w++ = *r++; }
             }
             *w = 0;
         }
         if (!fname[0]) { http_json(sock, "{\"error\":\"Missing name\"}"); close(sock); return NULL; }
         if (ps5param_is_sfo_name(fname)) goto mounted_file_request;
         char filepath[MAX_PATH_LEN];
         snprintf(filepath, sizeof(filepath), "%s/%s", g_mount_point, fname);
         struct stat st;
         if (stat(filepath, &st) < 0 || !S_ISREG(st.st_mode)) {
             http_json(sock, "{\"error\":\"File not found\"}"); close(sock); return NULL;
         }
         int fd = open(filepath, O_RDONLY);
         if (fd < 0) { http_json(sock, "{\"error\":\"Cannot read file\"}"); close(sock); return NULL; }
         const char *bname = strrchr(fname, '/');
         bname = bname ? bname + 1 : fname;
         long long send_len = (long long)st.st_size;
         char hdr[1024];
         int hlen = snprintf(hdr, sizeof(hdr),
             "HTTP/1.1 200 OK\r\n"
             "Content-Type: application/octet-stream\r\n"
             "Content-Disposition: attachment; filename=\"%s\"\r\n"
             "Content-Length: %lld\r\n"
             "Access-Control-Allow-Origin: *\r\n"
             "Connection: close\r\n\r\n", bname, send_len);
         send(sock, hdr, hlen, 0);
         /* Stream read→send */
         char *buf = malloc(BUF_SIZE);
         if (buf) {
             ssize_t nr;
             while ((nr = read(fd, buf, BUF_SIZE)) > 0) {
                 ssize_t off = 0;
                 while (off < nr) {
                     ssize_t s = send(sock, buf + off, nr - off, 0);
                     if (s <= 0) goto dl_done;
                     off += s;
                 }
             }
             dl_done:
             free(buf);
         }
         close(fd);
         close(sock);
         return NULL;
     }

     /* Read-only editor read — no lock needed (reads from server buffer) */
     if (strcmp(method, "GET") == 0 && strncmp(url, "/api/editor/read", 16) == 0) {
         if (!g_ed_buf) { http_json(sock, "{\"error\":\"No file open\"}"); close(sock); return NULL; }
         size_t off = 0, len = 4096;
         char *op = strstr(url, "offset=");
         char *lp = strstr(url, "length=");
         if (op) off = strtoul(op + 7, NULL, 10);
         if (lp) len = strtoul(lp + 7, NULL, 10);
         if (off >= g_ed_size) { http_send(sock, "200 OK", "application/octet-stream", "", 0); close(sock); return NULL; }
         if (off + len > g_ed_size) len = g_ed_size - off;
         http_send(sock, "200 OK", "application/octet-stream", g_ed_buf + off, len);
         close(sock);
         return NULL;
     }

     /* Editor status — no lock needed */
     if (strcmp(method, "GET") == 0 && strncmp(url, "/api/editor/status", 18) == 0) {
         char json[512];
         snprintf(json, sizeof(json), "{\"open\":%s,\"name\":\"%s\",\"size\":%zu,\"dirty\":%s}",
             g_ed_buf ? "true" : "false", g_ed_name, g_ed_size, g_ed_dirty ? "true" : "false");
         http_json(sock, json);
         close(sock);
         return NULL;
     }

     /* Cloud endpoints stay responsive while a background upload runs */
     if (strcmp(method, "GET") == 0 && strcmp(url, "/api/cloud/status") == 0) {
         cloud_send_status(sock);
         close(sock);
         return NULL;
     }

     if (strcmp(method, "GET") == 0 && strcmp(url, "/api/cloud/test_ftp") == 0) {
         cloud_send_test_ftp(sock);
         close(sock);
         return NULL;
     }

     if (strcmp(method, "GET") == 0 && strcmp(url, "/api/settings/cloud") == 0) {
         cloud_send_settings(sock);
         close(sock);
         return NULL;
     }

     if (strcmp(method, "GET") == 0 && strcmp(url, "/api/settings/cloud/oauth") == 0) {
         cloud_send_oauth_settings(sock);
         close(sock);
         return NULL;
     }

     if (strcmp(method, "POST") == 0 && strcmp(url, "/api/settings/cloud") == 0) {
         char *iobuf = malloc(BUF_SIZE);
         if (iobuf) {
             cloud_handle_settings_post(sock, iobuf, req, n);
             free(iobuf);
         }
         close(sock);
         return NULL;
     }

     if (strcmp(method, "GET") == 0 && strncmp(url, "/api/cloud/upload_title", 23) == 0) {
         cloud_begin_upload_title(sock, url);
         close(sock);
         return NULL;
     }

     if (strcmp(method, "GET") == 0 && strncmp(url, "/api/cloud/upload", 17) == 0) {
         cloud_begin_upload_save(sock, url);
         close(sock);
         return NULL;
     }

     if (strcmp(method, "GET") == 0 && strcmp(url, "/api/cloud/auto_status") == 0) {
         cloud_send_auto_status(sock);
         close(sock);
         return NULL;
     }

     if (strcmp(method, "POST") == 0 && strcmp(url, "/api/cloud/auto_scan") == 0) {
         http_json(sock, "{\"ok\":true,\"message\":\"Auto backup uses game-close detection only\"}");
         close(sock);
         return NULL;
     }

     if (strcmp(method, "GET") == 0 && strcmp(url, "/api/cloud/queue") == 0) {
         cloud_send_queue(sock);
         close(sock);
         return NULL;
     }

     if (strcmp(method, "GET") == 0 && strncmp(url, "/api/cloud/queue_download", 25) == 0) {
         char id[256] = {0};
         char *ip = strstr(url, "id=");
         if (ip) url_param_decode(ip + 3, id, sizeof(id));
         cloud_queue_download(sock, id);
         close(sock);
         return NULL;
     }

     if (strcmp(method, "POST") == 0 && strncmp(url, "/api/cloud/queue_done", 21) == 0) {
         char id[256] = {0};
         char *ip = strstr(url, "id=");
         if (ip) url_param_decode(ip + 3, id, sizeof(id));
         cloud_queue_done(sock, id);
         close(sock);
         return NULL;
     }

 mounted_file_request:;
     /* Old browser tabs must not start a job for the removed key-only action. */
     if (!strcmp(url,"/api/transfer_begin?kind=key") ||
         !strncmp(url,"/api/export_save_key",20)) {
         http_json(sock,"{\"error\":\"Standalone key recovery is not available in this build\"}");
         close(sock);return NULL;
     }
     uint64_t job_id=0;
     int tagged=garlic_transfer_header(req,(size_t)n,&job_id);
     if(tagged<0){http_json(sock,"{\"error\":\"Invalid transfer ID\"}");close(sock);return NULL;}
     if(!strcmp(method,"POST")&&!strcmp(url,"/api/transfer_begin")){
         uint64_t id=0;char json[128];
         int opened = garlic_transfer_begin(&g_transfer,&id);
         if(opened){
             snprintf(json,sizeof(json),"{\"ok\":true,\"id\":\"%016llx\"}",(unsigned long long)id);http_json(sock,json);
         }else http_json(sock,"{\"error\":\"Another Encrypt/Decrypt job is active or awaiting Cancel cleanup\"}");
         close(sock);return NULL;
     }
     if(!strcmp(method,"POST")&&!strcmp(url,"/api/transfer_cancel")){
         char error[256]={0},escaped[512],json[640];
         if(tagged!=1||!garlic_transfer_cancel(&g_transfer,job_id)){
             http_json(sock,"{\"error\":\"No matching transfer to cancel\"}");close(sock);return NULL;
         }
         /* Set cancellation and shutdown data sockets BEFORE waiting for the
          * mount lock. This wakes the worker that may be holding that lock. */
         pthread_mutex_lock(&g_mtx);
         int result=-1;
         result=cleanup_web_transfer_job(&g_transfer,job_id,"/data/save_files",error,sizeof(error));
         if(!result)garlic_transfer_end(&g_transfer,job_id,1);
         pthread_mutex_unlock(&g_mtx);
         if(result){chives_escape(error,escaped,sizeof(escaped));snprintf(json,sizeof(json),"{\"error\":\"%s\"}",escaped);}
         else snprintf(json,sizeof(json),"{\"ok\":true,\"cancelled\":true}");
         http_json(sock,json);close(sock);return NULL;
     }
     if(!strcmp(method,"POST")&&!strcmp(url,"/api/transfer_end")){
         pthread_mutex_lock(&g_mtx);
         int result=tagged==1&&garlic_transfer_allowed(&g_transfer,job_id)&&garlic_transfer_end(&g_transfer,job_id,0);
         pthread_mutex_unlock(&g_mtx);
         http_json(sock,result?"{\"ok\":true}":"{\"error\":\"Transfer was cancelled or replaced\"}");close(sock);return NULL;
     }
     int job_slot=-1;
     if(tagged==1&&(job_slot=garlic_transfer_attach(&g_transfer,job_id,sock))<0){
         http_json(sock,"{\"error\":\"Transfer was cancelled or replaced\"}");close(sock);return NULL;
     }
     /* All other requests go through the handler with mutex */
     char *iobuf = malloc(BUF_SIZE);
     if(!iobuf){garlic_transfer_detach(&g_transfer,job_slot,job_id,sock);close(sock);return NULL;}
     pthread_mutex_lock(&g_mtx);
     req_begin(method,url);
     if(garlic_lifecycle_stopping())
         http_json(sock,"{\"error\":\"Flan Saves is shutting down\"}");
     else if(tagged==1&&!garlic_transfer_allowed(&g_transfer,job_id))
         http_json(sock,"{\"error\":\"Transfer was cancelled or replaced\"}");
     else if(!tagged&&garlic_transfer_busy(&g_transfer)&&strcmp(url,"/api/log")&&strncmp(url,"/api/diag",9)&&strcmp(url,"/api/log/app"))
         http_json(sock,"{\"error\":\"Encrypt/Decrypt is active; use its Cancel button first\"}");
     else handle_request_inner(sock,iobuf,req,n);
     req_end();
     pthread_mutex_unlock(&g_mtx);
     free(iobuf);
     garlic_transfer_detach(&g_transfer,job_slot,job_id,sock);
     close(sock);
     return NULL;
 }

 /* ── GTA VI editor API helpers ──────────────────────────────────── */
 static int gta6_cur(char *tid, size_t tid_sz, char *sname, size_t sname_sz) {
     if (!g_mounted || g_mounted_idx < 0 || g_mounted_idx >= g_save_count) return -1;
     const save_entry_t *s = &g_saves[g_mounted_idx];
     if (!gta6_title_supported(s->title_id)) return -1;
     if (tid && tid_sz) snprintf(tid, tid_sz, "%s", s->title_id);
     if (sname && sname_sz) snprintf(sname, sname_sz, "%s", s->save_name);
     return 0;
 }

 static void gta6_send_error(int sock, const char *msg) {
     char esc[1200], json[1400];
     json_escape(msg ? msg : "error", esc, sizeof(esc));
     snprintf(json, sizeof(json), "{\"error\":\"%s\"}", esc);
     http_json(sock, json);
 }

 static int gta6_read_body(int sock, char *req, int n, size_t max, char **out, size_t *out_len,
                           char *err, size_t err_sz) {
     *out = NULL;
     *out_len = 0;
     char *cl = strcasestr(req, "Content-Length:");
     if (!cl) { snprintf(err, err_sz, "bad_request: Content-Length is missing"); return -1; }
     size_t clen = strtoul(cl + 15, NULL, 10);
     if (clen == 0 || clen > max) { snprintf(err, err_sz, "bad_request: request body is empty or too large"); return -1; }
     char *hdr_end = strstr(req, "\r\n\r\n");
     if (!hdr_end) { snprintf(err, err_sz, "bad_request: malformed HTTP request"); return -1; }
     size_t hdr_len = (size_t)(hdr_end + 4 - req);
     size_t already = (n > (int)hdr_len) ? (size_t)(n - (int)hdr_len) : 0;
     if (already > clen) already = clen;
     char *body = malloc(clen + 1);
     if (!body) { snprintf(err, err_sz, "out of memory"); return -1; }
     if (already) memcpy(body, req + hdr_len, already);
     size_t got = already;
     while (got < clen) {
         ssize_t r = recv(sock, body + got, clen - got, 0);
         if (r < 0 && errno == EINTR) continue;
         if (r <= 0) break;
         got += (size_t)r;
     }
     if (got != clen) { free(body); snprintf(err, err_sz, "bad_request: request body was incomplete"); return -1; }
     body[got] = 0;
     *out = body;
     *out_len = got;
     return 0;
 }

 /* ── Ready or Not: every profile component is its own save (one GVAS file each) ── */
 static uint8_t *game_read_file(const char *path, size_t *len) {
     *len = 0;
     int fd = open(path, O_RDONLY);
     if (fd < 0) return NULL;
     struct stat st;
     if (fstat(fd, &st) < 0 || st.st_size <= 0 || st.st_size > 64 * 1024 * 1024) { close(fd); return NULL; }
     uint8_t *b = malloc((size_t)st.st_size + 1);
     size_t got = 0;
     while (b && got < (size_t)st.st_size) {
         ssize_t r = read(fd, b + got, (size_t)st.st_size - got);
         if (r <= 0) break;
         got += (size_t)r;
     }
     close(fd);
     if (!b || got != (size_t)st.st_size) { free(b); return NULL; }
     *len = got;
     return b;
 }

 static int game_write_file(const char *path, const uint8_t *data, size_t len) {
     int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0666);
     if (fd < 0) return -1;
     size_t put = 0;
     while (put < len) {
         ssize_t w = write(fd, data + put, len - put);
         if (w <= 0) { close(fd); return -1; }
         put += (size_t)w;
     }
     fsync(fd);
     close(fd);
     return 0;
 }

 /* the original of a component, before it is written: /data/flan-saves/game_backups/<title>/<save>-<time>.sav */
 /* Opens a user's savedata.db for writing. A user who has never saved has no database yet: it is made with the layout
  * (tables, indexes, user_version) of another user's database on this console, so the system reads it as its own.
  * Only when no other user has one is the layout written here used. */
 static int savedata_db_open(const char *db_path, sqlite3 **db) {
     struct stat st;
     int existed = stat(db_path, &st) == 0 && st.st_size > 0;
     int rc = sqlite3_open(db_path, db);
     if (rc != SQLITE_OK || existed) return rc;
     /* /system_data/<kind>/<uid>/db/user/savedata.db */
     char kind[64] = {0}, uid[32] = {0};
     if (sscanf(db_path, "/system_data/%63[^/]/%31[^/]/db/user/savedata.db", kind, uid) != 2) return rc;
     char root[MAX_PATH_LEN];
     snprintf(root, sizeof(root), "/system_data/%s", kind);
     DIR *d = opendir(root);
     if (!d) return rc;
     struct dirent *ent;
     int seeded = 0;
     while (!seeded && (ent = readdir(d))) {
         if (ent->d_name[0] == '.' || !strcmp(ent->d_name, uid)) continue;
         char donor_path[MAX_PATH_LEN];
         snprintf(donor_path, sizeof(donor_path), "%s/%s/db/user/savedata.db", root, ent->d_name);
         sqlite3 *donor = NULL;
         if (sqlite3_open_v2(donor_path, &donor, SQLITE_OPEN_READONLY, NULL) != SQLITE_OK) { if (donor) sqlite3_close(donor); continue; }
         sqlite3_stmt *q = NULL;
         int ok = 1, n = 0;
         sqlite3_exec(*db, "BEGIN", NULL, NULL, NULL);
         if (sqlite3_prepare_v2(donor, "SELECT sql FROM sqlite_master WHERE sql IS NOT NULL AND name NOT LIKE 'sqlite_%' "
                                "ORDER BY CASE type WHEN 'table' THEN 0 WHEN 'index' THEN 1 ELSE 2 END", -1, &q, NULL) == SQLITE_OK) {
             while (sqlite3_step(q) == SQLITE_ROW) {
                 const char *sql = (const char *)sqlite3_column_text(q, 0);
                 if (sql && sqlite3_exec(*db, sql, NULL, NULL, NULL) != SQLITE_OK) ok = 0;
                 n++;
             }
         } else ok = 0;
         if (q) sqlite3_finalize(q);
         int version = 0;
         if (ok && sqlite3_prepare_v2(donor, "PRAGMA user_version", -1, &q, NULL) == SQLITE_OK) {
             if (sqlite3_step(q) == SQLITE_ROW) version = sqlite3_column_int(q, 0);
             sqlite3_finalize(q);
         }
         sqlite3_close(donor);
         if (ok && n > 0) {
             char pragma[64];
             snprintf(pragma, sizeof(pragma), "PRAGMA user_version=%d", version);
             sqlite3_exec(*db, "COMMIT", NULL, NULL, NULL);
             sqlite3_exec(*db, pragma, NULL, NULL, NULL);
             logprintf("[Flan Saves] savedata.db for user %s made with the layout of user %s's (%d parts, version %d)\n",
                       uid, ent->d_name, n, version);
             seeded = 1;
         } else {
             sqlite3_exec(*db, "ROLLBACK", NULL, NULL, NULL);
         }
     }
     closedir(d);
     if (!seeded) logprintf("[Flan Saves] savedata.db for user %s: no other user's to copy the layout from\n", uid);
     return rc;
 }

 /* Keeps the newest `keep` files in dir named <prefix><number><suffix> (the number a time) and deletes older ones, so
  * backups don't fill /data over the years. */
 static void prune_backups(const char *dir, const char *prefix, const char *suffix, int keep) {
     DIR *d = opendir(dir);
     if (!d) return;
     long times[256];
     int n = 0;
     size_t pl = strlen(prefix), sl = strlen(suffix);
     struct dirent *e;
     while ((e = readdir(d)) && n < 256) {
         size_t l = strlen(e->d_name);
         if (l <= pl + sl || strncmp(e->d_name, prefix, pl) || strcmp(e->d_name + l - sl, suffix)) continue;
         char *endp = NULL;
         long t = strtol(e->d_name + pl, &endp, 10);
         if (t <= 0 || endp != e->d_name + l - sl) continue;
         times[n++] = t;
     }
     closedir(d);
     if (n <= keep) return;
     for (int i = 1; i < n; i++)
         for (int j = i; j > 0 && times[j] > times[j - 1]; j--) { long x = times[j]; times[j] = times[j - 1]; times[j - 1] = x; }
     for (int i = keep; i < n; i++) {
         char path[MAX_PATH_LEN];
         snprintf(path, sizeof(path), "%s/%s%ld%s", dir, prefix, times[i], suffix);
         unlink(path);
     }
 }

 /* the time at the end of a backup's name: <save>-<file>-<time>.sav */
 static long gb_name_time(const char *nm, size_t pl) {
     size_t l = strlen(nm);
     if (l < pl + 6 || strcmp(nm + l - 4, ".sav")) return 0;
     const char *dash = nm + l - 4;
     while (dash > nm + pl && dash[-1] != '-') dash--;
     if (dash <= nm + pl || dash == nm + l - 4) return 0;
     char *endp = NULL;
     long t = strtol(dash, &endp, 10);
     return t > 0 && endp == nm + l - 4 ? t : 0;
 }

 /* Keeps the backups of the newest 10 edits of a save (all the files of each) and deletes the rest, so a restore never
  * finds only some of an edit's files. */
 /* a backup named <save>-... that is another save's: that save's name is <save>-<more> ("Save" and "Save-2") */
 static int gb_other_save(const char *title, const char *save, const char *name) {
     size_t sl = strlen(save);
     for (int i = 0; i < g_save_count; i++) {
         const char *t = g_saves[i].save_name;
         size_t tl = strlen(t);
         if (tl <= sl + 1 || strcmp(g_saves[i].title_id, title) || strncmp(t, save, sl) || t[sl] != '-') continue;
         if (!strncmp(name, t, tl) && name[tl] == '-') return 1;
     }
     return 0;
 }
 static void prune_save_backups(const char *dir, const char *save) {
     const char *title = strrchr(dir, '/');
     title = title ? title + 1 : dir;
     char prefix[300];
     snprintf(prefix, sizeof(prefix), "%s-", save);
     size_t pl = strlen(prefix);
     long keep[10];
     int nk = 0;
     DIR *d = opendir(dir);
     if (!d) return;
     struct dirent *e;
     while ((e = readdir(d))) {
         if (strncmp(e->d_name, prefix, pl) || gb_other_save(title, save, e->d_name)) continue;
         long t = gb_name_time(e->d_name, pl);
         if (!t) continue;
         int seen = 0;
         for (int i = 0; i < nk; i++) seen |= keep[i] == t;
         if (seen) continue;
         if (nk < 10) keep[nk++] = t;
         else {
             int lo = 0;
             for (int i = 1; i < nk; i++) if (keep[i] < keep[lo]) lo = i;
             if (t > keep[lo]) keep[lo] = t;
         }
     }
     if (nk < 10) { closedir(d); return; }
     long oldest = keep[0];
     for (int i = 1; i < nk; i++) if (keep[i] < oldest) oldest = keep[i];
     rewinddir(d);
     while ((e = readdir(d))) {
         if (strncmp(e->d_name, prefix, pl) || gb_other_save(title, save, e->d_name)) continue;
         long t = gb_name_time(e->d_name, pl);
         if (!t || t >= oldest) continue;
         char path[MAX_PATH_LEN];
         snprintf(path, sizeof(path), "%s/%s", dir, e->d_name);
         unlink(path);
     }
     closedir(d);
 }

 /* the file `inner` of save `save`, as it is before an edit writes it:
  * /data/flan-saves/game_backups/<title>/<save>-<inner with / as _>-<time>.sav. Every backup one request makes gets
  * the same time, and no two requests get the same one. */
 static void game_backup(const char *title, const char *save, const char *inner, const uint8_t *data, size_t len) {
     char dir[512], path[MAX_PATH_LEN], name[300];
     if (!g_edit_time) {
         long now = (long)time(NULL);
         g_edit_time = now > g_edit_last ? now : g_edit_last + 1;
         g_edit_last = g_edit_time;
     }
     mkdir("/data/flan-saves", 0777);
     mkdir("/data/flan-saves/game_backups", 0777);
     snprintf(dir, sizeof(dir), "/data/flan-saves/game_backups/%s", title);
     mkdir(dir, 0777);
     snprintf(name, sizeof(name), "%s", inner);
     for (char *c = name; *c; c++) if (*c == '/') *c = '_';
     snprintf(path, sizeof(path), "%s/%s-%s-%ld.sav", dir, save, name, g_edit_time);
     struct stat st;
     if (stat(path, &st) == 0) return;            /* this edit already keeps this file as it was first */
     if (game_write_file(path, data, len) == 0) logprintf("[Flan Saves] game backup %s\n", path);
     prune_save_backups(dir, save);
 }

 /* The mounted save's title, read with every other save of the same title (mounted one at a time, read only), then the
  * save that was mounted is mounted again. files[k].key is the save's name; files[k].data malloc'ed. */
 static int game_gather(const char *title, const char *file_name, rd_file *files, int *idx_of, size_t cap, size_t *nf,
                        char *err, size_t err_sz) {
     *nf = 0;
     int cur = g_mounted_idx;
     char path[MAX_PATH_LEN];
     snprintf(path, sizeof(path), "%s/%s", g_mount_point, file_name);
     size_t len;
     uint8_t *d = game_read_file(path, &len);
     if (!d) { snprintf(err, err_sz, "Couldn't read %s in this save", file_name); return -1; }
     files[0].key = strdup(g_saves[cur].save_name);
     files[0].data = d;
     files[0].len = len;
     idx_of[0] = cur;
     *nf = 1;
     int others = 0;
     for (int i = 0; i < g_save_count; i++) others += i != cur && !strcmp(g_saves[i].title_id, title) && !g_saves[i].is_backup;
     if (!others) return 0;
     /* closed the normal way: changes made since it was opened (an edit just before a re-read, or the Save Data edits
      * written first in the same request) are written back, not dropped */
     if (unmount_save() != 0) { snprintf(err, err_sz, "Couldn't close the save to read its other parts"); return -1; }
     int rc = 0;
     for (int i = 0; i < g_save_count && *nf < cap; i++) {
         if (i == cur || strcmp(g_saves[i].title_id, title) || g_saves[i].is_backup) continue;
         if (mount_save(i) != 0) continue;            /* a part that won't open is left out */
         snprintf(path, sizeof(path), "%s/%s", g_mount_point, file_name);
         d = game_read_file(path, &len);
         g_mount_discard_changes = 1;
         unmount_save();
         if (!d) continue;
         files[*nf].key = strdup(g_saves[i].save_name);
         files[*nf].data = d;
         files[*nf].len = len;
         idx_of[*nf] = i;
         (*nf)++;
     }
     if (mount_save(cur) != 0) { snprintf(err, err_sz, "Couldn't open the save again"); rc = -1; }
     return rc;
 }

 static void game_files_free(rd_file *files, size_t n) {
     for (size_t i = 0; i < n; i++) { free((void *)files[i].key); free(files[i].data); }
 }

 static int game_write_checked(const char *path, const uint8_t *data, size_t len, const uint8_t *orig, size_t orig_len);
 #define UV_FILES 48
 static size_t uv_read_files(rd_file *out, size_t cap);

 /* ── Game item lists: what a game's saves can name (Ready or Not's guns, attachments and cosmetics; any Unreal game's
  *    items, outfits, characters, maps), read from the game's own files (ue_catalog.h) while the game is mounted (it
  *    is whenever it runs or sits in the background). Kept per title in /data/flan-saves/catalogs/:
  *      <title>.txt     Ready or Not's catalog (its item and cosmetic folders, blueprint classes told apart)
  *      <title>.assets  any other Unreal game: every asset a save could name
  *      <title>.none    one read found nothing usable (why, inside): not tried again by itself
  *      <title>.want    asked for (a save of the game was opened and there is no list): read once, the next time the
  *                      game is running
  *    Nothing is watched for a game nobody opened in the editor, a game's files are read once per asking, and once a
  *    list is there nothing is checked again ("Read the Game's List Again" in the editor asks once more). ── */
 #define CAT_DIR "/data/flan-saves/catalogs"
 #define RON_CATALOG_FILE CAT_DIR "/PPSA18605.txt"
 static pthread_mutex_t g_cat_mtx = PTHREAD_MUTEX_INITIALIZER;
 static volatile int g_cat_watching;                 /* the watcher runs only while some game is asked for */
 enum { CAT_UNSET, CAT_WANT, CAT_NONE, CAT_READY };

 /* a title id as it can be a file name ("PPSA18605", "CUSA01234") */
 static int cat_tid_ok(const char *tid) {
     size_t l = tid ? strlen(tid) : 0;
     if (l < 9 || l > 12) return 0;
     for (size_t i = 0; i < l; i++) if (!((tid[i] >= 'A' && tid[i] <= 'Z') || (tid[i] >= '0' && tid[i] <= '9'))) return 0;
     return 1;
 }

 static void cat_path(const char *tid, const char *ext, char *buf, size_t cap) {
     if (!ext) ext = strcmp(tid, RON_TITLE_ID) ? "assets" : "txt";
     snprintf(buf, cap, CAT_DIR "/%s.%s", tid, ext);
 }

 static int cat_has(const char *tid, const char *ext, off_t min) {
     char p[160];
     struct stat st;
     cat_path(tid, ext, p, sizeof p);
     return stat(p, &st) == 0 && st.st_size >= min;
 }

 static int cat_state(const char *tid) {
     if (!cat_tid_ok(tid)) return CAT_NONE;
     if (cat_has(tid, NULL, 33)) return CAT_READY;
     if (cat_has(tid, "want", 0)) return CAT_WANT;
     if (cat_has(tid, "none", 0)) return CAT_NONE;
     return CAT_UNSET;
 }

 /* why the one read found nothing ("the game's file lists are encrypted"), from <title>.none */
 static void cat_why(const char *tid, char *out, size_t cap) {
     char p[160];
     cat_path(tid, "none", p, sizeof p);
     out[0] = 0;
     FILE *f = fopen(p, "r");
     if (!f) return;
     if (!fgets(out, (int)cap, f)) out[0] = 0;
     fclose(f);
     char *nl = strpbrk(out, "\r\n");
     if (nl) *nl = 0;
 }

 /* the game's folder while it is mounted: one stat per place it can be */
 static const char *cat_game_root(const char *tid, char *buf, size_t cap) {
     static const char *const SUF[] = {"-app0-patch0-union", "-app0"};
     for (size_t r = 0; r < 2; r++) {
         struct stat st;
         snprintf(buf, cap, "/mnt/sandbox/pfsmnt/%s%s", tid, SUF[r]);
         if (stat(buf, &st) == 0 && S_ISDIR(st.st_mode)) return buf;
     }
     return NULL;
 }

 /* dir/<name> in any case ("Content", "content"), when it is a folder */
 static int cat_find_dir(const char *dir, const char *name, char *out, size_t cap) {
     DIR *d = opendir(dir);
     if (!d) return 0;
     struct dirent *de;
     int found = 0;
     while (!found && (de = readdir(d)) != NULL) {
         if (strcasecmp(de->d_name, name)) continue;
         struct stat st;
         snprintf(out, cap, "%s/%s", dir, de->d_name);
         found = stat(out, &st) == 0 && S_ISDIR(st.st_mode);
     }
     closedir(d);
     return found;
 }

 /* the Unreal game's paks: <game>/<Project>/Content/Paks. Only folders are listed; no file of the game is opened. */
 static const char *cat_paks_dir(const char *tid, char *buf, size_t cap) {
     char root[160];
     if (!cat_game_root(tid, root, sizeof root)) return NULL;
     DIR *d = opendir(root);
     if (!d) return NULL;
     struct dirent *de;
     const char *found = NULL;
     char proj[512], content[600];
     while (!found && (de = readdir(d)) != NULL) {
         if (de->d_name[0] == '.' || !strcasecmp(de->d_name, "sce_sys") || !strcasecmp(de->d_name, "sce_module") || !strcasecmp(de->d_name, "Engine")) continue;
         snprintf(proj, sizeof proj, "%s/%s", root, de->d_name);
         if (cat_find_dir(proj, "Content", content, sizeof content) && cat_find_dir(content, "Paks", buf, cap)) found = buf;
     }
     closedir(d);
     return found;
 }

 /* Reads the game's files once and keeps what it found (or why not); the asking is used up either way. n or -1. */
 static int cat_make(const char *tid) {
     if (!cat_tid_ok(tid)) return -1;
     char dir[700], err[200] = "", want[160], none[160], out[160];
     pthread_mutex_lock(&g_cat_mtx);
     cat_path(tid, "want", want, sizeof want);
     cat_path(tid, "none", none, sizeof none);
     cat_path(tid, NULL, out, sizeof out);
     /* read by someone else meanwhile (the watcher and an open save at the same moment): once is enough */
     struct stat st;
     if (stat(want, &st) != 0 && (stat(out, &st) == 0 || stat(none, &st) == 0)) { pthread_mutex_unlock(&g_cat_mtx); return 0; }
     mkdir("/data/flan-saves", 0777);
     mkdir(CAT_DIR, 0777);
     int n;
     if (!cat_paks_dir(tid, dir, sizeof dir)) { n = -1; snprintf(err, sizeof err, "No Unreal Engine game files were found in the game's folder."); }
     else if (!strcmp(tid, RON_TITLE_ID)) {
         static const char *const F[] = {"Blueprints/Items/", "Blueprints/Customization/"};
         n = ue_catalog_build(dir, F, 2, out, err, sizeof err);
     } else n = ue_catalog_build_all(dir, out, err, sizeof err);
     unlink(want);
     if (n > 0) unlink(none);
     else {
         FILE *f = fopen(none, "w");
         if (f) { fprintf(f, "%s\n", err[0] ? err : "Nothing was found."); fclose(f); }
     }
     if (n > 0) logprintf("[Flan Saves] game item list for %s: %d items read from the game's files\n", tid, n);
     else logprintf("[Flan Saves] game item list for %s: none (%s)\n", tid, err);
     pthread_mutex_unlock(&g_cat_mtx);
     return n;
 }

 /* the titles asked for (<title>.want), at most cap */
 static int cat_wanted(char (*tids)[16], int cap) {
     DIR *d = opendir(CAT_DIR);
     if (!d) return 0;
     int n = 0;
     struct dirent *de;
     while (n < cap && (de = readdir(d)) != NULL) {
         size_t l = strlen(de->d_name);
         if (l < 6 || l - 5 >= 16 || strcmp(de->d_name + l - 5, ".want")) continue;
         snprintf(tids[n], 16, "%.*s", (int)(l - 5), de->d_name);
         if (cat_tid_ok(tids[n])) n++;
     }
     closedir(d);
     return n;
 }

 /* While some game is asked for: one stat a minute of each one's folder. When one is mounted, it is left to finish
  * loading, read once, and no longer asked for. Stops when nothing is asked for. */
 static void *catalog_watch(void *arg) {
     (void)arg;
     int first = 1;
     for (;;) {
         char want[8][16];
         int n = cat_wanted(want, 8), read = 0;
         if (!n) break;
         for (int i = 0; i < n; i++) {
             char root[160];
             if (!cat_game_root(want[i], root, sizeof root)) continue;
             sleep(first ? 5 : 45);                   /* just started: let it load first */
             cat_make(want[i]);
             read = 1;
         }
         first = 0;
         if (!read) sleep(60);
     }
     g_cat_watching = 0;
     logprintf("[Flan Saves] game item list watcher stopped (nothing asked for)\n");
     return NULL;
 }

 static void catalog_watch_start(void) {
     char want[1][16];
     if (g_cat_watching || !cat_wanted(want, 1)) return;
     g_cat_watching = 1;
     pthread_t cw;
     pthread_attr_t ca;
     pthread_attr_init(&ca);
     pthread_attr_setstacksize(&ca, 512 * 1024);
     if (pthread_create(&cw, &ca, catalog_watch, NULL) == 0) pthread_detach(cw);
     else g_cat_watching = 0;
     pthread_attr_destroy(&ca);
 }

 /* A save of the game is open and it has no list: read now if the game is in the background, else ask for one read
  * the next time it runs (again: forget what was there and ask once more). Returns the state after. */
 static int cat_ask(const char *tid, int again) {
     if (!cat_tid_ok(tid)) return CAT_NONE;
     char p[160];
     if (again) {
         pthread_mutex_lock(&g_cat_mtx);
         cat_path(tid, NULL, p, sizeof p); unlink(p);
         cat_path(tid, "none", p, sizeof p); unlink(p);
         pthread_mutex_unlock(&g_cat_mtx);
     }
     int st = cat_state(tid);
     if (st == CAT_READY || st == CAT_NONE) return st;
     char root[160];
     if (cat_game_root(tid, root, sizeof root) && !again) { cat_make(tid); return cat_state(tid); }
     if (st == CAT_UNSET) {
         mkdir("/data/flan-saves", 0777);
         mkdir(CAT_DIR, 0777);
         cat_path(tid, "want", p, sizeof p);
         FILE *f = fopen(p, "w");
         if (f) fclose(f);
         logprintf("[Flan Saves] game item list for %s: read the next time the game runs\n", tid);
     }
     catalog_watch_start();
     return CAT_WANT;
 }

 /* the title's list, sorted (ue_catalog_free it); -1 none */
 static int cmp_cat(const void *a, const void *b) { return strcmp(*(char *const *)a, *(char *const *)b); }
 static int cat_load(const char *tid, char ***paths) {
     *paths = NULL;
     if (!cat_tid_ok(tid)) return -1;
     char p[160];
     cat_path(tid, NULL, p, sizeof p);
     pthread_mutex_lock(&g_cat_mtx);
     int n = ue_catalog_load(p, paths);
     pthread_mutex_unlock(&g_cat_mtx);
     if (n > 1) qsort(*paths, (size_t)n, sizeof **paths, cmp_cat);
     return n;
 }

 static int ron_catalog_load(char ***paths) { return cat_load(RON_TITLE_ID, paths); }

 /* the cosmetics a loadout's SavedCustomization takes, by key: the catalog folder that holds them */
 static const struct { const char *key, *folder; int direct; } RON_COSMETICS[] = {
     {"Character", "/Game/Blueprints/Customization/Characters/", 1}, {"Voice", "/Game/Blueprints/Customization/Voices/", 1},
     {"Helmet", "/Game/Blueprints/Customization/Helmets/", 1},       {"Shirt", "/Game/Blueprints/Customization/Shirts/", 1},
     {"Pants", "/Game/Blueprints/Customization/Pants/", 1},          {"Shoes", "/Game/Blueprints/Customization/Shoes/", 1},
     {"Eyewear", "/Game/Blueprints/Customization/Eyewear/", 1},      {"Belt", "/Game/Blueprints/Customization/Belts/", 1},
     {"Gloves", "/Game/Blueprints/Customization/Gloves/", 1},        {"Watch", "/Game/Blueprints/Customization/Watches/", 1},
     {"Tattoo", "/Game/Blueprints/Customization/Tattoos/", 1},       {"ArmorSkin", "/Game/Blueprints/Customization/Vests/", 1},
     {"HelmetSkin", "/Game/Blueprints/Customization/HelmetSkins/", 1}, {"HelmetMountSkin", "/Game/Blueprints/Customization/HelmetMounts/", 1},
     {"FacewearSkin", "/Game/Blueprints/Customization/Facewear/", 1}, {"PrimarySkin", "/Game/Blueprints/Items/Skins/", 0},
     {"SecondarySkin", "/Game/Blueprints/Items/Skins/", 0},           {"PlayerSkin", "/Game/Blueprints/Items/Skins/BP_Skin_Player", 0},
 };

 /* "lists":{"rc.Voice":[{"value":"None","label":"None"},...],...} for the cosmetics the catalog has; kl gets the keys */
 static size_t ron_cosmetic_lists(char **cat, int ncat, gj_buf *lists, uv_keylist *kl, char ids[][24]) {
     size_t nk = 0;
     for (size_t c = 0; c < sizeof RON_COSMETICS / sizeof RON_COSMETICS[0]; c++) {
         const char *folder = RON_COSMETICS[c].folder;
         size_t fl = strlen(folder);
         int count = 0;
         gj_buf one;
         gj_buf_init(&one);
         gj_buf_puts(&one, "{\"value\":\"None\",\"label\":\"None\"}");
         for (int i = 0; i < ncat; i++) {
             if (strncmp(cat[i], folder, fl)) continue;
             const char *rest = cat[i] + fl;
             if (RON_COSMETICS[c].direct && strchr(rest, '/')) continue;           /* the folder's own items */
             if (!strcmp(RON_COSMETICS[c].key, "PrimarySkin") || !strcmp(RON_COSMETICS[c].key, "SecondarySkin"))
                 if (strstr(rest, "Player")) continue;                              /* weapon skins only */
             char lab[64];
             uv_clean_name(cat[i], lab, sizeof lab);
             gj_buf_puts(&one, ",{\"value\":\"");
             gj_buf_esc(&one, cat[i]);
             gj_buf_puts(&one, "\",\"label\":\"");
             gj_buf_esc(&one, lab);
             gj_buf_puts(&one, "\"}");
             count++;
         }
         if (count && nk < 22) {
             snprintf(ids[nk], 24, "rc.%s", RON_COSMETICS[c].key);
             gj_buf_printf(lists, "%s\"%s\":[", lists->len ? "," : "", ids[nk]);
             gj_buf_put(lists, one.data, one.len);
             gj_buf_puts(lists, "]");
             kl[nk].key = RON_COSMETICS[c].key;
             kl[nk].list_id = ids[nk];
             nk++;
         }
         gj_buf_free(&one);
     }
     /* the armour material (the save spells it ArmourMaterial): the game's materials */
     {
         gj_buf one;
         gj_buf_init(&one);
         int count = 0;
         for (int i = 0; i < ncat; i++) {
             if (!strstr(cat[i], "/Items/ArmorRevised/ArmorMaterials/")) continue;
             char lab[64];
             uv_clean_name(cat[i], lab, sizeof lab);
             gj_buf_printf(&one, "%s{\"value\":\"", count ? "," : "");
             gj_buf_esc(&one, cat[i]);
             gj_buf_puts(&one, "\",\"label\":\"");
             gj_buf_esc(&one, lab);
             gj_buf_puts(&one, "\"}");
             count++;
         }
         if (count && nk < 23) {
             snprintf(ids[nk], 24, "rc.ArmourMaterial");
             gj_buf_printf(lists, "%s\"%s\":[", lists->len ? "," : "", ids[nk]);
             gj_buf_put(lists, one.data, one.len);
             gj_buf_puts(lists, "]");
             kl[nk].key = "ArmourMaterial";
             kl[nk].list_id = ids[nk];
             nk++;
         }
         gj_buf_free(&one);
     }
     return nk;
 }

 /* the secondary's attachment slots take the same attachments as the curated primary slots' lists */
 static const uv_keylist RON_SECONDARY_ATTACH[] = {
     {"SecondaryScope", "ron.PrimaryScope"}, {"SecondaryMuzzle", "ron.PrimaryMuzzle"}, {"SecondaryUnderbarrel", "ron.PrimaryUnderbarrel"},
     {"SecondaryOverbarrel", "ron.PrimaryOverbarrel"}, {"SecondaryStock", "ron.PrimaryStock"}, {"SecondaryGrip", "ron.PrimaryGrip"},
     {"SecondaryIlluminator", "ron.PrimaryIlluminator"}, {"SecondaryAmmunition", "ron.PrimaryAmmunition"},
 };

 /* Ready or Not: what its curated rows leave out, from the universal editor on the opened part: every other
  * property of each squad member (voice, looks, ...) and each loadout (the secondary's attachments, ...), and the
  * profile's presets; texts are choices of the values the save holds. The groups go before the notes. */
 static void ron_detail_groups(gj_buf *out) {
     static const char *const ROSTER_ROOTS[] = {"RosterSaveData/Characters"};
     static const char *const ROSTER_SKIP[] = {"FirstName", "LastName", "Position", "MissionsPlayed", "Trait", "bTraitUnlocked",
                                               "YearsInSWAT", "StressLevel", "Index"};
     static const char *const LOADOUT_ROOTS[] = {"Loadouts"};
     static const char *const LOADOUT_SKIP[] = {"Name", "CharacterType", "Primary", "Secondary", "LongTactical", "Armor", "Helmet",
                                                "Facewear", "HelmetMount", "ArmorMaterial", "ArmourCoverage", "NvgStyle",
                                                "PrimaryScope", "PrimaryMuzzle", "PrimaryUnderbarrel", "PrimaryOverbarrel",
                                                "PrimaryStock", "PrimaryGrip", "PrimaryIlluminator", "PrimaryAmmunition",
                                                "GrenadeSlots", "TacticalSlots", "GrenadeSlotsCount", "TacticalSlotsCount"};
     static const char *const PRESET_ROOTS[] = {"LoadoutPresetMap", "CustomizationPresetMap"};
     rd_file uf[UV_FILES];
     size_t nuf = uv_read_files(uf, UV_FILES);
     gj_buf extra, lists;
     gj_buf_init(&extra);
     gj_buf_init(&lists);
     char e2[160];
     char **cat = NULL;
     int ncat = ron_catalog_load(&cat);
     uv_keylist kl[40];
     char ids[24][24];
     size_t nkl = ncat > 0 ? ron_cosmetic_lists(cat, ncat, &lists, kl, ids) : 0;
     /* only when the reply has those lists (the catalog widened them) */
     for (size_t q = 0; ncat > 0 && q < sizeof RON_SECONDARY_ATTACH / sizeof RON_SECONDARY_ATTACH[0] && nkl < 40; q++) {
         char want[48];
         snprintf(want, sizeof want, "\"%s\":[", RON_SECONDARY_ATTACH[q].list_id);
         if (out->data && strstr(out->data, want)) kl[nkl++] = RON_SECONDARY_ATTACH[q];
     }
     struct { const char *name; const char *const *roots; size_t nr; const char *const *skip; size_t ns; } G[] = {
         {"Squad Details", ROSTER_ROOTS, 1, ROSTER_SKIP, sizeof ROSTER_SKIP / sizeof ROSTER_SKIP[0]},
         {"Loadout Details", LOADOUT_ROOTS, 1, LOADOUT_SKIP, sizeof LOADOUT_SKIP / sizeof LOADOUT_SKIP[0]},
         {"Presets and Looks", PRESET_ROOTS, 2, NULL, 0},
     };
     for (size_t g = 0; g < sizeof G / sizeof G[0]; g++) {
         gj_buf one;
         gj_buf_init(&one);
         int nf = 0;
         if (uv_detail_group(uf, nuf, G[g].name, G[g].roots, G[g].nr, G[g].skip, G[g].ns, kl, nkl, &one, &nf, e2, sizeof e2) == 0 && nf && one.len) {
             gj_buf_putc(&extra, ',');
             gj_buf_put(&extra, one.data, one.len);
         }
         gj_buf_free(&one);
     }
     for (size_t i = 0; i < nuf; i++) { free((void *)uf[i].key); free(uf[i].data); }
     /* where the choices come from */
     {
         char note[300], why[200];
         int st = cat_state(RON_TITLE_ID);
         if (ncat > 0) snprintf(note, sizeof note, "%d guns, attachments, pieces of gear and cosmetics, read from Ready or Not's own files.", ncat);
         else if (st == CAT_NONE) { cat_why(RON_TITLE_ID, why, sizeof why); snprintf(note, sizeof note, "The game's files were read once: %s Read the Game's List Again asks once more.", why); }
         else snprintf(note, sizeof note, "Start Ready or Not once while Save Manager runs: every gun, attachment, voice and outfit is then read from the game's own files (once) and offered here.");
         gj_buf_puts(&extra, ",{\"name\":\"Game Catalog\",\"fields\":[{\"id\":\"about.catalog\",\"label\":\"");
         gj_buf_puts(&extra, ncat > 0 ? "Choices from the game" : "Full choices");
         gj_buf_puts(&extra, "\",\"type\":\"info\",\"value\":\"");
         gj_buf_puts(&extra, ncat > 0 ? "Loaded" : "Not loaded yet");
         gj_buf_puts(&extra, "\",\"desc\":\"");
         gj_buf_esc(&extra, note);
         gj_buf_puts(&extra, "\",\"experimental\":false,\"readonly\":true}");
         if (ncat > 0 || st == CAT_NONE)
             gj_buf_puts(&extra, ",{\"id\":\"catalog.reread\",\"label\":\"Read the Game's List Again\",\"type\":\"bool\",\"value\":false,"
                                 "\"desc\":\"After a game update: the next time Ready or Not is loaded, its files are read once more.\","
                                 "\"experimental\":false,\"readonly\":false}");
         gj_buf_puts(&extra, "]}");
     }
     if (cat) ue_catalog_free(cat, ncat);
     if (lists.len && out->data) {
         /* the cosmetic lists into the reply's "lists" (or a new one before "groups") */
         gj_buf nb;
         gj_buf_init(&nb);
         char *at = strstr(out->data, "\"lists\":{");
         if (at) {
             size_t pos = (size_t)(at - out->data) + 9;
             gj_buf_put(&nb, out->data, pos);
             gj_buf_put(&nb, lists.data, lists.len);
             if (out->data[pos] != '}') gj_buf_putc(&nb, ',');
             gj_buf_puts(&nb, out->data + pos);
         } else if ((at = strstr(out->data, "\"groups\":[")) != NULL) {
             size_t pos = (size_t)(at - out->data);
             gj_buf_put(&nb, out->data, pos);
             gj_buf_puts(&nb, "\"lists\":{");
             gj_buf_put(&nb, lists.data, lists.len);
             gj_buf_puts(&nb, "},");
             gj_buf_puts(&nb, out->data + pos);
         }
         if (nb.len) { gj_buf_free(out); *out = nb; } else gj_buf_free(&nb);
     }
     gj_buf_free(&lists);
     if (extra.len && out->data) {
         /* before "],\"notes\"" */
         char *at = strstr(out->data, "],\"notes\":");
         if (at) {
             size_t pos = (size_t)(at - out->data);
             gj_buf nb;
             gj_buf_init(&nb);
             gj_buf_put(&nb, out->data, pos);
             int empty = pos > 0 && out->data[pos - 1] == '[';
             gj_buf_put(&nb, extra.data + (empty ? 1 : 0), extra.len - (empty ? 1 : 0));
             gj_buf_puts(&nb, out->data + pos);
             gj_buf_free(out);
             *out = nb;
         }
     }
     gj_buf_free(&extra);
 }

 /* inspect (apply 0) or apply (apply 1) the mounted Ready or Not save, with the rest of its profile */
 static int game_ron(int apply, const char *body, size_t body_len, gj_buf *out, char *err, size_t err_sz) {
     rd_file files[16];
     int idx_of[16];
     size_t nf = 0;
     int cur = g_mounted_idx;
     if (game_gather(RON_TITLE_ID, RON_COMPONENT_FILE, files, idx_of, 16, &nf, err, err_sz) < 0) { game_files_free(files, nf); return -1; }
     /* a Commander slot opened: its own squad, loadouts and missions, so the other slots are left out */
     const char *slot = strstr(g_saves[cur].save_name, "CommanderSlot");
     if (slot && !strstr(slot, "LevelStats")) {
         char tok[32];
         size_t tl = 13;
         while (slot[tl] >= '0' && slot[tl] <= '9' && tl < sizeof(tok) - 1) tl++;
         snprintf(tok, sizeof(tok), "%.*s", (int)tl, slot);
         size_t w = 1;
         for (size_t q = 1; q < nf; q++) {
             const char *ks = strstr(files[q].key, "CommanderSlot");
             int other = ks && strncmp(ks, tok, tl) != 0;
             if (!other && ks) other = ks[tl] >= '0' && ks[tl] <= '9';     /* CommanderSlot0021 is not CommanderSlot002 */
             if (other) { free((void *)files[q].key); free(files[q].data); continue; }
             files[w] = files[q];
             idx_of[w] = idx_of[q];
             w++;
         }
         nf = w;
     }
     int rc;
     /* no list yet: read now if the game is in the background, else once the next time it runs */
     if (cat_state(RON_TITLE_ID) != CAT_READY) cat_ask(RON_TITLE_ID, 0);
     char **cat = NULL;
     int ncat = ron_catalog_load(&cat);
     if (!apply) {
         rc = ron_inspect_json_cat(files, nf, g_saves[cur].save_name, (const char *const *)cat, ncat > 0 ? (size_t)ncat : 0, out, err, err_sz);
         if (cat) ue_catalog_free(cat, ncat);
         game_files_free(files, nf);
         if (rc == 0) ron_detail_groups(out);
         return rc;
     }
     rd_file *outs = NULL;
     size_t no = 0;
     rc = ron_apply_json_cat(files, nf, (const char *const *)cat, ncat > 0 ? (size_t)ncat : 0, body, body_len, &outs, &no, out, err, err_sz);
     if (cat) ue_catalog_free(cat, ncat);
     if (rc < 0) { game_files_free(files, nf); return -1; }
     /* write the changed parts: the mounted one first, then each other one (mounted, written, closed) */
     char path[MAX_PATH_LEN];
     for (size_t k = 0; rc == 0 && k < no; k++) {
         for (size_t q = 0; q < nf; q++) {
             if (strcmp(files[q].key, outs[k].key) || idx_of[q] != cur) continue;
             game_backup(RON_TITLE_ID, files[q].key, RON_COMPONENT_FILE, files[q].data, files[q].len);
             snprintf(path, sizeof(path), "%s/%s", g_mount_point, RON_COMPONENT_FILE);
             if (game_write_checked(path, outs[k].data, outs[k].len, files[q].data, files[q].len) < 0) { snprintf(err, err_sz, "Couldn't write %s (left as it was)", files[q].key); rc = -1; }
         }
     }
     int others = 0;
     for (size_t k = 0; k < no; k++)
         for (size_t q = 0; q < nf; q++) others += !strcmp(files[q].key, outs[k].key) && idx_of[q] != cur;
     if (rc == 0 && others) {
         if (unmount_save() != 0) { snprintf(err, err_sz, "Couldn't close the save to write its other parts"); rc = -1; }
         for (size_t k = 0; rc == 0 && k < no; k++) {
             for (size_t q = 0; q < nf && rc == 0; q++) {
                 if (strcmp(files[q].key, outs[k].key) || idx_of[q] == cur) continue;
                 if (mount_save(idx_of[q]) != 0) { snprintf(err, err_sz, "Couldn't open %s to write it", files[q].key); rc = -1; break; }
                 game_backup(RON_TITLE_ID, files[q].key, RON_COMPONENT_FILE, files[q].data, files[q].len);
                 snprintf(path, sizeof(path), "%s/%s", g_mount_point, RON_COMPONENT_FILE);
                 if (game_write_checked(path, outs[k].data, outs[k].len, files[q].data, files[q].len) < 0) { snprintf(err, err_sz, "Couldn't write %s (left as it was)", files[q].key); rc = -1; }
                 unmount_save();
             }
         }
         if (!g_mounted && mount_save(cur) != 0 && rc == 0) { snprintf(err, err_sz, "Saved, but the save couldn't be opened again"); rc = -1; }
     }
     if (rc == 0) logprintf("[Flan Saves] Ready or Not apply: %zu part(s) written\n", no);
     rd_files_free(outs, no);
     game_files_free(files, nf);
     return rc;
 }

 /* ── The value finder: every other game. Search the save's files for a number the game shows, search again after it
  *    changes in the game, then write a new value where it was found (a backup of each file first). ── */
 /* the big-endian kinds (bytes the other way round: games ported from older consoles, Java and network formats) come
  * after the others, so a kind's number in a saved list of found values stays the same */
 enum { VF_U8, VF_I16, VF_I32, VF_I64, VF_F32, VF_F64, VF_I16BE, VF_I32BE, VF_F32BE, VF_NT };
 static const char *const VF_TYPES[VF_NT] = {"u8", "i16", "i32", "i64", "f32", "f64", "i16be", "i32be", "f32be"};
 static const char *const VF_LABELS[VF_NT] = {"Byte (0 to 255)", "Small number (2 bytes)", "Whole number (4 bytes)",
                                              "Large number (8 bytes)", "Decimal (4 bytes)", "Decimal (8 bytes)",
                                              "Small number (2 bytes, big-endian)", "Whole number (4 bytes, big-endian)",
                                              "Decimal (4 bytes, big-endian)"};
 static const int VF_SIZE[VF_NT] = {1, 2, 4, 8, 4, 8, 2, 4, 4};
 #define VF_FLOAT(t) ((t) == VF_F32 || (t) == VF_F64 || (t) == VF_F32BE)
 static int vf_le_of(int t) { return t == VF_I16BE ? VF_I16 : t == VF_I32BE ? VF_I32 : t == VF_F32BE ? VF_F32 : t; }
 #define VF_MAX_FILES 256
 #define VF_MAX_HITS 4000000
 #define VF_WRITE_MAX 16
 #define VF_SNAP_MAX (48u * 1024 * 1024)
 typedef struct { uint16_t file; uint32_t off; } vf_hit;
 static struct {
     char save[MAX_PATH_LEN];
     int type, searches;
     double last;
     char files[VF_MAX_FILES][256];
     int nfiles;
     vf_hit *hits;
     size_t nhits;
     /* a search without a number: each file's bytes as they were at the last search, every place a candidate (all)
      * until the first "how it changed" */
     int unknown, all, capped;
     size_t nall;
     uint8_t *snap[VF_MAX_FILES];
     size_t snap_len[VF_MAX_FILES];
 } g_vf;

 static void vf_reset(void) {
     free(g_vf.hits);
     for (int f = 0; f < VF_MAX_FILES; f++) free(g_vf.snap[f]);
     memset(&g_vf, 0, sizeof(g_vf));
 }

 /* the number of this type at p */
 static double vf_value(const uint8_t *p, int type) {
     if (type >= VF_I16BE) {
         uint8_t r[8];
         int sz = VF_SIZE[type];
         for (int i = 0; i < sz; i++) r[i] = p[sz - 1 - i];
         return vf_value(r, vf_le_of(type));
     }
     switch (type) {
     case VF_U8: return p[0];
     case VF_I16: return (double)(int16_t)(p[0] | p[1] << 8);
     case VF_I32: { int32_t x; memcpy(&x, p, 4); return x; }
     case VF_I64: { int64_t x; memcpy(&x, p, 8); return (double)x; }
     case VF_F32: { float x; memcpy(&x, p, 4); return x; }
     default: { double x; memcpy(&x, p, 8); return x; }
     }
 }

 static void vf_encode(int type, double v, uint8_t out[8]) {
     if (type >= VF_I16BE) {
         int sz = VF_SIZE[type];
         vf_encode(vf_le_of(type), v, out);
         for (int i = 0; i < sz / 2; i++) { uint8_t t = out[i]; out[i] = out[sz - 1 - i]; out[sz - 1 - i] = t; }
         return;
     }
     memset(out, 0, 8);
     if (type == VF_F32) { float f = (float)v; memcpy(out, &f, 4); return; }
     if (type == VF_F64) { memcpy(out, &v, 8); return; }
     long long x = (long long)v;
     for (int i = 0; i < 8; i++) out[i] = (uint8_t)((unsigned long long)x >> (8 * i));
 }

 /* the save's files, relative to the mount point, sce_sys left out */
 static void vf_walk(const char *rel, char files[][256], int *n) {
     char path[MAX_PATH_LEN];
     snprintf(path, sizeof(path), "%s/%s", g_mount_point, rel);
     DIR *dir = opendir(path);
     if (!dir) return;
     struct dirent *de;
     while ((de = readdir(dir)) != NULL && *n < VF_MAX_FILES) {
         if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
         if (!rel[0] && !strcmp(de->d_name, "sce_sys")) continue;
         char r2[256], p2[MAX_PATH_LEN];
         snprintf(r2, sizeof(r2), "%s%s%s", rel, rel[0] ? "/" : "", de->d_name);
         snprintf(p2, sizeof(p2), "%s/%s", g_mount_point, r2);
         struct stat st;
         if (stat(p2, &st) < 0) continue;
         if (S_ISDIR(st.st_mode)) vf_walk(r2, files, n);
         else if (S_ISREG(st.st_mode) && st.st_size > 0) snprintf(files[(*n)++], 256, "%s", r2);
     }
     closedir(dir);
 }

 /* the save's files for the universal editor (sce_sys left out), up to 16 MB each */
 static size_t uv_read_files(rd_file *out, size_t cap) {
     static char names[VF_MAX_FILES][256];
     int n = 0;
     vf_walk("", names, &n);
     size_t k = 0;
     for (int i = 0; i < n && k < cap; i++) {
         char path[MAX_PATH_LEN];
         snprintf(path, sizeof(path), "%s/%s", g_mount_point, names[i]);
         struct stat st;
         if (stat(path, &st) < 0 || st.st_size > 16 * 1024 * 1024) continue;
         size_t len;
         uint8_t *d = game_read_file(path, &len);
         if (!d) continue;
         out[k].key = strdup(names[i]);
         out[k].data = d;
         out[k].len = len;
         k++;
     }
     return k;
 }

 /* a file as the value finder searches it: a compressed or encoded file unpacked (packed again by vf_write).
  * *raw gets the file's bytes when asked for. NULL when it can't be read. */
 static uint8_t *vf_load(const char *rel, size_t *len, uint8_t **raw, size_t *raw_len, int *packed) {
     char path[MAX_PATH_LEN];
     snprintf(path, sizeof(path), "%s/%s", g_mount_point, rel);
     size_t rl = 0;
     uint8_t *d = game_read_file(path, &rl);
     if (packed) *packed = 0;
     if (raw) { *raw = NULL; *raw_len = 0; }
     if (!d) return NULL;
     rd_file f = {rel, d, rl};
     uint8_t *plain = NULL;
     size_t pn = 0;
     if (uv_unwrap_file(&f, &plain, &pn) == 1) {
         if (packed) *packed = 1;
         if (raw) { *raw = d; *raw_len = rl; } else free(d);
         *len = pn;
         return plain;
     }
     if (raw) {
         *raw = malloc(rl ? rl : 1);
         if (!*raw) { free(d); return NULL; }
         memcpy(*raw, d, rl);
         *raw_len = rl;
     }
     *len = rl;
     return d;
 }

 static void vf_snap_refresh(void);

 /* the bytes at each place the last search left (when few enough to change): a change is written only where those
  * bytes still are, so an edit that moved the file's bytes, or the game saving again, can't put the number elsewhere */
 static uint8_t g_vf_seen[VF_WRITE_MAX][8];
 static size_t g_vf_seen_n;
 static void vf_note_hits(void) {
     g_vf_seen_n = 0;
     if (!g_vf.nhits || g_vf.nhits > VF_WRITE_MAX) return;
     const size_t sz = (size_t)VF_SIZE[g_vf.type];
     uint8_t *d = NULL;
     size_t len = 0;
     int cur = -1;
     for (size_t i = 0; i < g_vf.nhits; i++) {
         if (g_vf.hits[i].file != cur) {
             free(d);
             cur = g_vf.hits[i].file;
             len = 0;
             d = vf_load(g_vf.files[cur], &len, NULL, NULL, NULL);
         }
         if (!d || g_vf.hits[i].off + sz > len) { free(d); return; }
         memcpy(g_vf_seen[i], d + g_vf.hits[i].off, sz);
     }
     free(d);
     g_vf_seen_n = g_vf.nhits;
 }
 /* 0 when every place still holds the bytes the last search saw */
 static int vf_hits_stale(void) {
     if (g_vf_seen_n != g_vf.nhits) return 1;
     const size_t sz = (size_t)VF_SIZE[g_vf.type];
     uint8_t *d = NULL;
     size_t len = 0;
     int cur = -1, stale = 0;
     for (size_t i = 0; i < g_vf.nhits && !stale; i++) {
         if (g_vf.hits[i].file != cur) {
             free(d);
             cur = g_vf.hits[i].file;
             len = 0;
             d = vf_load(g_vf.files[cur], &len, NULL, NULL, NULL);
         }
         stale = !d || g_vf.hits[i].off + sz > len || memcmp(d + g_vf.hits[i].off, g_vf_seen[i], sz) != 0;
     }
     free(d);
     return stale;
 }

 /* places that overlap in a file can't all be the value: of each such run one is kept, the one on a multiple of the
  * number's size if there is one (where a game keeps it), else the first */
 static void vf_dedupe(void) {
     const size_t sz = (size_t)VF_SIZE[g_vf.type];
     size_t w = 0;
     for (size_t i = 0; i < g_vf.nhits;) {
         size_t j = i + 1;
         while (j < g_vf.nhits && g_vf.hits[j].file == g_vf.hits[i].file && g_vf.hits[j].off < g_vf.hits[j - 1].off + sz) j++;
         size_t keep = i;
         for (size_t k = i; k < j; k++) if (g_vf.hits[k].off % sz == 0) { keep = k; break; }
         g_vf.hits[w++] = g_vf.hits[keep];
         i = j;
     }
     g_vf.nhits = w;
     vf_note_hits();
 }

 /* does the number at p match: exactly v, or between lo and hi for a range; a decimal the game rounds to 2 places */
 static int vf_match(const uint8_t *p, int type, const uint8_t *pat, int sz, int range, double lo, double hi) {
     if (!range) return !memcmp(p, pat, (size_t)sz);
     double x = vf_value(p, type);
     return x == x && x >= lo && x <= hi;
 }

 /* lo..hi: one number when lo == hi (a decimal: give or take 0.005, as a game shows it rounded) */
 static int vf_search(int fresh, int type, double lo, double hi, char *err, size_t err_sz) {
     const char *save = g_saves[g_mounted_idx].path;
     double v = lo;
     if (hi < lo) hi = lo;
     int range = hi > lo || VF_FLOAT(type);
     if (VF_FLOAT(type) && hi == lo) { lo -= 0.005; hi += 0.005; }
     uint8_t pat[8];
     vf_encode(type, v, pat);
     int sz = VF_SIZE[type];
     if (fresh || strcmp(g_vf.save, save) || g_vf.type != type || g_vf.all) {
         vf_reset();
         snprintf(g_vf.save, sizeof(g_vf.save), "%s", save);
         g_vf.type = type;
         vf_walk("", g_vf.files, &g_vf.nfiles);
         g_vf.hits = malloc(sizeof(vf_hit) * 65536);
         if (!g_vf.hits) { snprintf(err, err_sz, "out_of_memory"); return -1; }
         size_t cap = 65536;
         for (int f = 0; f < g_vf.nfiles; f++) {
             size_t len;
             uint8_t *d = vf_load(g_vf.files[f], &len, NULL, NULL, NULL);
             if (!d) continue;
             for (size_t o = 0; o + (size_t)sz <= len && g_vf.nhits < VF_MAX_HITS; o++) {
                 if (!vf_match(d + o, type, pat, sz, range, lo, hi)) continue;
                 if (g_vf.nhits == cap) {
                     vf_hit *nh = realloc(g_vf.hits, sizeof(vf_hit) * cap * 2);
                     if (!nh) break;
                     g_vf.hits = nh;
                     cap *= 2;
                 }
                 g_vf.hits[g_vf.nhits++] = (vf_hit){(uint16_t)f, (uint32_t)o};
             }
             free(d);
         }
     } else {
         /* again: keep the places that now hold the new value */
         size_t w = 0;
         int cur = -1;
         uint8_t *d = NULL;
         size_t len = 0;
         for (size_t i = 0; i < g_vf.nhits; i++) {
             if (g_vf.hits[i].file != cur) {
                 free(d);
                 cur = g_vf.hits[i].file;
                 d = vf_load(g_vf.files[cur], &len, NULL, NULL, NULL);
             }
             if (d && g_vf.hits[i].off + (size_t)sz <= len && vf_match(d + g_vf.hits[i].off, type, pat, sz, range, lo, hi)) g_vf.hits[w++] = g_vf.hits[i];
         }
         free(d);
         g_vf.nhits = w;
         vf_snap_refresh();
     }
     if (g_vf.nhits <= VF_WRITE_MAX * 8) vf_dedupe();
     g_vf.searches++;
     g_vf.last = v;
     (void)err; (void)err_sz;
     return 0;
 }

 /* a search without a number: every value of every file noted as it is now */
 static void vf_start_unknown(int type) {
     vf_reset();
     snprintf(g_vf.save, sizeof(g_vf.save), "%s", g_saves[g_mounted_idx].path);
     g_vf.type = type;
     g_vf.unknown = g_vf.all = 1;
     vf_walk("", g_vf.files, &g_vf.nfiles);
     size_t total = 0, sz = (size_t)VF_SIZE[type];
     for (int f = 0; f < g_vf.nfiles; f++) {
         size_t len;
         uint8_t *d = vf_load(g_vf.files[f], &len, NULL, NULL, NULL);
         if (!d) continue;
         if (len < sz || total + len > VF_SNAP_MAX) { free(d); if (len >= sz) g_vf.capped = 1; continue; }
         g_vf.snap[f] = d;
         g_vf.snap_len[f] = len;
         total += len;
         g_vf.nall += len - sz + 1;
     }
     g_vf.searches = 1;
 }

 /* the noted bytes again, for the files that still have places found (the rest are let go) */
 static void vf_snap_refresh(void) {
     if (!g_vf.unknown) return;
     for (int f = 0; f < g_vf.nfiles; f++) {
         int used = 0;
         for (size_t i = 0; i < g_vf.nhits && !used; i++) used = g_vf.hits[i].file == f;
         free(g_vf.snap[f]);
         g_vf.snap[f] = NULL;
         g_vf.snap_len[f] = 0;
         if (used) g_vf.snap[f] = vf_load(g_vf.files[f], &g_vf.snap_len[f], NULL, NULL, NULL);
     }
 }

 /* keep the places whose value went up (0), down (1), changed (2) or stayed the same (3) since the last search */
 static int vf_compare(int how, char *err, size_t err_sz) {
     if (g_vf.all && how == 3) { snprintf(err, err_sz, "bad_request: change the value in the game first, then say how it changed"); return -1; }
     const int type = g_vf.type, sz = VF_SIZE[type];
     size_t cap = 65536, n = 0, i = 0;
     vf_hit *nh = malloc(sizeof(vf_hit) * cap);
     if (!nh) { snprintf(err, err_sz, "out_of_memory"); return -1; }
     g_vf.capped = 0;
     for (int f = 0; f < g_vf.nfiles; f++) {
         while (!g_vf.all && i < g_vf.nhits && g_vf.hits[i].file < f) i++;
         if (!g_vf.snap[f]) continue;
         if (!g_vf.all && (i >= g_vf.nhits || g_vf.hits[i].file != f)) continue;
         size_t len = 0;
         uint8_t *cur = vf_load(g_vf.files[f], &len, NULL, NULL, NULL);
         const uint8_t *was = g_vf.snap[f];
         size_t m = len < g_vf.snap_len[f] ? len : g_vf.snap_len[f];
         size_t o = 0, end = m >= (size_t)sz ? m - (size_t)sz + 1 : 0;
         for (;;) {
             size_t at;
             if (g_vf.all) { if (o >= end) break; at = o++; }
             else { if (i >= g_vf.nhits || g_vf.hits[i].file != f) break; at = g_vf.hits[i++].off; if (at >= end) continue; }
             if (!cur) { if (g_vf.all) break; continue; }
             double a = vf_value(was + at, type), b = vf_value(cur + at, type);
             if (a != a || b != b) continue;
             int keep = how == 0 ? b > a : how == 1 ? b < a : how == 2 ? b != a : b == a;
             if (!keep) continue;
             if (n == cap) {
                 if (cap * 2 > VF_MAX_HITS) { g_vf.capped = 1; break; }
                 vf_hit *g2 = realloc(nh, sizeof(vf_hit) * cap * 2);
                 if (!g2) { g_vf.capped = 1; break; }
                 nh = g2;
                 cap *= 2;
             }
             nh[n++] = (vf_hit){(uint16_t)f, (uint32_t)at};
         }
         if (!g_vf.all) while (i < g_vf.nhits && g_vf.hits[i].file == f) i++;
         free(cur);
     }
     free(g_vf.hits);
     g_vf.hits = nh;
     g_vf.nhits = n;
     g_vf.all = 0;
     if (g_vf.nhits <= VF_WRITE_MAX * 8) vf_dedupe();
     g_vf.searches++;
     vf_snap_refresh();
     return 0;
 }

 /* writes v as a number of this type at each place (hits sorted by file), a backup of each file first, a checksum the
  * file keeps over itself made again, a packed file packed again */
 static int vf_write_at(int type, double v, char files[][256], const vf_hit *hits, size_t nhits, char *err, size_t err_sz) {
     {
         /* the number has to fit its kind, or other bytes would change with it */
         static const double LO[VF_NT] = {0, -32768, -2147483648.0, -9007199254740992.0, -3.4e38, -1.7e308, -32768, -2147483648.0, -3.4e38};
         static const double HI[VF_NT] = {255, 65535, 4294967295.0, 9007199254740992.0, 3.4e38, 1.7e308, 65535, 4294967295.0, 3.4e38};
         if (v != v || v < LO[type] || v > HI[type] || (!VF_FLOAT(type) && v != (double)(long long)v)) {
             snprintf(err, err_sz, "bad_value: %.6g doesn't fit a %s", v, VF_LABELS[type]);
             return -1;
         }
     }
     uint8_t pat[8];
     vf_encode(type, v, pat);
     int sz = VF_SIZE[type];
     /* every file changed in memory first, then written; a write that fails puts back the files written before it */
     enum { VFW_MAX = 16 };
     struct { int f, packed, has_cs; uint8_t *d, *orig, *out; size_t len, orig_len, out_len; uv_csum cs; } w[VFW_MAX];
     int nw = 0, rc = 0;
     memset(w, 0, sizeof w);
     for (size_t i = 0; i < nhits && rc == 0; i++) {
         int f = hits[i].file, k = 0;
         while (k < nw && w[k].f != f) k++;
         if (k == nw) {
             if (nw == VFW_MAX) { snprintf(err, err_sz, "Too many files to change at once"); rc = -1; break; }
             w[k].f = f;
             w[k].d = vf_load(files[f], &w[k].len, &w[k].orig, &w[k].orig_len, &w[k].packed);
             nw++;
             if (!w[k].d || !w[k].orig) { snprintf(err, err_sz, "Couldn't read %s", files[f]); rc = -1; break; }
             /* a checksum the file keeps over itself: found on the original, made again after the change */
             w[k].has_cs = uv_checksum_find(w[k].d, w[k].len, &w[k].cs);
         }
         if (hits[i].off + (size_t)sz > w[k].len) { snprintf(err, err_sz, "stale_value: %s is shorter than it was. Search again.", files[f]); rc = -1; break; }
         memcpy(w[k].d + hits[i].off, pat, (size_t)sz);
     }
     for (int k = 0; k < nw && rc == 0; k++) {
         if (w[k].has_cs) {
             char nm[48];
             uv_checksum_fix(w[k].d, w[k].len, &w[k].cs);
             logprintf("[Flan Saves] value finder: %s made again in %s\n", uv_checksum_name(&w[k].cs, nm, sizeof nm), files[w[k].f]);
         }
         if (w[k].packed) {
             /* packed again the way the game keeps it */
             rd_file of = {files[w[k].f], w[k].orig, w[k].orig_len};
             if (uv_rewrap_file(&of, w[k].d, w[k].len, &w[k].out, &w[k].out_len) != 0) {
                 logprintf("[Flan Saves] value finder: %s couldn't be packed again; left as it was\n", files[w[k].f]);
                 snprintf(err, err_sz, "Couldn't write %s", files[w[k].f]);
                 rc = -1;
             }
         }
     }
     int written = 0;
     for (int k = 0; k < nw && rc == 0; k++, written++) {
         char path[MAX_PATH_LEN];
         snprintf(path, sizeof(path), "%s/%s", g_mount_point, files[w[k].f]);
         game_backup(g_saves[g_mounted_idx].title_id, g_saves[g_mounted_idx].save_name, files[w[k].f], w[k].orig, w[k].orig_len);
         const uint8_t *data = w[k].packed ? w[k].out : w[k].d;
         size_t dlen = w[k].packed ? w[k].out_len : w[k].len;
         if (game_write_checked(path, data, dlen, w[k].orig, w[k].orig_len) < 0) {
             for (int q = 0; q < k; q++) {
                 char pp[MAX_PATH_LEN];
                 snprintf(pp, sizeof(pp), "%s/%s", g_mount_point, files[w[q].f]);
                 game_write_file(pp, w[q].orig, w[q].orig_len);
             }
             snprintf(err, err_sz, written ? "Couldn't write %s. The save is as it was." : "Couldn't write %s", files[w[k].f]);
             rc = -1;
         }
     }
     for (int k = 0; k < nw; k++) { free(w[k].d); free(w[k].orig); free(w[k].out); }
     if (rc < 0) return -1;
     logprintf("[Flan Saves] value finder: %zu place(s) written\n", nhits);
     return 0;
 }

 static int vf_write(double v, char *err, size_t err_sz) {
     if (!g_vf.nhits) { snprintf(err, err_sz, "bad_request: the last search found nothing to change"); return -1; }
     if (g_vf.nhits > VF_WRITE_MAX) { snprintf(err, err_sz, "bad_request: search until %d places or fewer are left", VF_WRITE_MAX); return -1; }
     if (vf_hits_stale()) { snprintf(err, err_sz, "stale_value: the save changed since the last search. Search again, then change it."); return -1; }
     if (vf_write_at(g_vf.type, v, g_vf.files, g_vf.hits, g_vf.nhits, err, err_sz) < 0) return -1;
     {
         uint8_t pat[8];
         vf_encode(g_vf.type, v, pat);
         for (size_t i = 0; i < g_vf.nhits && i < VF_WRITE_MAX; i++) memcpy(g_vf_seen[i], pat, (size_t)VF_SIZE[g_vf.type]);
     }
     g_vf.last = v;
     vf_snap_refresh();
     return 0;
 }

 static void vf_num(gj_buf *o, double v, int type) {
     if (VF_FLOAT(type)) gj_buf_printf(o, "%.6g", v);
     else gj_buf_printf(o, "%lld", (long long)v);
 }

 /* writes data over path and reads it back; any difference puts the original back. 0 ok */
 static int game_write_checked(const char *path, const uint8_t *data, size_t len, const uint8_t *orig, size_t orig_len) {
     if (game_write_file(path, data, len) < 0) { if (orig) game_write_file(path, orig, orig_len); return -1; }
     size_t rl = 0;
     uint8_t *rb = game_read_file(path, &rl);
     int ok = rb && rl == len && !memcmp(rb, data, len);
     free(rb);
     if (!ok) { if (orig) game_write_file(path, orig, orig_len); logprintf("[Flan Saves] write of %s didn't read back; the original was put back\n", path); return -1; }
     return 0;
 }

 /* ── Trash and replaced saves ─────────────────────────────────────────────────────────────────────────────────────────
  * A deleted save on the console goes to /data/flan-saves/trash/<time>_<user>_<title>_<save>/ first: its image (and a PS4
  * save's key file), its icon, its row of the user's savedata.db and info.txt. Put Back writes them where they were. A
  * save an install replaced is in /data/flan-saves/replaced/<user>/<title>/sdimg_<save>.<time> (with .row, the database
  * row, from now on); Bring Back swaps it with the save there now. Trash keeps 30 days and at most 40 saves. */
 #define TRASH_DIR "/data/flan-saves/trash"
 #define TRASH_DAYS 30
 #define TRASH_MAX 40

 static int tr_safe_name(const char *n) {
     if (!n[0] || n[0] == '.' || strlen(n) > 200) return 0;
     for (const char *c = n; *c; c++) if (*c == '/' || *c == '\\' || (unsigned char)*c < 0x20) return 0;
     return 1;
 }
 static void tr_db_path(char *out, size_t cap, const char *uid, int ps4) {
     snprintf(out, cap, "/system_data/%s/%s/db/user/savedata.db", ps4 ? "savedata" : "savedata_prospero", uid);
 }
 /* the save's database row: line 1 its column names, line 2 their values as SQL literals (quote()) */
 static int db_row_save(const char *uid, int ps4, const char *title, const char *dir, const char *out_path) {
     char dbp[MAX_PATH_LEN];
     tr_db_path(dbp, sizeof dbp, uid, ps4);
     sqlite3 *db = NULL;
     if (sqlite3_open_v2(dbp, &db, SQLITE_OPEN_READONLY, NULL) != SQLITE_OK) { if (db) sqlite3_close(db); return -1; }
     char cols[2048] = "", sel[4096] = "SELECT ";
     size_t cl = 0, sl = strlen(sel);
     sqlite3_stmt *st = NULL;
     int ncol = 0;
     if (sqlite3_prepare_v2(db, "PRAGMA table_info(savedata)", -1, &st, NULL) == SQLITE_OK) {
         while (sqlite3_step(st) == SQLITE_ROW) {
             const char *c = (const char *)sqlite3_column_text(st, 1);
             if (!c || !strcmp(c, "id") || strchr(c, '"') || cl + strlen(c) + 4 >= sizeof cols || sl + 2 * strlen(c) + 24 >= sizeof sel) continue;
             cl += (size_t)snprintf(cols + cl, sizeof cols - cl, "%s\"%s\"", ncol ? "," : "", c);
             sl += (size_t)snprintf(sel + sl, sizeof sel - sl, "%squote(\"%s\")", ncol ? "||','||" : "", c);
             ncol++;
         }
     }
     if (st) sqlite3_finalize(st);
     st = NULL;
     int rc = -1;
     if (ncol && sl + 60 < sizeof sel) {
         snprintf(sel + sl, sizeof sel - sl, " FROM savedata WHERE title_id=?1 AND dir_name=?2 LIMIT 1");
         if (sqlite3_prepare_v2(db, sel, -1, &st, NULL) == SQLITE_OK) {
             sqlite3_bind_text(st, 1, title, -1, SQLITE_STATIC);
             sqlite3_bind_text(st, 2, dir, -1, SQLITE_STATIC);
             if (sqlite3_step(st) == SQLITE_ROW) {
                 const char *vals = (const char *)sqlite3_column_text(st, 0);
                 int fd = vals ? open(out_path, O_CREAT | O_WRONLY | O_TRUNC, 0666) : -1;
                 if (fd >= 0) {
                     int ok = write(fd, cols, strlen(cols)) == (ssize_t)strlen(cols) && write(fd, "\n", 1) == 1 &&
                              write(fd, vals, strlen(vals)) == (ssize_t)strlen(vals) && write(fd, "\n", 1) == 1;
                     close(fd);
                     rc = ok ? 0 : -1;
                     if (!ok) unlink(out_path);
                 }
             }
         }
         if (st) sqlite3_finalize(st);
     }
     sqlite3_close(db);
     return rc;
 }
 /* the row db_row_save kept, back in place of the save's row (made when missing). 0 = done. */
 static int db_row_put(const char *uid, int ps4, const char *title, const char *dir, const char *row_path) {
     size_t len = 0;
     uint8_t *txt = game_read_file(row_path, &len);
     if (!txt) return -1;
     txt[len] = 0;
     char *nl = strchr((char *)txt, '\n');
     if (!nl) { free(txt); return -1; }
     *nl = 0;
     char *vals = nl + 1, *end = strrchr(vals, '\n');
     if (end) *end = 0;
     char dbp[MAX_PATH_LEN], dbdir[MAX_PATH_LEN];
     tr_db_path(dbp, sizeof dbp, uid, ps4);
     snprintf(dbdir, sizeof dbdir, "%s", dbp);
     char *sl = strrchr(dbdir, '/');
     if (sl) { *sl = 0; recursive_mkdir(dbdir); }
     /* the kept row names this save (a row file swapped from another save would put a second entry in) */
     {
         char q1[64], q2[520];
         size_t ql = 0;
         snprintf(q1, sizeof q1, "'%s'", title);
         q2[ql++] = '\'';
         for (const char *c = dir; *c && ql + 4 < sizeof q2; c++) { if (*c == '\'') q2[ql++] = '\''; q2[ql++] = *c; }   /* quote() doubles a ' */
         q2[ql++] = '\'';
         q2[ql] = 0;
         if (!strstr(vals, q1) || !strstr(vals, q2)) { logprintf("[Flan Saves] put back: the kept row isn't %s/%s's\n", title, dir); free(txt); return -1; }
     }
     sqlite3 *db = NULL;
     if (savedata_db_open(dbp, &db) != SQLITE_OK) { if (db) sqlite3_close(db); free(txt); return -1; }
     sqlite3_busy_timeout(db, 2000);
     size_t need = strlen((char *)txt) + strlen(vals) + 64;
     char *ins = malloc(need);
     int rc = -1;
     if (ins) {
         snprintf(ins, need, "INSERT INTO savedata(%s) VALUES(%s)", (char *)txt, vals);
         sqlite3_stmt *del = NULL;
         sqlite3_exec(db, "BEGIN", NULL, NULL, NULL);
         int ok = sqlite3_prepare_v2(db, "DELETE FROM savedata WHERE title_id=?1 AND dir_name=?2", -1, &del, NULL) == SQLITE_OK;
         if (ok) {
             sqlite3_bind_text(del, 1, title, -1, SQLITE_STATIC);
             sqlite3_bind_text(del, 2, dir, -1, SQLITE_STATIC);
             ok = sqlite3_step(del) == SQLITE_DONE;
         }
         if (del) sqlite3_finalize(del);
         char *em = NULL;
         if (ok) {
             /* the kept row is one INSERT: anything after it in the file is not run */
             sqlite3_stmt *is = NULL;
             const char *tail = NULL;
             ok = sqlite3_prepare_v2(db, ins, -1, &is, &tail) == SQLITE_OK && is;
             while (ok && tail && (*tail == ' ' || *tail == '\n' || *tail == '\r' || *tail == '\t' || *tail == ';')) tail++;
             if (ok && tail && *tail) ok = 0;
             if (ok) ok = sqlite3_step(is) == SQLITE_DONE;
             if (!ok) em = sqlite3_mprintf("%s", sqlite3_errmsg(db));
             if (is) sqlite3_finalize(is);
         }
         if (em) { logprintf("[Flan Saves] put back: database row: %s\n", em); sqlite3_free(em); }
         sqlite3_exec(db, ok ? "COMMIT" : "ROLLBACK", NULL, NULL, NULL);
         rc = ok ? 0 : -1;
         free(ins);
     }
     sqlite3_close(db);
     free(txt);
     return rc;
 }
 static int db_row_exists(const char *uid, int ps4, const char *title, const char *dir) {
     char dbp[MAX_PATH_LEN];
     tr_db_path(dbp, sizeof dbp, uid, ps4);
     sqlite3 *db = NULL;
     int have = 0;
     if (sqlite3_open_v2(dbp, &db, SQLITE_OPEN_READONLY, NULL) == SQLITE_OK) {
         sqlite3_stmt *st = NULL;
         if (sqlite3_prepare_v2(db, "SELECT 1 FROM savedata WHERE title_id=?1 AND dir_name=?2 LIMIT 1", -1, &st, NULL) == SQLITE_OK) {
             sqlite3_bind_text(st, 1, title, -1, SQLITE_STATIC);
             sqlite3_bind_text(st, 2, dir, -1, SQLITE_STATIC);
             have = sqlite3_step(st) == SQLITE_ROW;
         }
         if (st) sqlite3_finalize(st);
     }
     if (db) sqlite3_close(db);
     return have;
 }
 static void tr_icon_path(char *out, size_t cap, const char *uid, const char *title, const char *dir) {
     snprintf(out, cap, "/user/home/%s/savedata_prospero_meta/user/%s/%s_icon0.png", uid, title, dir);
 }

 typedef struct { char uid[16], title[32], dir[200], path[MAX_PATH_LEN]; int ps4; long t; } trash_info;
 static int trash_read_info(const char *entry, trash_info *ti) {
     char p[MAX_PATH_LEN];
     memset(ti, 0, sizeof *ti);
     snprintf(p, sizeof p, "%s/info.txt", entry);
     size_t len = 0;
     uint8_t *txt = game_read_file(p, &len);
     if (!txt) return -1;
     txt[len] = 0;
     for (char *line = (char *)txt, *next; line && *line; line = next) {
         next = strchr(line, '\n');
         if (next) *next++ = 0;
         if (!strncmp(line, "uid=", 4)) snprintf(ti->uid, sizeof ti->uid, "%s", line + 4);
         else if (!strncmp(line, "title=", 6)) snprintf(ti->title, sizeof ti->title, "%s", line + 6);
         else if (!strncmp(line, "dir=", 4)) snprintf(ti->dir, sizeof ti->dir, "%s", line + 4);
         else if (!strncmp(line, "ps4=", 4)) ti->ps4 = atoi(line + 4);
         else if (!strncmp(line, "path=", 5)) snprintf(ti->path, sizeof ti->path, "%s", line + 5);
         else if (!strncmp(line, "time=", 5)) ti->t = atol(line + 5);
     }
     free(txt);
     /* the path must be that user's save of that title and name */
     char want[MAX_PATH_LEN];
     snprintf(want, sizeof want, "/user/home/%s/%s/%s/sdimg_%s", ti->uid, ti->ps4 ? "savedata" : "savedata_prospero", ti->title, ti->dir);
     if (!ti->uid[0] || strlen(ti->title) != 9 || !is_title_id_text(ti->title) || !tr_safe_name(ti->dir) || !tr_safe_name(ti->uid) || strcmp(want, ti->path)) return -1;
     return 0;
 }

 /* the oldest trashed saves beyond TRASH_MAX, and every one older than TRASH_DAYS, deleted; keep (an entry's name, or
  * NULL) is never deleted: the one just made */
 static long tr_entry_time(const char *name) { return atol(name); }
 static int tr_newer_first(const void *a, const void *b) {
     const char *x = *(const char *const *)a, *y = *(const char *const *)b;
     long tx = tr_entry_time(x), ty = tr_entry_time(y);
     if (tx != ty) return tx > ty ? -1 : 1;
     return strcmp(y, x);
 }
 static void trash_prune(const char *keep) {
     DIR *d = opendir(TRASH_DIR);
     if (!d) return;
     char **names = NULL;
     size_t n = 0, cap = 0;
     struct dirent *e;
     while ((e = readdir(d))) {
         if (e->d_name[0] == '.') continue;
         if (n == cap) {
             size_t nc = cap ? cap * 2 : 64;
             char **nn = realloc(names, nc * sizeof *nn);
             if (!nn) break;
             names = nn;
             cap = nc;
         }
         if (!(names[n] = strdup(e->d_name))) break;
         n++;
     }
     closedir(d);
     if (n > 1) qsort(names, n, sizeof *names, tr_newer_first);
     /* a time before 2024 is a console clock that wasn't set: those aren't aged, and nothing is while the clock is wrong.
      * Saves trashed in the last day stay past the 40 (deleting all of a game's saves keeps every one of them). */
     long now = (long)time(NULL);
     const long sane = 1704067200L;
     for (size_t i = 0; i < n; i++) {
         long t = tr_entry_time(names[i]);
         int recent = t >= sane && now >= t && now - t < 86400;
         int aged = now >= sane && t >= sane && now - t >= (long)TRASH_DAYS * 86400;
         int is_keep = keep && !strcmp(keep, names[i]);
         if (is_keep || ((i < TRASH_MAX || recent) && !aged)) continue;
         char p[MAX_PATH_LEN];
         snprintf(p, sizeof p, "%s/%s", TRASH_DIR, names[i]);
         delete_recursive(p);
         rmdir(p);
         logprintf("[Flan Saves] trash: removed an old save (%s)\n", aged ? "older than 30 days" : "more than 40");
     }
     for (size_t i = 0; i < n; i++) free(names[i]);
     free(names);
 }

 /* the save at s into the Trash before it is deleted. 0 = kept. */
 static int trash_keep(const save_entry_t *s, char *made, size_t made_sz, char *err, size_t err_sz) {
     if (strncmp(s->save_name, "sdimg_", 6) || !s->user_id[0]) { snprintf(err, err_sz, "This save can't be kept in the Trash."); return -1; }
     const char *dir = s->save_name + 6;
     char entry[MAX_PATH_LEN], p[MAX_PATH_LEN], src[MAX_PATH_LEN];
     mkdir("/data/flan-saves", 0777);
     mkdir(TRASH_DIR, 0777);
     snprintf(entry, sizeof entry, "%s/%ld_%s_%s_%s", TRASH_DIR, (long)time(NULL), s->user_id, s->title_id, dir);
     for (char *c = entry + strlen(TRASH_DIR) + 1; *c; c++) if (*c == '/' || *c == '\\') *c = '_';
     if (mkdir(entry, 0777) != 0 && errno != EEXIST) { snprintf(err, err_sz, "Couldn't make a folder in the Trash."); return -1; }
     snprintf(p, sizeof p, "%s/%s", entry, s->save_name);
     int ok = copy_file(s->path, p) == 0;
     if (ok && s->is_ps4) {
         /* the PS4 save's key file next to its image */
         snprintf(src, sizeof src, "%s", s->path);
         char *sl = strrchr(src, '/');
         if (sl) snprintf(sl + 1, sizeof src - (size_t)(sl + 1 - src), "%s.bin", dir);
         snprintf(p, sizeof p, "%s/%s.bin", entry, dir);
         ok = copy_file(src, p) == 0;
     }
     if (!ok) {
         delete_recursive(entry);
         rmdir(entry);
         snprintf(err, err_sz, "Couldn't keep a copy in the Trash (is /data full?), so nothing was deleted.");
         return -1;
     }
     tr_icon_path(src, sizeof src, s->user_id, s->title_id, dir);
     snprintf(p, sizeof p, "%s/icon0.png", entry);
     copy_file(src, p);
     snprintf(p, sizeof p, "%s/row", entry);
     if (db_row_save(s->user_id, s->is_ps4, s->title_id, dir, p) < 0) logprintf("[Flan Saves] trash: no database row for %s/%s\n", s->title_id, dir);
     snprintf(p, sizeof p, "%s/info.txt", entry);
     FILE *f = fopen(p, "w");
     int info_ok = f && fprintf(f, "uid=%s\ntitle=%s\ndir=%s\nps4=%d\npath=%s\ntime=%ld\n", s->user_id, s->title_id, dir, s->is_ps4, s->path, (long)time(NULL)) > 0;
     if (f && fclose(f) != 0) info_ok = 0;
     trash_info chk;
     if (!info_ok || trash_read_info(entry, &chk) < 0) {
         /* without it the Trash can't list or put back the save: nothing is deleted */
         delete_recursive(entry);
         rmdir(entry);
         snprintf(err, err_sz, "Couldn't keep a copy in the Trash (is /data full?), so nothing was deleted.");
         return -1;
     }
     logprintf("[Flan Saves] trash: kept %s/%s\n", s->title_id, s->save_name);
     if (made) snprintf(made, made_sz, "%s", entry);
     trash_prune(entry + strlen(TRASH_DIR) + 1);
     return 0;
 }

 /* the save at path (a user's save on the console) into replaced/, with its database row. 0 = kept or nothing there. */
 static int keep_replaced(const char *uid, int ps4, const char *title, const char *dir, const char *path) {
     struct stat st;
     if (stat(path, &st) != 0 || !S_ISREG(st.st_mode)) return 0;
     char bdir[MAX_PATH_LEN], bdst[MAX_PATH_LEN], row[MAX_PATH_LEN + 8];
     snprintf(bdir, sizeof bdir, "/data/flan-saves/replaced/%s/%s", uid, title);
     recursive_mkdir(bdir);
     snprintf(bdst, sizeof bdst, "%s/sdimg_%s.%ld", bdir, dir, (long)time(NULL));
     if (copy_file(path, bdst) < 0) { unlink(bdst); return -1; }
     snprintf(row, sizeof row, "%s.row", bdst);
     db_row_save(uid, ps4, title, dir, row);
     logprintf("[Flan Saves] kept the replaced save at %s\n", bdst);
     char bprefix[300];
     snprintf(bprefix, sizeof bprefix, "sdimg_%s.", dir);
     prune_backups(bdir, bprefix, "", 5);
     prune_backups(bdir, bprefix, ".row", 5);
     return 0;
 }

 /* puts a kept image (and key, icon, database row) at the user's save path. 0 = done; err says why not. 1 = back, with
 * a warning in err; 2 = back, but its database row couldn't be written, so the caller keeps what it put back. */
 static int put_back_image(const char *img, const char *key, const char *icon, const char *row, const char *uid, int ps4,
                           const char *title, const char *dir, char *err, size_t err_sz) {
     char dst[MAX_PATH_LEN], sd[MAX_PATH_LEN];
     snprintf(sd, sizeof sd, "/user/home/%s/%s/%s", uid, ps4 ? "savedata" : "savedata_prospero", title);
     snprintf(dst, sizeof dst, "%s/sdimg_%s", sd, dir);
     if (save_title_running(title)) { snprintf(err, err_sz, "The game is running. Close it first, then try again."); return -1; }
     {
         /* a PS4 save there now: a replaced copy keeps only the image, and the image can't be opened without its key
          * file, so that save is deleted first (to the Trash, which keeps both) */
         struct stat pst;
         if (ps4 && stat(dst, &pst) == 0) {
             snprintf(err, err_sz, "A save with this name is on the console now. Delete it first (it goes to the Trash), then put this one back.");
             return -1;
         }
     }
     if (g_mounted && unmount_save() != 0) { snprintf(err, err_sz, "Couldn't close the open save."); return -1; }
     pid_t rpid = getpid();
     kernel_set_ucred_uid(rpid, 0);
     kernel_set_ucred_authid(rpid, 0x4800000000000010ULL);
     if (keep_replaced(uid, ps4, title, dir, dst) < 0) {
         snprintf(err, err_sz, "Couldn't keep the save that's there now, so nothing was changed.");
         return -1;
     }
     recursive_mkdir(sd);
     /* a PS4 save's key file is written with its image: the one there now is set aside until the image is in place,
      * and put back when it can't be (an image with another save's key can't be opened) */
     char kd[MAX_PATH_LEN] = "", kold[MAX_PATH_LEN + 16] = "";
     if (ps4 && key) {
         struct stat kst;
         snprintf(kd, sizeof kd, "%s/%s.bin", sd, dir);
         if (stat(kd, &kst) == 0) {
             snprintf(kold, sizeof kold, "%s.flan-old", kd);
             if (copy_file(kd, kold) < 0) { unlink(kold); snprintf(err, err_sz, "Couldn't keep the save's key file, so nothing was changed."); return -1; }
         }
         if (replace_file(key, kd) < 0) { if (kold[0]) unlink(kold); snprintf(err, err_sz, "Couldn't write the save's key file."); return -1; }
         chmod(kd, 0600);
     }
     if (replace_file(img, dst) < 0) {
         if (kold[0] && replace_file(kold, kd) < 0) logprintf("[Flan Saves] put back: the old key file is kept as %s\n", kold);
         else if (kold[0]) unlink(kold);
         snprintf(err, err_sz, "Couldn't write the save (is the console's storage full?).");
         return -1;
     }
     if (kold[0]) unlink(kold);
     save_perms(dst);
     if (icon) {
         char id[MAX_PATH_LEN], ip[MAX_PATH_LEN];
         snprintf(id, sizeof id, "/user/home/%s/savedata_prospero_meta/user/%s", uid, title);
         recursive_mkdir(id);
         tr_icon_path(ip, sizeof ip, uid, title, dir);
         copy_file(icon, ip);
     }
     struct stat st;
     if (row && stat(row, &st) == 0) {
         if (db_row_put(uid, ps4, title, dir, row) < 0) { snprintf(err, err_sz, "The save is back, but its entry in the system's list couldn't be written. Its copy is kept, so Put Back can be tried again."); return 2; }
     } else if (!db_row_exists(uid, ps4, title, dir)) {
         snprintf(err, err_sz, "The save is back, but it has no entry in the system's list.");
         return 1;
     }
     logprintf("[Flan Saves] put back %s/%s for a user\n", title, dir);
     return 0;
 }

 /* the Trash as JSON */
 static void trash_json(gj_buf *out) {
     trash_prune(NULL);
     gj_buf_puts(out, "{\"items\":[");
     /* newest first (the names start with the time): the app shows the first ones */
     static char names[256][224];
     int nn = 0;
     DIR *d = opendir(TRASH_DIR);
     struct dirent *de;
     while (d && (de = readdir(d)) && nn < 256)
         if (de->d_name[0] != '.' && tr_safe_name(de->d_name) && strlen(de->d_name) < sizeof names[0]) snprintf(names[nn++], sizeof names[0], "%s", de->d_name);
     if (d) closedir(d);
     for (int i = 1; i < nn; i++)
         for (int j = i; j > 0 && (atol(names[j]) > atol(names[j - 1]) || (atol(names[j]) == atol(names[j - 1]) && strcmp(names[j], names[j - 1]) > 0)); j--) {
             char t[224];
             memcpy(t, names[j], sizeof t); memcpy(names[j], names[j - 1], sizeof t); memcpy(names[j - 1], t, sizeof t);
         }
     int n = 0;
     for (int ni = 0; ni < nn; ni++) {
         char entry[MAX_PATH_LEN], img[MAX_PATH_LEN], esc[600], tn[300];
         snprintf(entry, sizeof entry, "%s/%s", TRASH_DIR, names[ni]);
         trash_info ti;
         if (trash_read_info(entry, &ti) < 0) continue;
         snprintf(img, sizeof img, "%s/sdimg_%s", entry, ti.dir);
         struct stat st;
         if (stat(img, &st) != 0) continue;
         const char *name = title_name_for(ti.title);
         json_escape(name ? name : ti.title, tn, sizeof tn);
         json_escape(ti.dir, esc, sizeof esc);
         char eid[500], euid[40];
         json_escape(names[ni], eid, sizeof eid);
         json_escape(ti.uid, euid, sizeof euid);
         gj_buf_printf(out, "%s{\"id\":\"%s\",\"title_id\":\"%s\",\"title_name\":\"%s\",\"save\":\"%s\",\"uid\":\"%s\",\"ps4\":%s,\"time\":%ld,\"size\":%lld}",
                       n++ ? "," : "", eid, ti.title, tn, esc, euid, ti.ps4 ? "true" : "false", ti.t, (long long)st.st_size);
     }
     gj_buf_puts(out, "]}");
 }
 /* the replaced saves (PS5 images: a PS4 save's key file wasn't kept with them) as JSON */
 static void replaced_json(gj_buf *out) {
     gj_buf_puts(out, "{\"items\":[");
     int n = 0;
     /* gathered, then written newest first: the app shows the first ones */
     typedef struct { long when; char *js; } rp_item;
     rp_item *items = calloc(200, sizeof *items);
     if (!items) { gj_buf_puts(out, "]}"); return; }
     DIR *ud = opendir("/data/flan-saves/replaced");
     struct dirent *u;
     while (ud && (u = readdir(ud)) && n < 200) {
         if (u->d_name[0] == '.' || !tr_safe_name(u->d_name)) continue;
         char up[MAX_PATH_LEN];
         snprintf(up, sizeof up, "/data/flan-saves/replaced/%s", u->d_name);
         DIR *td = opendir(up);
         struct dirent *t;
         while (td && (t = readdir(td)) && n < 200) {
             if (!is_title_id_text(t->d_name) || strlen(t->d_name) != 9) continue;
             char tp[MAX_PATH_LEN];
             snprintf(tp, sizeof tp, "%s/%s", up, t->d_name);
             DIR *fd = opendir(tp);
             struct dirent *f;
             while (fd && (f = readdir(fd)) && n < 200) {
                 const char *nm = f->d_name, *dot = strrchr(nm, '.');
                 if (strncmp(nm, "sdimg_", 6) || !dot || dot == nm + 6) continue;
                 char *endp = NULL;
                 long when = strtol(dot + 1, &endp, 10);
                 if (!endp || *endp || when <= 0) continue;     /* .row files and others */
                 char fp[MAX_PATH_LEN];
                 snprintf(fp, sizeof fp, "%s/%s", tp, nm);
                 int hfd = open(fp, O_RDONLY);
                 uint8_t h = 0;
                 if (hfd >= 0) { if (pread(hfd, &h, 1, 0) != 1) h = 0; close(hfd); }
                 if (h != 0x02) continue;
                 struct stat st;
                 if (stat(fp, &st) != 0) continue;
                 char dir[200], esc[600], tn[300], id[MAX_PATH_LEN];
                 snprintf(dir, sizeof dir, "%.*s", (int)(dot - nm - 6), nm + 6);
                 snprintf(id, sizeof id, "%s/%s/%s", u->d_name, t->d_name, nm);
                 const char *name = title_name_for(t->d_name);
                 json_escape(name ? name : t->d_name, tn, sizeof tn);
                 json_escape(dir, esc, sizeof esc);
                 char eid[2 * MAX_PATH_LEN];
                 json_escape(id, eid, sizeof eid);
                 size_t jl = strlen(eid) + strlen(tn) + strlen(esc) + strlen(u->d_name) + 160;
                 char *js = malloc(jl);
                 if (!js) continue;
                 snprintf(js, jl, "{\"id\":\"%s\",\"title_id\":\"%s\",\"title_name\":\"%s\",\"save\":\"%s\",\"uid\":\"%s\",\"time\":%ld,\"size\":%lld}",
                          eid, t->d_name, tn, esc, u->d_name, when, (long long)st.st_size);
                 items[n].when = when;
                 items[n++].js = js;
             }
             if (fd) closedir(fd);
         }
         if (td) closedir(td);
     }
     if (ud) closedir(ud);
     for (int i = 1; i < n; i++)
         for (int j = i; j > 0 && items[j].when > items[j - 1].when; j--) { rp_item t = items[j]; items[j] = items[j - 1]; items[j - 1] = t; }
     for (int i = 0; i < n; i++) { gj_buf_printf(out, "%s%s", i ? "," : "", items[i].js); free(items[i].js); }
     free(items);
     gj_buf_puts(out, "]}");
 }

 /* a save deleted from the console: into the Trash first (a save on a USB drive is deleted as it is), then its image, key
  * file and database row. The save the caller has open is closed without writing it back. 0 = deleted; 1 = deleted, err
  * has a warning. */
 static int delete_console_save(int idx, char *err, size_t err_sz) {
     save_entry_t *s = &g_saves[idx];
     int warn = 0;
     if (!s->is_usb && save_title_running(s->title_id)) { snprintf(err, err_sz, "The game is running. Close it first, then delete the save."); return -1; }
     if (g_mounted && g_mounted_idx == idx) {
         g_mount_discard_changes = 1;
         if (unmount_save() != 0) {
             g_mount_discard_changes = 0;      /* still open: a later close writes its changes back as usual */
             snprintf(err, err_sz, "Couldn't close the save, so it wasn't deleted.");
             return -1;
         }
     }
     char made[MAX_PATH_LEN] = "";
     if (!s->is_usb && trash_keep(s, made, sizeof made, err, err_sz) < 0) return -1;
     pid_t rpid = getpid();
     kernel_set_ucred_uid(rpid, 0);
     kernel_set_ucred_authid(rpid, 0x4800000000000010ULL);
     if (unlink(s->path) != 0 && errno != ENOENT) {
         snprintf(err, err_sz, "Couldn't delete the save (%s).", strerror(errno));
         if (made[0]) { delete_recursive(made); rmdir(made); }   /* the save is still there: no copy of it in the Trash */
         return -1;
     }
     printf("[Flan Saves] delete_save: %s\n", s->path);
     if (s->is_ps4 && strncmp(s->save_name, "sdimg_", 6) == 0) {
         char bin_path[MAX_PATH_LEN];
         snprintf(bin_path, sizeof bin_path, "%s", s->path);
         char *sl = strrchr(bin_path, '/');
         if (sl) snprintf(sl + 1, sizeof bin_path - (size_t)(sl + 1 - bin_path), "%s.bin", s->save_name + 6);
         unlink(bin_path);
     }
     if (!s->is_usb && strncmp(s->save_name, "sdimg_", 6) == 0 && s->user_id[0]) {
         char dbp[MAX_PATH_LEN];
         tr_db_path(dbp, sizeof dbp, s->user_id, s->is_ps4);
         sqlite3 *db = NULL;
         int row_ok = 0;
         if (sqlite3_open_v2(dbp, &db, SQLITE_OPEN_READWRITE, NULL) == SQLITE_OK) {
             sqlite3_busy_timeout(db, 2000);
             sqlite3_stmt *st = NULL;
             if (sqlite3_prepare_v2(db, "DELETE FROM savedata WHERE title_id=?1 AND dir_name=?2", -1, &st, NULL) == SQLITE_OK) {
                 sqlite3_bind_text(st, 1, s->title_id, -1, SQLITE_STATIC);
                 sqlite3_bind_text(st, 2, s->save_name + 6, -1, SQLITE_STATIC);
                 row_ok = sqlite3_step(st) == SQLITE_DONE;
                 if (!row_ok) logprintf("[Flan Saves] delete_save: database row: %s\n", sqlite3_errmsg(db));
             }
             if (st) sqlite3_finalize(st);
         }
         if (db) sqlite3_close(db);
         if (!row_ok) {
             snprintf(err, err_sz, "The save is deleted, but its entry in the system's list couldn't be removed. Restart the console to clear it.");
             warn = 1;
         }
     }
     char title_dir[MAX_PATH_LEN];
     snprintf(title_dir, sizeof title_dir, "%s", s->path);
     char *sl = strrchr(title_dir, '/');
     if (sl) { *sl = 0; rmdir(title_dir); }   /* only when empty */
     return warn;
 }

 /* ── Bring In Files ───────────────────────────────────────────────────────────────────────────────────────────────────
  * Save files from somewhere else go into this console's saves of the same game: files in PS5/FLAN-SAVES/Bring In on a
  * USB drive (a PC save's files, a decrypted PS4 save, any files), or a PS4 save's files. Each file is matched to a file
  * of the save the user chose: the same name; for an Unreal Engine game, <slot>.sav to its ue4savegame.dpx.sav in the
  * save named <slot> (any save of the game); the same name without its extension; or the one file left on each side.
  * PC saves the game keeps differently are converted first (Armored Core VI's .sl2). A file is refused when it can't be
  * the same kind of file. Every file replaced is kept first the way the editors keep it, so Restore a Backup puts it
  * back. */
 #define BR_FILES 64
 #define BR_TOTAL ((size_t)96 << 20)
 #define BR_SAVES 64
 typedef struct { char name[256]; char from[300]; uint8_t *data; size_t len; int used; int pad_ok; } br_src;
 typedef struct { int save; char file[256]; int src; int guess; } br_pair;   /* guess: the one file left on each side */
 typedef struct {
     br_src src[BR_FILES]; int nsrc; size_t total;
     br_pair pair[BR_FILES]; int npair;
     char refused[BR_FILES][200]; int nref;
     char unread[200];
 } br_plan;

 static void br_free(br_plan *p) {
     for (int i = 0; i < p->nsrc; i++) free(p->src[i].data);
     p->nsrc = 0;
 }
 static const char *br_slot(const char *save_name) { return strncmp(save_name, "sdimg_", 6) ? save_name : save_name + 6; }
 static int br_skip_name(const char *n) {
     return n[0] == '.' || !strcasecmp(n, "desktop.ini") || !strcasecmp(n, "Thumbs.db") || !strcasecmp(n, "sce_sys") ||
            !strcasecmp(n, "info.txt");
 }
 /* one file into the plan's sources */
 static void br_add(br_plan *p, const char *path, const char *rel) {
     const char *base = strrchr(rel, '/');
     base = base ? base + 1 : rel;
     if (p->nsrc >= BR_FILES) { if (!p->unread[0]) snprintf(p->unread, sizeof p->unread, "more than %d files: the rest were left out", BR_FILES); return; }
     size_t len = 0;
     uint8_t *d = game_read_file(path, &len);
     if (!d) { if (!p->unread[0]) snprintf(p->unread, sizeof p->unread, "%s couldn't be read (empty, or bigger than 64 MB)", rel); return; }
     if (p->total + len > BR_TOTAL) { free(d); if (!p->unread[0]) snprintf(p->unread, sizeof p->unread, "more than 96 MB of files: the rest were left out"); return; }
     br_src *s = &p->src[p->nsrc++];
     memset(s, 0, sizeof *s);
     snprintf(s->name, sizeof s->name, "%s", base);
     snprintf(s->from, sizeof s->from, "%s", rel);
     s->data = d;
     s->len = len;
     p->total += len;
 }
 /* the files of a folder (and its folders, depth levels down) */
 static void br_walk(br_plan *p, const char *dir, const char *rel, int depth) {
     DIR *d = opendir(dir);
     if (!d) return;
     struct dirent *e;
     while ((e = readdir(d))) {
         if (br_skip_name(e->d_name)) continue;
         char path[MAX_PATH_LEN], r[MAX_PATH_LEN];
         struct stat st;
         if (snprintf(path, sizeof path, "%s/%s", dir, e->d_name) >= (int)sizeof path) continue;
         snprintf(r, sizeof r, "%s%s%s", rel, rel[0] ? "/" : "", e->d_name);
         if (stat(path, &st) != 0) continue;
         if (S_ISDIR(st.st_mode)) { if (depth > 0) br_walk(p, path, r, depth - 1); }
         else if (S_ISREG(st.st_mode)) br_add(p, path, r);
     }
     closedir(d);
 }
 /* the files of the mounted save, without sce_sys: names (relative) into out */
 static int br_list_mounted(const char *dir, const char *rel, char (*out)[256], int n, int cap) {
     DIR *d = opendir(dir);
     if (!d) return n;
     struct dirent *e;
     while ((e = readdir(d)) && n < cap) {
         if (e->d_name[0] == '.' || (!rel[0] && !strcmp(e->d_name, "sce_sys"))) continue;
         char path[MAX_PATH_LEN], r[256];
         struct stat st;
         if (snprintf(path, sizeof path, "%s/%s", dir, e->d_name) >= (int)sizeof path) continue;
         if (snprintf(r, sizeof r, "%s%s%s", rel, rel[0] ? "/" : "", e->d_name) >= (int)sizeof r) continue;
         if (stat(path, &st) != 0) continue;
         if (S_ISDIR(st.st_mode)) n = br_list_mounted(path, r, out, n, cap);
         else if (S_ISREG(st.st_mode)) snprintf(out[n++], 256, "%s", r);
     }
     closedir(d);
     return n;
 }
 /* "<hex>" after key in url, decoded */
 static int br_hex_param(const char *url, const char *key, char *out, size_t cap) {
     const char *q = strstr(url, key);
     size_t n = 0;
     out[0] = 0;
     if (!q) return -1;
     for (q += strlen(key); n + 1 < cap && isxdigit((unsigned char)q[0]) && isxdigit((unsigned char)q[1]); q += 2) {
         char hx[3] = {q[0], q[1], 0};
         out[n++] = (char)strtol(hx, NULL, 16);
     }
     out[n] = 0;
     return n ? 0 : -1;
 }
 /* The Bring In folders: on this console (the web UI uploads there, or FTP) and on each USB drive */
 #define BR_HOME "/data/flan-saves/Bring In"
 static int br_base_len(const char *path) {
     size_t hl = strlen(BR_HOME), ul = strlen("/PS5/FLAN-SAVES/Bring In");
     if (!strncmp(path, BR_HOME, hl) && (!path[hl] || path[hl] == '/')) return (int)hl;
     if (!strncmp(path, "/mnt/usb", 8) && path[8] >= '0' && path[8] <= '7' && !strncmp(path + 9, "/PS5/FLAN-SAVES/Bring In", ul) &&
         (!path[9 + ul] || path[9 + ul] == '/'))
         return (int)(9 + ul);
     return 0;
 }
 /* a source the list offered: a Bring In folder or one folder in it ("u:<path>"), or a PS4 save ("p:<path>") */
 static int br_read_source(br_plan *p, const char *id, char *err, size_t err_sz) {
     if (!strncmp(id, "u:/", 3)) {
         const char *path = id + 2;
         int bl = br_base_len(path);
         const char *after = path + bl;
         if (!bl || strstr(path, "/..") || (*after && (*after != '/' || strchr(after + 1, '/') || !after[1]))) {
             snprintf(err, err_sz, "That folder isn't in a Bring In folder.");
             return -1;
         }
         struct stat st;
         if (stat(path, &st) != 0 || !S_ISDIR(st.st_mode)) { snprintf(err, err_sz, "That folder isn't on the USB drive any more."); return -1; }
         if (!*after) {
             /* the files right in Bring In */
             DIR *d = opendir(path);
             struct dirent *e;
             while (d && (e = readdir(d))) {
                 char fp[MAX_PATH_LEN];
                 if (br_skip_name(e->d_name) || snprintf(fp, sizeof fp, "%s/%s", path, e->d_name) >= (int)sizeof fp) continue;
                 if (stat(fp, &st) == 0 && S_ISREG(st.st_mode)) br_add(p, fp, e->d_name);
             }
             if (d) closedir(d);
         } else {
             const char *leaf = strrchr(path, '/') + 1;
             br_walk(p, path, leaf, 4);
         }
         return 0;
     }
     if (!strncmp(id, "p:/", 3)) {
         int ps4 = -1;
         for (int i = 0; i < g_save_count && ps4 < 0; i++) if (g_saves[i].is_ps4 && !strcmp(g_saves[i].path, id + 2)) ps4 = i;
         if (ps4 < 0) { snprintf(err, err_sz, "That PS4 save isn't in the list any more. Refresh the list."); return -1; }
         if (g_mounted && unmount_save() != 0) { snprintf(err, err_sz, "Couldn't close the open save."); return -1; }
         if (mount_save(ps4) != 0) { snprintf(err, err_sz, "Couldn't open the PS4 save%s%s", g_mount_error[0] ? ": " : ".", g_mount_error); return -1; }
         br_walk(p, g_mount_point, "", 4);
         g_mount_discard_changes = 1;
         unmount_save();
         return 0;
     }
     snprintf(err, err_sz, "Unknown source.");
     return -1;
 }
 /* PC saves kept differently on the PS5: replaced by the files the PS5 save has */
 static void br_convert(br_plan *p, const char *title) {
     if (strcmp(title, AC6_TITLE_ID)) return;
     for (int i = 0; i < p->nsrc; i++) {
         br_src *s = &p->src[i];
         if (!pc_is_bnd4(s->data, s->len)) continue;
         pc_file out[12];
         char err[160] = "";
         int n = pc_ac6_unpack(s->data, s->len, out, 12, err, sizeof err);
         if (n < 0) {
             if (p->nref < BR_FILES) snprintf(p->refused[p->nref++], 200, "%s: %s", s->from, err);
             s->used = 1;
             continue;
         }
         char from[300];
         snprintf(from, sizeof from, "%s", s->from);
         free(s->data);
         p->total -= s->len;
         /* the first file in this one's place, the rest at the end */
         for (int k = 0; k < n; k++) {
             br_src *t = k == 0 ? s : (p->nsrc < BR_FILES ? &p->src[p->nsrc++] : NULL);
             if (!t) { free(out[k].data); continue; }
             memset(t, 0, sizeof *t);
             snprintf(t->name, sizeof t->name, "%s", out[k].name);
             snprintf(t->from, sizeof t->from, "%s (%s)", from, out[k].name);
             t->data = out[k].data;
             t->len = out[k].len;
             t->pad_ok = 1;
             p->total += t->len;
         }
         logprintf("[Flan Saves] bring in: %s converted to %d PS5 file(s)\n", from, n);
     }
 }
 static const char *br_ext_less(const char *n, char *buf, size_t cap) {
     snprintf(buf, cap, "%s", n);
     char *dot = strrchr(buf, '.');
     if (dot && dot != buf) *dot = 0;
     return buf;
 }
 static int br_alnum4(const uint8_t *d, size_t n) {
     if (n < 4) return 0;
     for (int i = 0; i < 4; i++) if (!isalnum(d[i])) return 0;
     return 1;
 }
 /* "" when src can go in place of the file (target: its bytes, or NULL for another Unreal save of the game) */
 static void br_check(const char *title, const br_src *s, const uint8_t *target, size_t tlen, int unreal, char *why, size_t cap) {
     why[0] = 0;
     if (unreal || (target && tlen >= 4 && !memcmp(target, "GVAS", 4))) {
         if (s->len < 4 || memcmp(s->data, "GVAS", 4)) snprintf(why, cap, "isn't an Unreal Engine save file like the one on the PS5");
         return;
     }
     if (!strcmp(title, DD2_TITLE_ID)) {
         uint8_t *o = NULL;
         size_t ol = 0;
         char e[120];
         if (dd2_payload(s->data, s->len, &o, &ol, e, sizeof e) != 0) snprintf(why, cap, "doesn't open with the PS5 version's key (a PC save of this game is locked to its PC account)");
         free(o);
         return;
     }
     if (s->pad_ok) {
         if (target && s->len > tlen) snprintf(why, cap, "is bigger than the file on the PS5");
         return;
     }
     if (target && br_alnum4(target, tlen) && (s->len < 4 || memcmp(s->data, target, 4)))
         snprintf(why, cap, "is a different kind of file than the one on the PS5");
 }

 /* the plan for the save at idx (mounted on return when keep_mounted and there's a plan) */
 static int br_make_plan(br_plan *p, int idx, char *err, size_t err_sz) {
     save_entry_t *s = &g_saves[idx];
     if (g_mounted && unmount_save() != 0) { snprintf(err, err_sz, "Couldn't close the open save."); return -1; }
     if (mount_save(idx) != 0) { snprintf(err, err_sz, "Couldn't open this save%s%s", g_mount_error[0] ? ": " : ".", g_mount_error); return -1; }
     static char tf[BR_FILES][256];
     int nt = br_list_mounted(g_mount_point, "", tf, 0, BR_FILES);
     int paired[BR_FILES] = {0};
     int unreal = 0;
     for (int t = 0; t < nt; t++) unreal |= !strcmp(tf[t], "ue4savegame.dpx.sav");
     /* 1 the same name, 2 <slot>.sav, 3 the same name without extensions */
     for (int rule = 1; rule <= 3; rule++)
         for (int t = 0; t < nt; t++) {
             if (paired[t]) continue;
             const char *tb = strrchr(tf[t], '/');
             tb = tb ? tb + 1 : tf[t];
             char want[300], a[256], b[256];
             if (rule == 2) {
                 if (strcmp(tf[t], "ue4savegame.dpx.sav")) continue;
                 snprintf(want, sizeof want, "%s.sav", br_slot(s->save_name));
             }
             for (int k = 0; k < p->nsrc && !paired[t]; k++) {
                 br_src *c = &p->src[k];
                 if (c->used) continue;
                 /* rule 3: one side has no extension (settings / settings.sav), never two different ones (save.0 / save.1) */
                 int hit = rule == 1 ? !strcasecmp(c->name, tb) : rule == 2 ? !strcasecmp(c->name, want)
                                     : (!strcasecmp(br_ext_less(c->name, a, sizeof a), tb) || !strcasecmp(c->name, br_ext_less(tb, b, sizeof b)));
                 if (!hit) continue;
                 c->used = 1;
                 paired[t] = 1;
                 br_pair *q = &p->pair[p->npair++];
                 q->save = idx; q->src = k;
                 snprintf(q->file, sizeof q->file, "%s", tf[t]);
             }
         }
     /* Unreal Engine: <slot>.sav into the game's other saves named <slot> */
     if (unreal)
         for (int k = 0; k < p->nsrc && p->npair < BR_FILES; k++) {
             br_src *c = &p->src[k];
             size_t l = strlen(c->name);
             if (c->used || l < 5 || strcasecmp(c->name + l - 4, ".sav")) continue;
             for (int i = 0; i < g_save_count; i++) {
                 const save_entry_t *o = &g_saves[i];
                 if (i == idx || strcmp(o->title_id, s->title_id) || strcmp(o->user_id, s->user_id) || o->is_usb || o->is_backup || o->is_ps4)
                     continue;
                 const char *slot = br_slot(o->save_name);
                 if (strlen(slot) != l - 4 || strncasecmp(slot, c->name, l - 4)) continue;
                 c->used = 1;
                 br_pair *q = &p->pair[p->npair++];
                 q->save = i; q->src = k;
                 snprintf(q->file, sizeof q->file, "ue4savegame.dpx.sav");
                 break;
             }
         }
     /* 4 the one file left on each side */
     {
         int lt = -1, ls = -1, nlt = 0, nls = 0;
         for (int t = 0; t < nt; t++) if (!paired[t]) { lt = t; nlt++; }
         for (int k = 0; k < p->nsrc; k++) if (!p->src[k].used) { ls = k; nls++; }
         /* never for a file made from a PC container (its slots go by name), which is only checked by its size */
         if (nlt == 1 && nls == 1 && p->npair < BR_FILES && !p->src[ls].pad_ok) {
             p->src[ls].used = 1;
             paired[lt] = 1;
             br_pair *q = &p->pair[p->npair++];
             q->save = idx; q->src = ls; q->guess = 1;
             snprintf(q->file, sizeof q->file, "%s", tf[lt]);
         }
     }
     /* each pair checked: the file in this save is read, another save's file is an Unreal save */
     int w = 0;
     for (int i = 0; i < p->npair; i++) {
         br_pair *q = &p->pair[i];
         char why[160] = "";
         if (q->save == idx) {
             char path[MAX_PATH_LEN];
             snprintf(path, sizeof path, "%s/%s", g_mount_point, q->file);
             size_t tl = 0;
             uint8_t *td = game_read_file(path, &tl);
             br_check(s->title_id, &p->src[q->src], td, tl, 0, why, sizeof why);
             free(td);
         } else br_check(s->title_id, &p->src[q->src], NULL, 0, 1, why, sizeof why);
         if (why[0]) {
             /* a guess that doesn't fit is only a file that isn't used */
             if (q->guess) p->src[q->src].used = 0;
             else if (p->nref < BR_FILES) snprintf(p->refused[p->nref++], 200, "%s %s", p->src[q->src].from, why);
             continue;
         }
         p->pair[w++] = *q;
     }
     p->npair = w;
     return 0;
 }

 /* the plan as text for the confirmation, and as JSON */
 /* text[] grows by BR_ADD only: snprintf's return is what it wanted to write, so at stays inside the array */
 #define BR_ADD(...) do { if (at < sizeof text) { int w_ = snprintf(text + at, sizeof text - at, __VA_ARGS__); \
                              if (w_ > 0) at += (size_t)w_; if (at >= sizeof text) at = sizeof text - 1; } } while (0)
 static void br_plan_json(const br_plan *p, int done, gj_buf *out) {
     char esc[700], text[600];   /* fits the app's dialog */
     int nsaves = 0;
     for (int i = 0; i < p->npair; i++) {
         int first = 1;
         for (int k = 0; k < i; k++) first &= p->pair[k].save != p->pair[i].save;
         nsaves += first;
     }
     size_t at = 0;
     if (done < 0)
         BR_ADD("Experimental: a game may not load files from its PC or PS4 version. "
                                "%d file%s go%s into %d save%s of this game, each backed up first.", p->npair, p->npair == 1 ? "" : "s",
                                p->npair == 1 ? "es" : "", nsaves, nsaves == 1 ? "" : "s");
     else
         BR_ADD("Brought in %d file%s to %d save%s. Restore a Backup in a save's editor puts "
                                "its files back.", done, done == 1 ? "" : "s", nsaves, nsaves == 1 ? "" : "s");
     int shown_pairs = 0;
     for (int i = 0; i < p->npair && i < 3 && at < sizeof text - 160; i++, shown_pairs++)
     {
         /* an Unreal save holds one file of the same name every time: the save's name is enough */
         if (!strcmp(p->pair[i].file, "ue4savegame.dpx.sav"))
             BR_ADD("\n%.40s from %.60s", br_slot(g_saves[p->pair[i].save].save_name),
                                    p->src[p->pair[i].src].from);
         else
             BR_ADD("\n%.40s: %.40s from %.50s", br_slot(g_saves[p->pair[i].save].save_name),
                                    p->pair[i].file, p->src[p->pair[i].src].from);
     }
     if (p->npair > shown_pairs && at < sizeof text - 40) BR_ADD("\nand %d more.", p->npair - shown_pairs);
     int unused = 0;
     for (int k = 0; k < p->nsrc; k++) unused += !p->src[k].used;
     if (unused && at < sizeof text - 120) {
         BR_ADD("\nNot used: ");
         int shown = 0;
         for (int k = 0; k < p->nsrc && shown < 3; k++)
             if (!p->src[k].used) BR_ADD("%s%.40s", shown++ ? ", " : "", p->src[k].name);
         if (unused > 3) BR_ADD(" and %d more", unused - 3);
     }
     if (p->nref && at < sizeof text - 140) BR_ADD("\nLeft out: %.120s%s", p->refused[0],
                                                                    p->nref > 1 ? " (and others)" : "");
     if (p->unread[0] && at < sizeof text - 140) BR_ADD("\nLeft out: %.120s", p->unread);
     gj_buf_puts(out, "{\"ok\":true,\"pairs\":[");
     for (int i = 0; i < p->npair; i++) {
         char e1[300], e2[600], e3[700];
         json_escape(br_slot(g_saves[p->pair[i].save].save_name), e1, sizeof e1);
         json_escape(p->pair[i].file, e2, sizeof e2);
         json_escape(p->src[p->pair[i].src].from, e3, sizeof e3);
         gj_buf_printf(out, "%s{\"save\":\"%s\",\"file\":\"%s\",\"from\":\"%s\"}", i ? "," : "", e1, e2, e3);
     }
     gj_buf_puts(out, "],\"refused\":[");
     for (int i = 0; i < p->nref; i++) { json_escape(p->refused[i], esc, sizeof esc); gj_buf_printf(out, "%s\"%s\"", i ? "," : "", esc); }
     gj_buf_puts(out, "],\"unused\":[");
     for (int k = 0, f = 1; k < p->nsrc; k++)
         if (!p->src[k].used) { json_escape(p->src[k].from, esc, sizeof esc); gj_buf_printf(out, "%s\"%s\"", f ? "" : ",", esc); f = 0; }
     static char etext[1300];
     json_escape(text, etext, sizeof etext);
     gj_buf_printf(out, "],\"text\":\"%s\"}", etext);
 }
 #undef BR_ADD

 /* writes the plan: each save opened, its files kept and replaced, closed (written back). Returns files written. */
 static int br_apply(br_plan *p, int idx, char *err, size_t err_sz) {
     int done = 0, order[BR_SAVES], no = 0;
     err[0] = 0;
     order[no++] = idx;
     for (int i = 0; i < p->npair && no < BR_SAVES; i++) {
         int seen = 0;
         for (int k = 0; k < no; k++) seen |= order[k] == p->pair[i].save;
         if (!seen) order[no++] = p->pair[i].save;
     }
     for (int o = 0; o < no; o++) {
         int si = order[o], any = 0;
         for (int i = 0; i < p->npair; i++) any |= p->pair[i].save == si;
         if (!any) continue;
         const save_entry_t *s = &g_saves[si];
         if (!(g_mounted && g_mounted_idx == si)) {
             if (g_mounted) {
                 char was[256];
                 snprintf(was, sizeof was, "%s", g_mounted_idx >= 0 ? br_slot(g_saves[g_mounted_idx].save_name) : "the open save");
                 if (unmount_save() != 0) { snprintf(err, err_sz, "Couldn't close %s.", was); break; }
             }
             if (mount_save(si) != 0) { if (!err[0]) snprintf(err, err_sz, "Couldn't open %s.", br_slot(s->save_name)); continue; }
         }
         /* the save's files as they were, to put back when one write fails */
         uint8_t *orig[BR_FILES] = {0};
         size_t olen[BR_FILES] = {0};
         int written[BR_FILES], nw = 0, bad = 0;
         for (int i = 0; i < p->npair && !bad; i++) {
             br_pair *q = &p->pair[i];
             if (q->save != si) continue;
             char path[MAX_PATH_LEN];
             snprintf(path, sizeof path, "%s/%s", g_mount_point, q->file);
             orig[i] = game_read_file(path, &olen[i]);
             if (!orig[i]) {
                 /* a file there that can't be read (or over 64 MB) is never written over: there'd be no backup of it */
                 struct stat tst;
                 if (stat(path, &tst) == 0 && tst.st_size > 0) {
                     bad = 1;
                     snprintf(err, err_sz, "Couldn't read %s in %s, so the save was left as it was.", q->file, br_slot(s->save_name));
                     break;
                 }
                 if (stat(path, &tst) == 0) { orig[i] = malloc(1); olen[i] = 0; }   /* an empty file: put back empty */
             }
             const br_src *c = &p->src[q->src];
             if (c->pad_ok && orig[i] && c->len > olen[i]) { bad = 1; snprintf(err, err_sz, "%s is bigger than %s.", c->from, q->file); break; }
             if (orig[i] && olen[i]) game_backup(s->title_id, s->save_name, q->file, orig[i], olen[i]);
             const uint8_t *data = c->data;
             size_t len = c->len;
             uint8_t *padded = NULL;
             if (c->pad_ok && orig[i] && c->len < olen[i]) {
                 padded = calloc(1, olen[i]);
                 if (!padded) { bad = 1; snprintf(err, err_sz, "out of memory"); break; }
                 memcpy(padded, c->data, c->len);
                 data = padded;
                 len = olen[i];
             }
             if (game_write_checked(path, data, len, orig[i], olen[i]) < 0) {
                 bad = 1;
                 snprintf(err, err_sz, "Couldn't write %s in %s (is the save full?).", q->file, br_slot(s->save_name));
             } else written[nw++] = i;
             free(padded);
         }
         if (bad) {
             for (int k = 0; k < nw; k++) {
                 int i = written[k];
                 char path[MAX_PATH_LEN];
                 snprintf(path, sizeof path, "%s/%s", g_mount_point, p->pair[i].file);
                 if (orig[i]) game_write_file(path, orig[i], olen[i]);
                 else unlink(path);
             }
             nw = 0;
         }
         for (int i = 0; i < BR_FILES; i++) free(orig[i]);
         int rc = unmount_save();
         if (rc != 0) { snprintf(err, err_sz, "%s couldn't be written back%s%s", br_slot(s->save_name), g_mount_error[0] ? ": " : ".", g_mount_error); continue; }
         done += nw;
         if (nw) logprintf("[Flan Saves] bring in: %d file(s) into %s/%s\n", nw, s->title_id, s->save_name);
     }
     return done;
 }

 /* the folders and PS4 saves Bring In Files can take files from, for the save at idx */
 static void br_sources_json(int idx, gj_buf *out) {
     const save_entry_t *t = &g_saves[idx];
     const char *tname = title_name_for(t->title_id);
     int n = 0;
     gj_buf_puts(out, "{\"folder\":\"PS5/FLAN-SAVES/Bring In\",\"sources\":[");
     for (int u = -1; u < 8 && n < 40; u++) {
         char base[64];
         if (u < 0) snprintf(base, sizeof base, "%s", BR_HOME);
         else snprintf(base, sizeof base, "/mnt/usb%d/PS5/FLAN-SAVES/Bring In", u);
         const char *where = u < 0 ? "" : " (USB)";
         DIR *d = opendir(base);
         if (!d) continue;
         int loose = 0;
         struct dirent *e;
         while ((e = readdir(d)) && n < 40) {
             if (br_skip_name(e->d_name)) continue;
             char path[MAX_PATH_LEN], id[MAX_PATH_LEN + 4], hex[2 * MAX_PATH_LEN + 16], esc[600], label[300];
             struct stat st;
             if (snprintf(path, sizeof path, "%s/%s", base, e->d_name) >= (int)sizeof path || stat(path, &st) != 0) continue;
             if (S_ISREG(st.st_mode)) { loose++; continue; }
             if (!S_ISDIR(st.st_mode)) continue;
             snprintf(id, sizeof id, "u:%s", path);
             size_t h = 0;
             for (const char *c = id; *c && h + 3 < sizeof hex; c++) h += (size_t)snprintf(hex + h, sizeof hex - h, "%02x", (unsigned char)*c);
             snprintf(label, sizeof label, "%.200s%s", e->d_name, where);
             json_escape(label, esc, sizeof esc);
             gj_buf_printf(out, "%s{\"id\":\"%s\",\"kind\":\"folder\",\"label\":\"%s\"}", n++ ? "," : "", hex, esc);
         }
         closedir(d);
         if (loose && n < 40) {
             char id[96], hex[200];
             snprintf(id, sizeof id, "u:%s", base);
             size_t h = 0;
             for (const char *c = id; *c && h + 3 < sizeof hex; c++) h += (size_t)snprintf(hex + h, sizeof hex - h, "%02x", (unsigned char)*c);
             gj_buf_printf(out, "%s{\"id\":\"%s\",\"kind\":\"files\",\"label\":\"Files in Bring In (%d)%s\"}", n++ ? "," : "", hex, loose, where);
         }
     }
     /* PS4 saves: the same game's first */
     for (int pass = 0; pass < 2; pass++)
         for (int i = 0; i < g_save_count && n < 40; i++) {
             const save_entry_t *s = &g_saves[i];
             if (!s->is_ps4 || s->is_backup) continue;
             const char *sn = title_name_for(s->title_id);
             int same = tname && sn && !strcasecmp(tname, sn);
             if (same != (pass == 0)) continue;
             char id[MAX_PATH_LEN + 4], hex[2 * MAX_PATH_LEN + 16], label[400], esc[900];
             snprintf(id, sizeof id, "p:%s", s->path);
             size_t h = 0;
             for (const char *c = id; *c && h + 3 < sizeof hex; c++) h += (size_t)snprintf(hex + h, sizeof hex - h, "%02x", (unsigned char)*c);
             snprintf(label, sizeof label, "PS4 \xC2\xB7 %.60s \xC2\xB7 %.80s%s", sn ? sn : s->title_id, br_slot(s->save_name), s->is_usb ? " (USB)" : "");
             json_escape(label, esc, sizeof esc);
             gj_buf_printf(out, "%s{\"id\":\"%s\",\"kind\":\"ps4\",\"label\":\"%s\"}", n++ ? "," : "", hex, esc);
         }
     gj_buf_puts(out, "]}");
 }

 /* ── Restoring the backups the editors make ──────────────────────────────────────────────────────────────────────────
  * Each edit keeps every file it changes in /data/flan-saves/game_backups/<title>/<save>-<file>-<time>.sav (the file's
  * path in the save with / as _). One edit = one time. Restore a Backup in each game's editor writes the files of one
  * edit back, after keeping the files as they are now the same way, so a restore can be undone too. */
 #define GB_MAX 256
 typedef struct { char name[300]; char inner[256]; long t; } gb_entry;

 /* the backups of the mounted save, newest first */
 static int gb_list(gb_entry *out, int cap) {
     if (!g_mounted || g_mounted_idx < 0 || g_mounted_idx >= g_save_count) return 0;
     const save_entry_t *s = &g_saves[g_mounted_idx];
     char dir[512];
     snprintf(dir, sizeof(dir), "/data/flan-saves/game_backups/%s", s->title_id);
     DIR *d = opendir(dir);
     if (!d) return 0;
     size_t pl = strlen(s->save_name);
     int n = 0;
     struct dirent *e;
     while ((e = readdir(d))) {
         const char *nm = e->d_name;
         size_t l = strlen(nm);
         if (l < pl + 6 || strncmp(nm, s->save_name, pl) || nm[pl] != '-' || strcmp(nm + l - 4, ".sav") ||
             gb_other_save(s->title_id, s->save_name, nm)) continue;
         long t = gb_name_time(nm, pl + 1);
         if (!t) continue;
         const char *dash = nm + l - 4;
         while (dash[-1] != '-') dash--;
         if (dash <= nm + pl + 1) continue;                       /* <save>-<time>.sav: no file name, can't be placed */
         size_t il = (size_t)(dash - 1 - (nm + pl + 1));
         if (il == 0 || il >= sizeof(out[0].inner) || strlen(nm) >= sizeof(out[0].name)) continue;
         int at = n;
         if (n == cap) {                                          /* full: the newest are kept */
             at = 0;
             for (int i = 1; i < n; i++) if (out[i].t < out[at].t) at = i;
             if (t <= out[at].t) continue;
         } else n++;
         snprintf(out[at].name, sizeof(out[at].name), "%s", nm);
         memcpy(out[at].inner, nm + pl + 1, il);
         out[at].inner[il] = 0;
         out[at].t = t;
     }
     closedir(d);
     for (int i = 1; i < n; i++)
         for (int j = i; j > 0 && out[j].t > out[j - 1].t; j--) { gb_entry x = out[j]; out[j] = out[j - 1]; out[j - 1] = x; }
     return n;
 }

 /* the file in the mounted save whose path, with / as _, is want */
 static int gb_find(const char *dir, const char *rel, const char *want, char *path, size_t path_sz, int depth) {
     if (depth > 8) return -1;
     DIR *d = opendir(dir);
     if (!d) return -1;
     struct dirent *e;
     int found = -1;
     while (found < 0 && (e = readdir(d))) {
         if (e->d_name[0] == '.' ) continue;
         char full[MAX_PATH_LEN], r[512];
         snprintf(full, sizeof(full), "%s/%s", dir, e->d_name);
         snprintf(r, sizeof(r), "%s%s%s", rel, rel[0] ? "_" : "", e->d_name);
         struct stat st;
         if (stat(full, &st) < 0) continue;
         if (S_ISDIR(st.st_mode)) found = gb_find(full, r, want, path, path_sz, depth + 1);
         else if (S_ISREG(st.st_mode) && !strcmp(r, want)) { snprintf(path, path_sz, "%s", full); found = 0; }
     }
     closedir(d);
     return found;
 }

 /* the "Backups" group for an editor's inspect: one choice per edit that can be put back */
 static void gb_group(gj_buf *g) {
     static gb_entry b[GB_MAX];
     int n = gb_list(b, GB_MAX);
     gj_buf_puts(g, "{\"name\":\"Backups\",\"fields\":[{\"id\":\"backup.restore\",\"label\":\"Restore a Backup\",\"type\":\"enum\","
                    "\"value\":\"none\",\"options\":[{\"value\":\"none\",\"label\":\"Keep the save as it is\"}");
     int shown = 0;
     for (int i = 0; i < n && shown < 12; i++) {
         if (i && b[i].t == b[i - 1].t) continue;
         char path[MAX_PATH_LEN];
         int files = 0;
         for (int k = i; k < n && b[k].t == b[i].t; k++) files += gb_find(g_mount_point, "", b[k].inner, path, sizeof(path), 0) == 0;
         if (!files) continue;
         time_t t = (time_t)b[i].t;
         struct tm tmv;
         gmtime_r(&t, &tmv);
         char when[64];
         strftime(when, sizeof(when), "%b %d, %H:%M:%S UTC", &tmv);
         gj_buf_printf(g, ",{\"value\":\"%ld\",\"label\":\"Before %s (%d file%s)\"}", b[i].t, when, files,
                       files == 1 ? "" : "s");
         shown++;
     }
     gj_buf_puts(g, "],\"desc\":\"Puts back the files as they were before a change. The files as they are now are kept first.\","
                    "\"experimental\":false,\"readonly\":false}]}");
 }

 /* Restore a Backup: the files of the edit made at time t, written back into the mounted save */
 static int gb_restore(long t, gj_buf *out, char *err, size_t err_sz) {
     static gb_entry b[GB_MAX];
     int n = gb_list(b, GB_MAX);
     const save_entry_t *s = &g_saves[g_mounted_idx];
     /* every file is read first, so nothing is written unless all of them can be put back */
     struct { char path[MAX_PATH_LEN]; const char *inner; uint8_t *bd, *cd; size_t bl, cl; } *w = calloc(GB_MAX, sizeof *w);
     if (!w) { snprintf(err, err_sz, "Out of memory"); return -1; }
     int nw = 0, rc = 0;
     for (int i = 0; i < n && rc == 0; i++) {
         if (b[i].t != t) continue;
         if (gb_find(g_mount_point, "", b[i].inner, w[nw].path, sizeof(w[nw].path), 0) != 0) continue;
         char src[MAX_PATH_LEN];
         snprintf(src, sizeof(src), "/data/flan-saves/game_backups/%s/%s", s->title_id, b[i].name);
         w[nw].inner = b[i].inner;
         w[nw].bd = game_read_file(src, &w[nw].bl);
         w[nw].cd = game_read_file(w[nw].path, &w[nw].cl);
         nw++;
         if (!w[nw - 1].bd) { snprintf(err, err_sz, "Couldn't read the backup of %s (nothing was changed)", b[i].inner); rc = -1; }
         else if (!w[nw - 1].cd) { snprintf(err, err_sz, "Couldn't read %s in the save (nothing was changed)", b[i].inner); rc = -1; }
     }
     if (rc == 0 && !nw) { snprintf(err, err_sz, "That backup has no files this save still has"); rc = -1; }
     for (int k = 0; rc == 0 && k < nw; k++) game_backup(s->title_id, s->save_name, w[k].inner, w[k].cd, w[k].cl);
     int done = 0;
     for (; rc == 0 && done < nw; done++) {
         if (game_write_checked(w[done].path, w[done].bd, w[done].bl, w[done].cd, w[done].cl) < 0) {
             /* the ones already put back are changed back, so the save stays one whole state */
             int undone = 1;
             for (int k = 0; k < done; k++)
                 undone &= game_write_checked(w[k].path, w[k].cd, w[k].cl, w[k].bd, w[k].bl) == 0;
             if (undone) snprintf(err, err_sz, "Couldn't write %s back. The save is as it was.", w[done].inner);
             else snprintf(err, err_sz, "Couldn't write %s back, and some files already put back couldn't be changed back. "
                           "Restore the newest backup to undo it.", w[done].inner);
             logprintf("[Flan Saves] restore of %ld into %s failed at %s (%s)\n", t, s->save_name, w[done].inner,
                       undone ? "rolled back" : "ROLLBACK FAILED");
             rc = -1;
         }
     }
     for (int k = 0; k < nw; k++) { free(w[k].bd); free(w[k].cd); }
     free(w);
     if (rc < 0) return -1;
     logprintf("[Flan Saves] restored %d file(s) of the backup from %ld into %s\n", nw, t, s->save_name);
     gj_buf_printf(out, "{\"ok\":true,\"snapshot\":null,\"changed\":[\"Put back %d file%s from before that change\"]}", nw,
                   nw == 1 ? "" : "s");
     return 0;
 }

 /* the universal editor's edits ("u." ids) on the mounted save's files: a backup of each changed file, then each is
  * written and read back. changed gets the "Label old -> new" entries. */
 static int universal_apply(const char *body, size_t body_len, gj_buf *changed, int *n_edits, char *err, size_t err_sz) {
     rd_file uf[UV_FILES];
     size_t nuf = uv_read_files(uf, UV_FILES);
     rd_file *outs = NULL;
     size_t no = 0;
     int rc = uv_apply(uf, nuf, body, body_len, &outs, &no, changed, n_edits, err, err_sz);
     for (size_t k = 0; rc == 0 && k < no; k++) {
         char path[MAX_PATH_LEN];
         snprintf(path, sizeof(path), "%s/%s", g_mount_point, outs[k].key);
         const rd_file *orig = NULL;
         for (size_t q = 0; q < nuf; q++) if (!strcmp(uf[q].key, outs[k].key)) orig = &uf[q];
         if (orig) game_backup(g_saves[g_mounted_idx].title_id, g_saves[g_mounted_idx].save_name, orig->key, orig->data, orig->len);
         if (game_write_checked(path, outs[k].data, outs[k].len, orig ? orig->data : NULL, orig ? orig->len : 0) < 0) {
             /* the files this edit already wrote are put back too, so the save stays one whole state */
             int undone = 1;
             for (size_t j = 0; j < k; j++) {
                 for (size_t q = 0; q < nuf; q++) {
                     if (strcmp(uf[q].key, outs[j].key)) continue;
                     char pj[MAX_PATH_LEN];
                     snprintf(pj, sizeof(pj), "%s/%s", g_mount_point, outs[j].key);
                     undone &= game_write_checked(pj, uf[q].data, uf[q].len, outs[j].data, outs[j].len) == 0;
                 }
             }
             if (undone) snprintf(err, err_sz, "Couldn't write %s. The save is as it was.", outs[k].key);
             else snprintf(err, err_sz, "Couldn't write %s, and the files written before it couldn't all be put back. "
                           "Use Restore a Backup.", outs[k].key);
             rc = -1;
         }
     }
     if (rc == 0) logprintf("[Flan Saves] universal editor: %d edit(s), %zu file(s) written\n", *n_edits, no);
     rd_files_free(outs, no);
     for (size_t i = 0; i < nuf; i++) { free((void *)uf[i].key); free(uf[i].data); }
     return rc;
 }

 /* the mounted save's game, as the editor names it: app.db, a name learned before, or the save's own param.sfo */
 static void save_identity(char *game, size_t gcap, char *stitle, size_t scap, char *sdetail, size_t dcap) {
     const char *tid = g_saves[g_mounted_idx].title_id;
     game[0] = stitle[0] = sdetail[0] = 0;
     char path[MAX_PATH_LEN];
     snprintf(path, sizeof(path), "%s/sce_sys/param.sfo", g_mount_point);
     sfo_info_t sfo;
     if (parse_sfo(path, &sfo) == 0) {
         const char *made_by = sfo.game_title_id[0] && strcmp(sfo.game_title_id, tid) ? lookup_title(sfo.game_title_id) : NULL;
         if (made_by && *made_by) lt_put(tid, made_by);
         if (sfo.main_title[0]) lt_put(tid, sfo.main_title);
         snprintf(stitle, scap, "%s", sfo.sub_title[0] ? sfo.sub_title : sfo.main_title);
         snprintf(sdetail, dcap, "%s", sfo.detail);
     }
     const char *n = title_name_for(tid);
     snprintf(game, gcap, "%s", n && *n ? n : "");
 }

 /* ── Remembered values: a place the finder found, named, shown and changed in every save of the game ──────────────
  * Kept per game in /data/flan-saves/values/<title>.values.txt, one line per place:
  *     <kind> TAB <file> TAB <offset> TAB <8 bytes before, hex> TAB <8 bytes after, hex> TAB <name>
  * Lines with the same name are one value kept in several places. The bytes around each place find it again in another
  * save, or after the game moved it. The same file on a USB drive (FLAN-SAVES/values/) shares a game's list. */
 #define RV_MAX 256
 typedef struct { int type; char file[256]; uint32_t off; uint8_t before[8], after[8]; uint8_t nb, na; char name[48]; } rv_place;
 static rv_place g_rv[RV_MAX];
 static int g_rv_n;

 static void rv_path(const char *title, char *out, size_t cap) {
     snprintf(out, cap, "/data/flan-saves/values/%s.values.txt", title);
 }

 static int rv_hex(const char *s, uint8_t *out, int cap) {
     int n = 0;
     while (n < cap && isxdigit((unsigned char)s[0]) && isxdigit((unsigned char)s[1])) {
         char b[3] = {s[0], s[1], 0};
         out[n++] = (uint8_t)strtoul(b, NULL, 16);
         s += 2;
     }
     return n;
 }

 /* adds the places in the file at path to out (a name already there is left as it is when keep_names) */
 static int rv_read(const char *path, rv_place *out, int n, int cap, int keep_names) {
     FILE *f = fopen(path, "r");
     if (!f) return n;
     char line[1024];
     int first = n;
     while (n < cap && fgets(line, sizeof line, f)) {
         if (line[0] == '#' || line[0] == '\n') continue;
         char *col[6] = {0};
         int nc = 0;
         char *p = line;
         col[nc++] = p;
         while (*p && nc < 6) { if (*p == '\t') { *p = 0; col[nc++] = p + 1; } p++; }
         if (nc < 6) continue;
         char *e = col[5] + strlen(col[5]);
         while (e > col[5] && (e[-1] == '\n' || e[-1] == '\r')) *--e = 0;
         rv_place r = {0};
         r.type = -1;
         for (int q = 0; q < VF_NT; q++) if (!strcmp(col[0], VF_TYPES[q])) r.type = q;
         if (r.type < 0 || !col[1][0] || strstr(col[1], "..") || col[1][0] == '/' || !col[5][0]) continue;
         snprintf(r.file, sizeof r.file, "%s", col[1]);
         r.off = (uint32_t)strtoul(col[2], NULL, 10);
         r.nb = (uint8_t)rv_hex(col[3], r.before, 8);
         r.na = (uint8_t)rv_hex(col[4], r.after, 8);
         snprintf(r.name, sizeof r.name, "%s", col[5]);
         if (keep_names) {
             int dup = 0;
             for (int i = 0; i < first && !dup; i++) dup = !strcmp(out[i].name, r.name);
             if (dup) continue;
         }
         out[n++] = r;
     }
     fclose(f);
     return n;
 }

 static void rv_load(const char *title) {
     char path[MAX_PATH_LEN];
     rv_path(title, path, sizeof path);
     g_rv_n = rv_read(path, g_rv, 0, RV_MAX, 0);
 }

 static int rv_write_file(const char *path, const char *title) {
     char tmp[MAX_PATH_LEN];
     snprintf(tmp, sizeof tmp, "%s.flan-new", path);
     FILE *f = fopen(tmp, "w");
     if (!f) return -1;
     fprintf(f, "# Flan Saves values for %s\n# kind\tfile\toffset\tbefore\tafter\tname\n", title);
     for (int i = 0; i < g_rv_n; i++) {
         const rv_place *r = &g_rv[i];
         fprintf(f, "%s\t%s\t%u\t", VF_TYPES[r->type], r->file, r->off);
         for (int k = 0; k < r->nb; k++) fprintf(f, "%02x", r->before[k]);
         fputc('\t', f);
         for (int k = 0; k < r->na; k++) fprintf(f, "%02x", r->after[k]);
         fprintf(f, "\t%s\n", r->name);
     }
     int ok = fflush(f) == 0;
     ok &= fclose(f) == 0;
     if (ok && rename(tmp, path) != 0 && !(unlink(path) == 0 && rename(tmp, path) == 0)) ok = 0;
     if (!ok) unlink(tmp);
     return ok ? 0 : -1;
 }

 static int rv_save(const char *title) {
     mkdir("/data/flan-saves", 0777);
     mkdir("/data/flan-saves/values", 0777);
     char path[MAX_PATH_LEN];
     rv_path(title, path, sizeof path);
     if (!g_rv_n) { unlink(path); return 0; }
     return rv_write_file(path, title);
 }

 /* where the place is in d: where it was if the bytes on either side still match, else the one place in the file the
  * bytes around it match (both sides, then one side), or -1 */
 static long rv_locate(const rv_place *r, const uint8_t *d, size_t len) {
     const size_t sz = (size_t)VF_SIZE[r->type];
     if (len < sz) return -1;
     #define RV_B(o) ((o) >= r->nb && !memcmp(d + (o) - r->nb, r->before, r->nb))
     #define RV_A(o) ((o) + sz + r->na <= len && !memcmp(d + (o) + sz, r->after, r->na))
     /* where it was, when what's around it there is the same (both sides when both were kept) */
     const int at_off = r->off + sz <= len;
     if (at_off && ((!r->nb && !r->na) || ((!r->nb || RV_B(r->off)) && (!r->na || RV_A(r->off))))) return r->off;
     for (int pass = 0; pass < 3; pass++) {
         if ((pass == 0 && (!r->nb || !r->na)) || (pass == 1 && !r->nb) || (pass == 2 && !r->na)) continue;
         /* one place elsewhere with both sides the same beats where it was with only one: else where it was, with one */
         if (pass == 1 && at_off && ((r->nb && RV_B(r->off)) || (r->na && RV_A(r->off)))) return r->off;
         long at = -1;
         int count = 0;
         for (size_t o = 0; o + sz <= len && count < 2; o++) {
             int m = pass == 0 ? RV_B(o) && RV_A(o) : pass == 1 ? RV_B(o) : RV_A(o);
             if (m) { at = (long)o; count++; }
         }
         if (count == 1) return at;
     }
     #undef RV_B
     #undef RV_A
     return -1;
 }

 static uint32_t rv_id(const char *name) {
     uint32_t h = 2166136261u;
     for (const char *c = name; *c; c++) h = (h ^ (uint8_t)*c) * 16777619u;
     return h;
 }

 /* the places of one name found in the mounted save: files[] and hits sorted by file */
 static size_t rv_find(const char *name, int *type, char files[][256], int *nfiles, vf_hit *hits, size_t cap) {
     size_t n = 0;
     int typed = 0;
     *nfiles = 0;
     for (int i = 0; i < g_rv_n && n < cap; i++) {
         if (strcmp(g_rv[i].name, name)) continue;
         /* one kind for the name: a place of another kind (a list joined from a USB drive) would be written at the
          * wrong width */
         if (typed && g_rv[i].type != *type) continue;
         *type = g_rv[i].type;
         typed = 1;
         int f = -1;
         for (int k = 0; k < *nfiles; k++) if (!strcmp(files[k], g_rv[i].file)) f = k;
         if (f < 0) { if (*nfiles >= 16) continue; f = (*nfiles)++; snprintf(files[f], 256, "%s", g_rv[i].file); }
         size_t len;
         uint8_t *d = vf_load(files[f], &len, NULL, NULL, NULL);
         long at = d ? rv_locate(&g_rv[i], d, len) : -1;
         free(d);
         if (at < 0) continue;
         int dup = 0;
         for (size_t k = 0; k < n; k++) dup |= hits[k].file == f && hits[k].off == (uint32_t)at;
         if (!dup) hits[n++] = (vf_hit){(uint16_t)f, (uint32_t)at};
     }
     for (size_t i = 1; i < n; i++)
         for (size_t j = i; j > 0 && (hits[j].file < hits[j - 1].file || (hits[j].file == hits[j - 1].file && hits[j].off < hits[j - 1].off)); j--) {
             vf_hit x = hits[j]; hits[j] = hits[j - 1]; hits[j - 1] = x;
         }
     return n;
 }

 /* the USB drive's copy of a game's list: /mnt/usbN/FLAN-SAVES/values/<title>.values.txt (the first drive with one) */
 static int rv_usb_file(const char *title, char *out, size_t cap) {
     for (int u = 0; u < 8; u++) {
         struct stat st;
         snprintf(out, cap, "/mnt/usb%d/FLAN-SAVES/values/%s.values.txt", u, title);
         if (stat(out, &st) == 0 && S_ISREG(st.st_mode)) return u;
     }
     out[0] = 0;
     return -1;
 }

 /* the "Remembered Values" group, or nothing when the game has none and no USB list */
 static void rv_group(gj_buf *out) {
     const char *title = g_saves[g_mounted_idx].title_id;
     rv_load(title);
     char usb[MAX_PATH_LEN];
     int on_usb = rv_usb_file(title, usb, sizeof usb) >= 0;
     if (!g_rv_n && !on_usb) return;
     gj_buf_puts(out, "{\"name\":\"Remembered Values\",\"fields\":[");
     int first = 1;
     static vf_hit hits[64];
     static char files[16][256];
     for (int i = 0; i < g_rv_n; i++) {
         int seen = 0;
         for (int k = 0; k < i && !seen; k++) seen = !strcmp(g_rv[k].name, g_rv[i].name);
         if (seen) continue;
         int type = g_rv[i].type, nf = 0;
         size_t n = rv_find(g_rv[i].name, &type, files, &nf, hits, 64);
         if (!first) gj_buf_putc(out, ',');
         first = 0;
         gj_buf_printf(out, "{\"id\":\"rv.%08x\",\"label\":\"", rv_id(g_rv[i].name));
         gj_buf_esc(out, g_rv[i].name);
         if (!n) {
             gj_buf_puts(out, "\",\"type\":\"info\",\"value\":\"Not in this save\",\"desc\":\"The bytes around it weren't found in this save's files.\","
                              "\"experimental\":false,\"readonly\":true}");
             continue;
         }
         size_t len;
         uint8_t *d = vf_load(files[hits[0].file], &len, NULL, NULL, NULL);
         double v = d && hits[0].off + (size_t)VF_SIZE[type] <= len ? vf_value(d + hits[0].off, type) : 0;
         free(d);
         gj_buf_printf(out, "\",\"type\":\"%s\",\"value\":", VF_FLOAT(type) ? "float" : "int");
         vf_num(out, v, type);
         static const char *const MAXS[VF_NT] = {"255", "32767", "2147483647", "9007199254740992", "3.4e38", "1.7e308", "32767", "2147483647", "3.4e38"};
         static const char *const MINS[VF_NT] = {"0", "-32768", "-2147483648", "-9007199254740992", "-3.4e38", "-1.7e308", "-32768", "-2147483648", "-3.4e38"};
         gj_buf_printf(out, ",\"min\":%s,\"max\":%s,\"step\":%s,\"desc\":\"", MINS[type], MAXS[type], VF_FLOAT(type) ? "0.01" : "1");
         char desc[400];
         snprintf(desc, sizeof desc, "%s in %s%s, %zu place%s. A backup of each file is made first.", VF_LABELS[type],
                  files[0], nf > 1 ? " and others" : "", n, n == 1 ? "" : "s");
         gj_buf_esc(out, desc);
         gj_buf_puts(out, "\",\"experimental\":true,\"readonly\":false}");
     }
     if (g_rv_n) {
         gj_buf_printf(out, "%s{\"id\":\"rv.forget\",\"label\":\"Forget a Value\",\"type\":\"enum\",\"value\":\"none\",\"options\":["
                            "{\"value\":\"none\",\"label\":\"Keep Them All\"}", first ? "" : ",");
         first = 0;
         for (int i = 0; i < g_rv_n; i++) {
             int seen = 0;
             for (int k = 0; k < i && !seen; k++) seen = !strcmp(g_rv[k].name, g_rv[i].name);
             if (seen) continue;
             gj_buf_puts(out, ",{\"value\":\"");
             gj_buf_esc(out, g_rv[i].name);
             gj_buf_puts(out, "\",\"label\":\"");
             gj_buf_esc(out, g_rv[i].name);
             gj_buf_puts(out, "\"}");
         }
         gj_buf_puts(out, "],\"desc\":\"Takes a value off this game's list. The save isn't changed.\",\"experimental\":false,\"readonly\":false},"
                          "{\"id\":\"rv.export\",\"label\":\"Copy the List to USB\",\"type\":\"bool\",\"value\":false,"
                          "\"desc\":\"Writes this game's list to FLAN-SAVES/values on the USB drive, to share it or keep it.\","
                          "\"experimental\":false,\"readonly\":false}");
     }
     if (on_usb) {
         gj_buf_printf(out, "%s{\"id\":\"rv.import\",\"label\":\"Add the List on USB\",\"type\":\"bool\",\"value\":false,"
                            "\"desc\":\"Adds the values in FLAN-SAVES/values on the USB drive to this game's list. Names already on it are kept as they are.\","
                            "\"experimental\":false,\"readonly\":false}", first ? "" : ",");
     }
     gj_buf_puts(out, "]},");
 }

 /* Remember As: the finder's places, named */
 static int rv_remember(const char *name, char *err, size_t err_sz) {
     if (!g_vf.nhits || g_vf.nhits > VF_WRITE_MAX) { snprintf(err, err_sz, "bad_request: search until %d places or fewer are left", VF_WRITE_MAX); return -1; }
     char nm[48];
     size_t l = 0;
     for (const char *c = name; *c && l < sizeof nm - 1; c++) nm[l++] = (*c == '\t' || *c == '\n' || *c == '\r') ? ' ' : *c;
     while (l && nm[l - 1] == ' ') l--;
     nm[l] = 0;
     if (!nm[0]) { snprintf(err, err_sz, "bad_value: give the value a name"); return -1; }
     const char *title = g_saves[g_mounted_idx].title_id;
     rv_load(title);
     int w = 0;
     for (int i = 0; i < g_rv_n; i++) if (strcmp(g_rv[i].name, nm)) g_rv[w++] = g_rv[i];
     g_rv_n = w;
     const size_t sz = (size_t)VF_SIZE[g_vf.type];
     int cur = -1;
     uint8_t *d = NULL;
     size_t len = 0;
     for (size_t i = 0; i < g_vf.nhits && g_rv_n < RV_MAX; i++) {
         if (g_vf.hits[i].file != cur) { free(d); cur = g_vf.hits[i].file; d = vf_load(g_vf.files[cur], &len, NULL, NULL, NULL); }
         uint32_t o = g_vf.hits[i].off;
         if (!d || o + sz > len) continue;
         rv_place *r = &g_rv[g_rv_n++];
         memset(r, 0, sizeof *r);
         r->type = g_vf.type;
         snprintf(r->file, sizeof r->file, "%s", g_vf.files[cur]);
         r->off = o;
         r->nb = (uint8_t)(o < 8 ? o : 8);
         memcpy(r->before, d + o - r->nb, r->nb);
         r->na = (uint8_t)(len - o - sz < 8 ? len - o - sz : 8);
         memcpy(r->after, d + o + sz, r->na);
         snprintf(r->name, sizeof r->name, "%s", nm);
     }
     free(d);
     if (rv_save(title) < 0) { snprintf(err, err_sz, "Couldn't write the list of values"); return -1; }
     logprintf("[Flan Saves] remembered value \"%s\" (%zu place(s)) for %s\n", nm, g_vf.nhits, title);
     return 0;
 }

 /* the rv. edits and Remember As; changed gets what was done. 0 ok, 1 none of them in the body */
 static int rv_apply(const char *body, size_t body_len, gj_buf *changed, char *err, size_t err_sz) {
     const uint8_t *t = (const uint8_t *)body;
     gj_span root, edits;
     if (gj_value(t, body_len, 0, &root) < 0 || gj_member(t, body_len, root.s, "edits", &edits) != 0 || t[edits.s] != '[') return 1;
     const char *title = g_saves[g_mounted_idx].title_id;
     size_t k = 0;
     gj_array_len(t, body_len, edits.s, &k);
     int did = 0;
     for (size_t i = 0; i < k; i++) {
         gj_span el, idv, vv;
         char id[32] = {0}, txt[200] = {0};
         if (gj_array_n(t, body_len, edits.s, i, &el) != 0 || gj_member(t, body_len, el.s, "id", &idv) != 0 ||
             gj_member(t, body_len, el.s, "value", &vv) != 0) continue;
         gj_tok_str(t, idv, id, sizeof id);
         if (strncmp(id, "rv.", 3) && strcmp(id, "finder.remember")) continue;
         if (gj_tok_is_string(t, vv)) gj_tok_str(t, vv, txt, sizeof txt);
         else { size_t l = vv.e - vv.s < sizeof txt - 1 ? vv.e - vv.s : sizeof txt - 1; memcpy(txt, body + vv.s, l); txt[l] = 0; }
         char line[300];
         if (!strcmp(id, "finder.remember")) {
             if (!txt[0]) continue;
             if (rv_remember(txt, err, err_sz) < 0) return -1;
             snprintf(line, sizeof line, "Remembered as %s", txt);
         } else if (!strcmp(id, "rv.forget")) {
             if (!strcmp(txt, "none")) continue;
             rv_load(title);
             int w = 0;
             for (int q = 0; q < g_rv_n; q++) if (strcmp(g_rv[q].name, txt)) g_rv[w++] = g_rv[q];
             g_rv_n = w;
             if (rv_save(title) < 0) { snprintf(err, err_sz, "Couldn't write the list of values"); return -1; }
             snprintf(line, sizeof line, "Forgot %s", txt);
         } else if (!strcmp(id, "rv.export")) {
             if (strcmp(txt, "true")) continue;
             int u = writable_usb();
             if (u < 0) { snprintf(err, err_sz, "Connect a USB drive Flan Saves can write to"); return -1; }
             rv_load(title);
             char dir[64], path[MAX_PATH_LEN];
             snprintf(dir, sizeof dir, "/mnt/usb%d/FLAN-SAVES", u);
             mkdir(dir, 0777);
             snprintf(dir, sizeof dir, "/mnt/usb%d/FLAN-SAVES/values", u);
             mkdir(dir, 0777);
             snprintf(path, sizeof path, "%s/%s.values.txt", dir, title);
             if (rv_write_file(path, title) < 0) { snprintf(err, err_sz, "Couldn't write %s: %s", path, strerror(errno)); return -1; }
             sync();
             snprintf(line, sizeof line, "List copied to %s", path);
         } else if (!strcmp(id, "rv.import")) {
             if (strcmp(txt, "true")) continue;
             char usb[MAX_PATH_LEN];
             if (rv_usb_file(title, usb, sizeof usb) < 0) { snprintf(err, err_sz, "No list for this game on the USB drive"); return -1; }
             rv_load(title);
             int before = g_rv_n;
             g_rv_n = rv_read(usb, g_rv, g_rv_n, RV_MAX, 1);
             if (rv_save(title) < 0) { snprintf(err, err_sz, "Couldn't write the list of values"); return -1; }
             snprintf(line, sizeof line, "%d place%s added from the USB drive", g_rv_n - before, g_rv_n - before == 1 ? "" : "s");
         } else {
             uint32_t want = (uint32_t)strtoul(id + 3, NULL, 16);
             rv_load(title);
             const char *name = NULL;
             for (int q = 0; q < g_rv_n && !name; q++) if (rv_id(g_rv[q].name) == want) name = g_rv[q].name;
             if (!name) { snprintf(err, err_sz, "That value isn't on this game's list any more"); return -1; }
             static vf_hit hits[64];
             static char files[16][256];
             int type = 0, nf = 0;
             size_t n = rv_find(name, &type, files, &nf, hits, 64);
             if (!n) { snprintf(err, err_sz, "%s isn't in this save", name); return -1; }
             double v = strtod(txt, NULL);
             if (vf_write_at(type, v, files, hits, n, err, err_sz) < 0) return -1;
             snprintf(line, sizeof line, VF_FLOAT(type) ? "%s -> %.6g" : "%s -> %.0f", name, v);
         }
         if (changed->len) gj_buf_putc(changed, ',');
         gj_buf_putc(changed, '"');
         gj_buf_esc(changed, line);
         gj_buf_putc(changed, '"');
         did++;
     }
     return did ? 0 : 1;
 }

 /* Compare With Another Save: the places found here that hold lo..hi in the other save of the game (its files read
  * with this one closed, then this one opened again) */
 static int vf_filter_other(const char *other_name, double lo, double hi, char *err, size_t err_sz) {
     const int cur = g_mounted_idx;
     const save_entry_t *s = &g_saves[cur];
     int other = -1;
     for (int i = 0; i < g_save_count && other < 0; i++)
         if (i != cur && !strcmp(g_saves[i].title_id, s->title_id) && !strcmp(g_saves[i].user_id, s->user_id) &&
             !strcmp(g_saves[i].save_name, other_name) && !g_saves[i].is_usb && !g_saves[i].is_backup) other = i;
     if (other < 0) { snprintf(err, err_sz, "The other save isn't in the list any more. Refresh the list."); return -1; }
     if (!g_vf.nhits) return 0;
     uint8_t **od = calloc((size_t)g_vf.nfiles, sizeof *od);
     size_t *ol = calloc((size_t)g_vf.nfiles, sizeof *ol);
     if (!od || !ol) { free(od); free(ol); snprintf(err, err_sz, "out_of_memory"); return -1; }
     if (unmount_save() != 0) { free(od); free(ol); snprintf(err, err_sz, "Couldn't close this save to read the other one"); return -1; }
     int rc = 0;
     if (mount_save(other) == 0) {
         for (size_t i = 0; i < g_vf.nhits; i++) {
             int f = g_vf.hits[i].file;
             if (!od[f]) od[f] = vf_load(g_vf.files[f], &ol[f], NULL, NULL, NULL);
         }
         g_mount_discard_changes = 1;
         unmount_save();
     } else { snprintf(err, err_sz, "Couldn't open the other save"); rc = -1; }
     if (mount_save(cur) != 0) { snprintf(err, err_sz, "Couldn't open this save again"); rc = -1; }
     if (rc == 0) {
         if (hi < lo) hi = lo;
         int type = g_vf.type, sz = VF_SIZE[type];
         int range = hi > lo || VF_FLOAT(type);
         if (VF_FLOAT(type) && hi == lo) { lo -= 0.005; hi += 0.005; }
         uint8_t pat[8];
         vf_encode(type, lo, pat);
         size_t w = 0;
         for (size_t i = 0; i < g_vf.nhits; i++) {
             int f = g_vf.hits[i].file;
             uint32_t o = g_vf.hits[i].off;
             if (od[f] && o + (size_t)sz <= ol[f] && vf_match(od[f] + o, type, pat, sz, range, lo, hi)) g_vf.hits[w++] = g_vf.hits[i];
         }
         g_vf.nhits = w;
         if (g_vf.nhits <= VF_WRITE_MAX * 8) vf_dedupe();
     }
     for (int f = 0; f < g_vf.nfiles; f++) free(od[f]);
     free(od);
     free(ol);
     return rc;
 }

 /* an edit for the finder itself in the body (finder.remember is a Remembered Values edit) */
 static int has_finder_edit(const char *body) {
     for (const char *p = body; (p = strstr(p, "\"finder.")); p += 8)
         if (strncmp(p, "\"finder.remember\"", 17)) return 1;
     return 0;
 }
 static int g_rv_wrote;   /* the request's Remembered Values edits were written before a later step */
 static int game_finder_impl(int apply, const char *body, size_t body_len, gj_buf *out, char *err, size_t err_sz);
 static int game_finder(int apply, const char *body, size_t body_len, gj_buf *out, char *err, size_t err_sz) {
     g_rv_wrote = 0;
     int rc = game_finder_impl(apply, body, body_len, out, err, err_sz);
     if (rc < 0 && g_rv_wrote) {
         /* the reply says what happened: the values before it are in the save */
         char *dot = strstr(err, " The save is as it was.");
         if (dot) *dot = 0;
         size_t l = strlen(err);
         snprintf(err + l, err_sz - l, " The changes asked for before it were already written.");
     }
     return rc;
 }
 static int game_finder_impl(int apply, const char *body, size_t body_len, gj_buf *out, char *err, size_t err_sz) {
     int same = !strcmp(g_vf.save, g_saves[g_mounted_idx].path) && g_vf.searches;
     /* Remembered Values (and Remember As) first, then Save Data's edits, then the finder's search */
     gj_buf rvc;
     gj_buf_init(&rvc);
     if (apply && (strstr(body, "\"rv.") || strstr(body, "\"finder.remember\""))) {
         if (rv_apply(body, body_len, &rvc, err, err_sz) < 0) { g_rv_wrote = rvc.len > 0; gj_buf_free(&rvc); return -1; }
         g_rv_wrote = rvc.len > 0;
     }
     if (apply && strstr(body, "\"u.")) {
         gj_buf changed;
         gj_buf_init(&changed);
         if (rvc.len) gj_buf_put(&changed, rvc.data, rvc.len);
         gj_buf_free(&rvc);
         int ne = 0;
         int rc = universal_apply(body, body_len, &changed, &ne, err, err_sz);
         if (rc != 0 || !has_finder_edit(body)) {
             if (rc == 0) {
                 gj_buf_puts(out, "{\"ok\":true,\"snapshot\":null,\"changed\":[");
                 if (changed.len) gj_buf_put(out, changed.data, changed.len);
                 gj_buf_puts(out, "]}");
             }
             gj_buf_free(&changed);
             return rc;
         }
         /* the finder's edits in the same request come next; what changed so far is reported with them */
         g_rv_wrote = 1;
         rvc = changed;
     }
     if (apply) {
         /* {"confirm":true,"edits":[{"id","old","value"}]} */
         const uint8_t *t = (const uint8_t *)body;
         gj_span root, edits;
         if (gj_value(t, body_len, 0, &root) < 0 || gj_member(t, body_len, root.s, "edits", &edits) != 0 || t[edits.s] != '[') {
             snprintf(err, err_sz, "bad_request");
             return -1;
         }
         int type = same ? g_vf.type : VF_I32, have_find = 0, have_again = 0, have_write = 0, have_unknown = 0, how = -1;
         int have_type = 0, have_find_to = 0, have_again_to = 0, have_other_value = 0;
         double find = 0, again = 0, wv = 0, find_to = 0, again_to = 0, other_value = 0;
         char other[200] = "";
         size_t k = 0;
         gj_array_len(t, body_len, edits.s, &k);
         for (size_t i = 0; i < k; i++) {
             gj_span el, idv, vv;
             char id[32] = {0}, txt[200] = {0};
             if (gj_array_n(t, body_len, edits.s, i, &el) != 0 || gj_member(t, body_len, el.s, "id", &idv) != 0 ||
                 gj_member(t, body_len, el.s, "value", &vv) != 0) continue;
             gj_tok_str(t, idv, id, sizeof(id));
             if (gj_tok_is_string(t, vv)) gj_tok_str(t, vv, txt, sizeof(txt));
             else { size_t l = vv.e - vv.s < sizeof(txt) - 1 ? vv.e - vv.s : sizeof(txt) - 1; memcpy(txt, body + vv.s, l); txt[l] = 0; }
             double x = strtod(txt, NULL);
             if (!strcmp(id, "finder.type")) { have_type = 1; for (int q = 0; q < VF_NT; q++) if (!strcmp(txt, VF_TYPES[q])) type = q; }
             else if (!strcmp(id, "finder.find")) { have_find = 1; find = x; }
             else if (!strcmp(id, "finder.find_to")) { have_find_to = 1; find_to = x; }
             else if (!strcmp(id, "finder.again_to")) { have_again_to = 1; again_to = x; }
             else if (!strcmp(id, "finder.other")) { if (strcmp(txt, "none")) snprintf(other, sizeof other, "%s", txt); }
             else if (!strcmp(id, "finder.other_value")) { have_other_value = 1; other_value = x; }
             else if (!strcmp(id, "finder.again")) { have_again = 1; again = x; }
             else if (!strcmp(id, "finder.write")) { have_write = 1; wv = x; }
             else if (!strcmp(id, "finder.unknown")) have_unknown = !strcmp(txt, "true");
             else if (!strcmp(id, "finder.compare")) {
                 static const char *const HOW[4] = {"up", "down", "changed", "same"};
                 for (int q = 0; q < 4; q++) if (!strcmp(txt, HOW[q])) how = q;
             }
         }
         int any = have_type || have_find || have_again || have_write || have_unknown || how >= 0 || have_find_to ||
                   have_again_to || other[0] || have_other_value;
         if (have_other_value && !other[0] && !have_find && !have_again) {
             gj_buf_free(&rvc);
             snprintf(err, err_sz, "bad_request: choose the other save in Compare With Another Save too");
             return -1;
         }
         if (!any) {
             /* only Remembered Values edits */
             gj_buf_puts(out, "{\"ok\":true,\"snapshot\":null,\"changed\":[");
             if (rvc.len) gj_buf_put(out, rvc.data, rvc.len);
             gj_buf_puts(out, "]}");
             gj_buf_free(&rvc);
             return 0;
         }
         int rc;
         const char *what;
         if (have_write) { rc = vf_write(wv, err, err_sz); what = "written"; }
         else if (how >= 0 && same && g_vf.unknown && type == g_vf.type) { rc = vf_compare(how, err, err_sz); what = "left"; }
         else if (have_unknown) { vf_start_unknown(type); rc = 0; what = "noted"; }
         else if ((have_again || have_again_to) && same && type == g_vf.type) {
             double a = have_again ? again : g_vf.last;
             rc = vf_search(0, type, a, have_again_to ? again_to : a, err, err_sz);
             what = "found";
         } else if (other[0] && same && !have_find && !have_find_to && type == g_vf.type) {
             rc = 0;                                  /* only the other save's value given: the places found so far */
             what = "found";
         } else {
             double f = have_find ? find : have_again ? again : 0;
             rc = vf_search(1, type, f, have_find_to ? find_to : f, err, err_sz);
             what = "found";
         }
         if (rc == 0 && other[0] && !have_write && how < 0 && !have_unknown) {
             rc = vf_filter_other(other, other_value, other_value, err, err_sz);
             what = "found in both saves";
         }
         if (rc < 0) { gj_buf_free(&rvc); return -1; }
         size_t places = g_vf.all ? g_vf.nall : g_vf.nhits;
         gj_buf_puts(out, "{\"ok\":true,\"snapshot\":null,\"changed\":[");
         if (rvc.len) { gj_buf_put(out, rvc.data, rvc.len); gj_buf_putc(out, ','); }
         gj_buf_printf(out, "\"%zu place%s %s\"]}", places, places == 1 ? "" : "s", what);
         gj_buf_free(&rvc);
         return 0;
     }
     gj_buf_free(&rvc);
     int type = same ? g_vf.type : VF_I32;
     char game[128], stitle[128], sdetail[256];
     save_identity(game, sizeof(game), stitle, sizeof(stitle), sdetail, sizeof(sdetail));
     gj_buf_puts(out, "{\"ok\":true,\"game\":\"universal\",\"title\":\"");
     gj_buf_esc(out, game[0] ? game : "Save Editor");
     gj_buf_puts(out, "\",\"file\":\"save\",\"groups\":[");
     gj_buf about, lists;
     gj_buf_init(&about);
     gj_buf_init(&lists);
     int nfields = 0;
     {
         /* the universal editor: what the save's files hold, as friendly groups, and what each file is */
         rd_file uf[UV_FILES];
         size_t nuf = uv_read_files(uf, UV_FILES);
         gj_buf groups;
         gj_buf_init(&groups);
         char e2[160];
         uv_meta meta = {game, g_saves[g_mounted_idx].title_id, g_saves[g_mounted_idx].is_ps4 ? "PS4" : "PS5",
                         g_saves[g_mounted_idx].save_name, stitle, sdetail, NULL, 0, NULL};
         /* an Unreal save names the game's items: the game's own list of them, read once from its files */
         int unreal = 0;
         for (size_t i = 0; i < nuf && !unreal; i++) unreal = uf[i].len > 4 && !memcmp(uf[i].data, "GVAS", 4);
         const char *tid = g_saves[g_mounted_idx].title_id;
         char **cat = NULL;
         int ncat = -1, cst = CAT_UNSET;
         char note[260] = "";
         if (unreal && cat_tid_ok(tid)) {
             cst = cat_state(tid);
             if (cst == CAT_UNSET || cst == CAT_WANT) cst = cat_ask(tid, 0);
             if (cst == CAT_READY) ncat = cat_load(tid, &cat);
             /* as package paths ("/Game/X/Name"): Ready or Not's list holds whole object paths ("...Name.Name_C") */
             if (ncat > 0) {
                 int w = 0;
                 for (int i = 0; i < ncat; i++) {
                     char *sl = strrchr(cat[i], '/'), *dot = sl ? strchr(sl, '.') : NULL;
                     if (dot) *dot = 0;
                 }
                 qsort(cat, (size_t)ncat, sizeof *cat, cmp_cat);
                 for (int i = 0; i < ncat; i++) {
                     if (w && !strcmp(cat[i], cat[w - 1])) { free(cat[i]); continue; }
                     cat[w++] = cat[i];
                 }
                 ncat = w;
             }
             if (ncat > 0) {
                 char c1[24];
                 snprintf(c1, sizeof c1, "%d", ncat);
                 snprintf(note, sizeof note, "%s items, read once from the game's own files", c1);
             } else if (cst == CAT_NONE) {
                 char why[200];
                 cat_why(tid, why, sizeof why);
                 snprintf(note, sizeof note, "%s Items this save names are offered instead.", why[0] ? why : "The game's files had no list.");
             } else snprintf(note, sizeof note, "Read once the next time the game runs (start it, then open this save again)");
             meta.assets = (const char *const *)cat;
             meta.nassets = ncat > 0 ? (size_t)ncat : 0;
             meta.catalog_note = note;
         }
         if (uv_inspect_lists(uf, nuf, &meta, &groups, &about, &lists, &nfields, e2, sizeof e2) == 0) {
             /* after a read: "Read the Game's List Again" in About This Save */
             if (unreal && (cst == CAT_READY || cst == CAT_NONE) && about.len > 2 && !memcmp(about.data + about.len - 2, "]}", 2)) {
                 about.len -= 2;
                 gj_buf_puts(&about, ",{\"id\":\"catalog.reread\",\"label\":\"Read the Game's List Again\",\"type\":\"bool\",\"value\":false,"
                                     "\"desc\":\"After a game update: the next time the game runs, its files are read once more for the item choices.\","
                                     "\"experimental\":false,\"readonly\":false}]}");
             }
             if (!nfields && about.len) { gj_buf_put(out, about.data, about.len); gj_buf_putc(out, ','); about.len = 0; }
             if (nfields && groups.len) { gj_buf_put(out, groups.data, groups.len); gj_buf_putc(out, ','); }
         }
         if (cat) ue_catalog_free(cat, ncat);
         gj_buf_free(&groups);
         for (size_t i = 0; i < nuf; i++) { free((void *)uf[i].key); free(uf[i].data); }
     }
     rv_group(out);
     gj_buf_puts(out, "{\"name\":\"Find a Value\",\"fields\":[");
     gj_buf_printf(out, "{\"id\":\"finder.type\",\"label\":\"Kind of Number\",\"type\":\"enum\",\"value\":\"%s\",\"options\":[", VF_TYPES[type]);
     for (int q = 0; q < VF_NT; q++) gj_buf_printf(out, "%s{\"value\":\"%s\",\"label\":\"%s\"}", q ? "," : "", VF_TYPES[q], VF_LABELS[q]);
     gj_buf_puts(out, "],\"desc\":\"Most counters, money and stats are whole numbers. Changing this starts a new search.\",\"experimental\":false,\"readonly\":false},");
     const char *num_type = VF_FLOAT(type) ? "float" : "int";
     const char *step = VF_FLOAT(type) ? "0.01" : "1";
     gj_buf_printf(out, "{\"id\":\"finder.find\",\"label\":\"Search For\",\"type\":\"%s\",\"value\":", num_type);
     vf_num(out, same ? g_vf.last : 0, type);
     gj_buf_printf(out, ",\"min\":-2147483648,\"max\":4294967295,\"step\":%s,\"desc\":\"Enter the value the game shows now, then press Save to search this save for it.\",\"experimental\":false,\"readonly\":false}", step);
     gj_buf_printf(out, ",{\"id\":\"finder.find_to\",\"label\":\"Up To\",\"type\":\"%s\",\"value\":", num_type);
     vf_num(out, same ? g_vf.last : 0, type);
     gj_buf_printf(out, ",\"min\":-2147483648,\"max\":4294967295,\"step\":%s,\"desc\":\"To search for anything between two numbers (a value the game rounds or shows as a bar), enter the higher one here. Left at or below Search For, only that number is searched for.\",\"experimental\":false,\"readonly\":false}", step);
     {
         /* the other saves of this game, to search for a value that differs between two saves */
         const save_entry_t *ms = &g_saves[g_mounted_idx];
         int others = 0;
         for (int i = 0; i < g_save_count; i++)
             others += i != g_mounted_idx && !strcmp(g_saves[i].title_id, ms->title_id) && !strcmp(g_saves[i].user_id, ms->user_id) &&
                       !g_saves[i].is_usb && !g_saves[i].is_backup;
         if (others) {
             gj_buf_puts(out, ",{\"id\":\"finder.other\",\"label\":\"Compare With Another Save\",\"type\":\"enum\",\"value\":\"none\",\"options\":["
                              "{\"value\":\"none\",\"label\":\"No Other Save\"}");
             for (int i = 0; i < g_save_count; i++) {
                 if (i == g_mounted_idx || strcmp(g_saves[i].title_id, ms->title_id) || strcmp(g_saves[i].user_id, ms->user_id) ||
                     g_saves[i].is_usb || g_saves[i].is_backup) continue;
                 const char *nm = g_saves[i].save_name;
                 if (!strncmp(nm, "sdimg_", 6)) nm += 6;
                 char label[48];
                 snprintf(label, sizeof label, "%s", nm);
                 gj_buf_puts(out, ",{\"value\":\"");
                 gj_buf_esc(out, g_saves[i].save_name);
                 gj_buf_puts(out, "\",\"label\":\"");
                 gj_buf_esc(out, label);
                 gj_buf_puts(out, "\"}");
             }
             gj_buf_puts(out, "],\"desc\":\"When another save of this game holds a different number for the same thing, choose it and enter its number below: only the places holding both numbers stay.\",\"experimental\":false,\"readonly\":false}");
             gj_buf_printf(out, ",{\"id\":\"finder.other_value\",\"label\":\"Its Value in That Save\",\"type\":\"%s\",\"value\":0,"
                                "\"min\":-2147483648,\"max\":4294967295,\"step\":%s,\"desc\":\"The number the game shows for it in the other save.\",\"experimental\":false,\"readonly\":false}",
                           num_type, step);
         }
     }
     gj_buf_puts(out, ",{\"id\":\"finder.unknown\",\"label\":\"Search Without a Number\",\"type\":\"bool\",\"value\":false,"
                      "\"desc\":\"For a value the game doesn't show as a number, like a health bar. Turn this on and press Save to note every value now. After it changes in the game, say how it changed.\","
                      "\"experimental\":false,\"readonly\":false}");
     if (same && g_vf.unknown && (g_vf.all || g_vf.nhits)) {
         gj_buf_puts(out, ",{\"id\":\"finder.compare\",\"label\":\"Since the Last Search\",\"type\":\"enum\",\"value\":\"pick\",\"options\":["
                          "{\"value\":\"pick\",\"label\":\"Choose How It Changed\"},{\"value\":\"up\",\"label\":\"It Went Up\"},"
                          "{\"value\":\"down\",\"label\":\"It Went Down\"},{\"value\":\"changed\",\"label\":\"It Changed\"}");
         if (!g_vf.all) gj_buf_puts(out, ",{\"value\":\"same\",\"label\":\"It Stayed the Same\"}");
         gj_buf_puts(out, "],\"desc\":\"Change the value in the game and save there, then come back, pick how it changed and press Save.\",\"experimental\":false,\"readonly\":false}");
     }
     if (same) {
         const size_t places = g_vf.all ? g_vf.nall : g_vf.nhits;
         gj_buf_printf(out, ",{\"id\":\"finder.found\",\"label\":\"Places Found\",\"type\":\"info\",\"value\":\"%zu%s\",\"desc\":\"%s\",\"experimental\":false,\"readonly\":true}",
                       places, g_vf.capped ? "+" : "",
                       g_vf.all ? "Every value is noted. Change it in the game, save there, then say how it changed." :
                       g_vf.nhits > VF_WRITE_MAX ? "Too many to change yet. Change the value in the game, save there, then search again." :
                       g_vf.nhits ? "Few enough to change." : "Nothing matched. Check the number and its kind, then search again.");
         double now = g_vf.last;
         if (g_vf.nhits && g_vf.nhits <= VF_WRITE_MAX) {
             /* what those places hold now */
             char vals[256] = "";
             size_t vl = 0;
             int cur = -1;
             uint8_t *d = NULL;
             size_t len = 0;
             for (size_t i = 0; i < g_vf.nhits && vl < sizeof(vals) - 32; i++) {
                 if (g_vf.hits[i].file != cur) { free(d); cur = g_vf.hits[i].file; d = vf_load(g_vf.files[cur], &len, NULL, NULL, NULL); }
                 if (!d || g_vf.hits[i].off + (size_t)VF_SIZE[type] > len) continue;
                 double x = vf_value(d + g_vf.hits[i].off, type);
                 if (!i) now = x;
                 vl += (size_t)snprintf(vals + vl, sizeof(vals) - vl, VF_FLOAT(type) ? "%s%.6g" : "%s%.0f", vl ? ", " : "", x);
             }
             free(d);
             if (vl) {
                 gj_buf_puts(out, ",{\"id\":\"finder.now\",\"label\":\"Values There Now\",\"type\":\"info\",\"value\":\"");
                 gj_buf_esc(out, vals);
                 gj_buf_puts(out, "\",\"desc\":\"What each place found holds in the save.\",\"experimental\":false,\"readonly\":true}");
             }
         }
         if (g_vf.nhits) {
             gj_buf_printf(out, ",{\"id\":\"finder.again\",\"label\":\"Search Again For\",\"type\":\"%s\",\"value\":", num_type);
             vf_num(out, g_vf.last, type);
             gj_buf_printf(out, ",\"min\":-2147483648,\"max\":4294967295,\"step\":%s,\"desc\":\"After the value changes in the game, enter the new one: only the places that changed to it stay.\",\"experimental\":false,\"readonly\":false}", step);
             gj_buf_printf(out, ",{\"id\":\"finder.again_to\",\"label\":\"Again, Up To\",\"type\":\"%s\",\"value\":", num_type);
             vf_num(out, g_vf.last, type);
             gj_buf_printf(out, ",\"min\":-2147483648,\"max\":4294967295,\"step\":%s,\"desc\":\"For a range: the higher number. Left at or below Search Again For, only that number is searched for.\",\"experimental\":false,\"readonly\":false}", step);
         }
         if (g_vf.nhits && g_vf.nhits <= VF_WRITE_MAX) {
             gj_buf_printf(out, ",{\"id\":\"finder.write\",\"label\":\"Change It To\",\"type\":\"%s\",\"value\":", num_type);
             vf_num(out, now, type);
             gj_buf_printf(out, ",\"min\":-2147483648,\"max\":4294967295,\"step\":%s,\"desc\":\"Writes the new value in all %zu place%s. A backup of each file is made first.\",\"experimental\":true,\"readonly\":false}",
                           step, g_vf.nhits, g_vf.nhits == 1 ? "" : "s");
             gj_buf_puts(out, ",{\"id\":\"finder.remember\",\"label\":\"Remember It As\",\"type\":\"string\",\"value\":\"\",\"maxLength\":40,"
                              "\"desc\":\"Give it a name, like Money. It then shows in Remembered Values in every save of this game, to see and change it without searching again.\","
                              "\"experimental\":false,\"readonly\":false}");
         }
     }
     gj_buf_puts(out, "]}");
     if (about.len) { gj_buf_putc(out, ','); gj_buf_put(out, about.data, about.len); }
     gj_buf_free(&about);
     gj_buf_puts(out, "],\"notes\":[\"Values are read from the save's own files and changed exactly where they are, each file read back after it is written, with a backup of each first. Experimental: a game may check its save and refuse it.\",\"Save Data lists every value of every file.\"],\"lists\":{");
     if (lists.len) gj_buf_put(out, lists.data, lists.len);
     gj_buf_free(&lists);
     gj_buf_puts(out, "},\"problem\":null}");
     (void)err; (void)err_sz;
     return 0;
 }

 /* Armored Core VI: the save's userdata files, the game's data and the system data found by what they hold (an empty
  * slot is zeros, the regulation file is compressed). 1 when there is none: the universal editor takes the save. */
 static int game_ac6(int apply, const char *body, size_t body_len, gj_buf *out, char *err, size_t err_sz) {
     DIR *dir = opendir(g_mount_point);
     if (!dir) { snprintf(err, err_sz, "Couldn't read this save"); return -1; }
     char names[24][64];
     int nn = 0;
     struct dirent *de;
     while ((de = readdir(dir)) != NULL && nn < 24) {
         if (strncmp(de->d_name, "userdata", 8) || strlen(de->d_name) >= sizeof names[0]) continue;
         snprintf(names[nn++], sizeof names[0], "%s", de->d_name);
     }
     closedir(dir);
     qsort(names, (size_t)nn, sizeof names[0], (int (*)(const void *, const void *))strcmp);
     rd_file game = {0}, sys = {0};
     char gpath[MAX_PATH_LEN] = "", spath[MAX_PATH_LEN] = "";
     for (int i = 0; i < nn && (!game.data || !sys.data); i++) {
         char path[MAX_PATH_LEN];
         snprintf(path, sizeof(path), "%s/%s", g_mount_point, names[i]);
         char head[16] = {0};
         FILE *f = fopen(path, "rb");
         if (!f) continue;
         size_t got = fread(head, 1, sizeof head, f);
         fclose(f);
         if (got < 16 || memcmp(head, "---- begin ----", 16)) continue;
         size_t len;
         uint8_t *d = game_read_file(path, &len);
         if (!d) continue;
         if (!game.data && ac6_is_game_file(d, len)) { game.key = strdup(names[i]); game.data = d; game.len = len; snprintf(gpath, sizeof gpath, "%s", path); }
         else if (!sys.data && ac6_is_system_file(d, len)) { sys.key = strdup(names[i]); sys.data = d; sys.len = len; snprintf(spath, sizeof spath, "%s", path); }
         else free(d);
     }
     if (!game.data) { free((void *)sys.key); free(sys.data); return 1; }
     int rc;
     if (!apply) rc = ac6_inspect_json(&game, sys.data ? &sys : NULL, out, err, err_sz);
     else {
         rd_file go, so;
         rc = ac6_apply_json(&game, sys.data ? &sys : NULL, body, body_len, &go, &so, out, err, err_sz);
         const char *tid = g_saves[g_mounted_idx].title_id;
         struct { rd_file *nw, *orig; const char *path; } W[2] = {{&go, &game, gpath}, {&so, &sys, spath}};
         for (int k = 0; rc == 0 && k < 2; k++) {
             if (!W[k].nw->data) continue;
             game_backup(tid, g_saves[g_mounted_idx].save_name, W[k].orig->key, W[k].orig->data, W[k].orig->len);
             if (game_write_checked(W[k].path, W[k].nw->data, W[k].nw->len, W[k].orig->data, W[k].orig->len) < 0) {
                 int undone = 1;   /* the file written before it is put back too */
                 for (int j = 0; j < k; j++)
                     if (W[j].nw->data) undone &= game_write_checked(W[j].path, W[j].orig->data, W[j].orig->len, W[j].nw->data, W[j].nw->len) == 0;
                 snprintf(err, err_sz, undone ? "Couldn't write %s. The save is as it was." :
                          "Couldn't write %s, and the file written before it couldn't be put back. Use Restore a Backup.", W[k].orig->key);
                 rc = -1;
             }
         }
         if (rc == 0) logprintf("[Flan Saves] Armored Core VI apply: %s%s%s written\n", go.data ? go.key : "", go.data && so.data ? ", " : "", so.data ? so.key : "");
         free((void *)go.key); free(go.data);
         free((void *)so.key); free(so.data);
     }
     free((void *)game.key); free(game.data);
     free((void *)sys.key); free(sys.data);
     return rc;
 }

 /* Dragon's Dogma 2: the mounted save's first .bin file (data000.bin, data001Slot.bin, ...), as the Swift app picks */
 static int game_dd2(int apply, const char *body, size_t body_len, gj_buf *out, char *err, size_t err_sz) {
     DIR *dir = opendir(g_mount_point);
     if (!dir) { snprintf(err, err_sz, "Couldn't read this save"); return -1; }
     char name[256] = {0};
     struct dirent *de;
     while ((de = readdir(dir)) != NULL) {
         size_t l = strlen(de->d_name);
         if (l < 5 || strcasecmp(de->d_name + l - 4, ".bin")) continue;
         if (!name[0] || strcmp(de->d_name, name) < 0) snprintf(name, sizeof(name), "%s", de->d_name);
     }
     closedir(dir);
     if (!name[0]) { snprintf(err, err_sz, "This save has no Dragon's Dogma 2 file to open"); return -1; }
     char path[MAX_PATH_LEN];
     snprintf(path, sizeof(path), "%s/%s", g_mount_point, name);
     size_t len;
     uint8_t *d = game_read_file(path, &len);
     if (!d) { snprintf(err, err_sz, "Couldn't read %s", name); return -1; }
     rd_file f = {name, d, len};
     int rc;
     if (!apply) {
         rc = dd2_inspect_json(&f, name, out, err, err_sz);
     } else {
         rd_file o;
         rc = dd2_apply_json(&f, body, body_len, &o, out, err, err_sz);
         if (rc == 0) {
             game_backup(g_saves[g_mounted_idx].title_id, g_saves[g_mounted_idx].save_name, name, d, len);
             if (game_write_checked(path, o.data, o.len, d, len) < 0) { snprintf(err, err_sz, "Couldn't write %s (left as it was)", name); rc = -1; }
             else logprintf("[Flan Saves] Dragon's Dogma 2 apply: %s written (%zu bytes)\n", name, o.len);
             free((void *)o.key);
             free(o.data);
         }
     }
     free(d);
     return rc;
 }

 /* the inside of a JSON reply's array, without its brackets (empty when it has none) */
 static void reply_array(const gj_buf *b, const char *key, const char **p, size_t *n) {
     const uint8_t *t = (const uint8_t *)b->data;
     gj_span root, v;
     *p = "";
     *n = 0;
     if (!t || gj_value(t, b->len, 0, &root) < 0 || gj_member(t, b->len, root.s, key, &v) != 0 || t[v.s] != '[') return;
     *p = b->data + v.s + 1;
     *n = v.e - v.s - 2;
 }

 /* Ghost of Yotei: the save's one file, dis.dat (memory.dat in the newest autosave). Its editor's groups come before the
  * universal editor's, so Find a Value stays at hand. 1 when it isn't a save the editor reads: the universal editor takes it. */
 static int game_yotei(int apply, const char *body, size_t body_len, gj_buf *out, char *err, size_t err_sz) {
     static const char *const NAMES[] = {"dis.dat", "memory.dat"};
     char path[MAX_PATH_LEN];
     const char *name = NULL;
     uint8_t *d = NULL;
     size_t len = 0;
     for (size_t i = 0; i < 2 && !d; i++) {
         name = NAMES[i];
         snprintf(path, sizeof(path), "%s/%s", g_mount_point, name);
         d = game_read_file(path, &len);
         if (d && !yotei_is_save(d, len)) { free(d); d = NULL; }
     }
     if (!d) return 1;
     rd_file f = {name, d, len};
     gj_buf own, uni, mine, rest;
     gj_buf_init(&own); gj_buf_init(&uni); gj_buf_init(&mine); gj_buf_init(&rest);
     const char *a, *b;
     size_t an, bn, n_mine = 0, n_rest = 0;
     int rc;
     if (!apply) {
         rc = yotei_inspect_json(&f, &own, err, err_sz);
         if (rc == 0) rc = game_finder(0, NULL, 0, &uni, err, err_sz);
         if (rc == 0) {
             reply_array(&own, "groups", &a, &an);
             reply_array(&uni, "groups", &b, &bn);
             if (bn) {
                 size_t at = (size_t)(b - uni.data);
                 gj_buf_put(out, uni.data, at);
                 gj_buf_put(out, a, an);
                 if (an) gj_buf_putc(out, ',');
                 gj_buf_put(out, b, uni.len - at);
             } else gj_buf_put(out, own.data, own.len);
         }
     } else {
         rc = rd_split_edits(body, body_len, "yotei.", &mine, &n_mine, &rest, &n_rest, err, err_sz);
         if (rc == 0 && n_mine) {
             rd_file o;
             rc = yotei_apply_json(&f, mine.data, mine.len, &o, &own, err, err_sz);
             if (rc == 0) {
                 game_backup(g_saves[g_mounted_idx].title_id, g_saves[g_mounted_idx].save_name, name, d, len);
                 if (game_write_checked(path, o.data, o.len, d, len) < 0) { snprintf(err, err_sz, "Couldn't write %s (left as it was)", name); rc = -1; }
                 else logprintf("[Flan Saves] Ghost of Yotei apply: %s written\n", name);
             }
             free((void *)o.key);
             free(o.data);
         }
         if (rc == 0 && (n_rest || !n_mine)) {
             rc = game_finder(1, rest.data, rest.len, &uni, err, err_sz);
             if (rc < 0 && n_mine && !strstr(err, "already written")) {
                 char *dot = strstr(err, " The save is as it was.");
                 if (dot) *dot = 0;
                 size_t l = strlen(err);
                 snprintf(err + l, err_sz - l, " The changes asked for before it were already written.");
             }
         }
         if (rc == 0) {
             reply_array(&own, "changed", &a, &an);
             reply_array(&uni, "changed", &b, &bn);
             gj_buf_puts(out, "{\"ok\":true,\"snapshot\":null,\"changed\":[");
             gj_buf_put(out, a, an);
             if (an && bn) gj_buf_putc(out, ',');
             gj_buf_put(out, b, bn);
             gj_buf_puts(out, "]}");
         }
     }
     gj_buf_free(&own); gj_buf_free(&uni); gj_buf_free(&mine); gj_buf_free(&rest);
     free(d);
     return rc;
 }

 static void handle_request_inner(int sock, char *iobuf, char *req, int n) {

     char method[8] = {0}, url[2048] = {0};
     sscanf(req, "%7s %2047s", method, url);

     /* Handle Expect: 100-continue for large uploads */
     if (strcasestr(req, "Expect: 100-continue"))
         send(sock, "HTTP/1.1 100 Continue\r\n\r\n", 25, 0);

     /* CORS preflight */
     if (strcmp(method, "OPTIONS") == 0) {
         http_send(sock, "204 No Content", "text/plain", NULL, 0);
         return;
     }

     /* ── GTA VI in-place editor API (native app backend) ────────── */
     if (strcmp(method, "GET") == 0 && strcmp(url, "/api/gta6/status") == 0) {
         char tid[32] = {0}, sname[256] = {0};
         if (g_mounted && g_mounted_idx >= 0 && g_mounted_idx < g_save_count) {
             snprintf(tid, sizeof(tid), "%s", g_saves[g_mounted_idx].title_id);
             snprintf(sname, sizeof(sname), "%s", g_saves[g_mounted_idx].save_name);
         }
         char *json = NULL, err[256] = {0};
         if (gta6_status_json(tid, sname, g_mounted, &json, err, sizeof(err)) < 0) gta6_send_error(sock, err);
         else { http_json(sock, json); free(json); }
         return;
     }
     if (strcmp(method, "GET") == 0 && strncmp(url, "/api/gta6/", 10) == 0) {
         char tid[32], sname[256];
         if (gta6_cur(tid, sizeof(tid), sname, sizeof(sname)) < 0) {
             gta6_send_error(sock, "No GTA VI save is mounted (mount a PPSA01547, PPSA29660 or PPSA38500 save first)");
             return;
         }
         char file[64] = {0}, base[96] = {0}, qual[96] = {0}, owner[32] = {0};
         char *p;
         if ((p = strstr(url, "file=")) != NULL) url_param_decode(p + 5, file, sizeof(file));
         if ((p = strstr(url, "base=")) != NULL) url_param_decode(p + 5, base, sizeof(base));
         if ((p = strstr(url, "qualifier=")) != NULL) url_param_decode(p + 10, qual, sizeof(qual));
         if ((p = strstr(url, "owner=")) != NULL) url_param_decode(p + 6, owner, sizeof(owner));
         char *json = NULL, err[256] = {0};
         int rc = -1;
         if (strcmp(url, "/api/gta6/inspect") == 0 || strncmp(url, "/api/gta6/inspect?", 18) == 0) {
             rc = gta6_inspect_json(g_mount_point, file, tid, sname, &json, err, sizeof(err));
         } else if (strcmp(url, "/api/gta6/snapshots") == 0 || strncmp(url, "/api/gta6/snapshots?", 20) == 0) {
             rc = gta6_snapshots_json(GTA6_SNAPSHOT_BASE, sname, &json, err, sizeof(err));
         } else if (strcmp(url, "/api/gta6/raw") == 0 || strncmp(url, "/api/gta6/raw?", 14) == 0) {
             char section[16] = {0}, rpath[1024] = {0}, roff[16] = {0};
             if ((p = strstr(url, "section=")) != NULL) url_param_decode(p + 8, section, sizeof(section));
             if ((p = strstr(url, "path=")) != NULL) url_param_decode(p + 5, rpath, sizeof(rpath));
             if ((p = strstr(url, "offset=")) != NULL) url_param_decode(p + 7, roff, sizeof(roff));
             rc = gta6_raw_json(g_mount_point, file, section, rpath[0] ? rpath : NULL, (size_t)strtoul(roff, NULL, 10), &json, err, sizeof(err));
         } else if (strcmp(url, "/api/gta6/named_stats") == 0 || strncmp(url, "/api/gta6/named_stats?", 22) == 0) {
             rc = gta6_named_stats_json(g_mount_point, file, &json, err, sizeof(err));
         } else if (strcmp(url, "/api/gta6/stat") == 0 || strncmp(url, "/api/gta6/stat?", 15) == 0) {
             if (!base[0]) { snprintf(err, sizeof(err), "bad_request: base is required"); rc = -1; }
             else rc = gta6_stat_json(g_mount_point, file, base, qual[0] ? qual : "0", owner[0] ? owner : "story000", &json, err, sizeof(err));
         } else {
             gta6_send_error(sock, "Unknown GTA VI API route");
             return;
         }
         if (rc < 0) gta6_send_error(sock, err);
         else { http_json(sock, json); free(json); }
         return;
     }
     if (strcmp(method, "POST") == 0 && strncmp(url, "/api/gta6/", 10) == 0) {
         char tid[32], sname[256];
         if (gta6_cur(tid, sizeof(tid), sname, sizeof(sname)) < 0) {
             gta6_send_error(sock, "No GTA VI save is mounted (mount a PPSA01547, PPSA29660 or PPSA38500 save first)");
             return;
         }
         if (g_ed_buf) {
             gta6_send_error(sock, "Close the open file editor before using the GTA VI editor");
             return;
         }
         int is_apply = !strcmp(url, "/api/gta6/apply") || strncmp(url, "/api/gta6/apply?", 16) == 0;
         int is_snap = !strcmp(url, "/api/gta6/snapshot") || strncmp(url, "/api/gta6/snapshot?", 19) == 0;
         int is_restore = !strcmp(url, "/api/gta6/restore") || strncmp(url, "/api/gta6/restore?", 18) == 0;
         if (!is_apply && !is_snap && !is_restore) { gta6_send_error(sock, "Unknown GTA VI API route"); return; }
         char *body = NULL;
         size_t body_len = 0;
         char err[256] = {0};
         if (gta6_read_body(sock, req, n, 256 * 1024, &body, &body_len, err, sizeof(err)) == 0) req_body(body, body_len);
         else {
             gta6_send_error(sock, err);
             return;
         }
         if ((is_apply || is_restore) && mounted_refused(sock, url)) { free(body); return; }
         char *json = NULL;
         int rc;
         if (is_apply) {
             rc = gta6_apply_json(g_mount_point, tid, GTA6_SNAPSHOT_BASE, sname, body, &json, err, sizeof(err));
             if (rc == 0) logprintf("[Flan Saves] GTA6 apply on %s: %s\n", sname, json);
         } else if (is_snap) {
             rc = gta6_snapshot_json(g_mount_point, GTA6_SNAPSHOT_BASE, sname, body, &json, err, sizeof(err));
             if (rc == 0) logprintf("[Flan Saves] GTA6 snapshot on %s: %s\n", sname, json);
         } else {
             rc = gta6_restore_json(g_mount_point, GTA6_SNAPSHOT_BASE, sname, body, &json, err, sizeof(err));
             if (rc == 0) logprintf("[Flan Saves] GTA6 restore on %s: %s\n", sname, json);
         }
         free(body);
         if (rc < 0) gta6_send_error(sock, err);
         else { http_json(sock, json); free(json); }
         return;
     }

     /* ── The Save Data browser for every game but GTA VI (it has its own): the mounted save's files, every value ── */
     if (strcmp(method, "GET") == 0 && (strcmp(url, "/api/game/raw") == 0 || strncmp(url, "/api/game/raw?", 14) == 0)) {
         if (!g_mounted || g_mounted_idx < 0 || g_mounted_idx >= g_save_count) { gta6_send_error(sock, "No save is mounted"); return; }
         if (gta6_title_supported(g_saves[g_mounted_idx].title_id)) { gta6_send_error(sock, "not_offered: GTA VI has its own Save Data"); return; }
         if (g_ed_buf) { gta6_send_error(sock, "Close the open file editor first"); return; }
         char section[16] = {0}, rpath[1024] = {0}, roff[16] = {0}, err[256] = {0};
         char *p;
         if ((p = strstr(url, "section=")) != NULL) url_param_decode(p + 8, section, sizeof(section));
         if ((p = strstr(url, "path=")) != NULL) url_param_decode(p + 5, rpath, sizeof(rpath));
         if ((p = strstr(url, "offset=")) != NULL) url_param_decode(p + 7, roff, sizeof(roff));
         rd_file uf[UV_FILES];
         size_t nuf = uv_read_files(uf, UV_FILES);
         gj_buf out;
         gj_buf_init(&out);
         gj_buf_puts(&out, "{\"ok\":true,\"raw\":");
         /* find=<text>: every value whose name or value has the text, with where it is */
         char rfind[200] = {0};
         if ((p = strstr(url, "find=")) != NULL) url_param_decode(p + 5, rfind, sizeof(rfind));
         int rc = rfind[0] ? uv_find(uf, nuf, rfind, &out, err, sizeof(err))
                           : uv_browse(uf, nuf, section, rpath[0] ? rpath : "[]", (size_t)strtoul(roff, NULL, 10), &out, err, sizeof(err));
         gj_buf_puts(&out, "}");
         for (size_t i = 0; i < nuf; i++) { free((void *)uf[i].key); free(uf[i].data); }
         if (rc < 0) gta6_send_error(sock, err);
         else http_json(sock, out.data ? out.data : "{}");
         gj_buf_free(&out);
         return;
     }

     /* ── Other games' editors: Ready or Not (generic editor schema) ─── */
     if ((strcmp(method, "GET") == 0 && (strcmp(url, "/api/game/inspect") == 0 || strncmp(url, "/api/game/inspect?", 18) == 0)) ||
         (strcmp(method, "POST") == 0 && (strcmp(url, "/api/game/apply") == 0 || strncmp(url, "/api/game/apply?", 16) == 0))) {
         int apply = strcmp(method, "POST") == 0;
         if (!g_mounted || g_mounted_idx < 0 || g_mounted_idx >= g_save_count) { gta6_send_error(sock, "No save is mounted"); return; }
         /* Ready or Not's own editor reads its profile parts; any other part (MissionPresets, ...) goes to the universal
          * editor */
         const char *sn = g_saves[g_mounted_idx].save_name;
         int is_ron = !strcmp(g_saves[g_mounted_idx].title_id, RON_TITLE_ID) &&
                      (strstr(sn, "CommanderSlot") || strstr(sn, "MetaGameProfile") || strstr(sn, "LevelStats") || strstr(sn, "Achievements"));
         /* every region's copy: Dragon's Dogma 2 US, Europe, Japan, Asia; Armored Core VI Japan, Europe, US */
         const char *mtid = g_saves[g_mounted_idx].title_id;
         int is_dd2 = !strcmp(mtid, DD2_TITLE_ID) || !strcmp(mtid, "PPSA09664") || !strcmp(mtid, "PPSA09665") ||
                      !strcmp(mtid, "PPSA18727");
         int is_ac6 = !strcmp(mtid, AC6_TITLE_ID) || !strcmp(mtid, "PPSA06773") || !strcmp(mtid, "PPSA06774");
         int is_yotei = !strcmp(mtid, YOTEI_TITLE_ID);
         int is_gta = gta6_title_supported(g_saves[g_mounted_idx].title_id);
         if (is_gta) { gta6_send_error(sock, "not_offered: GTA VI has its own editor"); return; }
         if (g_ed_buf) { gta6_send_error(sock, "Close the open file editor first"); return; }
         char err[256] = {0};
         char *body = NULL;
         size_t body_len = 0;
         if (apply && gta6_read_body(sock, req, n, 256 * 1024, &body, &body_len, err, sizeof(err)) < 0) { gta6_send_error(sock, err); return; }
         if (apply) req_body(body, body_len);
         if (apply && mounted_refused(sock, url)) { free(body); return; }         if (apply && strstr(body, "\"backup.restore\"")) {
             /* Restore a Backup, by itself: other changes in the same request are not made */
             const uint8_t *t = (const uint8_t *)body;
             gj_span root, eds;
             size_t k = 0;
             char when[32] = {0};
             int others = 0;
             if (gj_value(t, body_len, 0, &root) == 0 && gj_member(t, body_len, root.s, "edits", &eds) == 0 && t[eds.s] == '[') {
                 gj_array_len(t, body_len, eds.s, &k);
                 for (size_t i = 0; i < k; i++) {
                     gj_span el, idv, vv;
                     char id[48] = {0};
                     if (gj_array_n(t, body_len, eds.s, i, &el) != 0 || gj_member(t, body_len, el.s, "id", &idv) != 0) continue;
                     gj_tok_str(t, idv, id, sizeof id);
                     if (!strcmp(id, "backup.restore") && gj_member(t, body_len, el.s, "value", &vv) == 0) gj_tok_str(t, vv, when, sizeof when);
                     else others++;
                 }
             }
             if (when[0] && strcmp(when, "none")) {
                 free(body);
                 if (others) { gta6_send_error(sock, "Restore a backup by itself: undo the other changes first, then save again."); return; }
                 gj_buf rb;
                 gj_buf_init(&rb);
                 char rerr[256] = {0};
                 if (gb_restore(strtol(when, NULL, 10), &rb, rerr, sizeof(rerr)) < 0) gta6_send_error(sock, rerr);
                 else http_json(sock, rb.data ? rb.data : "{\"ok\":true}");
                 gj_buf_free(&rb);
                 return;
             }
         }

         gj_buf out;
         gj_buf_init(&out);
         int rc;
         if (apply && !is_dd2 && strstr(body, "\"catalog.reread\"")) {
             /* "Read the Game's List Again": forget the catalog, read it once at the next game launch */
             int on = 0, left = 0;
             gj_buf nb;
             gj_buf_init(&nb);
             const uint8_t *t = (const uint8_t *)body;
             gj_span root, eds;
             size_t k = 0;
             if (gj_value(t, body_len, 0, &root) == 0 && gj_member(t, body_len, root.s, "edits", &eds) == 0 && t[eds.s] == '[') {
                 gj_array_len(t, body_len, eds.s, &k);
                 gj_buf_put(&nb, body, eds.s + 1);
                 for (size_t i = 0; i < k; i++) {
                     gj_span el, idv, vv;
                     char id[48] = {0};
                     if (gj_array_n(t, body_len, eds.s, i, &el) != 0) continue;
                     if (gj_member(t, body_len, el.s, "id", &idv) == 0) gj_tok_str(t, idv, id, sizeof id);
                     if (!strcmp(id, "catalog.reread")) {
                         on = gj_member(t, body_len, el.s, "value", &vv) == 0 && gj_tok_raw_eq(t, vv, "true");
                         continue;
                     }
                     if (left++) gj_buf_putc(&nb, ',');
                     gj_buf_put(&nb, body + el.s, el.e - el.s);
                 }
                 gj_buf_puts(&nb, body + eds.e - 1);
             }
             if (on) cat_ask(g_saves[g_mounted_idx].title_id, 1);      /* forget it, read once at the next launch */
             if (!left) {
                 free(body);
                 gj_buf_printf(&out, "{\"ok\":true,\"snapshot\":null,\"changed\":[\"%s\"]}",
                               on ? "The game's list is read again the next time the game is running" : "Nothing to change");
                 http_json(sock, out.data);
                 gj_buf_free(&out);
                 gj_buf_free(&nb);
                 return;
             }
             free(body);
             body = gj_buf_take(&nb);
             body_len = strlen(body);
         }
         if (apply && (is_ron || is_dd2) && strstr(body, "\"u.")) {
             /* Save Data edits in a game with its own editor: the universal editor writes them first, then the game's
              * editor reads the files again for the rest */
             gj_buf changed;
             gj_buf_init(&changed);
             int ne = 0;
             rc = universal_apply(body, body_len, &changed, &ne, err, sizeof(err));
             int others = 0;
             if (rc == 0) {
                 const uint8_t *t = (const uint8_t *)body;
                 gj_span root, eds;
                 size_t k = 0;
                 if (gj_value(t, body_len, 0, &root) == 0 && gj_member(t, body_len, root.s, "edits", &eds) == 0) {
                     gj_array_len(t, body_len, eds.s, &k);
                     for (size_t i = 0; i < k; i++) {
                         gj_span el, idv;
                         char id[48] = {0};
                         if (gj_array_n(t, body_len, eds.s, i, &el) == 0 && gj_member(t, body_len, el.s, "id", &idv) == 0) {
                             gj_tok_str(t, idv, id, sizeof id);
                             others += strncmp(id, "u.", 2) != 0;
                         }
                     }
                 }
             }
             if (rc == 0 && others) {
                 gj_buf inner;
                 gj_buf_init(&inner);
                 rc = is_ron ? game_ron(1, body, body_len, &inner, err, sizeof(err)) : game_dd2(1, body, body_len, &inner, err, sizeof(err));
                 /* its changed entries after ours */
                 const char *c = inner.data ? strstr(inner.data, "\"changed\":[") : NULL;
                 if (rc == 0 && c) {
                     c += 11;
                     const char *e = strchr(c, ']');
                     if (e && e > c) { if (changed.len) gj_buf_putc(&changed, ','); gj_buf_put(&changed, c, (size_t)(e - c)); }
                 }
                 gj_buf_free(&inner);
             }
             if (rc == 0) {
                 gj_buf_puts(&out, "{\"ok\":true,\"snapshot\":null,\"changed\":[");
                 if (changed.len) gj_buf_put(&out, changed.data, changed.len);
                 gj_buf_puts(&out, "]}");
             }
             gj_buf_free(&changed);
         } else {
             rc = is_ron ? game_ron(apply, body, body_len, &out, err, sizeof(err))
                : is_dd2 ? game_dd2(apply, body, body_len, &out, err, sizeof(err))
                : is_ac6 ? game_ac6(apply, body, body_len, &out, err, sizeof(err))
                : is_yotei ? game_yotei(apply, body, body_len, &out, err, sizeof(err))
                         : game_finder(apply, body, body_len, &out, err, sizeof(err));
             if (rc == 1) { gj_buf_free(&out); gj_buf_init(&out); rc = game_finder(apply, body, body_len, &out, err, sizeof(err)); }
         }
         free(body);
         /* every editor's inspect gets the Backups group, after the editor's own groups */
         if (rc >= 0 && !apply && out.data) {
             char *gs = strstr(out.data, "\"groups\":[");
             if (gs) {
                 char *end = gs + 9;   /* the [ */
                 int depth = 0, in_str = 0;
                 for (; *end; end++) {
                     if (in_str) { if (*end == '\\' && end[1]) end++; else if (*end == '"') in_str = 0; continue; }
                     if (*end == '"') in_str = 1;
                     else if (*end == '[' || *end == '{') depth++;
                     else if (*end == ']' || *end == '}') { if (--depth == 0) break; }
                 }
                 if (*end == ']') {
                     gj_buf nb;
                     gj_buf_init(&nb);
                     gj_buf_put(&nb, out.data, (size_t)(end - out.data));
                     if (end[-1] != '[') gj_buf_putc(&nb, ',');
                     gb_group(&nb);
                     gj_buf_puts(&nb, end);
                     gj_buf_free(&out);
                     out = nb;
                 }
             }
         }
         if (rc < 0) gta6_send_error(sock, err);
         else http_json(sock, out.data ? out.data : "{}");
         gj_buf_free(&out);
         return;
     }

     /* GET / → embedded web UI */
     if (strcmp(method, "GET") == 0 && (strcmp(url, "/") == 0 || strcmp(url, "/index.html") == 0)) {
         http_send(sock, "200 OK", "text/html", (const char *)src_ui_html, src_ui_html_len);
         return;
     }

     /* GET /api/file_exists?name=... */
     if (strcmp(method, "GET") == 0 && strncmp(url, "/api/file_exists", 16) == 0) {
         if (!g_mounted) { http_json(sock, "{\"exists\":false}"); return; }
         char fname[512] = {0};
         char *np = strstr(url, "name=");
         if (np) {
             strncpy(fname, np + 5, sizeof(fname) - 1);
             char *r = fname, *w = fname;
             while (*r) {
                 if (*r == '%' && r[1] && r[2]) {
                     char hex[3] = {r[1], r[2], 0};
                     *w++ = (char)strtol(hex, NULL, 16);
                     r += 3;
                 } else { *w++ = *r++; }
             }
             *w = 0;
         }
         char filepath[MAX_PATH_LEN];
         snprintf(filepath, sizeof(filepath), "%s/%s", g_mount_point, fname);
         struct stat st;
         int exists = (stat(filepath, &st) == 0 && S_ISREG(st.st_mode));
         char json[128];
         snprintf(json, sizeof(json), "{\"exists\":%s}", exists ? "true" : "false");
         http_json(sock, json);
         return;
     }

     /* GET /api/download_file?name=<path> -> download single file from mounted save */
     if (strcmp(method, "GET") == 0 && strncmp(url, "/api/download_file", 18) == 0) {
         if (!g_mounted) { http_json(sock, "{\"error\":\"No save mounted\"}"); return; }
         char fname[512] = {0};
         char *np = strstr(url, "name=");
         if (np) {
             strncpy(fname, np + 5, sizeof(fname) - 1);
             char *r = fname, *w = fname;
             while (*r && *r != '&') {
                 if (*r == '%' && r[1] && r[2]) {
                     char hex[3] = {r[1], r[2], 0};
                     *w++ = (char)strtol(hex, NULL, 16);
                     r += 3;
                 } else { *w++ = *r++; }
             }
             *w = 0;
         }
         if (!fname[0]) { http_json(sock, "{\"error\":\"Missing name\"}"); return; }
         char filepath[MAX_PATH_LEN];
         snprintf(filepath, sizeof(filepath), "%s/%s", g_mount_point, fname);
         int serve_blob = ps5param_cached_for_mount(g_mount_point) && ps5param_is_sfo_name(fname);
         struct stat st; memset(&st, 0, sizeof(st));
         int fd = -1;
         if (!serve_blob) {
             if (stat(filepath, &st) < 0 || !S_ISREG(st.st_mode)) {
                 http_json(sock, "{\"error\":\"File not found\"}"); return;
             }
             fd = open(filepath, O_RDONLY);
             if (fd < 0) { http_json(sock, "{\"error\":\"Cannot read file\"}"); return; }
         }
         const char *basename = strrchr(fname, '/');
         basename = basename ? basename + 1 : fname;
         long long send_len = serve_blob ? (long long)ps5param_cache_size() : (long long)st.st_size;
         char hdr[1024];
         int hlen = snprintf(hdr, sizeof(hdr),
             "HTTP/1.1 200 OK\r\n"
             "Content-Type: application/octet-stream\r\n"
             "Content-Disposition: attachment; filename=\"%s\"\r\n"
             "Content-Length: %lld\r\n"
             "Access-Control-Allow-Origin: *\r\n"
             "Connection: close\r\n\r\n", basename, send_len);
         send(sock, hdr, hlen, 0);
         if (serve_blob) {
             send_all_fd(sock, ps5param_cache_data(), ps5param_cache_size());
             if (fd >= 0) close(fd);
             return;
         }
         char *buf = iobuf;
         ssize_t nr;
         while ((nr = read(fd, buf, BUF_SIZE)) > 0) {
             ssize_t off = 0;
             while (off < nr) {
                 ssize_t s = send(sock, buf + off, nr - off, 0);
                 if (s <= 0) break;
                 off += s;
             }
             if (off < nr) break;
         }
         close(fd);
         return;
     }

     /* GET /api/delete_file?name=<path> -> delete file from mounted save */
     if (strcmp(method, "GET") == 0 && strncmp(url, "/api/delete_file", 16) == 0) {
         if (!g_mounted) { http_json(sock, "{\"error\":\"No save mounted\"}"); return; }
         char fname[512] = {0};
         char *np = strstr(url, "name=");
         if (np) {
             strncpy(fname, np + 5, sizeof(fname) - 1);
             char *r = fname, *w = fname;
             while (*r && *r != '&') {
                 if (*r == '%' && r[1] && r[2]) {
                     char hex[3] = {r[1], r[2], 0};
                     *w++ = (char)strtol(hex, NULL, 16);
                     r += 3;
                 } else { *w++ = *r++; }
             }
             *w = 0;
         }
         if (!fname[0]) { http_json(sock, "{\"error\":\"Missing name\"}"); return; }
         char filepath[MAX_PATH_LEN];
         snprintf(filepath, sizeof(filepath), "%s/%s", g_mount_point, fname);
         if (unlink(filepath) < 0) {
             http_json(sock, "{\"error\":\"Delete failed\"}"); return;
         }
         sync();
         printf("[Flan Saves] Deleted %s\n", fname);
         http_json(sock, "{\"ok\":true}");
         return;
     }

     /* GET /api/read_file?name=<path>&offset=N&length=N -> read chunk as base64 JSON */
     if (strcmp(method, "GET") == 0 && strncmp(url, "/api/read_file", 14) == 0) {
         if (!g_mounted) { http_json(sock, "{\"error\":\"No save mounted\"}"); return; }
         char fname[512] = {0};
         char *np = strstr(url, "name=");
         if (np) {
             strncpy(fname, np + 5, sizeof(fname) - 1);
             char *r = fname, *w = fname;
             while (*r && *r != '&') {
                 if (*r == '%' && r[1] && r[2]) {
                     char hex[3] = {r[1], r[2], 0};
                     *w++ = (char)strtol(hex, NULL, 16);
                     r += 3;
                 } else { *w++ = *r++; }
             }
             *w = 0;
         }
         if (!fname[0]) { http_json(sock, "{\"error\":\"Missing name\"}"); return; }

         /* Parse optional offset and length */
         off_t req_off = 0;
         size_t req_len = 0; /* 0 = whole file */
         char *op = strstr(url, "offset=");
         if (op) req_off = (off_t)atoll(op + 7);
         char *lp = strstr(url, "length=");
         if (lp) req_len = (size_t)atoll(lp + 7);

         char filepath[MAX_PATH_LEN];
         snprintf(filepath, sizeof(filepath), "%s/%s", g_mount_point, fname);
         struct stat st;
         if (stat(filepath, &st) < 0 || !S_ISREG(st.st_mode)) {
             http_json(sock, "{\"error\":\"File not found\"}"); return;
         }

         /* Clamp offset/length */
         if (req_off >= st.st_size) req_off = st.st_size;
         if (req_len == 0 || req_len > (size_t)(st.st_size - req_off))
             req_len = (size_t)(st.st_size - req_off);
         /* Cap single read at 64KB */
         if (req_len > 262144) req_len = 262144; /* 256KB max per read */

         int fd = open(filepath, O_RDONLY);
         if (fd < 0) { http_json(sock, "{\"error\":\"Cannot read file\"}"); return; }
         uint8_t *fbuf = malloc(req_len);
         if (!fbuf) { close(fd); http_json(sock, "{\"error\":\"Out of memory\"}"); return; }
         ssize_t nr = pread(fd, fbuf, req_len, req_off);
         close(fd);
         if (nr < 0) { free(fbuf); http_json(sock, "{\"error\":\"Read error\"}"); return; }

         size_t b64_len = 4 * ((nr + 2) / 3) + 1;
         size_t json_len = b64_len + 128;
         char *json = malloc(json_len);
         if (!json) { free(fbuf); http_json(sock, "{\"error\":\"Out of memory\"}"); return; }
         int pos = snprintf(json, json_len, "{\"total\":%lld,\"offset\":%lld,\"length\":%d,\"data\":\"",
                            (long long)st.st_size, (long long)req_off, (int)nr);
         b64_encode(fbuf, nr, json + pos, json_len - pos);
         pos += strlen(json + pos);
         snprintf(json + pos, json_len - pos, "\"}");
         free(fbuf);
         http_json(sock, json);
         free(json);
         return;
     }

     /* POST /api/write_file?name=<path> -> write base64 JSON body to file */
     if (strcmp(method, "POST") == 0 && strncmp(url, "/api/write_file", 15) == 0) {
         if (!g_mounted) { http_json(sock, "{\"error\":\"No save mounted\"}"); return; }
         char fname[512] = {0};
         char *np = strstr(url, "name=");
         if (np) {
             strncpy(fname, np + 5, sizeof(fname) - 1);
             char *r = fname, *w = fname;
             while (*r && *r != '&') {
                 if (*r == '%' && r[1] && r[2]) {
                     char hex[3] = {r[1], r[2], 0};
                     *w++ = (char)strtol(hex, NULL, 16);
                     r += 3;
                 } else { *w++ = *r++; }
             }
             *w = 0;
         }
         if (!fname[0]) { http_json(sock, "{\"error\":\"Missing name\"}"); return; }

         /* Read POST body */
         char *cl_hdr = strcasestr(req, "Content-Length:");
         size_t body_len = 0;
         if (cl_hdr) body_len = (size_t)atol(cl_hdr + 15);
         if (body_len == 0 || body_len > 4 * 1024 * 1024) {
             http_json(sock, "{\"error\":\"Invalid body\"}"); return;
         }
         char *body = malloc(body_len + 1);
         if (!body) { http_json(sock, "{\"error\":\"Out of memory\"}"); return; }
         char *hdr_end = strstr(req, "\r\n\r\n");
         size_t hdr_len = hdr_end ? (hdr_end + 4 - req) : n;
         size_t already = (n > (int)hdr_len) ? n - hdr_len : 0;
         if (already > body_len) already = body_len;
         if (already) memcpy(body, req + hdr_len, already);
         size_t got = already;
         while (got < body_len) {
             ssize_t r2 = recv(sock, body + got, body_len - got, 0);
             if (r2 <= 0) break;
             got += r2;
         }
         body[got] = 0;

         /* Body is base64 string */
         size_t dec_sz = (got * 3) / 4 + 4;
         uint8_t *dec = malloc(dec_sz);
         if (!dec) { free(body); http_json(sock, "{\"error\":\"Out of memory\"}"); return; }
         int dec_len = b64_decode(body, got, dec, dec_sz);
         free(body);

         char filepath[MAX_PATH_LEN];
         snprintf(filepath, sizeof(filepath), "%s/%s", g_mount_point, fname);
         int fd = open(filepath, O_CREAT | O_WRONLY | O_TRUNC, 0777);
         if (fd < 0) { free(dec); http_json(sock, "{\"error\":\"Cannot write file\"}"); return; }
         write(fd, dec, dec_len);
         close(fd);
         sync();
         free(dec);
         printf("[Flan Saves] Wrote %d bytes to %s\n", dec_len, fname);
         char json[128];
         snprintf(json, sizeof(json), "{\"ok\":true,\"size\":%d}", dec_len);
         http_json(sock, json);
         return;
     }

     /* POST /api/patch_file?name=<path>&offset=N&length=N -> patch bytes in file */
     if (strcmp(method, "POST") == 0 && strncmp(url, "/api/patch_file", 15) == 0) {
         if (!g_mounted) { http_json(sock, "{\"error\":\"No save mounted\"}"); return; }
         char fname[512] = {0};
         char *np = strstr(url, "name=");
         if (np) {
             strncpy(fname, np + 5, sizeof(fname) - 1);
             char *r = fname, *w = fname;
             while (*r && *r != '&') {
                 if (*r == '%' && r[1] && r[2]) {
                     char hex[3] = {r[1], r[2], 0};
                     *w++ = (char)strtol(hex, NULL, 16);
                     r += 3;
                 } else { *w++ = *r++; }
             }
             *w = 0;
         }
         if (!fname[0]) { http_json(sock, "{\"error\":\"Missing name\"}"); return; }

         off_t patch_off = 0;
         char *op = strstr(url, "offset=");
         if (op) patch_off = (off_t)atoll(op + 7);

         /* Read POST body (base64) */
         char *cl_hdr = strcasestr(req, "Content-Length:");
         size_t body_len = 0;
         if (cl_hdr) body_len = (size_t)atol(cl_hdr + 15);
         if (body_len == 0 || body_len > 1024 * 1024) {
             http_json(sock, "{\"error\":\"Invalid body\"}"); return;
         }
         char *body = malloc(body_len + 1);
         if (!body) { http_json(sock, "{\"error\":\"Out of memory\"}"); return; }
         char *hdr_end = strstr(req, "\r\n\r\n");
         size_t hdr_len = hdr_end ? (hdr_end + 4 - req) : n;
         size_t already = (n > (int)hdr_len) ? n - hdr_len : 0;
         if (already > body_len) already = body_len;
         if (already) memcpy(body, req + hdr_len, already);
         size_t got = already;
         while (got < body_len) {
             ssize_t r2 = recv(sock, body + got, body_len - got, 0);
             if (r2 <= 0) break;
             got += r2;
         }
         body[got] = 0;

         /* Decode base64 */
         size_t dec_sz = (got * 3) / 4 + 4;
         uint8_t *dec = malloc(dec_sz);
         if (!dec) { free(body); http_json(sock, "{\"error\":\"Out of memory\"}"); return; }
         int dec_len = b64_decode(body, got, dec, dec_sz);
         free(body);

         char filepath[MAX_PATH_LEN];
         snprintf(filepath, sizeof(filepath), "%s/%s", g_mount_point, fname);
         int fd = open(filepath, O_WRONLY);
         if (fd < 0) { free(dec); http_json(sock, "{\"error\":\"Cannot open file\"}"); return; }
         ssize_t written = pwrite(fd, dec, dec_len, patch_off);
         close(fd);
         sync();
         free(dec);
         printf("[Flan Saves] Patched %d bytes at offset %lld in %s\n", (int)written, (long long)patch_off, fname);
         char json[128];
         snprintf(json, sizeof(json), "{\"ok\":true,\"written\":%d}", (int)written);
         http_json(sock, json);
         return;
     }

     /* GET /api/files → file listing of mounted save */
     if (strcmp(method, "GET") == 0 && strcmp(url, "/api/files") == 0) {
         if (!g_mounted) { http_json(sock, "{\"files\":[]}"); return; }
         int need = snprintf(NULL, 0, "{\"files\":[");
         need += json_list_dir(NULL, 0, g_mount_point, "");
         need += snprintf(NULL, 0, "]}");
         char *json = malloc(need + 1);
         if (!json) { http_json(sock, "{\"error\":\"Out of memory\"}"); return; }
         int pos = snprintf(json, need + 1, "{\"files\":[");
         pos += json_list_dir(json + pos, need + 1 - pos, g_mount_point, "");
         snprintf(json + pos, need + 1 - pos, "]}");
         http_json(sock, json);
         free(json);
         return;
     }

     /* GET /api/icon -> serve icon0.png from mounted save */
     if (strcmp(method, "GET") == 0 && strncmp(url, "/api/icon", 9) == 0) {
         if (!g_mounted) { http_send(sock, "404 Not Found", "text/plain", "No mount", 8); return; }
         char icon_path[MAX_PATH_LEN];
         snprintf(icon_path, sizeof(icon_path), "%s/sce_sys/icon0.png", g_mount_point);
         struct stat st;
         if (stat(icon_path, &st) < 0) {
             http_send(sock, "404 Not Found", "text/plain", "No icon", 7); return;
         }
         int fd = open(icon_path, O_RDONLY);
         if (fd < 0) { http_send(sock, "500 Error", "text/plain", "Open fail", 9); return; }
         char hdr[512];
         int hlen = snprintf(hdr, sizeof(hdr),
             "HTTP/1.1 200 OK\r\n"
             "Content-Type: image/png\r\n"
             "Content-Length: %lld\r\n"
             "Access-Control-Allow-Origin: *\r\n"
             "Cache-Control: no-cache\r\n"
             "Connection: close\r\n\r\n", (long long)st.st_size);
         send(sock, hdr, hlen, 0);
         char *buf = iobuf;
         ssize_t nr;
         while ((nr = read(fd, buf, BUF_SIZE)) > 0)
             send(sock, buf, nr, 0);
         close(fd);
         return;
     }

     /* GET /api/usb_list -> detect connected USB drives */
     if (strcmp(method, "GET") == 0 && strcmp(url, "/api/usb_list") == 0) {
         char json[256] = "{\"usb\":[";
         int pos = strlen(json), first = 1;
         for (int u = 0; u < 8; u++) {
             char mp[32];
             snprintf(mp, sizeof(mp), "/mnt/usb%d", u);
             struct stat st;
             if (stat(mp, &st) == 0 && S_ISDIR(st.st_mode)) {
                 /* Check if it's actually mounted (has contents) */
                 DIR *d = opendir(mp);
                 if (d) {
                     struct dirent *ent;
                     int has_files = 0;
                     while ((ent = readdir(d))) {
                         if (ent->d_name[0] != '.') { has_files = 1; break; }
                     }
                     closedir(d);
                     if (has_files) {
                         if (!first) json[pos++] = ',';
                         pos += snprintf(json + pos, sizeof(json) - pos, "%d", u);
                         first = 0;
                     }
                 }
             }
         }
         snprintf(json + pos, sizeof(json) - pos, "]}");
         http_json(sock, json);
         return;
     }

     /* GET /api/account_current -> read-only foreground PS5 profile lookup. */
     if (strcmp(method,"GET") == 0 && strcmp(url,"/api/account_current") == 0) {
         char uid_hex[9], username[17], escaped_name[128], json[512];
         uint64_t account_id = 0; const char *error = NULL;
         if (current_psn_account(uid_hex,username,&account_id,&error) < 0) {
             snprintf(json,sizeof(json),"{\"error\":\"%s\"}",error);
             http_json(sock,json); return;
         }
         json_escape(username,escaped_name,sizeof(escaped_name));
         snprintf(json,sizeof(json),
             "{\"ok\":true,\"user_id\":\"%s\",\"user_name\":\"%s\",\"account_id\":\"%016llX\"}",
             uid_hex,escaped_name,(unsigned long long)account_id);
         http_json(sock,json); return;
     }

     /* GET /api/users -> list users with usernames */
     if (strcmp(method, "GET") == 0 && strcmp(url, "/api/users") == 0) {
         DIR *home = opendir("/user/home");
         char json[4096] = "{\"users\":[";
         int pos = strlen(json), first = 1;
         if (home) {
             struct dirent *ue;
             while ((ue = readdir(home))) {
                 if (ue->d_name[0] == '.') continue;
                 char uname[17] = {0};
                 uint64_t uaid = 0;
                 user_profile(ue->d_name, uname, &uaid);
                 if (!uname[0]) snprintf(uname, sizeof(uname), "User %s", ue->d_name);
                 for (char *c = uname; *c; c++) if (*c == '"' || *c == '\\' || (unsigned char)*c < 0x20) *c = '_';
                 char aid_txt[24] = "";
                 if (uaid) snprintf(aid_txt, sizeof(aid_txt), "%016llX", (unsigned long long)uaid);
                 if (pos > (int)sizeof(json) - 128) break;
                 if (!first) json[pos++] = ',';
                 pos += snprintf(json + pos, sizeof(json) - pos,
                     "{\"id\":\"%s\",\"name\":\"%s\",\"account_id\":\"%s\"}", ue->d_name, uname, aid_txt);
                 first = 0;
             }
             closedir(home);
         }
         snprintf(json + pos, sizeof(json) - pos, "]}");
         http_json(sock, json);
         return;
     }

     /* GET /api/saves */
     if (strcmp(method, "GET") == 0 && strcmp(url, "/api/saves") == 0) {
         scan_saves();
         {
             static int last_count = -1;
             if (g_save_count != last_count) {
                 int usb = 0, ps4 = 0;
                 for (int i = 0; i < g_save_count; i++) { usb += g_saves[i].is_usb; ps4 += g_saves[i].is_ps4; }
                 logprintf("[Flan Saves] save list: %d save(s), %d on USB, %d PS4\n", g_save_count, usb, ps4);
                 last_count = g_save_count;
             }
         }
         /* names for games that aren't installed, from each user's save database */
         for (int i = 0; i < g_save_count; i++) {
             int seen = 0;
             for (int k = 0; k < i && !seen; k++) seen = !strcmp(g_saves[k].user_id, g_saves[i].user_id);
             if (!seen && g_saves[i].user_id[0]) lt_learn_savedata(g_saves[i].user_id);
         }
         int need = snprintf(NULL, 0, "{\"saves\":[");
         for (int i = 0; i < g_save_count; i++) {
             if (i > 0) need++;
             const char *tname = title_name_for(g_saves[i].title_id);
             const char *stype = g_saves[i].is_ps4 ? "ps4" : "ps5";
             /* Count escaped title_name length */
             int tname_esc_len = 0;
             if (tname) {
                 for (const char *c = tname; *c; c++)
                     tname_esc_len += (*c == '"' || *c == '\\' || *c < 0x20) ? 2 : 1;
             }
             need += snprintf(NULL, 0,
                 "{\"title_id\":\"%s\",\"save_name\":\"%s\",\"path\":\"%s\",\"dir\":\"%s\",\"title_name\":\"\",\"type\":\"%s\",\"backup\":%s,\"usb\":%s,\"uid\":\"%s\",\"owner\":\"%s\"}",
                 g_saves[i].title_id, g_saves[i].save_name, g_saves[i].path, g_saves[i].dir_name,
                 stype, g_saves[i].is_backup ? "true" : "false", g_saves[i].is_usb ? "true" : "false",
                 g_saves[i].user_id, g_saves[i].owner);
             need += tname_esc_len;
         }
         need += snprintf(NULL, 0, "]}");
         char *json = malloc(need + 1);
         if (!json) { http_json(sock, "{\"error\":\"Out of memory\"}"); return; }
         int pos = snprintf(json, need + 1, "{\"saves\":[");
         for (int i = 0; i < g_save_count; i++) {
             if (i > 0) json[pos++] = ',';
             const char *tname = title_name_for(g_saves[i].title_id);
             const char *stype = g_saves[i].is_ps4 ? "ps4" : "ps5";
             /* Escape title_name for JSON */
             char esc_tname[512] = {0};
             if (tname) {
                 int tp = 0;
                 for (const char *c = tname; *c && tp < (int)sizeof(esc_tname) - 2; c++) {
                     if (*c == '"' || *c == '\\') { esc_tname[tp++] = '\\'; esc_tname[tp++] = *c; }
                     else if (*c >= 0x20) { esc_tname[tp++] = *c; }
                 }
                 esc_tname[tp] = 0;
             }
             pos += snprintf(json + pos, need + 1 - pos,
                 "{\"title_id\":\"%s\",\"save_name\":\"%s\",\"path\":\"%s\",\"dir\":\"%s\",\"title_name\":\"%s\",\"type\":\"%s\",\"backup\":%s,\"usb\":%s,\"uid\":\"%s\",\"owner\":\"%s\"}",
                 g_saves[i].title_id, g_saves[i].save_name, g_saves[i].path, g_saves[i].dir_name,
                 esc_tname, stype, g_saves[i].is_backup ? "true" : "false", g_saves[i].is_usb ? "true" : "false",
                 g_saves[i].user_id, g_saves[i].owner);
         }
         snprintf(json + pos, need + 1 - pos, "]}");
         http_json(sock, json);
         free(json);
         return;
     }

     /* GET /api/mount?idx=N */
     /* /api/mount itself, not /api/mount_copy (handled further down) */
     if (strcmp(method, "GET") == 0 && strncmp(url, "/api/mount", 10) == 0 && (url[10] == 0 || url[10] == '?')) {
         int idx = -1;
         char *p = strstr(url, "idx=");
         if (p) idx = atoi(p + 4);
         if (idx < 0 || idx >= g_save_count) {
             http_json(sock, "{\"error\":\"Invalid index\"}"); return;
         }
         /* refused before the open save is closed, so a refused request leaves it open */
         if (expect_refused(sock, url, &idx)) return;
         if (!g_saves[idx].is_usb && save_title_running(g_saves[idx].title_id)) {
             http_json(sock, "{\"error\":\"The game is running. Close it first: it can save at any time and write over the changes.\"}");
             return;
         }
         if (g_mounted && unmount_save() == -20) {
             /* the save open before couldn't take its changes: said now, not lost behind the next save */
             char esc[MAX_PATH_LEN * 2], json[MAX_PATH_LEN * 2 + 200];
             json_escape(g_unsaved_copy, esc, sizeof esc);
             snprintf(json, sizeof json, "{\"error\":\"The changes to the save open before couldn't be written back, so that save is as it was. "
                      "The changed copy is %s. Open this save again to go on.\"}", esc);
             http_json(sock, json);
             return;
         }

         /* Check if this is a decrypted folder (USB) — just list contents, no mount */
         struct stat path_st;
         int is_dir = (stat(g_saves[idx].path, &path_st) == 0 && S_ISDIR(path_st.st_mode));

         const char *browse_root;
         if (is_dir) {
             browse_root = g_saves[idx].path;
             /* Set mount point so read_file/write_file work on USB folders */
             snprintf(g_mount_point, sizeof(g_mount_point), "%s", browse_root);
             g_mounted = 1;
             g_mounted_idx = idx;
             g_mounted_path[0] = 0;
             g_local_copy[0] = 0;
             ps5param_clear_cache();
         } else {
             int ret = mount_save(idx);
             if (ret < 0) {
                 char json[1200], escaped_error[1024];
                 if (g_mount_error[0]) {
                     json_escape(g_mount_error, escaped_error, sizeof(escaped_error));
                     snprintf(json, sizeof(json), "{\"error\":\"%s\"}", escaped_error);
                 } else {
                     snprintf(json, sizeof(json), "{\"error\":\"Mount failed: %d (0x%x)\"}", ret, ret);
                 }
                 http_json(sock, json);
                 return;
             }
             browse_root = g_mount_point;
         }

         /* Parse param.sfo properly using key-value parser */
         char acct_id[20] = {0};
         char save_title[64] = {0};
         char sfo_title_id[16] = {0};
         char sfo_path[MAX_PATH_LEN];
         snprintf(sfo_path, sizeof(sfo_path), "%s/sce_sys/param.sfo", browse_root);
         sfo_info_t sfo_info;
         uint8_t sfo_buf[0x8000];
         int sfo_from_blob = 0;
         int sfo_bytes = read_effective_param_sfo(sfo_path, sfo_buf, sizeof(sfo_buf), &sfo_from_blob);
         int sfo_ret = sfo_bytes > 0 ? parse_sfo_mem(sfo_buf, (size_t)sfo_bytes, &sfo_info)
                                     : (sfo_bytes == 0 ? -2 : -1);
         if (sfo_ret < 0) memset(&sfo_info, 0, sizeof(sfo_info));
         int sfo_zeroed = (sfo_ret == -2) && !sfo_from_blob;
         int sfo_db_found = 0;
         if (sfo_zeroed) {
             /* Strip sdimg_ prefix for DB dir_name lookup */
             const char *db_dir = g_saves[idx].save_name;
             if (strncmp(db_dir, "sdimg_", 6) == 0) db_dir += 6;
             const char *db_types[] = {"savedata_prospero", "savedata"};
             for (int dt = 0; dt < 2 && !sfo_db_found; dt++) {
                 char db_path[MAX_PATH_LEN];
                 snprintf(db_path, sizeof(db_path), "/system_data/%s/%s/db/user/savedata.db",
                          db_types[dt], g_saves[idx].user_id);
                 sqlite3 *db = NULL;
                 if (sqlite3_open_v2(db_path, &db, SQLITE_OPEN_READONLY, NULL) == SQLITE_OK) {
                     char sql[512];
                     snprintf(sql, sizeof(sql),
                         "SELECT 1 FROM savedata WHERE title_id='%s' AND dir_name='%s' LIMIT 1",
                         g_saves[idx].title_id, db_dir);
                     sqlite3_stmt *st = NULL;
                     if (sqlite3_prepare_v2(db, sql, -1, &st, NULL) == SQLITE_OK &&
                         sqlite3_step(st) == SQLITE_ROW) sfo_db_found = 1;
                     if (st) sqlite3_finalize(st);
                     sqlite3_close(db);
                 }
             }
         }
         if (sfo_ret == 0) {
             if (sfo_from_blob) cache_params_hmac_mem(sfo_buf, (size_t)sfo_bytes);
             else cache_params_hmac(sfo_path);
             snprintf(acct_id, sizeof(acct_id), "0x%016llX",
                      (unsigned long long)sfo_info.account_id);
             if (sfo_info.main_title[0]) {
                 int tp = 0;
                 for (int ti = 0; sfo_info.main_title[ti] && tp < (int)sizeof(save_title) - 2; ti++) {
                     char ch = sfo_info.main_title[ti];
                     if (ch == '"' || ch == '\\') { save_title[tp++] = '\\'; }
                     if (ch >= 0x20) save_title[tp++] = ch;
                 }
                 save_title[tp] = 0;
             }
             if (sfo_info.title_id[0])
                 strncpy(sfo_title_id, sfo_info.title_id, sizeof(sfo_title_id) - 1);
         }

         const char *tid = sfo_title_id[0] ? sfo_title_id : g_saves[idx].title_id;
         int need = snprintf(NULL, 0,
             "{\"title_id\":\"%s\",\"save_name\":\"%s\",\"mount\":\"%s\","
             "\"account_id\":\"%s\",\"save_title\":\"%s\",\"sfo_zeroed\":%s,\"db_found\":%s,\"blob_found\":%s,\"files\":[",
             tid, g_saves[idx].save_name, browse_root, acct_id, save_title,
             sfo_zeroed ? "true" : "false", sfo_db_found ? "true" : "false",
             sfo_from_blob ? "true" : "false");
         need += json_list_dir(NULL, 0, browse_root, "");
         need += snprintf(NULL, 0, "]}");
         char *json = malloc(need + 1);
         if (!json) { http_json(sock, "{\"error\":\"Out of memory\"}"); return; }
         int pos = snprintf(json, need + 1,
             "{\"title_id\":\"%s\",\"save_name\":\"%s\",\"mount\":\"%s\","
             "\"account_id\":\"%s\",\"save_title\":\"%s\",\"sfo_zeroed\":%s,\"db_found\":%s,\"blob_found\":%s,\"files\":[",
             tid, g_saves[idx].save_name, browse_root, acct_id, save_title,
             sfo_zeroed ? "true" : "false", sfo_db_found ? "true" : "false",
             sfo_from_blob ? "true" : "false");
         pos += json_list_dir(json + pos, need + 1 - pos, browse_root, "");
         snprintf(json + pos, need + 1 - pos, "]}");
         http_json(sock, json);
         free(json);
         return;
     }

     /* GET /api/save_meta[?uid=HEX] -> the system's own save metadata (title,
      * subtitle, detail, last-saved time) for every save of a user, from the
      * PS5 savedata.db. Read-only. Used by the Flan Saves app's save list. */
     if (strcmp(method, "GET") == 0 && strncmp(url, "/api/save_meta", 14) == 0) {
         char uid_hex[16] = {0};
         char *uidp = strstr(url, "uid=");
         if (uidp) { strncpy(uid_hex, uidp + 4, sizeof(uid_hex) - 1);
             char *amp = strchr(uid_hex, '&'); if (amp) *amp = 0; }
         if (!uid_hex[0]) {
             int lu = 0; sceUserServiceGetForegroundUser(&lu);
             snprintf(uid_hex, sizeof(uid_hex), "%x", (uint32_t)lu);
         }
         for (const char *c = uid_hex; *c; c++)
             if (!isxdigit((unsigned char)*c)) { http_json(sock, "{\"error\":\"uid must be a hex user ID\"}"); return; }
         size_t cap = 65536, pos = 0;
         char *resp = malloc(cap);
         if (!resp) { http_json(sock, "{\"error\":\"Out of memory\"}"); return; }
         /* the console's time zone, for the app to show the times (UTC here) as the console's clock does */
         long utc_off = 0;
         int off_src = 0;
         {
             time_t now = time(NULL);
             int (*conv)(time_t, time_t *, void *, int *) = (int (*)(time_t, time_t *, void *, int *))dlsym(RTLD_DEFAULT, "sceKernelConvertUtcToLocaltime");
             time_t local = 0;
             int tzb[4] = {0}, dst = 0;
             if (conv && conv(now, &local, tzb, &dst) == 0) {
                 long d = (long)(local - now);
                 if (d >= -14 * 3600 && d <= 14 * 3600 && d % 900 == 0) { utc_off = d; off_src = 1; }
             }
             if (!off_src) {
                 void *ss = dlopen("libSceSystemService.sprx", RTLD_LAZY);
                 int (*param)(int, int *) = ss ? (int (*)(int, int *))dlsym(ss, "sceSystemServiceParamGetInt") : NULL;
                 int tzm = 0, summer = 0;
                 if (param && param(4, &tzm) == 0 && tzm >= -14 * 60 && tzm <= 14 * 60) {   /* time zone, minutes */
                     if (param(5, &summer) != 0) summer = 0;                                   /* summer time */
                     utc_off = (long)tzm * 60 + (summer ? 3600 : 0);
                     off_src = 2;
                 }
             }
         }
         pos += snprintf(resp + pos, cap - pos, "{\"ok\":true,\"uid\":\"%s\",\"utc_offset\":%ld,\"offset_from\":\"%s\",\"saves\":[", uid_hex,
                         utc_off, off_src == 1 ? "kernel" : off_src == 2 ? "settings" : "none");
         const char *db_types[] = {"savedata_prospero", "savedata"};
         int first = 1;
         for (int dt = 0; dt < 2; dt++) {
             char db_path[MAX_PATH_LEN];
             snprintf(db_path, sizeof(db_path), "/system_data/%s/%s/db/user/savedata.db", db_types[dt], uid_hex);
             sqlite3 *db = NULL;
             if (sqlite3_open_v2(db_path, &db, SQLITE_OPEN_READONLY, NULL) != SQLITE_OK) { if (db) sqlite3_close(db); continue; }
             sqlite3_stmt *stmt = NULL;
             const char *sql = "SELECT title_id, dir_name, main_title, sub_title, detail, mtime, size_kib "
                               "FROM savedata ORDER BY title_id, dir_name";
             if (sqlite3_prepare_v2(db, sql, -1, &stmt, NULL) == SQLITE_OK) {
                 while (sqlite3_step(stmt) == SQLITE_ROW) {
                     const char *cols[6];
                     char esc[6][512];
                     for (int c = 0; c < 6; c++) {
                         cols[c] = (const char *)sqlite3_column_text(stmt, c);
                         json_escape(cols[c] ? cols[c] : "", esc[c], sizeof(esc[c]));
                     }
                     if (!cols[0] || !cols[1]) continue;
                     if (cap - pos < 4096) {
                         char *bigger = realloc(resp, cap * 2);
                         if (!bigger) break;
                         resp = bigger; cap *= 2;
                     }
                     pos += snprintf(resp + pos, cap - pos,
                         "%s{\"title_id\":\"%s\",\"dir\":\"%s\",\"title\":\"%s\",\"subtitle\":\"%s\","
                         "\"detail\":\"%s\",\"mtime\":\"%s\",\"size_kib\":%lld,\"ps4\":%d}",
                         first ? "" : ",", esc[0], esc[1], esc[2], esc[3], esc[4], esc[5],
                         (long long)sqlite3_column_int64(stmt, 6), dt == 1 ? 1 : 0);
                     first = 0;
                 }
             }
             if (stmt) sqlite3_finalize(stmt);
             sqlite3_close(db);
         }
         snprintf(resp + pos, cap - pos, "]}");
         http_json(sock, resp);
         free(resp);
         return;
     }

     /* GET /api/db_titles -> list all title_id/dir_name combos from savedata DBs */
     if (strcmp(method, "GET") == 0 && strncmp(url, "/api/db_titles", 14) == 0) {
         char uid_hex[16] = {0};
         char *uidp = strstr(url, "uid=");
         if (uidp) { strncpy(uid_hex, uidp + 4, sizeof(uid_hex) - 1);
             char *amp = strchr(uid_hex, '&'); if (amp) *amp = 0; }
         if (!uid_hex[0]) {
             int lu = 0; sceUserServiceGetForegroundUser(&lu);
             snprintf(uid_hex, sizeof(uid_hex), "%x", (uint32_t)lu);
         }

         char resp[32768];
         int pos = 0;
         pos += snprintf(resp + pos, sizeof(resp) - pos, "{\"titles\":[");

         const char *db_types[] = {"savedata_prospero", "savedata"};
         int first = 1;
         for (int dt = 0; dt < 2; dt++) {
             char db_path[MAX_PATH_LEN];
             snprintf(db_path, sizeof(db_path),
                      "/system_data/%s/%s/db/user/savedata.db", db_types[dt], uid_hex);
             sqlite3 *db = NULL;
             if (sqlite3_open_v2(db_path, &db, SQLITE_OPEN_READONLY, NULL) != SQLITE_OK) continue;
             sqlite3_stmt *stmt = NULL;
             const char *sql = "SELECT title_id, dir_name, main_title FROM savedata ORDER BY title_id, dir_name";
             if (sqlite3_prepare_v2(db, sql, -1, &stmt, NULL) == SQLITE_OK) {
                 while (sqlite3_step(stmt) == SQLITE_ROW) {
                     const char *tid = (const char *)sqlite3_column_text(stmt, 0);
                     const char *dir = (const char *)sqlite3_column_text(stmt, 1);
                     const char *title = (const char *)sqlite3_column_text(stmt, 2);
                     if (!tid || !dir) continue;
                     if (!first) pos += snprintf(resp + pos, sizeof(resp) - pos, ",");
                     first = 0;
                     /* Escape title for JSON */
                     char esc_title[256] = {0};
                     if (title) {
                         int j = 0;
                         for (int k = 0; title[k] && j < (int)sizeof(esc_title) - 2; k++) {
                             if (title[k] == '"' || title[k] == '\\') esc_title[j++] = '\\';
                             esc_title[j++] = title[k];
                         }
                     }
                     pos += snprintf(resp + pos, sizeof(resp) - pos,
                         "{\"tid\":\"%s\",\"dir\":\"%s\",\"title\":\"%s\",\"ps4\":%d}",
                         tid, dir, esc_title, dt == 1 ? 1 : 0);
                     if (pos >= (int)sizeof(resp) - 256) break;
                 }
             }
             if (stmt) sqlite3_finalize(stmt);
             sqlite3_close(db);
         }
         pos += snprintf(resp + pos, sizeof(resp) - pos, "]}");
         http_json(sock, resp);
         return;
     }

     /* GET /api/regen_sfo -> regenerate param.sfo from savedata DB for mounted save */
     if (strcmp(method, "GET") == 0 && strncmp(url, "/api/regen_sfo", 14) == 0) {
         if (!g_mounted) {
             http_json(sock, "{\"error\":\"No save mounted\"}"); return;
         }

         /* PS5: the real metadata was recovered from the PS5PARAM blob before
          * mounting.  Restore it into the PFS instead of rebuilding a lossy
          * SFO from the display-only savedata DB. */
         if (ps5param_cached_for_mount(g_mount_point)) {
             char real_sfo_path[MAX_PATH_LEN];
             snprintf(real_sfo_path, sizeof(real_sfo_path), "%s/sce_sys/param.sfo", g_mount_point);
             if (install_sfo_file(real_sfo_path, ps5param_cache_data(), ps5param_cache_size()) == 0) {
                 cache_params_hmac_mem(ps5param_cache_data(), ps5param_cache_size());
                 sfo_info_t si;
                 if (parse_sfo(real_sfo_path, &si) == 0) {
                     char t_esc[512], st_esc[512], resp[1280];
                     json_escape(si.main_title, t_esc, sizeof(t_esc));
                     json_escape(si.sub_title, st_esc, sizeof(st_esc));
                     snprintf(resp, sizeof(resp),
                              "{\"ok\":true,\"blob\":true,\"title\":\"%s\",\"subtitle\":\"%s\","
                              "\"blocks\":%llu,\"system_blocks\":%llu}",
                              t_esc, st_esc,(unsigned long long)si.blocks,(unsigned long long)si.system_blocks);
                     http_json(sock, resp);
                     return;
                 }
             } else {
                 http_json(sock, "{\"error\":\"Cannot restore real PS5 metadata\"}"); return;
             }
         }

         /* Accept title_id and dir_name from query params (for zeroed SFO where we can't detect) */
         char q_title_id[32] = {0}, q_dir_name[256] = {0};
         char *tp = strstr(url, "title_id=");
         if (tp) { tp += 9; int i = 0;
             while (tp[i] && tp[i] != '&' && i < (int)sizeof(q_title_id) - 1) { q_title_id[i] = tp[i]; i++; }
             q_title_id[i] = 0;
         }
         char *dp = strstr(url, "dir_name=");
         if (dp) { dp += 9; int i = 0;
             while (dp[i] && dp[i] != '&' && i < (int)sizeof(q_dir_name) - 1) { q_dir_name[i] = dp[i]; i++; }
             q_dir_name[i] = 0;
         }

         /* Use query params if provided, else fall back to save entry */
         const char *lookup_tid = q_title_id[0] ? q_title_id : (g_mounted_idx >= 0 ? g_saves[g_mounted_idx].title_id : "");
         const char *lookup_dir = q_dir_name[0] ? q_dir_name : (g_mounted_idx >= 0 ? g_saves[g_mounted_idx].save_name : "");
         /* Strip sdimg_ prefix for DB lookup */
         if (strncmp(lookup_dir, "sdimg_", 6) == 0) lookup_dir += 6;

         if (!lookup_tid[0] || !lookup_dir[0]) {
             http_json(sock, "{\"error\":\"Missing title_id or dir_name\"}"); return;
         }

         /* Get uid — from save entry or foreground user */
         char uid_hex[16] = {0};
         if (g_mounted_idx >= 0 && g_saves[g_mounted_idx].user_id[0]) {
             strncpy(uid_hex, g_saves[g_mounted_idx].user_id, sizeof(uid_hex) - 1);
         } else {
             char *uidp = strstr(url, "uid=");
             if (uidp) { strncpy(uid_hex, uidp + 4, sizeof(uid_hex) - 1);
                 char *amp = strchr(uid_hex, '&'); if (amp) *amp = 0; }
             if (!uid_hex[0]) {
                 int lu = 0; sceUserServiceGetForegroundUser(&lu);
                 snprintf(uid_hex, sizeof(uid_hex), "%x", (uint32_t)lu);
             }
         }

         int is_ps4 = (g_mounted_idx >= 0) ? g_saves[g_mounted_idx].is_ps4 : 0;

         /* Try both PS5 and PS4 DBs */
         sqlite3 *db = NULL;
         int db_opened = 0;
         const char *db_types[] = {"savedata_prospero", "savedata"};
         for (int dt = 0; dt < 2 && !db_opened; dt++) {
             char db_path[MAX_PATH_LEN];
             snprintf(db_path, sizeof(db_path),
                      "/system_data/%s/%s/db/user/savedata.db", db_types[dt], uid_hex);
             if (sqlite3_open_v2(db_path, &db, SQLITE_OPEN_READONLY, NULL) == SQLITE_OK) {
                 /* Check if entry exists */
                 char chk[512];
                 snprintf(chk, sizeof(chk), "SELECT 1 FROM savedata WHERE title_id='%s' AND dir_name='%s' LIMIT 1",
                          lookup_tid, lookup_dir);
                 sqlite3_stmt *chk_st = NULL;
                 if (sqlite3_prepare_v2(db, chk, -1, &chk_st, NULL) == SQLITE_OK &&
                     sqlite3_step(chk_st) == SQLITE_ROW) {
                     db_opened = 1;
                     is_ps4 = (dt == 1);
                 }
                 if (chk_st) sqlite3_finalize(chk_st);
                 if (!db_opened) { sqlite3_close(db); db = NULL; }
             }
         }
         if (!db_opened) {
             char err[256];
             snprintf(err, sizeof(err), "{\"error\":\"No DB entry for %s/%s\"}", lookup_tid, lookup_dir);
             http_json(sock, err);
             return;
         }

         sqlite3_stmt *stmt = NULL;
         const char *sql = "SELECT main_title, sub_title, blocks, account_id, system_blocks, "
                           "user_id, game_title_id "
                           "FROM savedata WHERE title_id=? AND dir_name=? LIMIT 1";
         if (sqlite3_prepare_v2(db, sql, -1, &stmt, NULL) != SQLITE_OK) {
             http_json(sock, "{\"error\":\"DB query failed\"}");
             sqlite3_close(db);
             return;
         }
         sqlite3_bind_text(stmt, 1, lookup_tid, -1, SQLITE_STATIC);
         sqlite3_bind_text(stmt, 2, lookup_dir, -1, SQLITE_STATIC);

         if (sqlite3_step(stmt) != SQLITE_ROW) {
             char err[256];
             snprintf(err, sizeof(err), "{\"error\":\"No DB entry for %s/%s\"}",
                      lookup_tid, lookup_dir);
             http_json(sock, err);
             sqlite3_finalize(stmt);
             sqlite3_close(db);
             return;
         }

         const char *main_title    = (const char *)sqlite3_column_text(stmt, 0);
         const char *sub_title     = (const char *)sqlite3_column_text(stmt, 1);
         int64_t blocks            = sqlite3_column_int64(stmt, 2);
         int64_t account_id_db     = sqlite3_column_int64(stmt, 3);
         int64_t system_blocks     = sqlite3_column_int64(stmt, 4);
         uint32_t db_user_id       = (uint32_t)sqlite3_column_int64(stmt, 5);
         const char *db_gtid       = (const char *)sqlite3_column_text(stmt, 6);

         char sfo_path[MAX_PATH_LEN];
         snprintf(sfo_path, sizeof(sfo_path), "%s/sce_sys/param.sfo", g_mount_point);
         logprintf("[Flan Saves] Regenerating param.sfo from DB: %s/%s title='%s' aid=%016llX uid=%u\n",
                   lookup_tid, lookup_dir,
                   main_title ? main_title : "", (unsigned long long)account_id_db, db_user_id);

         generate_sfo(sfo_path, lookup_tid, lookup_dir,
                      main_title ? main_title : lookup_tid,
                      sub_title ? sub_title : "",
                      (uint64_t)account_id_db, (uint64_t)blocks,
                      (uint64_t)system_blocks, db_user_id,
                      db_gtid, is_ps4,
                      params_hmac_for(db_user_id));

         /* Re-read to verify and return info */
         sfo_info_t sfo_info;
         if (parse_sfo(sfo_path, &sfo_info) == 0) {
             char resp[512];
             snprintf(resp, sizeof(resp),
                      "{\"ok\":true,\"title\":\"%s\",\"subtitle\":\"%s\","
                      "\"blocks\":%lld,\"system_blocks\":%lld}",
                      main_title ? main_title : "",
                      sub_title ? sub_title : "",
                      (long long)blocks, (long long)system_blocks);
             http_json(sock, resp);
         } else {
             http_json(sock, "{\"error\":\"Generated SFO failed verification\"}");
         }

         sqlite3_finalize(stmt);
         sqlite3_close(db);
         return;
     }

     /* GET /api/download_raw?idx=N -> stream raw save image (no mount needed) */
     if (strcmp(method, "GET") == 0 && strncmp(url, "/api/download_raw", 17) == 0) {
         scan_saves();
         int idx = -1;
         char *p = strstr(url, "idx=");
         if (p) idx = atoi(p + 4);
         if (idx < 0 || idx >= g_save_count) {
             http_json(sock, "{\"error\":\"Invalid index\"}");
             return;
         }
         save_entry_t *s = &g_saves[idx];
         /* Escalate to read savedata_prospero */
         pid_t rpid = getpid();
         kernel_set_ucred_uid(rpid, 0);
         kernel_set_ucred_authid(rpid, 0x4800000000000010ULL);

         struct stat st;
         if (stat(s->path, &st) < 0) {
             http_json(sock, "{\"error\":\"File not found\"}");
             return;
         }

         if (s->is_ps4 && strncmp(s->save_name, "sdimg_", 6) == 0) {
             /* PS4: zip the save image + .bin sealed key together */
             const char *savename = s->save_name + 6;
             char dir[MAX_PATH_LEN];
             strncpy(dir, s->path, sizeof(dir) - 1);
             dir[sizeof(dir) - 1] = 0;
             char *sl = strrchr(dir, '/');
             if (sl) *(sl + 1) = 0;
             char bin_path[MAX_PATH_LEN];
             snprintf(bin_path, sizeof(bin_path), "%s%s.bin", dir, savename);

             char zip_name[512];
             snprintf(zip_name, sizeof(zip_name), "%s_%s.zip", s->title_id, savename);
             char key_name[256];
             snprintf(key_name, sizeof(key_name), "%s.bin", savename);

             zip_file_t zfiles[2] = {
                 { s->path, s->save_name },
                 { bin_path, key_name }
             };
             /* Check if .bin exists; if not, just send 1 file */
             int nfiles = (stat(bin_path, &st) == 0) ? 2 : 1;

             char hdr[512];
             int hlen = snprintf(hdr, sizeof(hdr),
                 "HTTP/1.1 200 OK\r\n"
                 "Content-Type: application/zip\r\n"
                 "Content-Disposition: attachment; filename=\"%s\"\r\n"
                 "Access-Control-Allow-Origin: *\r\n"
                 "Connection: close\r\n"
                 "\r\n", zip_name);
             send(sock, hdr, hlen, 0);
             zip_send_files(sock, zfiles, nfiles, iobuf);
         } else {
             /* PS5: stream raw image */
             int fd = open(s->path, O_RDONLY);
             if (fd < 0) {
                 http_json(sock, "{\"error\":\"Cannot open file\"}");
                 return;
             }
             char hdr[512];
             int hlen = snprintf(hdr, sizeof(hdr),
                 "HTTP/1.1 200 OK\r\n"
                 "Content-Type: application/octet-stream\r\n"
                 "Content-Disposition: attachment; filename=\"%s\"\r\n"
                 "Content-Length: %lld\r\n"
                 "Access-Control-Allow-Origin: *\r\n"
                 "Connection: close\r\n"
                 "\r\n", s->save_name, (long long)st.st_size);
             send(sock, hdr, hlen, 0);
             char *buf = iobuf;
             ssize_t nr;
             while ((nr = read(fd, buf, BUF_SIZE)) > 0)
                 send(sock, buf, nr, 0);
             close(fd);
         }
         return;
     }

     /* GET /api/download -> decrypted ZIP stream */
     if (strcmp(method, "GET") == 0 && strcmp(url, "/api/download") == 0) {
         if (!g_mounted) { http_json(sock, "{\"error\":\"No save mounted\"}"); return; }
         char metadata[3072];
         const char *image = g_local_copy[0] ? g_local_copy : g_mounted_path;
         const char *export_metadata = NULL;
         /* A decrypted USB folder has no mounted image; retain its existing
          * sidecar, if present, and keep legacy folder downloads available. */
         if (image[0]) {
             int meta_len=chives_export_json(image,g_mount_point,metadata,sizeof(metadata));
             if (meta_len < 0) {
                 http_json(sock, "{\"error\":\"Cannot read original PFS geometry for export\"}"); return;
             }
             if (meta_len > 0) export_metadata = metadata;
         }
         char hdr[512];
         int hlen = snprintf(hdr, sizeof(hdr),
             "HTTP/1.1 200 OK\r\n"
             "Content-Type: application/zip\r\n"
             "Access-Control-Allow-Origin: *\r\n"
             "Connection: close\r\n"
             "\r\n");
         send(sock, hdr, hlen, 0);
         zip_send(sock, g_mount_point, export_metadata, g_encrypted_name);
         return;
     }

     /* GET /api/dump_usb?idx=N&usb=U -> mount, copy decrypted files to USB, unmount */
     if (strcmp(method, "GET") == 0 && strncmp(url, "/api/dump_usb", 13) == 0) {
         scan_saves();
         int idx = -1, usb_num = 0;
         char *p = strstr(url, "idx=");
         if (p) idx = atoi(p + 4);
         p = strstr(url, "usb=");
         if (p) usb_num = atoi(p + 4);
         if (usb_num < 0 || usb_num > 7) usb_num = 0;
         if (idx < 0 || idx >= g_save_count) {
             http_json(sock, "{\"error\":\"Invalid index\"}"); return;
         }
         save_entry_t *s = &g_saves[idx];
         pid_t rpid = getpid();
         kernel_set_ucred_uid(rpid, 0);
         kernel_set_ucred_authid(rpid, 0x4800000000000010ULL);

         /* Mount the save */
         if (g_mounted) unmount_save();
         int ret = mount_save(idx);
         if (ret < 0) {
             char json[128];
             snprintf(json, sizeof(json), "{\"error\":\"Mount failed: %d\"}", ret);
             http_json(sock, json);
             return;
         }

         /* Create USB destination dirs */
         char usb_base[64];
         char uid[16];
        request_profile_uid(url, uid, sizeof(uid));
        snprintf(usb_base, sizeof(usb_base), "/mnt/usb%d", usb_num);
         char tmp[MAX_PATH_LEN];
         snprintf(tmp, sizeof(tmp), "%s/PS5", usb_base); mkdir(tmp, 0777);
         snprintf(tmp, sizeof(tmp), "%s/PS5/SAVEDATA", usb_base); mkdir(tmp, 0777);
         snprintf(tmp, sizeof(tmp), "%s/PS5/SAVEDATA/GARLIC", usb_base); mkdir(tmp, 0777);
         char title_dir[MAX_PATH_LEN];
         snprintf(title_dir, sizeof(title_dir), "%s/PS5/SAVEDATA/GARLIC/%s", usb_base, s->title_id);
         mkdir(title_dir, 0777);
         char save_dir[MAX_PATH_LEN];
         snprintf(save_dir, sizeof(save_dir), "%s/%s", title_dir, s->save_name);

         /* Copy decrypted files from mount point to USB */
         int cpret = copy_dir_recursive(g_mount_point, save_dir);
         if (cpret == 0) cpret = chives_write_export(g_local_copy[0] ? g_local_copy : g_mounted_path,
                                                    g_mount_point,save_dir);

         /* PS5: the in-PFS param.sfo is a zero placeholder; write the real one
          * recovered from the header blob into the exported folder. */
         if (cpret == 0 && ps5param_cached_for_mount(g_mount_point)) {
             char usb_sfo[MAX_PATH_LEN];
             snprintf(usb_sfo, sizeof(usb_sfo), "%s/sce_sys/param.sfo", save_dir);
             install_sfo_file(usb_sfo, ps5param_cache_data(), ps5param_cache_size());
         }

         /* Unmount (no changes made, just reading) */
         unmount_save();

         if (cpret < 0) {
             http_json(sock, "{\"error\":\"Failed to copy files to USB\"}");
             return;
         }

         char json[512];
         snprintf(json, sizeof(json),
             "{\"ok\":true,\"path\":\"%s\"}", save_dir);
         http_json(sock, json);
         return;
     }

     /* GET /api/export_usb?idx=N[&usb=K]: everything about one save on a USB drive, for sharing it or sending it in.
      * /mnt/usbK/PS5/FLAN-SAVES/<TITLE>_<save>_<time>/ holds encrypted/ (the save as the console stores it),
      * decrypted/ (its files, with the real param.sfo) and info.txt (the title, the save's owner and this console). */
     /* POST /api/bring_upload?folder=<hex>&name=<hex> : a file into /data/flan-saves/Bring In/<folder> (the web UI) */
     if (strcmp(method, "POST") == 0 && strncmp(url, "/api/bring_upload", 17) == 0) {
         char folder[128], name[256];
         if (br_hex_param(url, "folder=", folder, sizeof folder) < 0 || br_hex_param(url, "name=", name, sizeof name) < 0) {
             http_json(sock, "{\"error\":\"Missing folder or name\"}"); return;
         }
         for (char *c = folder; *c; c++) if (*c == '/' || *c == '\\' || (unsigned char)*c < 0x20) *c = '_';
         for (char *c = name; *c; c++) if (*c == '/' || *c == '\\' || (unsigned char)*c < 0x20) *c = '_';
         if (folder[0] == '.' || name[0] == '.') { http_json(sock, "{\"error\":\"A name can't start with a dot\"}"); return; }
         size_t clen = 0;
         char *cl = strcasestr(req, "Content-Length:");
         if (cl) clen = strtoul(cl + 15, NULL, 10);
         if (!clen || clen > (size_t)64 * 1024 * 1024) { http_json(sock, "{\"error\":\"A file must be 1 byte to 64 MB\"}"); return; }
         char *body_start = strstr(req, "\r\n\r\n");
         if (!body_start) { http_json(sock, "{\"error\":\"Bad request\"}"); return; }
         body_start += 4;
         size_t body_in_buf = n - (body_start - req);
         if (body_in_buf > clen) body_in_buf = clen;
         char dir[MAX_PATH_LEN], path[MAX_PATH_LEN];
         mkdir("/data/flan-saves", 0777);
         mkdir(BR_HOME, 0777);
         snprintf(dir, sizeof dir, "%s/%s", BR_HOME, folder);
         mkdir(dir, 0777);
         snprintf(path, sizeof path, "%s/%s", dir, name);
         int fd = open(path, O_CREAT | O_WRONLY | O_TRUNC, 0666);
         if (fd < 0) { http_json(sock, "{\"error\":\"Couldn't make the file on the console\"}"); return; }
         garlic_upload_t progress = { .expected = clen, .crc = UINT32_C(0xffffffff) };
         garlic_upload_receive(fd, body_start, body_in_buf, &progress, iobuf, BUF_SIZE, upload_socket_receive, &sock);
         if (garlic_upload_finish(fd, path, &progress, iobuf, BUF_SIZE) < 0) {
             unlink(path);
             http_json(sock, "{\"error\":\"The upload didn't finish\"}"); return;
         }
         logprintf("[Flan Saves] bring in: %zu bytes uploaded to the console's Bring In folder\n", clen);
         http_json(sock, "{\"ok\":true}");
         return;
     }

     /* GET /api/bring_remove?folder=<hex> : deletes a folder in /data/flan-saves/Bring In */
     if (strcmp(method, "GET") == 0 && strncmp(url, "/api/bring_remove", 17) == 0) {
         char folder[128], dir[MAX_PATH_LEN];
         if (br_hex_param(url, "folder=", folder, sizeof folder) < 0 || strchr(folder, '/') || folder[0] == '.') {
             http_json(sock, "{\"error\":\"Missing folder\"}"); return;
         }
         snprintf(dir, sizeof dir, "%s/%s", BR_HOME, folder);
         struct stat st;
         if (stat(dir, &st) != 0 || !S_ISDIR(st.st_mode)) { http_json(sock, "{\"error\":\"That folder isn't there\"}"); return; }
         delete_recursive(dir);
         rmdir(dir);
         http_json(sock, "{\"ok\":true}");
         return;
     }

     /* GET /api/bring_sources?idx=&expect= : the folders and PS4 saves Bring In Files can take files from */
     if (strcmp(method, "GET") == 0 && strncmp(url, "/api/bring_sources", 18) == 0) {
         if (g_save_count == 0) scan_saves();
         int idx = -1;
         char *p = strstr(url, "idx=");
         if (p) idx = atoi(p + 4);
         if (idx < 0 || idx >= g_save_count) { http_json(sock, "{\"error\":\"Invalid index\"}"); return; }
         if (expect_refused(sock, url, &idx)) return;
         gj_buf out;
         gj_buf_init(&out);
         br_sources_json(idx, &out);
         http_json(sock, out.data ? out.data : "{\"error\":\"Out of memory\"}");
         gj_buf_free(&out);
         return;
     }

     /* GET /api/bring_in?idx=&expect=&src=<hex id>[&dry=1] : files from a folder or a PS4 save into this game's saves;
      * dry=1 only says what would go where */
     if (strcmp(method, "GET") == 0 && strncmp(url, "/api/bring_in", 13) == 0) {
         if (g_save_count == 0) scan_saves();
         int idx = -1, dry = strstr(url, "dry=1") != NULL;
         char *p = strstr(url, "idx=");
         if (p) idx = atoi(p + 4);
         if (idx < 0 || idx >= g_save_count) { http_json(sock, "{\"error\":\"Invalid index\"}"); return; }
         if (expect_refused(sock, url, &idx)) return;
         save_entry_t *s = &g_saves[idx];
         if (s->is_usb || s->is_backup || s->is_ps4) {
             http_json(sock, "{\"error\":\"Files can only be brought into a PS5 save on this console.\"}"); return;
         }
         char id[MAX_PATH_LEN + 8], err[300] = "";
         if (br_hex_param(url, "src=", id, sizeof id) < 0) { http_json(sock, "{\"error\":\"No source chosen\"}"); return; }
         if (!dry && save_title_running(s->title_id)) {
             http_json(sock, "{\"error\":\"The game is running. Close it first, then bring the files in again.\"}"); return;
         }
         char want_path[MAX_PATH_LEN];
         snprintf(want_path, sizeof want_path, "%s", s->path);
         static br_plan plan;
         memset(&plan, 0, sizeof plan);
         int rc = br_read_source(&plan, id, err, sizeof err);
         /* reading a PS4 save may have rescanned: the save is found again by its path */
         if (rc == 0) {
             idx = -1;
             for (int i = 0; i < g_save_count && idx < 0; i++) if (!strcmp(g_saves[i].path, want_path)) idx = i;
             if (idx < 0) { snprintf(err, sizeof err, "The save isn't in the list any more. Refresh the list."); rc = -1; }
         }
         if (rc == 0 && !plan.nsrc) {
             snprintf(err, sizeof err, "There are no files there%s%s", plan.unread[0] ? ": " : ".", plan.unread);
             rc = -1;
         }
         if (rc == 0) br_convert(&plan, g_saves[idx].title_id);
         if (rc == 0) rc = br_make_plan(&plan, idx, err, sizeof err);
         if (rc == 0 && !plan.npair) {
             if (plan.nref) snprintf(err, sizeof err, "Nothing can be brought in: %.240s", plan.refused[0]);
             else snprintf(err, sizeof err, "None of the files match the files in this save.");
             rc = -1;
         }
         logprintf("[Flan Saves] bring in%s: %s into %s/%s: %d file(s), %d pair(s), %d left out%s%s\n", dry ? " (preview)" : "",
                   id[0] == 'p' ? "a PS4 save" : !strncmp(id, "u:/mnt/usb", 10) ? "a USB folder" : "the console's Bring In folder", g_saves[idx].title_id, g_saves[idx].save_name, plan.nsrc, plan.npair,
                   plan.nref, rc ? ": " : "", rc ? err : "");
         if (rc == 0 && dry) {
             if (g_mounted) { g_mount_discard_changes = 1; unmount_save(); }
             gj_buf out;
             gj_buf_init(&out);
             br_plan_json(&plan, -1, &out);
             http_json(sock, out.data ? out.data : "{\"error\":\"Out of memory\"}");
             gj_buf_free(&out);
             br_free(&plan);
             return;
         }
         if (rc == 0) {
             int done = br_apply(&plan, idx, err, sizeof err);
             if (done > 0) {
                 gj_buf out;
                 gj_buf_init(&out);
                 br_plan_json(&plan, done, &out);
                 if (err[0] && out.data) {
                     /* some went in: the reply says which didn't */
                     char esc[700];
                     json_escape(err, esc, sizeof esc);
                     out.len--;  /* the closing brace */
                     gj_buf_printf(&out, ",\"warning\":\"%s\"}", esc);
                 }
                 http_json(sock, out.data ? out.data : "{\"ok\":true}");
                 gj_buf_free(&out);
                 br_free(&plan);
                 return;
             }
             if (!err[0]) snprintf(err, sizeof err, "Nothing was brought in.");
         }
         if (g_mounted) { g_mount_discard_changes = 1; unmount_save(); }
         br_free(&plan);
         char esc[700], json[800];
         json_escape(err, esc, sizeof esc);
         snprintf(json, sizeof json, "{\"error\":\"%s\"}", esc);
         http_json(sock, json);
         return;
     }

     if (strcmp(method, "GET") == 0 && strncmp(url, "/api/export_usb", 15) == 0) {
         if (g_save_count == 0) scan_saves(); /* idx is from the app's last /api/saves */
         int idx = -1, usb_num = -1;
         char *p = strstr(url, "idx=");
         if (p) idx = atoi(p + 4);
         p = strstr(url, "usb=");
         if (p) usb_num = atoi(p + 4);
         if (idx < 0 || idx >= g_save_count) { http_json(sock, "{\"error\":\"Invalid index\"}"); return; }
         if (expect_refused(sock, url, &idx)) return;
         if (usb_num < 0 || usb_num > 7) {
             usb_num = -1;
             for (int u = 0; u < 8 && usb_num < 0; u++) {
                 char m[32]; struct stat ust;
                 snprintf(m, sizeof(m), "/mnt/usb%d", u);
                 if (stat(m, &ust) == 0 && S_ISDIR(ust.st_mode)) {
                     char probe[48];
                     snprintf(probe, sizeof(probe), "/mnt/usb%d/.flan-probe", u);
                     int fd = open(probe, O_CREAT | O_WRONLY | O_TRUNC, 0644);
                     if (fd >= 0) { close(fd); unlink(probe); usb_num = u; }
                 }
             }
             if (usb_num < 0) { http_json(sock, "{\"error\":\"No USB drive found. Connect a USB drive formatted exFAT or FAT32.\"}"); return; }
         }
         save_entry_t *s = &g_saves[idx];
         pid_t rpid = getpid();
         kernel_set_ucred_uid(rpid, 0);
         kernel_set_ucred_authid(rpid, 0x4800000000000010ULL);
         char base[MAX_PATH_LEN], dir[MAX_PATH_LEN], sub[MAX_PATH_LEN];
         time_t now = time(NULL);
         struct tm tmv; gmtime_r(&now, &tmv);
         const char *sname = strncmp(s->save_name, "sdimg_", 6) == 0 ? s->save_name + 6 : s->save_name;
         snprintf(base, sizeof(base), "/mnt/usb%d/PS5/FLAN-SAVES", usb_num);
         recursive_mkdir(base);
         snprintf(dir, sizeof(dir), "%s/%s_%s_%04d%02d%02d-%02d%02d%02d", base, s->title_id, sname,
                  tmv.tm_year + 1900, tmv.tm_mon + 1, tmv.tm_mday, tmv.tm_hour, tmv.tm_min, tmv.tm_sec);
         for (char *c = dir + strlen(base) + 1; *c; c++) if (strchr(":*?\"<>|\\", *c)) *c = '_';
         if (mkdir(dir, 0777) < 0 && errno != EEXIST) { http_json(sock, "{\"error\":\"Could not write to the USB drive\"}"); return; }
         /* encrypted: the image (and a PS4 save's key) as stored */
         snprintf(sub, sizeof(sub), "%s/encrypted", dir);
         mkdir(sub, 0777);
         char dst[MAX_PATH_LEN];
         const char *leaf = strrchr(s->path, '/');
         snprintf(dst, sizeof(dst), "%s/%s", sub, leaf ? leaf + 1 : s->save_name);
         int enc_ok = copy_file(s->path, dst) == 0;
         if (s->is_ps4 && strncmp(s->save_name, "sdimg_", 6) == 0) {
             char key_src[MAX_PATH_LEN], key_dst[MAX_PATH_LEN];
             char *slash = strrchr(s->path, '/');
             if (slash) {
                 snprintf(key_src, sizeof(key_src), "%.*s/%s.bin", (int)(slash - s->path), s->path, sname);
                 snprintf(key_dst, sizeof(key_dst), "%s/%s.bin", sub, sname);
                 copy_file(key_src, key_dst);
             }
         }
         /* decrypted: mount read-only and copy the files out */
         int dec_ok = 0;
         char sfo_note[160] = "";
         sfo_info_t sfo; memset(&sfo, 0, sizeof(sfo));
         if (g_mounted) unmount_save();
         if (mount_save(idx) >= 0) {
             g_mount_discard_changes = 1; /* read only: never copy the image back over the original */
             snprintf(sub, sizeof(sub), "%s/decrypted", dir);
             mkdir(sub, 0777);
             dec_ok = copy_dir_recursive(g_mount_point, sub) == 0;
             char usb_sfo[MAX_PATH_LEN];
             snprintf(usb_sfo, sizeof(usb_sfo), "%s/sce_sys/param.sfo", sub);
             if (ps5param_cached_for_mount(g_mount_point)) install_sfo_file(usb_sfo, ps5param_cache_data(), ps5param_cache_size());
             if (parse_sfo(usb_sfo, &sfo) != 0) snprintf(sfo_note, sizeof(sfo_note), "(param.sfo could not be read)");
             unmount_save();
         }
         /* info.txt */
         char user_name[17] = {0}, upath[MAX_PATH_LEN];
         snprintf(upath, sizeof(upath), "/user/home/%s/username.dat", s->user_id);
         int ufd = open(upath, O_RDONLY);
         if (ufd >= 0) { read(ufd, user_name, 16); close(ufd); }
         uint64_t user_aid = 0;
         int have_aid = s->user_id[0] && get_account_id_for_user(s->user_id, &user_aid) == 0;
         uint32_t fw = kernel_get_fw_version();
         const char *tname = title_name_for(s->title_id);
         snprintf(dst, sizeof(dst), "%s/info.txt", dir);
         FILE *f = fopen(dst, "w");
         if (f) {
             fprintf(f, "Flan Saves %s export\n\n", GARLIC_VERSION);
             fprintf(f, "Title ID:         %s\n", s->title_id);
             fprintf(f, "Game:             %s\n", tname ? tname : (sfo.main_title[0] ? sfo.main_title : ""));
             fprintf(f, "Save:             %s\n", s->save_name);
             fprintf(f, "Save type:        %s\n", s->is_ps4 ? "PS4" : "PS5");
             struct stat img_st;
             fprintf(f, "Save size:        %lld bytes\n", stat(s->path, &img_st) == 0 ? (long long)img_st.st_size : 0LL);
             fprintf(f, "Save Account ID:  %016llX %s\n", (unsigned long long)sfo.account_id, sfo_note);
             fprintf(f, "Save subtitle:    %s\n", sfo.sub_title);
             fprintf(f, "Owner user:       %s (%s)\n", user_name, s->user_id);
             if (have_aid) fprintf(f, "Owner Account ID: %016llX\n", (unsigned long long)user_aid);
             fprintf(f, "Firmware:         %x.%02x\n", (fw >> 24) & 0xff, (fw >> 16) & 0xff);
             fprintf(f, "Exported:         %04d-%02d-%02d %02d:%02d:%02d UTC\n", tmv.tm_year + 1900, tmv.tm_mon + 1, tmv.tm_mday,
                     tmv.tm_hour, tmv.tm_min, tmv.tm_sec);
             fprintf(f, "Encrypted copy:   %s\nDecrypted files:  %s\n", enc_ok ? "yes" : "no", dec_ok ? "yes" : "no");
             fclose(f);
         }
         sync();
         if (!enc_ok && !dec_ok) { http_json(sock, "{\"error\":\"Could not copy the save to the USB drive\"}"); return; }
         if (strstr(url, "zip=1")) {
             /* Share as One File: the folder as PS5/FLAN-SAVES/Shared/<folder>.zip, the folder then removed */
             if (!enc_ok) { delete_recursive(dir); rmdir(dir); http_json(sock, "{\"error\":\"The save itself couldn't be copied, so there's nothing to share\"}"); return; }
             char shared[MAX_PATH_LEN], zpath[MAX_PATH_LEN];
             snprintf(shared, sizeof(shared), "%s/Shared", base);
             mkdir(shared, 0777);
             const char *dleaf = strrchr(dir, '/');
             snprintf(zpath, sizeof(zpath), "%s/%s.zip", shared, dleaf ? dleaf + 1 : "save");
             {
                 /* a file to share: info.txt without the owner's user name and Account IDs */
                 char ip[MAX_PATH_LEN];
                 snprintf(ip, sizeof(ip), "%s/info.txt", dir);
                 size_t il = 0;
                 uint8_t *it = game_read_file(ip, &il);
                 FILE *wf = it ? fopen(ip, "w") : NULL;
                 if (wf) {
                     for (char *ln = (char *)it, *end = (char *)it + il; ln < end;) {
                         char *nl = memchr(ln, '\n', (size_t)(end - ln));
                         size_t ll = nl ? (size_t)(nl - ln + 1) : (size_t)(end - ln);
                         if (strncmp(ln, "Owner", 5) && strncmp(ln, "Save Account ID", 15)) fwrite(ln, 1, ll, wf);
                         ln += ll;
                     }
                     fclose(wf);
                 }
                 free(it);
             }
             int nz = share_zip_write(dir, zpath);
             if (nz < 0) {
                 char esc[MAX_PATH_LEN * 2], j[MAX_PATH_LEN * 2 + 128];
                 json_escape(dir, esc, sizeof(esc));
                 snprintf(j, sizeof(j), "{\"error\":\"The one file couldn't be written (%s). The save is in the folder %s\"}", strerror(errno), esc);
                 http_json(sock, j);
                 return;
             }
             delete_recursive(dir);
             rmdir(dir);
             sync();
             logprintf("[Flan Saves] shared %s/%s as %s (%d files)\n", s->title_id, s->save_name, zpath, nz);
             char json[MAX_PATH_LEN + 128], esc_z[MAX_PATH_LEN * 2];
             json_escape(zpath, esc_z, sizeof(esc_z));
             snprintf(json, sizeof(json), "{\"ok\":true,\"path\":\"%s\",\"shared\":true}", esc_z);
             http_json(sock, json);
             return;
         }
         char json[MAX_PATH_LEN + 128], esc_dir[MAX_PATH_LEN * 2];
         json_escape(dir, esc_dir, sizeof(esc_dir));
         snprintf(json, sizeof(json), "{\"ok\":true,\"path\":\"%s\",\"decrypted\":%s,\"encrypted\":%s}", esc_dir,
                  dec_ok ? "true" : "false", enc_ok ? "true" : "false");
         http_json(sock, json);
         return;
     }
     /* GET /api/unmount: an already completed finalization is not a native
      * unmount failure. A real failure still keeps the tracked mount intact. */
     if (strcmp(method, "GET") == 0 && strcmp(url, "/api/unmount") == 0) {
         if (!g_mounted) { http_json(sock,"{\"ok\":true,\"already_unmounted\":true}"); return; }
         int ret = unmount_save();
         char json[192 + MAX_PATH_LEN];
         if (ret == -20) snprintf(json,sizeof(json),"{\"ok\":false,\"error\":\"The changes could not be written back to the save, so the save is as it was before. The changed copy is %s.\"}", g_unsaved_copy);
         else if (ret < 0) snprintf(json,sizeof(json),"{\"ok\":false,\"error\":\"Native unmount failed (result=%d); mount retained\"}",ret);
         else snprintf(json,sizeof(json),"{\"ok\":true}");
         http_json(sock,json); return;
     }

     /* GET /api/log */
     if (strcmp(method, "GET") == 0 && strcmp(url, "/api/log") == 0) {
         size_t len = 0;
         char *txt = diag_log_text(&len);
         if (!txt) { http_json(sock, "{\"error\":\"Out of memory\"}"); return; }
         http_send(sock, "200 OK", "text/plain; charset=utf-8", txt, (int)len);
         free(txt);
         return;
     }

     /* GET /api/diag -> the support log as text (?download=1: as the file flan-saves-log.txt) */
     if (strcmp(method, "GET") == 0 && (strcmp(url, "/api/diag") == 0 || strncmp(url, "/api/diag?", 10) == 0)) {
         size_t len = 0;
         char *txt = diag_build(&len);
         if (!txt) { http_json(sock, "{\"error\":\"Out of memory\"}"); return; }
         if (strstr(url, "download=1")) {
             char hdr[512];
             int hl = snprintf(hdr, sizeof hdr, "HTTP/1.1 200 OK\r\nContent-Type: text/plain; charset=utf-8\r\n"
                               "Content-Disposition: attachment; filename=\"flan-saves-log.txt\"\r\nContent-Length: %zu\r\n"
                               "Access-Control-Allow-Origin: *\r\nConnection: close\r\n\r\n", len);
             send(sock, hdr, (size_t)hl, 0);
             for (size_t off = 0; off < len;) {
                 ssize_t w = send(sock, txt + off, len - off > 262144 ? 262144 : len - off, 0);
                 if (w <= 0) break;
                 off += (size_t)w;
             }
         } else {
             http_send(sock, "200 OK", "text/plain; charset=utf-8", txt, (int)len);
         }
         free(txt);
         return;
     }

     /* GET /api/diag/save -> the support log written to a USB drive as flan-saves-log.txt (over the last one); with no
      * drive, the address to open it from a phone or computer */
     if (strcmp(method, "GET") == 0 && strcmp(url, "/api/diag/save") == 0) {
         size_t len = 0;
         char *txt = diag_build(&len);
         if (!txt) { http_json(sock, "{\"error\":\"Out of memory\"}"); return; }
         char json[512], why[200] = "";
         int written = 0;
         for (int u = 0; u < 8 && !written; u++) {
             char mnt[32], path[96], tmp[112];
             snprintf(mnt, sizeof mnt, "/mnt/usb%d", u);
             struct statfs fs;
             if (statfs(mnt, &fs) != 0 || strcmp(fs.f_mntonname, mnt) || (fs.f_flags & MNT_RDONLY)) continue;
             snprintf(path, sizeof path, "%s/flan-saves-log.txt", mnt);
             snprintf(tmp, sizeof tmp, "%s.flan-new", path);
             int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0666);
             int ok = fd >= 0;
             for (size_t off = 0; ok && off < len;) {
                 ssize_t w = write(fd, txt + off, len - off);
                 if (w < 0 && errno == EINTR) continue;
                 if (w <= 0) ok = 0; else off += (size_t)w;
             }
             if (fd >= 0 && close(fd) < 0) ok = 0;
             /* some USB file systems won't rename over a file: the old log goes first then */
             if (ok && rename(tmp, path) != 0 && !(unlink(path) == 0 && rename(tmp, path) == 0)) ok = 0;
             if (ok) {
                 sync();
                 snprintf(json, sizeof json, "{\"ok\":true,\"where\":\"usb\",\"path\":\"%s\"}", path);
                 written = 1;
             } else {
                 snprintf(why, sizeof why, "%s: %s", mnt, strerror(errno));
                 unlink(tmp);
             }
         }
         free(txt);
         if (!written) {
             char ip[64] = "";
             if (diag_lan_ip(ip, sizeof ip) < 0) snprintf(ip, sizeof ip, "<PS5 IP>");
             char esc[256];
             json_escape(why, esc, sizeof esc);
             snprintf(json, sizeof json, "{\"ok\":true,\"where\":\"none\",\"url\":\"http://%s:%d/api/diag\",\"usb_error\":\"%s\"}", ip, PORT, esc);
         }
         if (written) logprintf("[Flan Saves] support log written to the USB drive\n");
         http_json(sock, json);
         return;
     }

     /* POST /api/log/app -> lines from the app (its failures, timings) into the log */
     if (strcmp(method, "POST") == 0 && strcmp(url, "/api/log/app") == 0) {
         char *body = NULL, err[160];
         size_t blen = 0;
         if (gta6_read_body(sock, req, n, 64 * 1024, &body, &blen, err, sizeof err) < 0) { gta6_send_error(sock, err); return; }
         char *line = body;
         while (line && *line) {
             char *nl = strchr(line, '\n');
             if (nl) *nl = 0;
             for (char *c = line; *c; c++) if ((unsigned char)*c < 0x20) *c = ' ';
             if (*line) logprintf("[app] %s\n", line);
             line = nl ? nl + 1 : NULL;
         }
         free(body);
         http_json(sock, "{\"ok\":true}");
         return;
     }

     /* ── Server-side editor APIs ─────────────────────────────────── */

     /* GET /api/editor/open?name=<path> — load file into server memory */
     if (strcmp(method, "GET") == 0 && strncmp(url, "/api/editor/open", 16) == 0) {
         if (!g_mounted) { http_json(sock, "{\"error\":\"No save mounted\"}"); return; }
         char fname[512] = {0};
         char *np = strstr(url, "name=");
         if (np) {
             strncpy(fname, np + 5, sizeof(fname) - 1);
             char *r = fname, *w = fname;
             while (*r && *r != '&') {
                 if (*r == '%' && r[1] && r[2]) {
                     char hex[3] = {r[1], r[2], 0};
                     *w++ = (char)strtol(hex, NULL, 16);
                     r += 3;
                 } else { *w++ = *r++; }
             }
             *w = 0;
         }
         if (!fname[0]) { http_json(sock, "{\"error\":\"Missing name\"}"); return; }

         /* Close previous editor buffer */
         if (g_ed_buf) { free(g_ed_buf); g_ed_buf = NULL; }
         g_ed_size = 0; g_ed_dirty = 0; g_ed_name[0] = 0;

         char filepath[MAX_PATH_LEN];
         snprintf(filepath, sizeof(filepath), "%s/%s", g_mount_point, fname);
         int use_blob = ps5param_cached_for_mount(g_mount_point) && ps5param_is_sfo_name(fname);
         if (use_blob) {
             g_ed_buf = malloc(ps5param_cache_size());
             if (!g_ed_buf) { http_json(sock, "{\"error\":\"Out of memory\"}"); return; }
             memcpy(g_ed_buf, ps5param_cache_data(), ps5param_cache_size());
             g_ed_size = ps5param_cache_size();
         } else {
             struct stat st;
             if (stat(filepath, &st) < 0 || !S_ISREG(st.st_mode)) {
                 http_json(sock, "{\"error\":\"File not found\"}"); return;
             }
             g_ed_buf = malloc(st.st_size ? (size_t)st.st_size : 1);
             if (!g_ed_buf) { http_json(sock, "{\"error\":\"Out of memory\"}"); return; }
             int fd = open(filepath, O_RDONLY);
             if (fd < 0) { free(g_ed_buf); g_ed_buf = NULL; http_json(sock, "{\"error\":\"Cannot read\"}"); return; }
             while (g_ed_size < (size_t)st.st_size) {
                 ssize_t nr = read(fd, g_ed_buf + g_ed_size, (size_t)st.st_size - g_ed_size);
                 if (nr < 0 && errno == EINTR) continue;
                 if (nr <= 0) break;
                 g_ed_size += (size_t)nr;
             }
             close(fd);
             if (g_ed_size != (size_t)st.st_size) {
                 free(g_ed_buf); g_ed_buf = NULL;
                 http_json(sock, "{\"error\":\"Incomplete file read\"}"); return;
             }
         }
         snprintf(g_ed_image, sizeof(g_ed_image), "%s", g_local_copy[0] ? g_local_copy : g_mounted_path);
         strncpy(g_ed_name, fname, sizeof(g_ed_name) - 1);
         logprintf("[Flan Saves] Editor opened: %s (%zu bytes)\n", fname, g_ed_size);
         char json[256];
         snprintf(json, sizeof(json), "{\"ok\":true,\"size\":%zu}", g_ed_size);
         http_json(sock, json);
         return;
     }

     /* GET /api/editor/read?offset=N&length=N — return raw bytes from buffer */
     if (strcmp(method, "GET") == 0 && strncmp(url, "/api/editor/read", 16) == 0) {
         if (!g_ed_buf) { http_json(sock, "{\"error\":\"No file open\"}"); return; }
         size_t off = 0, len = 4096;
         char *op = strstr(url, "offset=");
         char *lp = strstr(url, "length=");
         if (op) off = strtoul(op + 7, NULL, 10);
         if (lp) len = strtoul(lp + 7, NULL, 10);
         if (off >= g_ed_size) { http_send(sock, "200 OK", "application/octet-stream", "", 0); return; }
         if (off + len > g_ed_size) len = g_ed_size - off;
         http_send(sock, "200 OK", "application/octet-stream", g_ed_buf + off, len);
         return;
     }

     /* POST /api/editor/patch — body: raw bytes, query: offset=N */
     if (strcmp(method, "POST") == 0 && strncmp(url, "/api/editor/patch", 17) == 0) {
         if (!g_ed_buf) { http_json(sock, "{\"error\":\"No file open\"}"); return; }
         size_t off = 0;
         char *op = strstr(url, "offset=");
         if (op) off = strtoul(op + 7, NULL, 10);

         size_t clen = 0;
         char *cl = strcasestr(req, "Content-Length:");
         if (cl) clen = strtoul(cl + 15, NULL, 10);

         char *body_start = strstr(req, "\r\n\r\n");
         if (!body_start) { http_json(sock, "{\"error\":\"Bad request\"}"); return; }
         body_start += 4;
         size_t body_in_buf = n - (body_start - req);

         /* Read remaining body if needed */
         char *patch = malloc(clen);
         if (!patch) { http_json(sock, "{\"error\":\"Out of memory\"}"); return; }
         size_t got = body_in_buf < clen ? body_in_buf : clen;
         memcpy(patch, body_start, got);
         while (got < clen) {
             ssize_t r = recv(sock, patch + got, clen - got, 0);
             if (r <= 0) break;
             got += r;
         }

         if (off + got > g_ed_size) {
             /* Grow buffer if patching past end */
             char *nb = realloc(g_ed_buf, off + got);
             if (!nb) { free(patch); http_json(sock, "{\"error\":\"Out of memory\"}"); return; }
             g_ed_buf = nb;
             if (off > g_ed_size) memset(g_ed_buf + g_ed_size, 0, off - g_ed_size);
             g_ed_size = off + got;
         }
         memcpy(g_ed_buf + off, patch, got);
         free(patch);
         g_ed_dirty = 1;
         char json[128];
         snprintf(json, sizeof(json), "{\"ok\":true,\"size\":%zu}", g_ed_size);
         http_json(sock, json);
         return;
     }

     /* GET /api/editor/save — write buffer back to file */
     if (strcmp(method, "GET") == 0 && strncmp(url, "/api/editor/save", 16) == 0) {
         if (!g_ed_buf || !g_ed_name[0]) { http_json(sock, "{\"error\":\"No file open\"}"); return; }
         if (!g_mounted) { http_json(sock, "{\"error\":\"No save mounted\"}"); return; }
         const char *image = g_local_copy[0] ? g_local_copy : g_mounted_path;
         if (strcmp(image, g_ed_image)) {
             http_json(sock, "{\"error\":\"Editor belongs to a different mounted save; reopen the file\"}"); return;
         }
         int real_sfo = ps5param_is_sfo_name(g_ed_name) && ps5param_cached_for_mount(g_mount_point);
         if (real_sfo && (!sfo_bytes_valid((const uint8_t *)g_ed_buf, g_ed_size) ||
                          g_ed_size > CMP_PS5PARAM_SFO_BYTES - 20)) {
             http_json(sock, "{\"error\":\"Invalid or oversized PS5 param.sfo; edits remain unsaved\"}"); return;
         }
         char filepath[MAX_PATH_LEN];
         snprintf(filepath, sizeof(filepath), "%s/%s", g_mount_point, g_ed_name);
         int fd = open(filepath, O_CREAT | O_WRONLY | O_TRUNC, 0777);
         if (fd < 0) { http_json(sock, "{\"error\":\"Cannot write file\"}"); return; }
         garlic_upload_t u = {.expected=g_ed_size, .received=g_ed_size, .crc=UINT32_C(0xffffffff)};
         uint8_t check[4096];
         garlic_upload_write(fd, g_ed_buf, g_ed_size, &u);
         if (garlic_upload_finish(fd, filepath, &u, check, sizeof(check)) < 0) {
             http_json(sock, "{\"error\":\"File write or verification failed; edits remain unsaved\"}"); return;
         }
         size_t written = u.written;
         if (real_sfo) {
             int wr = ps5param_write_sfo(image, (const uint8_t *)g_ed_buf, (uint32_t)g_ed_size);
             if (wr < 0) {
                 http_json(sock, "{\"error\":\"PS5PARAM write or read-back failed; edits remain unsaved\"}"); return;
             }
             if (ps5param_cache_replace((const uint8_t *)g_ed_buf,(uint32_t)g_ed_size) < 0) {
                 http_json(sock, "{\"error\":\"PS5PARAM cache update failed; edits remain unsaved\"}"); return;
             }
         }
         g_ed_dirty = 0;
         logprintf("[Flan Saves] Editor saved: %s (%zu bytes)\n", g_ed_name, g_ed_size);
         char json[128];
         snprintf(json, sizeof(json), "{\"ok\":true,\"written\":%zu}", written);
         http_json(sock, json);
         return;
     }

     /* GET /api/editor/close — free buffer */
     if (strcmp(method, "GET") == 0 && strncmp(url, "/api/editor/close", 17) == 0) {
         if (g_ed_buf) { free(g_ed_buf); g_ed_buf = NULL; }
         g_ed_size = 0; g_ed_dirty = 0; g_ed_name[0] = 0;
         http_json(sock, "{\"ok\":true}");
         return;
     }

     /* GET /api/editor/status — check editor state */
     if (strcmp(method, "GET") == 0 && strncmp(url, "/api/editor/status", 18) == 0) {
         char json[512];
         snprintf(json, sizeof(json), "{\"open\":%s,\"name\":\"%s\",\"size\":%zu,\"dirty\":%s}",
             g_ed_buf ? "true" : "false", g_ed_name, g_ed_size, g_ed_dirty ? "true" : "false");
         http_json(sock, json);
         return;
     }

     /* Shutdown is handled by the early, graceful lifecycle endpoint. */
     /* GET /api/status */
     if (strcmp(method, "GET") == 0 && strcmp(url, "/api/status") == 0) {
         char json[512];
         snprintf(json, sizeof(json),
             "{\"mounted\":%s,\"mount_point\":\"%s\",\"save_path\":\"%s\"}",
             g_mounted ? "true" : "false", g_mount_point, g_mounted_path);
         http_json(sock, json);
         return;
     }

     /* GET/POST /api/settings/cloud -> read/write cloud backup settings */
     if (strcmp(method, "GET") == 0 && strcmp(url, "/api/settings/cloud") == 0) {
         cloud_send_settings(sock);
         return;
     }
     if (strcmp(method, "GET") == 0 && strcmp(url, "/api/settings/cloud/oauth") == 0) {
         cloud_send_oauth_settings(sock);
         return;
     }
     if (strcmp(method, "POST") == 0 && strcmp(url, "/api/settings/cloud") == 0) {
         cloud_handle_settings_post(sock, iobuf, req, n);
         return;
     }

     /* GET /api/cloud/status -> redacted config + background job status */
     if (strcmp(method, "GET") == 0 && strcmp(url, "/api/cloud/status") == 0) {
         cloud_send_status(sock);
         return;
     }

     /* Direct Google Drive OAuth placeholders: direct mode needs a TLS backend in this payload. */
     if (strcmp(method, "GET") == 0 && strncmp(url, "/api/cloud/google/", 18) == 0) {
         http_json(sock, "{\"error\":\"Direct Google Drive OAuth needs HTTPS/TLS support not available in this payload build\",\"direct_drive_supported\":false}");
         return;
     }

     /* GET /api/cloud/package_title?id=<title_id> -> encrypted ZIP for browser Drive upload */
     if (strcmp(method, "GET") == 0 && strncmp(url, "/api/cloud/package_title", 24) == 0) {
         char tid[64] = {0};
         char *tp = strstr(url, "id=");
         if (tp) url_param_decode(tp + 3, tid, sizeof(tid));
         if (!tid[0]) { http_json(sock, "{\"error\":\"Missing id\"}"); return; }

         mem_buf_t pkg;
         char filename[256], err[256] = {0};
         char uid[16];
        request_profile_uid(url, uid, sizeof(uid));
        if (cloud_package_title(tid, uid, iobuf, &pkg, filename, sizeof(filename), err, sizeof(err)) < 0) {
             char eesc[512], json[768];
             json_escape(err, eesc, sizeof(eesc));
             snprintf(json, sizeof(json), "{\"error\":\"%s\"}", eesc);
             http_json(sock, json);
             return;
         }
         cloud_send_package_response(sock, filename, &pkg);
         free(pkg.data);
         return;
     }

     /* GET /api/cloud/package?idx=N -> encrypted ZIP for browser Drive upload */
     if (strcmp(method, "GET") == 0 && strncmp(url, "/api/cloud/package", 18) == 0) {
         int idx = -1;
         char *p = strstr(url, "idx=");
         if (p) idx = atoi(p + 4);

         mem_buf_t pkg;
         char filename[256], err[256] = {0};
         if (cloud_package_single(idx, iobuf, &pkg, filename, sizeof(filename), err, sizeof(err)) < 0) {
             char eesc[512], json[768];
             json_escape(err, eesc, sizeof(eesc));
             snprintf(json, sizeof(json), "{\"error\":\"%s\"}", eesc);
             http_json(sock, json);
             return;
         }
         cloud_send_package_response(sock, filename, &pkg);
         free(pkg.data);
         return;
     }

     /* GET /api/cloud/upload_title?id=<title_id>&mode=enc -> FTP encrypted title backup */
     if (strcmp(method, "GET") == 0 && strncmp(url, "/api/cloud/upload_title", 23) == 0) {
         char tid[64] = {0};
         char mode[16] = "enc";
         char *tp = strstr(url, "id=");
         if (tp) url_param_decode(tp + 3, tid, sizeof(tid));
         char *mp = strstr(url, "mode=");
         if (mp) url_param_decode(mp + 5, mode, sizeof(mode));
         if (!tid[0]) { http_json(sock, "{\"error\":\"Missing id\"}"); return; }
         if (strcmp(mode, "enc") != 0) {
             http_json(sock, "{\"error\":\"Only encrypted cloud backups are supported in Phase 1\"}");
             return;
         }

         cloud_job_args_t *job = calloc(1, sizeof(*job));
         if (!job) { http_json(sock, "{\"error\":\"Out of memory\"}"); return; }
         job->is_title = 1;
         snprintf(job->title_id, sizeof(job->title_id), "%s", tid);
    request_profile_uid(url, job->user_id, sizeof(job->user_id));

         char err[256] = {0};
         if (cloud_start_job(job, err, sizeof(err)) < 0) {
             free(job);
             char eesc[512], json[768];
             json_escape(err, eesc, sizeof(eesc));
             snprintf(json, sizeof(json), "{\"error\":\"%s\"}", eesc);
             http_json(sock, json);
             return;
         }
         http_json(sock, "{\"ok\":true}");
         return;
     }

     /* GET /api/cloud/upload?idx=N&mode=enc -> FTP encrypted single-save backup */
     if (strcmp(method, "GET") == 0 && strncmp(url, "/api/cloud/upload", 17) == 0) {
         int idx = -1;
         char mode[16] = "enc";
         char *p = strstr(url, "idx=");
         if (p) idx = atoi(p + 4);
         char *mp = strstr(url, "mode=");
         if (mp) url_param_decode(mp + 5, mode, sizeof(mode));
         if (strcmp(mode, "enc") != 0) {
             http_json(sock, "{\"error\":\"Only encrypted cloud backups are supported in Phase 1\"}");
             return;
         }

         scan_saves();
         if (idx < 0 || idx >= g_save_count || g_saves[idx].is_usb) {
             http_json(sock, "{\"error\":\"Invalid system save index\"}");
             return;
         }

         cloud_job_args_t *job = calloc(1, sizeof(*job));
         if (!job) { http_json(sock, "{\"error\":\"Out of memory\"}"); return; }
         job->is_title = 0;
         job->save = g_saves[idx];

         char err[256] = {0};
         if (cloud_start_job(job, err, sizeof(err)) < 0) {
             free(job);
             char eesc[512], json[768];
             json_escape(err, eesc, sizeof(eesc));
             snprintf(json, sizeof(json), "{\"error\":\"%s\"}", eesc);
             http_json(sock, json);
             return;
         }
         http_json(sock, "{\"ok\":true}");
         return;
     }

     /* POST /api/upload_key -> upload PS4 .bin sealed key for decrypt */
     if (strcmp(method, "POST") == 0 && strcmp(url, "/api/upload_key") == 0) {
         size_t clen = 0;
         char *cl = strcasestr(req, "Content-Length:");
         if (cl) clen = strtoul(cl + 15, NULL, 10);
         if (clen == 0 || clen > 4096) {
             http_json(sock, "{\"error\":\"Invalid key size\"}"); return;
         }
         char *body_start = strstr(req, "\r\n\r\n");
         if (!body_start) { http_json(sock, "{\"error\":\"Bad request\"}"); return; }
         body_start += 4;
         size_t body_in_buf = n - (body_start - req);
         if (body_in_buf > clen) body_in_buf = clen;

         mkdir("/data/save_files", 0777);
         int fd = open("/data/save_files/_tmp_key.bin", O_CREAT | O_WRONLY | O_TRUNC, 0755);
         if (fd < 0) { http_json(sock, "{\"error\":\"Cannot create key file\"}"); return; }
         if(receive_web_image(sock,fd,"/data/save_files/_tmp_key.bin",body_start,body_in_buf,clen,iobuf)<0)return;
         size_t received=clen;
         printf("[Flan Saves] upload_key: received %zu bytes\n", received);
         http_json(sock, "{\"ok\":true}");
         return;
     }

     /* POST /api/decrypt_upload -> upload encrypted save, get decrypted .zip */
     if (strcmp(method, "POST") == 0 && strncmp(url, "/api/decrypt_upload", 19) == 0) {
         size_t clen = 0;
         char *cl = strcasestr(req, "Content-Length:");
         if (cl) clen = strtoul(cl + 15, NULL, 10);
         if (clen == 0 || clen > (size_t)2 * 1024 * 1024 * 1024) {
             http_json(sock, "{\"error\":\"Invalid size\"}"); return;
         }
         char *body_start = strstr(req, "\r\n\r\n");
         if (!body_start) { http_json(sock, "{\"error\":\"Bad request\"}"); return; }
         body_start += 4;
         size_t body_in_buf = n - (body_start - req);

         g_encrypted_name[0] = 0;
         char *dec_name = strstr(url, "name=");
         if (dec_name) {
             char *r = dec_name + 5, *w = g_encrypted_name;
             while (*r && *r != '&' && w < g_encrypted_name + sizeof(g_encrypted_name) - 1) {
                 if (*r == '%' && r[1] && r[2]) {
                     char hex[3] = {r[1], r[2], 0};
                     *w++ = (char)strtol(hex, NULL, 16);
                     r += 3;
                 } else *w++ = *r++;
             }
             *w = 0;
             if (!chives_path_safe(g_encrypted_name) || strchr(g_encrypted_name, '/')) {
                 g_encrypted_name[0] = 0;
                 http_json(sock,"{\"error\":\"Invalid encrypted save name\"}"); return;
             }
         }

         mkdir("/data/save_files", 0777);
         int is_ps4_dec = (strstr(url, "ps4=1") != NULL);
         const char *tmp = is_ps4_dec ? "/data/save_files/sdimg__tmp_dec" : "/data/save_files/_tmp_dec";
         int fd = open(tmp, O_CREAT | O_WRONLY | O_TRUNC, 0755);
         if (fd < 0) { http_json(sock, "{\"error\":\"Cannot create temp file\"}"); return; }
         if (body_in_buf > clen) body_in_buf = clen;
         if(receive_web_image(sock,fd,tmp,body_start,body_in_buf,clen,iobuf)<0)return;
         size_t received=clen;
         printf("[Flan Saves] decrypt_upload: received %zu bytes (ps4=%d)\n", received, is_ps4_dec);

         /* For PS4, rename uploaded key to match the expected .bin path */
         if (is_ps4_dec)
             rename("/data/save_files/_tmp_key.bin", "/data/save_files/_tmp_dec.bin");

         int ret = mount_by_path(tmp);
         if (ret < 0) {
             unlink(tmp);
             char json[128];
             snprintf(json, sizeof(json), "{\"error\":\"Mount failed: %d\"}", ret);
             http_json(sock, json); return;
         }

         /* Mount succeeded — return JSON with download URL instead of streaming zip
          * on the same connection (avoids browser XHR issues with large blob responses) */
         char sfo_path[MAX_PATH_LEN], json[256];
         sfo_info_t sfo;
         snprintf(sfo_path, sizeof(sfo_path), "%s/sce_sys/param.sfo", g_mount_point);
         /* PS5: restore real metadata from the header blob (in-PFS is zeroed) */
         if (!is_ps4_dec && ps5param_cached_for_mount(g_mount_point)) {
             if (install_sfo_file(sfo_path, ps5param_cache_data(), ps5param_cache_size()) < 0) {
                 http_json(sock, "{\"error\":\"Cannot restore real PS5 metadata\"}"); return;
             }
             cache_params_hmac_mem(ps5param_cache_data(), ps5param_cache_size());
         }
         parse_sfo(sfo_path, &sfo);
         /* Only include a safe title ID; missing/zeroed SFOs can still be downloaded. */
         if (strlen(sfo.title_id) != 9 ||
             (strncmp(sfo.title_id, "CUSA", 4) != 0 && strncmp(sfo.title_id, "PPSA", 4) != 0) ||
             strspn(sfo.title_id + 4, "0123456789") != 5)
             sfo.title_id[0] = '\0';
         snprintf(json, sizeof(json),
                  "{\"ok\":true,\"download\":\"/api/download\",\"title_id\":\"%s\"}", sfo.title_id);
         http_json(sock, json);
         return;
     }

     /* POST /api/import_encrypted?uid=<hex>&ps4=1 -> upload encrypted save, mount, check SFO + AID */
     if (strcmp(method, "POST") == 0 && strncmp(url, "/api/import_encrypted", 21) == 0) {
         size_t clen = 0;
         char *cl = strcasestr(req, "Content-Length:");
         if (cl) clen = strtoul(cl + 15, NULL, 10);
         if (clen == 0 || clen > (size_t)2 * 1024 * 1024 * 1024) {
             http_json(sock, "{\"error\":\"Invalid size\"}"); return;
         }
         char *body_start = strstr(req, "\r\n\r\n");
         if (!body_start) { http_json(sock, "{\"error\":\"Bad request\"}"); return; }
         body_start += 4;
         size_t body_in_buf = n - (body_start - req);

         int is_ps4_imp = (strstr(url, "ps4=1") != NULL);
         mkdir("/data/save_files", 0777);
         const char *tmp = is_ps4_imp ? "/data/save_files/sdimg__tmp_import" : "/data/save_files/_tmp_import";
         int fd = open(tmp, O_CREAT | O_WRONLY | O_TRUNC, 0755);
         if (fd < 0) { http_json(sock, "{\"error\":\"Cannot create temp file\"}"); return; }
         if (body_in_buf > clen) body_in_buf = clen;
         write(fd, body_start, body_in_buf);
         size_t received = body_in_buf;
         while (received < clen) {
             char *buf = iobuf;
             size_t want = BUF_SIZE < (clen - received) ? BUF_SIZE : (clen - received);
             ssize_t r = recv_all(sock, buf, want);
             if (r <= 0) break;
             write(fd, buf, r);
             received += r;
         }
         close(fd);
         printf("[Flan Saves] import_encrypted: received %zu bytes (ps4=%d)\n", received, is_ps4_imp);

         /* For PS4, rename uploaded key to match */
         if (is_ps4_imp)
             rename("/data/save_files/_tmp_key.bin", "/data/save_files/_tmp_import.bin");

         /* Mount the encrypted image */
         int ret = mount_by_path(tmp);
         if (ret < 0) {
             unlink(tmp);
             char json[128];
             snprintf(json, sizeof(json), "{\"error\":\"Mount failed: %d\"}", ret);
             http_json(sock, json); return;
         }

         /* Parse param.sfo from mounted save */
         char sfo_path[MAX_PATH_LEN];
         snprintf(sfo_path, sizeof(sfo_path), "%s/sce_sys/param.sfo", g_mount_point);
         /* PS5: restore real metadata from the header blob before parsing so the
          * UI sees title/dir/account instead of a zeroed placeholder. */
         if (!is_ps4_imp && ps5param_cached_for_mount(g_mount_point)) {
             if (install_sfo_file(sfo_path, ps5param_cache_data(), ps5param_cache_size()) < 0) {
                 http_json(sock, "{\"error\":\"Cannot restore real PS5 metadata\"}"); return;
             }
             cache_params_hmac_mem(ps5param_cache_data(), ps5param_cache_size());
         }
         sfo_info_t sfo;
         int sfo_ret = parse_sfo(sfo_path, &sfo);
         if (sfo_ret == -1 && !is_ps4_imp && mount_nested_save_image(tmp,g_mount_point) >= 0) {
             if (ps5param_cached_for_mount(g_mount_point)) {
                 if (install_sfo_file(sfo_path,ps5param_cache_data(),ps5param_cache_size()) < 0) {
                     http_json(sock,"{\"error\":\"Cannot restore real PS5 metadata\"}"); return;
                 }
                 cache_params_hmac_mem(ps5param_cache_data(),ps5param_cache_size());
             }
             sfo_ret=parse_sfo(sfo_path,&sfo);
         }
         if (sfo_ret == -2) {
             /* Zeroed SFO — keep mounted, let UI handle via doImportFinish */
             printf("[Flan Saves] import_encrypted: zeroed param.sfo, passing to UI\n");
             char json[128];
             snprintf(json, sizeof(json),
                      "{\"ok\":true,\"sfo_zeroed\":true,\"title_id\":\"\",\"dir_name\":\"\","
                      "\"main_title\":\"\",\"match\":true,\"exists\":false}");
             http_json(sock, json);
             return;
         }
         if (sfo_ret < 0) {
             unmount_save(); unlink(tmp);
             http_json(sock, "{\"error\":\"Cannot parse param.sfo\"}"); return;
         }
         if (!sfo.title_id[0] || !sfo.dir_name[0]) {
             unmount_save(); unlink(tmp);
             http_json(sock, "{\"error\":\"param.sfo missing TITLE_ID or SAVEDATA_DIRECTORY\"}"); return;
         }

         /* Detect PS4 vs PS5 from SFO FORMAT field: "obs"=PS4, "ppr"=PS5 */
         g_enc_ps4 = sfo_is_ps4(&sfo, g_enc_ps4);
         printf("[Flan Saves] import_encrypted: FORMAT=%s -> %s\n",
                sfo.format, g_enc_ps4 ? "PS4" : "PS5");

         /* Get user's account_id for comparison */
         char uid_hex[16] = {0};
         char *uidp = strstr(url, "uid=");
         if (uidp) {
             strncpy(uid_hex, uidp + 4, sizeof(uid_hex) - 1);
             char *amp = strchr(uid_hex, '&');
             if (amp) *amp = 0;
         }
         if (!uid_hex[0]) {
             int local_uid = 0;
             sceUserServiceGetForegroundUser(&local_uid);
             snprintf(uid_hex, sizeof(uid_hex), "%x", (uint32_t)local_uid);
         }

         uint64_t user_aid = 0;
         int user_aid_known = get_account_id_for_user(uid_hex, &user_aid) == 0;

         int match = !user_aid_known || (sfo.account_id == user_aid);

         /* Check if save already exists on system */
         char exist_path[MAX_PATH_LEN];
         snprintf(exist_path, sizeof(exist_path), "/user/home/%s/%s/%s/sdimg_%s",
                  uid_hex, g_enc_ps4 ? "savedata" : "savedata_prospero",
                  sfo.title_id, sfo.dir_name);
         struct stat ex_st;
         int exists = (stat(exist_path, &ex_st) == 0) ? 1 : 0;

         logprintf("[Flan Saves] import_encrypted: title=%s dir=%s save_aid=%llx user_aid=%llx match=%d exists=%d\n",
                sfo.title_id, sfo.dir_name,
                (unsigned long long)sfo.account_id, (unsigned long long)user_aid, match, exists);

         char json[512];
         snprintf(json, sizeof(json),
                  "{\"ok\":true,\"title_id\":\"%s\",\"dir_name\":\"%s\",\"main_title\":\"%s\","
                  "\"save_aid\":\"%016llX\",\"user_aid\":\"%016llX\",\"match\":%s,\"exists\":%s}",
                  sfo.title_id, sfo.dir_name, sfo.main_title,
                  (unsigned long long)sfo.account_id, (unsigned long long)user_aid,
                  match ? "true" : "false", exists ? "true" : "false");
         http_json(sock, json);
         return;
     }

     /* POST /api/encrypt_upload?aid=<optional hex> -> upload .zip, get encrypted save */
     if (strcmp(method, "POST") == 0 && strncmp(url, "/api/encrypt_upload", 19) == 0) {
         size_t clen = 0;
         char *cl = strcasestr(req, "Content-Length:");
         if (cl) clen = strtoul(cl + 15, NULL, 10);
         if (clen == 0 || clen > (size_t)2 * 1024 * 1024 * 1024) {
             http_json(sock, "{\"error\":\"Invalid size\"}"); return;
         }
         char *body_start = strstr(req, "\r\n\r\n");
         if (!body_start) { http_json(sock, "{\"error\":\"Bad request\"}"); return; }
         body_start += 4;
         size_t body_in_buf = n - (body_start - req);

         uint8_t *tar_data = malloc(clen);
         if (!tar_data) { http_json(sock, "{\"error\":\"Out of memory\"}"); return; }
         if (body_in_buf > clen) body_in_buf = clen;
         memcpy(tar_data, body_start, body_in_buf);
         size_t received = body_in_buf;
         while (received < clen) {
             ssize_t r = recv_all(sock, tar_data + received, clen - received);
             if (r <= 0) break;
             received += r;
         }
         printf("[Flan Saves] encrypt_upload: received %zu bytes zip\n", received);
         chives_geometry_t original;
         int preserve_geometry = chives_zip_geometry(tar_data,received,&original);
         if (received != clen || preserve_geometry < 0 || (preserve_geometry && original.is_ps4)) {
             free(tar_data);
             http_json(sock,"{\"error\":\"Invalid ZIP or incompatible PS5 save metadata\"}"); return;
         }
         snprintf(g_encrypted_name,sizeof(g_encrypted_name),"%s",
                  preserve_geometry ? original.encrypted_name : "");

         if (g_mounted && unmount_save() < 0) {
             free(tar_data);
             http_json(sock,"{\"error\":\"Cannot finalize the previous mount; new image was not created\"}"); return;
         }
         mkdir("/data/save_files", 0777);
         const char *tmp = "/data/save_files/_tmp_enc";
         unlink(tmp);
         kernel_set_ucred_authid(getpid(), 0x4800000000000010ULL);

         /* Size: data + 25% overhead + 4MB, min 32MB, aligned to 32K */
         uint64_t img_size = clen + (clen / 4) + (4 * 1024 * 1024);
         if (img_size < 32 * 1024 * 1024)
             img_size = 32 * 1024 * 1024;
         img_size = ((img_size + 32767) / 32768) * 32768;
         if (preserve_geometry)
             img_size = original.block_count * (uint64_t)original.block_size_bytes;

         int native_allocation = preserve_geometry && chives_zip_physical_sfo(tar_data,received,&original);
         int reuse_cow = 0;
         if (preserve_geometry && original.fs_ext) {
             reuse_cow = chives_zip_write_original_image(tar_data,received,tmp,img_size);
             if (reuse_cow <= 0) {
                 free(tar_data); unlink(tmp);
                 http_json(sock,"{\"error\":\"CoW encryption requires the original PS5IMAGE; decrypt again with the updated SaveMgr\"}");
                 return;
             }
             goto cow_image_ready;
         }

         /* Step 1: Create file and allocate space (same as mkpfs) */
         int imgfd = open(tmp, O_CREAT | O_TRUNC | O_RDWR, 0777);
         if (imgfd < 0) {
             free(tar_data);
             http_json(sock, "{\"error\":\"Cannot create temp file\"}"); return;
         }
         int ret = sceFsUfsAllocateSaveData(imgfd, img_size, native_allocation ? 0x80 : 0, NULL);
         if (ret < 0 && native_allocation) {
             int allocation_errno = errno;
             close(imgfd); free(tar_data); unlink(tmp);
             char json[256];
             snprintf(json,sizeof(json),"{\"error\":\"Native PS5 allocation flags=0x80 failed: ret=%d (0x%x) errno=%d; ordinary-file fallback blocked\"}",ret,(unsigned)ret,allocation_errno);
             http_json(sock,json); return;
         }
         if (ret < 0) {
             printf("[Flan Saves] UfsAllocate failed (0x%x), using ftruncate\n", ret);
             if (ftruncate(imgfd, img_size) < 0) {
                 close(imgfd); free(tar_data); unlink(tmp);
                 http_json(sock, "{\"error\":\"Cannot allocate image\"}"); return;
             }
         }
         close(imgfd);
         printf("[Flan Saves] Created image file %llu bytes\n", (unsigned long long)img_size);

         /* Step 2: Format PPR and initialize its metadata region. */
         CreateOpt copt;
         memset(&copt, 0, sizeof(copt));
         sceFsInitCreatePfsSaveDataOpt(&copt);
         if (preserve_geometry) chives_apply_opt(&copt,&original);
         copt.flags[1] = native_allocation ? 0 : 0x02;
         if (!g_pprCreate) {
             free(tar_data); unlink(tmp);
             http_json(sock, "{\"error\":\"PprCreate not available\"}"); return;
         }
         ret = chives_ppr_create(&copt, tmp, img_size, preserve_geometry ? &original : NULL, native_allocation);
         printf("[Flan Saves] PprCreate returned 0x%x\n", ret);
         if (ret < 0) {
             free(tar_data); unlink(tmp);
             char json[128];
             snprintf(json, sizeof(json), "{\"error\":\"Format PFS failed: 0x%x\"}", ret);
             http_json(sock, json); return;
         }
         if (preserve_geometry && chives_verify_created(tmp,&original) < 0) {
             free(tar_data); unlink(tmp);
             http_json(sock,"{\"error\":\"Formatter geometry mismatch\"}"); return;
         }
         printf("[Flan Saves] Formatted PFS image OK\n");

 cow_image_ready:

         /* Step 3: Recover the sealed key generated by the native PPR formatter. */
         snprintf(g_mount_point, sizeof(g_mount_point), "/data/mount_sd");
         mkdir(g_mount_point, 0777);
         MountOpt emopt;
         memset(&emopt, 0, sizeof(emopt));
         sceFsInitMountSaveDataOpt(&emopt);
         emopt.budgetid = "system";
         signal(SIGPIPE, SIG_DFL);
         g_mount_error[0] = 0;
         ret = mount_by_path_at_checked(tmp, "/data/mount_sd", 1, 1);
         signal(SIGPIPE, SIG_IGN);
         if (ret < 0) {
             free(tar_data); unlink(tmp);
             char json[1024];
             if (g_mount_error[0]) {
                 char escaped[768]; chives_escape(g_mount_error,escaped,sizeof(escaped));
                 snprintf(json,sizeof(json),"{\"error\":\"%s\"}",escaped);
             } else snprintf(json, sizeof(json), "{\"error\":\"Mount failed: 0x%x\"}", ret);
             http_json(sock, json); return;
         }
         snprintf(g_mounted_path, sizeof(g_mounted_path), "%s", tmp);
         g_local_copy[0] = 0;
         g_mounted = 1;
         printf("[Flan Saves] Mounted new PFS (handle=%d)\n", ret);

         /* Step 4: Extract zip into mounted PFS */
         int files = extract_zip(g_mount_point, tar_data, received);
         if (files >= 0 && restore_legacy_sfo_from_zip(tar_data,received,g_mount_point) < 0)
             files = -1;
         free(tar_data);
         if (files < 0) {
             if (unmount_save() >= 0) unlink(tmp);
             http_json(sock,"{\"error\":\"Failed to copy ZIP files into the save image\"}"); return;
         }
         sync();
         printf("[Flan Saves] Extracted %d files for encrypt\n", files);

         /* A decrypted save downloaded from a PS5 console carries the real
          * param.sfo (recovered from the PS5PARAM blob).  Make sure it lands at
          * the PFS root even if the zip is rooted at <title_id>/<save_name>/. */
         {
             char found_sfo[MAX_PATH_LEN];
             char root_sfo[MAX_PATH_LEN];
             snprintf(root_sfo, sizeof(root_sfo), "%s/sce_sys/param.sfo", g_mount_point);
             if (find_real_sfo(g_mount_point, found_sfo, sizeof(found_sfo), 0) == 0) {
                 if (strcmp(found_sfo, root_sfo) != 0) {
                     int rfd = open(found_sfo, O_RDONLY);
                     if (rfd >= 0) {
                         struct stat rs;
                         if (fstat(rfd, &rs) == 0 && rs.st_size >= 20 && rs.st_size <= 0x8000) {
                             uint8_t *rb = malloc((size_t)rs.st_size);
                             if (rb) {
                                 ssize_t rn = read(rfd, rb, (size_t)rs.st_size);
                                 if (rn == rs.st_size)
                                     install_sfo_file(root_sfo, rb, (uint32_t)rn);
                                 free(rb);
                             }
                         }
                         close(rfd);
                     }
                 }
             } else {
                 logprintf("[Flan Saves] encrypt_upload: no real param.sfo in upload; leaving PFS copy as-is\n");
             }
         }

         /* Optional: patch account ID in param.sfo */
         char *ap = strstr(url, "aid=");
         if (ap) {
             char aid_hex[64] = {0};
             strncpy(aid_hex, ap + 4, sizeof(aid_hex) - 1);
             char *rp2 = aid_hex, *wp2 = aid_hex;
             while (*rp2 && *rp2 != '&') {
                 if (*rp2 == '%' && rp2[1] && rp2[2]) {
                     char hx[3] = {rp2[1], rp2[2], 0};
                     *wp2++ = (char)strtol(hx, NULL, 16);
                     rp2 += 3;
                 } else { *wp2++ = *rp2++; }
             }
             *wp2 = 0;
             char *hs = aid_hex;
             if (hs[0] == '0' && (hs[1] == 'x' || hs[1] == 'X')) hs += 2;
             if (strlen(hs) == 16) {
                 uint8_t new_aid[8];
                 if (sfo_account_from_hex(hs, new_aid) < 0) {
                     http_json(sock, "{\"error\":\"Invalid Account ID\"}"); return;
                 }
                 char sfo_path[MAX_PATH_LEN];
                 snprintf(sfo_path, sizeof(sfo_path), "%s/sce_sys/param.sfo", g_mount_point);
                 int patch_result;
                 if (preserve_geometry && original.fs_ext && ps5param_cached_for_mount(g_mount_point)) {
                     const char *temp = "/data/save_files/_cow_sfo_patch";
                     int fd = open(temp,O_CREAT|O_WRONLY|O_TRUNC,0755);
                     if (fd < 0 || write(fd,ps5param_cache_data(),ps5param_cache_size()) != (ssize_t)ps5param_cache_size())
                         patch_result = -1;
                     else
                         patch_result = 0;
                     if (fd >= 0) close(fd);
                     if (!patch_result) patch_result = patch_sfo_account(temp,new_aid,NULL);
                     if (!patch_result) {
                         static uint8_t updated[0x8000];
                         fd = open(temp,O_RDONLY);
                         ssize_t n = fd >= 0 ? read(fd,updated,sizeof(updated)) : -1;
                         if (fd >= 0) close(fd);
                         if (n != (ssize_t)ps5param_cache_size() ||
                             ps5param_cache_replace(updated,(uint32_t)n) < 0)
                             patch_result = -1;
                     }
                     unlink(temp);
                 } else {
                     patch_result = patch_sfo_account(sfo_path,new_aid,NULL);
                 }
                 if (patch_result < 0) {
                     http_json(sock, "{\"error\":\"Failed to write and verify Account ID in param.sfo\"}"); return;
                 }
             }
         }

         /* Capture the final SFO (including any account patch) for the header
          * blob before unmounting clears the mount point. */
         int enc_blob_sfo_fresh = g_image_fresh;
         uint8_t enc_blob_sfo[0x8000];
         uint32_t enc_blob_sfo_len = 0;
         {
             char root_sfo[MAX_PATH_LEN];
             snprintf(root_sfo, sizeof(root_sfo), "%s/sce_sys/param.sfo", g_mount_point);
             int sn;
             if (preserve_geometry && original.fs_ext && ps5param_cached_for_mount(g_mount_point)) {
                 sn = (int)ps5param_cache_size();
                 memcpy(enc_blob_sfo,ps5param_cache_data(),sn);
             } else {
                 sn = read_sfo_file(root_sfo, enc_blob_sfo, sizeof(enc_blob_sfo) - 20);
             }
             if (sn <= 0) {
                 if (preserve_geometry && original.has_fs_ext && !original.fs_ext) {
                     logprintf("[Flan Saves] Physical container has no param.sfo; preserving its original layout\n");
                 } else {
                     logprintf("[Flan Saves] final SFO read failed: path=%s result=%d\n", root_sfo, sn);
                     http_json(sock, "{\"error\":\"Cannot read complete final PS5 param.sfo; output was not published or installed\"}"); return;
                 }
             } else enc_blob_sfo_len = (uint32_t)sn;
         }

         if(unmount_save()<0){
             http_json(sock,"{\"error\":\"Native save finalization failed; encrypted output was not published\"}");return;
         }

         /* Store and verify the real metadata before accepting encrypted output. */
         if (enc_blob_sfo_len) {
             int wr = finalize_ps5_sfo(tmp, enc_blob_sfo, enc_blob_sfo_len, enc_blob_sfo_fresh);
             if (wr < 0) {
                 http_ps5param_failure(sock); return;
             } else
                 logprintf("[Flan Saves] PS5PARAM: finalized real param.sfo (%u B)\n",
                           enc_blob_sfo_len);
         }

         struct stat est;
         if (stat(tmp, &est) < 0) {
             unlink(tmp);
             http_json(sock, "{\"error\":\"Encrypted image not found\"}"); return;
         }
         char json[2048],warning[768],encrypted_name[512];
         json_escape(ps5param_warning(),warning,sizeof(warning));
         chives_escape(g_encrypted_name,encrypted_name,sizeof(encrypted_name));
         snprintf(json,sizeof(json),"{\"ok\":true,\"size\":%lld,\"warning\":\"%s\",\"encrypted_name\":\"%s\"}",
                  (long long)est.st_size,warning,encrypted_name);
         http_json(sock, json);
         return;
     }

     /* GET /api/encrypt_download?name=<optional> -> serve the encrypted file */
     if (strcmp(method, "GET") == 0 && strncmp(url, "/api/encrypt_download", 21) == 0) {
         const char *tmp = "/data/save_files/_tmp_enc";
         struct stat est;
         if (stat(tmp, &est) < 0) {
             http_json(sock, "{\"error\":\"No encrypted file\"}"); return;
         }
         char dlname[512] = "encrypted_save";
         if (g_encrypted_name[0]) {
             snprintf(dlname,sizeof(dlname),"%s",g_encrypted_name);
         } else {
             char *np = strstr(url, "name=");
             if (np) {
                 strncpy(dlname, np + 5, sizeof(dlname) - 1);
                 dlname[sizeof(dlname) - 1] = 0;
                 char *r = dlname, *w = dlname;
                 while (*r && *r != '&') {
                     if (*r == '%' && r[1] && r[2]) {
                         char hex[3] = {r[1], r[2], 0};
                         *w++ = (char)strtol(hex, NULL, 16);
                         r += 3;
                     } else { *w++ = *r++; }
                 }
                 *w = 0;
             }
         }
         char zip_name[600];
         snprintf(zip_name,sizeof(zip_name),"%s.zip",dlname);
         zip_file_t zfiles[1] = {{tmp,dlname}};
         char hdr[1024];
         int hlen = snprintf(hdr, sizeof(hdr),
             "HTTP/1.1 200 OK\r\n"
             "Content-Type: application/zip\r\n"
             "Content-Disposition: attachment; filename=\"%s\"\r\n"
             "Access-Control-Allow-Origin: *\r\n"
             "Connection: close\r\n\r\n", zip_name);
         send(sock, hdr, hlen, 0);
         zip_send_files(sock,zfiles,1,iobuf);
         unlink(tmp);
         return;
     }

     /* GET /api/resign_download?name=<optional>&ps4=1 -> serve the resigned file */
     if (strcmp(method, "GET") == 0 && strncmp(url, "/api/resign_download", 20) == 0) {
         int is_ps4 = (strstr(url, "ps4=1") != NULL);
         const char *tmp = is_ps4 ? "/data/save_files/sdimg__tmp_resign" : "/data/save_files/_tmp_resign";
         struct stat rst;
         if (stat(tmp, &rst) < 0) {
             http_json(sock, "{\"error\":\"No resigned file\"}"); return;
         }
         char dlname[512] = "resigned_save";
         char *np = strstr(url, "name=");
         if (np) {
             strncpy(dlname, np + 5, sizeof(dlname) - 1);
             dlname[sizeof(dlname) - 1] = 0;
             char *r = dlname, *w = dlname;
             while (*r && *r != '&') {
                 if (*r == '%' && r[1] && r[2]) {
                     char hex[3] = {r[1], r[2], 0};
                     *w++ = (char)strtol(hex, NULL, 16);
                     r += 3;
                 } else { *w++ = *r++; }
             }
             *w = 0;
         }

         if (is_ps4) {
             /* PS4: zip both sdimg_ image and .bin key */
             const char *bin_tmp = "/data/save_files/_tmp_resign.bin";
             char img_name[512], key_name[512], zip_name[512];
             /* Strip sdimg_ prefix from dlname if present for key naming */
             const char *base = dlname;
             if (strncmp(base, "sdimg_", 6) == 0) base += 6;
             snprintf(img_name, sizeof(img_name), "sdimg_%s", base);
             snprintf(key_name, sizeof(key_name), "%s.bin", base);
             snprintf(zip_name, sizeof(zip_name), "%s.zip", base);

             zip_file_t zfiles[2] = {
                 { tmp,     img_name },
                 { bin_tmp, key_name }
             };
             char hdr[1024];
             int hlen = snprintf(hdr, sizeof(hdr),
                 "HTTP/1.1 200 OK\r\n"
                 "Content-Type: application/zip\r\n"
                 "Content-Disposition: attachment; filename=\"%s\"\r\n"
                 "Access-Control-Allow-Origin: *\r\n"
                 "Connection: close\r\n\r\n", zip_name);
             send(sock, hdr, hlen, 0);
             zip_send_files(sock, zfiles, 2, iobuf);
             unlink(tmp);
             unlink(bin_tmp);
         } else {
             int fd = open(tmp, O_RDONLY);
             if (fd < 0) {
                 http_json(sock, "{\"error\":\"Cannot read file\"}"); return;
             }
             char hdr[1024];
             int hlen = snprintf(hdr, sizeof(hdr),
                 "HTTP/1.1 200 OK\r\n"
                 "Content-Type: application/octet-stream\r\n"
                 "Content-Disposition: attachment; filename=\"%s\"\r\n"
                 "Content-Length: %lld\r\n"
                 "Access-Control-Allow-Origin: *\r\n"
                 "Connection: close\r\n\r\n", dlname, (long long)rst.st_size);
             send(sock, hdr, hlen, 0);
             char *buf = iobuf;
             ssize_t nr;
             while ((nr = read(fd, buf, BUF_SIZE)) > 0)
                 send(sock, buf, nr, 0);
             close(fd);
             unlink(tmp);
         }
         return;
     }

     /* POST /api/upload_file?name=<path> -> write raw file into mounted save */
     if (strcmp(method, "POST") == 0 && strncmp(url, "/api/upload_file", 16) == 0) {
         if (!g_mounted) { http_json(sock, "{\"error\":\"No save mounted\"}"); return; }

         char fname[512] = {0};
         char *np = strstr(url, "name=");
         if (np) {
             strncpy(fname, np + 5, sizeof(fname) - 1);
             /* URL-decode %xx sequences */
             char *r = fname, *w = fname;
             while (*r) {
                 if (*r == '%' && r[1] && r[2]) {
                     char hex[3] = {r[1], r[2], 0};
                     *w++ = (char)strtol(hex, NULL, 16);
                     r += 3;
                 } else { *w++ = *r++; }
             }
             *w = 0;
         }
         if (!fname[0]) { http_json(sock, "{\"error\":\"Missing name param\"}"); return; }
         if (!chives_path_safe(fname) || chives_is_sidecar(fname)) {
             http_json(sock,"{\"error\":\"chives.json is metadata and cannot be uploaded into PFS\"}"); return;
         }

         size_t clen = 0;
         char *cl = strcasestr(req, "Content-Length:");
         if (cl) clen = strtoul(cl + 15, NULL, 10);
         if (clen > (size_t)2 * 1024 * 1024 * 1024) {
             http_json(sock, "{\"error\":\"File too large\"}"); return;
         }

         char *body_start = strstr(req, "\r\n\r\n");
         if (!body_start) { http_json(sock, "{\"error\":\"Bad request\"}"); return; }
         body_start += 4;
         size_t body_in_buf = n - (body_start - req);

         uid_t owner = pfs_owner_for_path(fname);
         char filepath[MAX_PATH_LEN];
         snprintf(filepath, sizeof(filepath), "%s/%s", g_mount_point, fname);

         /* Create parent dirs */
         char *slash = filepath + strlen(g_mount_point) + 1;
         while ((slash = strchr(slash, '/')) != NULL) {
             *slash = 0; mkdir(filepath, 0777); chown(filepath,owner,0); *slash = '/'; slash++;
         }

         int fd = open(filepath, O_CREAT | O_WRONLY | O_TRUNC, 0777);
         if (fd < 0) {
             char json[256];
             snprintf(json, sizeof(json), "{\"error\":\"Cannot create %s\"}", fname);
             http_json(sock, json); return;
         }

         if (body_in_buf > clen) body_in_buf = clen;
         pfs_log_snapshot_t log_before = pfs_log_snapshot();
         garlic_upload_t progress = { .expected = clen,
                                      .crc = UINT32_C(0xffffffff) };
         garlic_upload_receive(fd,body_start,body_in_buf,&progress,iobuf,BUF_SIZE,
                               upload_socket_receive,&sock);
         if (garlic_upload_finish(fd,filepath,&progress,iobuf,BUF_SIZE) < 0) {
             pfs_log_snapshot_t log_after = pfs_log_snapshot();
             garlic_pfs_diag_t native_diag;
             memset(&native_diag,0,sizeof(native_diag));
             int has_native_diag = log_after.bytes && garlic_pfs_diag_find(
                 log_before.bytes,log_before.size,log_after.bytes,log_after.size,
                 progress.error,&native_diag);
             int log_error = log_after.error ? log_after.error : log_before.error;
             free(log_before.bytes); free(log_after.bytes);
             char error_text[1024], escaped[2048], json[3584];
             snprintf(error_text,sizeof(error_text),
                 "Upload %s failed: errno=%d (%s); received=%zu/%zu, written=%zu/%zu, file_size=%lld; offset=%zu request=%zu result=%lld",
                 progress.stage,progress.error,strerror(progress.error),progress.received,
                 progress.expected,progress.written,progress.expected,(long long)progress.actual_size,
                 progress.last_write_offset,progress.last_write_request,(long long)progress.last_write_result);
             size_t error_len = strlen(error_text);
             if (has_native_diag) {
                 snprintf(error_text+error_len,sizeof(error_text)-error_len,"; %s kernel: %s",
                          native_diag.fresh ? "new" : "recent (freshness unknown)",native_diag.text);
             } else if (log_error) {
                 snprintf(error_text+error_len,sizeof(error_text)-error_len,
                          "; kernel log unavailable errno=%d",log_error);
             } else {
                 snprintf(error_text+error_len,sizeof(error_text)-error_len,
                          "; no matching new PFS kernel record");
             }
             logprintf("[Flan Saves] %s: %s\n",fname,error_text);
             chives_escape(error_text,escaped,sizeof(escaped));
             snprintf(json,sizeof(json),"{\"error\":\"%s\",\"stage\":\"%s\",\"errno\":%d,"
                 "\"expected\":%zu,\"received\":%zu,\"written\":%zu,\"file_size\":%lld,"
                 "\"write_offset\":%zu,\"write_request\":%zu,\"write_result\":%lld,"
                 "\"kernel_kind\":%d,\"kernel_line\":%d,\"kernel_log_fresh\":%s,\"kernel_log_error\":%d}",
                 escaped,progress.stage,progress.error,progress.expected,progress.received,progress.written,
                 (long long)progress.actual_size,progress.last_write_offset,
                 progress.last_write_request,(long long)progress.last_write_result,
                 native_diag.kind,native_diag.line,native_diag.fresh ? "true" : "false",log_error);
             unlink(filepath);
             http_json(sock,json); return;
         }
         if (chown(filepath,owner,0) < 0) {
             free(log_before.bytes);
             unlink(filepath);
             http_json(sock,"{\"error\":\"Cannot assign save file ownership\"}"); return;
         }
         free(log_before.bytes);
         if (!progress.sync_warning) sync();
         else logprintf("[Flan Saves] %s: fsync errno=%d; sync + length/CRC readback passed\n",
                        fname,progress.sync_warning);
         logprintf("[Flan Saves] %s: buffered upload complete, bytes=%zu writes=%zu block=%u\n",
                   fname,progress.written,progress.write_calls,GARLIC_UPLOAD_BLOCK);

         char json[1280], escaped_name[1024];
         chives_escape(fname,escaped_name,sizeof(escaped_name));
         snprintf(json, sizeof(json), "{\"ok\":true,\"name\":\"%s\",\"size\":%zu,\"sync_fallback_errno\":%d}",
                  escaped_name,progress.received,progress.sync_warning);
         http_json(sock, json);
         return;
     }

     /* POST /api/upload -> zip extract into mounted save */
     if (strcmp(method, "POST") == 0 && strcmp(url, "/api/upload") == 0) {
         if (!g_mounted) { http_json(sock, "{\"error\":\"No save mounted\"}"); return; }

         size_t clen = 0;
         char *cl = strcasestr(req, "Content-Length:");
         if (cl) clen = strtoul(cl + 15, NULL, 10);
         if (clen == 0 || clen > (size_t)2 * 1024 * 1024 * 1024) {
             http_json(sock, "{\"error\":\"Invalid content length\"}");
             return;
         }

         char *body_start = strstr(req, "\r\n\r\n");
         if (!body_start) { http_json(sock, "{\"error\":\"Bad request\"}"); return; }
         body_start += 4;
         size_t body_in_buf = n - (body_start - req);

         uint8_t *body = malloc(clen);
         if (!body) { http_json(sock, "{\"error\":\"Out of memory\"}"); return; }

         if (body_in_buf > clen) body_in_buf = clen;
         memcpy(body, body_start, body_in_buf);
         size_t received = body_in_buf;

         while (received < clen) {
             ssize_t r = recv_all(sock, body + received, clen - received);
             if (r <= 0) break;
             received += r;
         }

         int files = extract_zip(g_mount_point, body, received);
         free(body);
         if (received != clen || files < 0) {
             http_json(sock,"{\"error\":\"ZIP extraction failed; check ZIP layout and image capacity\"}"); return;
         }
         sync();

         char json[128];
         snprintf(json, sizeof(json), "{\"files\":%d}", files);
         http_json(sock, json);
         return;
     }

     /* GET creates an estimated image. POST carries the original chives.json. */
     if ((strcmp(method, "GET") == 0 || strcmp(method, "POST") == 0) &&
         strncmp(url, "/api/create_pfs", 15) == 0) {
         chives_geometry_t original;
         int preserve_geometry = strcmp(method,"POST") == 0;
         if (preserve_geometry) {
             size_t clen=0;
             char *cl=strcasestr(req,"Content-Length:");
             if (cl) clen=strtoul(cl+15,NULL,10);
             char *body=strstr(req,"\r\n\r\n");
             if (!body || !clen || clen > CHIVES_MAX_JSON) {
                 http_json(sock,"{\"error\":\"Invalid chives.json size\"}"); return;
             }
             body+=4;
             char json[CHIVES_MAX_JSON+1];
             size_t got=n-(size_t)(body-req);
             if (got > clen) got=clen;
             memcpy(json,body,got);
             while (got < clen) {
                 ssize_t r=recv_all(sock,json+got,clen-got);
                 if (r <= 0) break;
                 got+=(size_t)r;
             }
             if (got != clen || chives_parse(json,clen,&original) < 0 ||
                 original.is_ps4 != (strstr(url,"ps4=1") != NULL)) {
                 http_json(sock,"{\"error\":\"Invalid or incompatible chives.json geometry\"}"); return;
             }
         }
         snprintf(g_encrypted_name,sizeof(g_encrypted_name),"%s",
                  preserve_geometry ? original.encrypted_name : "");
         if (g_mounted && unmount_save() < 0) {
             http_json(sock,"{\"error\":\"Cannot finalize the previous mount; new image was not created\"}"); return;
         }
         kernel_set_ucred_authid(getpid(), 0x4800000000000010ULL);

         int is_ps4 = (strstr(url, "ps4=1") != NULL);
         g_enc_ps4 = is_ps4;

         /* Parse optional size (default 256MB) */
         uint64_t img_size = 256 * 1024 * 1024;
         char *sp = strstr(url, "size=");
         if (sp) {
             uint64_t req_size = strtoull(sp + 5, NULL, 10);
             if (req_size > 0) {
                 /* Add 25% overhead + 4MB, min 32MB */
                 img_size = req_size + (req_size / 4) + (4 * 1024 * 1024);
                 if (img_size < 32 * 1024 * 1024)
                     img_size = 32 * 1024 * 1024;
             }
         }
         img_size = ((img_size + 32767) / 32768) * 32768;
         if (preserve_geometry) {
             img_size = original.block_count * (uint64_t)original.block_size_bytes;
             logprintf("[Flan Saves] Restoring PFS: blocks=%llu blockSize=%u logical=%llu physical_original=%llu\n",
                 (unsigned long long)original.block_count,original.block_size_bytes,
                 (unsigned long long)img_size,(unsigned long long)original.original_image_size_bytes);
         } else {
             logprintf("[Flan Saves] No chives.json: using estimated image size; SFO blocks do not describe PFS geometry\n");
         }
         if (img_size > CHIVES_MAX_IMAGE) {
             http_json(sock,"{\"error\":\"Requested image exceeds supported size\"}"); return;
         }

         int native_allocation = !is_ps4 && preserve_geometry && original.block_size_bytes == 65536;

         mkdir("/data/save_files", 0777);
         const char *tmp = "/data/save_files/_tmp_enc";
         unlink(tmp);

         uint8_t ckey[0x20] = {0};

         if (is_ps4) {
             /* PS4: generate sealed key, decrypt it, use non-Ppr create */
             uint8_t *kbuf = malloc(0x100);
             if (!kbuf) { http_json(sock, "{\"error\":\"Out of memory\"}"); return; }
             memset(kbuf, 0, 0x100);

             /* Try sbl_srv first, then pfsmgr for sealed key generation */
             int gen_ok = 0;
             int kfd = open("/dev/sbl_srv", O_RDWR);
             if (kfd >= 0) {
                 if (ioctl(kfd, 0x40845303, kbuf) >= 0) gen_ok = 1;
                 close(kfd);
             }
             if (!gen_ok) {
                 memset(kbuf, 0, 0x100);
                 kfd = open("/dev/pfsmgr", O_RDWR);
                 if (kfd >= 0) {
                     if (ioctl(kfd, 0x40845303, kbuf) >= 0) gen_ok = 1;
                     close(kfd);
                 }
             }
             if (!gen_ok) {
                 free(kbuf);
                 http_json(sock, "{\"error\":\"Cannot generate sealed key\"}"); return;
             }
             memcpy(g_sealed_key, kbuf, 96);
             printf("[Flan Saves] create_pfs: PS4 sealed key generated (keyset=%d)\n",
                    (kbuf[9] << 8) | kbuf[8]);

             /* Decrypt sealed key via pfsmgr */
             memset(kbuf, 0, 0x100);
             memcpy(kbuf, g_sealed_key, 96);
             int pfsmgr = open("/dev/pfsmgr", O_RDWR);
             if (pfsmgr < 0) {
                 free(kbuf);
                 http_json(sock, "{\"error\":\"Cannot open pfsmgr\"}"); return;
             }
             int ret = ioctl(pfsmgr, 0xc0845302, kbuf);
             close(pfsmgr);
             if (ret < 0) {
                 free(kbuf);
                 http_json(sock, "{\"error\":\"Cannot decrypt sealed key\"}"); return;
             }
             memcpy(ckey, kbuf + 0x60, 0x20);
             free(kbuf);
             printf("[Flan Saves] create_pfs: PS4 sealed key decrypted OK\n");
         }

         int imgfd = open(tmp, O_CREAT | O_TRUNC | O_RDWR, 0777);
         if (imgfd < 0) {
             http_json(sock, "{\"error\":\"Cannot create temp file\"}"); return;
         }
         int ret = sceFsUfsAllocateSaveData(imgfd, img_size, native_allocation ? 0x80 : 0, NULL);
         if (ret < 0 && native_allocation) {
             int allocation_errno = errno;
             close(imgfd); unlink(tmp);
             char json[256];
             snprintf(json,sizeof(json),"{\"error\":\"Native PS5 allocation flags=0x80 failed: ret=%d (0x%x) errno=%d; ordinary-file fallback blocked\"}",ret,(unsigned)ret,allocation_errno);
             http_json(sock,json); return;
         }
         if (ret < 0) {
             printf("[Flan Saves] UfsAllocate failed (0x%x), using ftruncate\n", ret);
             if (ftruncate(imgfd, img_size) < 0) {
                 close(imgfd); unlink(tmp);
                 http_json(sock, "{\"error\":\"Cannot allocate image\"}"); return;
             }
         }
         close(imgfd);
         printf("[Flan Saves] create_pfs: image %llu bytes\n", (unsigned long long)img_size);

         CreateOpt copt;
         memset(&copt, 0, sizeof(copt));
         sceFsInitCreatePfsSaveDataOpt(&copt);
         if (preserve_geometry) chives_apply_opt(&copt,&original);

         if (is_ps4) {
             /* PS4: use non-Ppr create with decrypted key */
             ret = sceFsCreatePfsSaveDataImage(&copt, tmp, 0, img_size, ckey);
         } else {
             /* PS5: native PPR creation generates its own sealed key. */
             copt.flags[1] = native_allocation ? 0 : 0x02;
            if (!g_pprCreate) {
                 unlink(tmp);
                 http_json(sock, "{\"error\":\"PprCreate not available\"}"); return;
             }
             ret = chives_ppr_create(&copt, tmp, img_size, preserve_geometry ? &original : NULL, native_allocation);
         }
         if (ret < 0) {
             unlink(tmp);
             char json[128];
             snprintf(json, sizeof(json), "{\"error\":\"Format PFS failed: 0x%x\"}", ret);
             http_json(sock, json); return;
         }
         if (preserve_geometry && chives_verify_created(tmp,&original) < 0) {
             unlink(tmp);
             http_json(sock,"{\"error\":\"Formatter geometry mismatch\"}"); return;
         }
         if (!is_ps4 && !preserve_geometry && garlic_creation_record_current(tmp) < 0) {
            http_json(sock, "{\"error\":\"Cannot record fresh image geometry\"}"); return;
        }
        printf("[Flan Saves] create_pfs: formatted OK (%s)\n", is_ps4 ? "PS4" : "PS5");

         snprintf(g_mount_point, sizeof(g_mount_point), "/data/mount_sd");
         mkdir(g_mount_point, 0777);
         MountOpt emopt;
         memset(&emopt, 0, sizeof(emopt));
         sceFsInitMountSaveDataOpt(&emopt);
         emopt.budgetid = "system";
         signal(SIGPIPE, SIG_DFL);
         g_mount_error[0] = 0;
         ret = is_ps4 ? sceFsMountSaveData(&emopt, tmp, g_mount_point, ckey) :
               mount_by_path_at_checked(tmp, "/data/mount_sd", 1, 1);
         signal(SIGPIPE, SIG_IGN);
         if (ret < 0) {
             unlink(tmp);
             char json[1024];
             if (g_mount_error[0]) {
                 char escaped[768]; chives_escape(g_mount_error,escaped,sizeof(escaped));
                 snprintf(json,sizeof(json),"{\"error\":\"%s\"}",escaped);
             } else snprintf(json, sizeof(json), "{\"error\":\"Mount failed: 0x%x\"}", ret);
             http_json(sock, json); return;
         }
         snprintf(g_mounted_path, sizeof(g_mounted_path), "%s", tmp);
         g_local_copy[0] = 0;
         g_mounted = 1;
         printf("[Flan Saves] create_pfs: mounted at %s\n", g_mount_point);

         if (is_ps4) {
            http_json(sock, "{\"ok\":true}");
        } else {
            chives_geometry_t created;
            char response[768];
            if (chives_read_image(tmp, &created) == 0) {
                snprintf(response, sizeof(response),
                         "{\"ok\":true,\"key_recovered\":true,\"native_allocation\":%s,"
                         "\"block_size_bytes\":%u,\"block_count\":%llu,\"fs_ext\":%u,"
                         "\"original_image_size_bytes\":%llu}",
                         native_allocation ? "true" : "false", created.block_size_bytes,
                         (unsigned long long)created.block_count, created.fs_ext,
                         (unsigned long long)created.original_image_size_bytes);
            } else {
                snprintf(response, sizeof(response), "{\"ok\":true,\"key_recovered\":true}");
            }
            http_json(sock, response);
        }
         return;
     }

     /* GET /api/mount_copy?idx=N -> copy save, mount, clear contents */
     if (strcmp(method, "GET") == 0 && strncmp(url, "/api/mount_copy", 15) == 0) {
         if (g_mounted) unmount_save();

         int idx = -1;
         char *p = strstr(url, "idx=");
         if (p) idx = atoi(p + 4);
         if (idx < 0 || idx >= g_save_count) {
             http_json(sock, "{\"error\":\"Invalid index\"}"); return;
         }

         /* a copy must never be made of another save than the one the caller listed */
         if (expect_refused(sock, url, &idx)) return;
         save_entry_t *s = &g_saves[idx];
         struct stat src_st;
         if (stat(s->path, &src_st) == 0 && S_ISDIR(src_st.st_mode)) {
             http_json(sock, "{\"error\":\"This save on the USB drive is a folder of decrypted files. Installing needs the save image, like the one Export to USB keeps in encrypted/.\"}");
             return;
         }
         kernel_set_ucred_authid(getpid(), 0x4800000000000010ULL);

         /* Copy save to temp location */
         const char *tmp = "/data/save_files/_tmp_newenc";
         mkdir("/data/save_files", 0777);
         if (copy_file(s->path, tmp) < 0) {
             http_json(sock, "{\"error\":\"Copy failed\"}"); return;
         }
         chmod(tmp, 0755);

         /* Mount the copy */
         int ret = mount_by_path(tmp);
         if (ret < 0) {
             unlink(tmp);
             char json[128];
             snprintf(json, sizeof(json), "{\"error\":\"Mount failed: %d\"}", ret);
             http_json(sock, json); return;
         }

         /* keep=1: a full copy, for copying a save to another user/account/title (Save Options) */
         g_copy_src[0] = 0;
         if (strstr(url, "keep=1")) {
             if (s->is_ps4) { unmount_save(); unlink(tmp); http_json(sock, "{\"error\":\"PS4 saves can't be copied this way yet\"}"); return; }
             snprintf(g_copy_src, sizeof(g_copy_src), "%s", s->path);
             http_json(sock, "{\"ok\":true,\"kept\":true}");
             return;
         }
         /* Delete all contents */
         delete_recursive(g_mount_point);
         sync();
         printf("[Flan Saves] mount_copy: cleared contents\n");

         /* Return empty file list */
         char json[1024];
         snprintf(json, sizeof(json), "{\"files\":[]}");
         http_json(sock, json);
         return;
     }

     /* GET /api/download_new?aid=<optional hex> -> patch aid, unmount, stream encrypted */
     if (strcmp(method, "GET") == 0 && strncmp(url, "/api/download_new", 17) == 0) {
         if (!g_mounted) {
             http_json(sock, "{\"error\":\"No save mounted\"}"); return;
         }

         uint8_t new_aid[8];
         int resign_account = encrypt_account_from_url(url,new_aid);
         if (resign_account < 0) {
             http_json(sock,"{\"error\":\"Account ID must contain exactly 16 hexadecimal digits\"}"); return;
         }

         /* Re-detect PS4 vs PS5 from SFO FORMAT field */
         {
             char sfo_chk[MAX_PATH_LEN];
             snprintf(sfo_chk, sizeof(sfo_chk), "%s/sce_sys/param.sfo", g_mount_point);
             sfo_info_t sfo_tmp;
             if (parse_sfo(sfo_chk, &sfo_tmp) == 0)
                g_enc_ps4 = sfo_is_ps4(&sfo_tmp, g_enc_ps4);
         }

         /* Apply the reviewed target only when ownership needs a change. */
         if (resign_account) {
             char sfo_path[MAX_PATH_LEN];
             snprintf(sfo_path,sizeof(sfo_path),"%s/sce_sys/param.sfo",g_mount_point);
             int local_uid = 0;
             int have_local_uid = sceUserServiceGetForegroundUser(&local_uid) == 0 && local_uid > 0;
             uint32_t uid = (uint32_t)local_uid;
             const uint32_t *uid_ptr = !g_enc_ps4 && have_local_uid ? &uid : NULL;
             int changes = g_enc_ps4 ? 1 : encrypt_sfo_owner_state(sfo_path,new_aid,uid_ptr);
             if (changes < 0) {
                 http_json(sock,"{\"error\":\"Cannot read Account ID or local user ownership from param.sfo\"}"); return;
             }
             if (!changes) {
                 logprintf(uid_ptr
                     ? "[Flan Saves] Encrypt: Account ID and local user ownership already match; no ownership changes needed\n"
                     : "[Flan Saves] Encrypt: Account ID already matches; active local user unavailable, local ownership left unchanged\n");
             } else {
                 int owner_ret = g_enc_ps4 ? (have_local_uid ? patch_local_sfo_owner(sfo_path,new_aid,
                     (uint32_t)local_uid,1) : -1) : patch_sfo_account(sfo_path,new_aid,uid_ptr);
                 if (owner_ret < 0) {
                     http_json(sock,"{\"error\":\"Cannot restore ownership. PS4 requires a fresh local save for the same game and slot under the target user.\"}"); return;
                 }
                 logprintf(changes == 2
                     ? "[Flan Saves] Encrypt: Account ID already matches; local user ownership updated and verified\n"
                     : "[Flan Saves] Encrypt: target Account ID applied and verified\n");
             }
         }

         int final_sfo_fresh = g_image_fresh;
         uint8_t final_sfo[0x8000];
         int final_sfo_len = 0;
         if (!g_enc_ps4) {
             char sfo_path[MAX_PATH_LEN];
             snprintf(sfo_path, sizeof(sfo_path), "%s/sce_sys/param.sfo", g_mount_point);
             final_sfo_len = read_sfo_file(sfo_path, final_sfo, sizeof(final_sfo) - 20);
             if (final_sfo_len <= 0) {
                 http_json(sock, "{\"error\":\"Cannot read complete final PS5 param.sfo; output was not published\"}"); return;
             }
         }

         /* Save path before unmount clears it */
         char tmp_path[MAX_PATH_LEN];
         snprintf(tmp_path, sizeof(tmp_path), "%s", g_mounted_path);
         if (unmount_save() < 0) {
             http_json(sock,"{\"error\":\"Native save finalization failed; encrypted output was not published\"}"); return;
         }

         if (!g_enc_ps4 && finalize_ps5_sfo(tmp_path, final_sfo, (uint32_t)final_sfo_len, final_sfo_fresh) < 0) {
             http_ps5param_failure(sock); return;
         }

         /* For PS4: write sealed key .bin companion file */
         if (g_enc_ps4) {
             const char *bin_tmp = "/data/save_files/_tmp_enc.bin";
             int bfd = open(bin_tmp, O_CREAT | O_WRONLY | O_TRUNC, 0644);
             if (bfd >= 0) {
                 write(bfd, g_sealed_key, 96);
                 close(bfd);
                 printf("[Flan Saves] download_new: wrote .bin sealed key\n");
             }
         }

         struct stat st;
         if (stat(tmp_path, &st) < 0) {
             unlink(tmp_path);
             http_json(sock, "{\"error\":\"File not found\"}"); return;
         }
         char dlname[512] = "new_save";
         char *np = strstr(url, "name=");
         if (np) {
             strncpy(dlname, np + 5, sizeof(dlname) - 1);
             dlname[sizeof(dlname) - 1] = 0;
             char *r = dlname, *w = dlname;
             while (*r && *r != '&') {
                 if (*r == '%' && r[1] && r[2]) {
                     char hex[3] = {r[1], r[2], 0};
                     *w++ = (char)strtol(hex, NULL, 16);
                     r += 3;
                 } else { *w++ = *r++; }
             }
             *w = 0;
         }
         if (!g_enc_ps4 && g_encrypted_name[0])
             snprintf(dlname,sizeof(dlname),"%s",g_encrypted_name);

         if (g_enc_ps4) {
             /* PS4: zip both sdimg_ image and .bin key together */
             const char *bin_tmp = "/data/save_files/_tmp_enc.bin";
             char img_name[512], key_name[512], zip_name[512];
             snprintf(img_name, sizeof(img_name), "sdimg_%s", dlname);
             snprintf(key_name, sizeof(key_name), "%s.bin", dlname);
             snprintf(zip_name, sizeof(zip_name), "%s_ps4.zip", dlname);

             zip_file_t zfiles[2] = {
                 { tmp_path, img_name },
                 { bin_tmp,  key_name }
             };
             char hdr[1024];
             int hlen = snprintf(hdr, sizeof(hdr),
                 "HTTP/1.1 200 OK\r\n"
                 "Content-Type: application/zip\r\n"
                 "Content-Disposition: attachment; filename=\"%s\"\r\n"
                 "Access-Control-Allow-Origin: *\r\n"
                 "Connection: close\r\n\r\n", zip_name);
             send(sock, hdr, hlen, 0);
             zip_send_files(sock, zfiles, 2, iobuf);
             unlink(tmp_path);
             unlink(bin_tmp);
         } else {
             char zip_name[600];
             snprintf(zip_name,sizeof(zip_name),"%s.zip",dlname);
             zip_file_t zfiles[1] = {{tmp_path,dlname}};
             char hdr[2048];
             int hlen = snprintf(hdr, sizeof(hdr),
                 "HTTP/1.1 200 OK\r\n"
                 "Content-Type: application/zip\r\n"
                 "Content-Disposition: attachment; filename=\"%s\"\r\n"
                 "Access-Control-Allow-Origin: *\r\n"
                 "Access-Control-Expose-Headers: X-Flan-Warning\r\n"
                 "%s%s%s"
                 "Connection: close\r\n\r\n", zip_name,
                 ps5param_warning()[0] ? "X-Flan-Warning: " : "",
                 ps5param_warning(), ps5param_warning()[0] ? "\r\n" : "");
             send(sock, hdr, hlen, 0);
             zip_send_files(sock,zfiles,1,iobuf);
             unlink(tmp_path);
         }
         return;
     }

     /* POST /api/resign?aid=<hex>&ps4=1 -> upload encrypted, change account id, download */
     if (strcmp(method, "POST") == 0 && strncmp(url, "/api/resign", 11) == 0) {
         int is_ps4 = (strstr(url, "ps4=1") != NULL);

         /* Parse account ID from query string */
         char aid_hex[64] = {0};
         char *ap = strstr(url, "aid=");
         if (ap) {
             strncpy(aid_hex, ap + 4, sizeof(aid_hex) - 1);
             char *rp = aid_hex, *wp = aid_hex;
             while (*rp && *rp != '&') {
                 if (*rp == '%' && rp[1] && rp[2]) {
                     char hex[3] = {rp[1], rp[2], 0};
                     *wp++ = (char)strtol(hex, NULL, 16);
                     rp += 3;
                 } else { *wp++ = *rp++; }
             }
             *wp = 0;
         }
         /* Strip 0x prefix if present */
         char *hex_str = aid_hex;
         if (hex_str[0] == '0' && (hex_str[1] == 'x' || hex_str[1] == 'X'))
             hex_str += 2;
         if (strlen(hex_str) != 16) {
             http_json(sock, "{\"error\":\"Account ID must be 16 hex chars (e.g. 0x0000000000000000)\"}");
             return;
         }
         uint8_t new_aid[8];
         if (sfo_account_from_hex(hex_str, new_aid) < 0) {
             http_json(sock, "{\"error\":\"Invalid Account ID\"}"); return;
         }

         /* Receive body */
         size_t clen = 0;
         char *cl = strcasestr(req, "Content-Length:");
         if (cl) clen = strtoul(cl + 15, NULL, 10);
         if (clen == 0 || clen > (size_t)2 * 1024 * 1024 * 1024) {
             http_json(sock, "{\"error\":\"Invalid size\"}"); return;
         }
         char *body_start = strstr(req, "\r\n\r\n");
         if (!body_start) { http_json(sock, "{\"error\":\"Bad request\"}"); return; }
         body_start += 4;
         size_t body_in_buf = n - (body_start - req);

         mkdir("/data/save_files", 0777);
         const char *tmp = "/data/save_files/_tmp_resign";
         /* PS4: name as sdimg_ so mount_by_path detects it */
         if (is_ps4) tmp = "/data/save_files/sdimg__tmp_resign";
         int fd = open(tmp, O_CREAT | O_WRONLY | O_TRUNC, 0755);
         if (fd < 0) { http_json(sock, "{\"error\":\"Cannot create temp file\"}"); return; }
         if (body_in_buf > clen) body_in_buf = clen;
         write(fd, body_start, body_in_buf);
         size_t received = body_in_buf;
         while (received < clen) {
             char *buf = iobuf;
             size_t want = BUF_SIZE < (clen - received) ? BUF_SIZE : (clen - received);
             ssize_t r = recv_all(sock, buf, want);
             if (r <= 0) break;
             write(fd, buf, r);
             received += r;
         }
         close(fd);
         printf("[Flan Saves] resign: received %zu bytes (ps4=%d)\n", received, is_ps4);

         /* For PS4: rename uploaded .bin key to match image name */
         if (is_ps4) {
             rename("/data/save_files/_tmp_key.bin", "/data/save_files/_tmp_resign.bin");
         }

         /* Mount the save */
         int ret = mount_by_path(tmp);
         if (ret < 0) {
             unlink(tmp);
             if (is_ps4) unlink("/data/save_files/_tmp_resign.bin");
             char json[128];
             snprintf(json, sizeof(json), "{\"error\":\"Mount failed: %d\"}", ret);
             http_json(sock, json); return;
         }

         /* Patch account ID in param.sfo */
         char sfo_path[MAX_PATH_LEN];
         snprintf(sfo_path, sizeof(sfo_path), "%s/sce_sys/param.sfo", g_mount_point);
         /* PS5: bring the real metadata in from the header blob first; the
          * in-PFS copy is a zero placeholder and would be "patched" blindly. */
         if (!is_ps4 && ps5param_cached_for_mount(g_mount_point)) {
             if (install_sfo_file(sfo_path, ps5param_cache_data(), ps5param_cache_size()) < 0) {
                 http_json(sock, "{\"error\":\"Cannot restore real PS5 metadata\"}"); return;
             }
             cache_params_hmac_mem(ps5param_cache_data(), ps5param_cache_size());
         }
         uint32_t resign_uid = 0;
         const uint32_t *resign_uid_ptr = NULL;
         {
             /* Resolve the target user for both PS4 and PS5 ownership. */
             char *up = strstr(url, "uid=");
             uint32_t uid = 0;
             int have_uid = 0;
             if (up) {
                 char uid_hex[16] = {0};
                 strncpy(uid_hex, up + 4, sizeof(uid_hex) - 1);
                 char *rp2 = uid_hex, *wp2 = uid_hex;
                 while (*rp2 && *rp2 != '&') {
                     if (*rp2 == '%' && rp2[1] && rp2[2]) {
                         char hx[3] = {rp2[1], rp2[2], 0};
                         *wp2++ = (char)strtol(hx, NULL, 16);
                         rp2 += 3;
                     } else { *wp2++ = *rp2++; }
                 }
                 *wp2 = 0;
                 char *us = uid_hex;
                 if (us[0] == '0' && (us[1] == 'x' || us[1] == 'X')) us += 2;
                 uid = (uint32_t)strtoul(us, NULL, 16);
                 have_uid = 1;
             }
             if (!have_uid) {
                 int local_uid = 0;
                 if (sceUserServiceGetForegroundUser(&local_uid) == 0) {
                     uid = (uint32_t)local_uid;
                     have_uid = 1;
                 }
             }
             if (have_uid) {
                 resign_uid = uid;
                 resign_uid_ptr = &resign_uid;
                 printf("[Flan Saves] resign: patched user_id to 0x%x\n", uid);
             }
         }
         int owner_ret = is_ps4 ? (resign_uid_ptr ?
             patch_local_sfo_owner(sfo_path, new_aid, resign_uid, 1) : -1) :
             patch_sfo_account(sfo_path, new_aid, resign_uid_ptr);
         if (owner_ret < 0) {
             unmount_save(); unlink(tmp);
             if (is_ps4) unlink("/data/save_files/_tmp_resign.bin");
             http_json(sock, "{\"error\":\"Cannot restore ownership. PS4 requires a fresh local save for the same game and slot under the target user.\"}"); return;
         }
         printf("[Flan Saves] resign: patched account ID to %s (%s)\n", aid_hex, is_ps4 ? "PS4" : "PS5");

         /* PS5: capture the patched SFO for the header blob before unmount. */
         uint8_t resign_sfo[0x8000];
         uint32_t resign_sfo_len = 0;
         if (!is_ps4) {
             int sn = read_sfo_file(sfo_path, resign_sfo, sizeof(resign_sfo) - 20);
             if (sn <= 0) {
                 http_json(sock, "{\"error\":\"Cannot read complete final PS5 param.sfo; output was not published or installed\"}"); return;
             }
             resign_sfo_len = (uint32_t)sn;
         }

         /* Unmount (re-encrypts) */
         if (unmount_save() < 0) {
             http_json(sock, "{\"error\":\"Native save finalization failed; output was not published or installed\"}"); return;
         }

         if (!is_ps4 && resign_sfo_len) {
             int wr = finalize_ps5_sfo(tmp, resign_sfo, resign_sfo_len, 0);
             if (wr < 0) {
                 http_ps5param_failure(sock); return;
             } else
                 logprintf("[Flan Saves] PS5PARAM: finalized resigned param.sfo (%u B)\n",
                           resign_sfo_len);
         }

         /* Return JSON, file available via GET /api/resign_download */
         struct stat st;
         if (stat(tmp, &st) < 0) {
             unlink(tmp);
             if (is_ps4) unlink("/data/save_files/_tmp_resign.bin");
             http_json(sock, "{\"error\":\"Resigned file not found\"}"); return;
         }
         char json[128];
         snprintf(json, sizeof(json), "{\"ok\":true,\"size\":%lld,\"ps4\":%s}",
                  (long long)st.st_size, is_ps4 ? "true" : "false");
         http_json(sock, json);
         return;
     }

     /* GET /api/import_check?uid=<hex> -> check if mounted save already exists on system */
     if (strcmp(method, "GET") == 0 && strncmp(url, "/api/import_check", 17) == 0) {
         if (!g_mounted) { http_json(sock, "{\"error\":\"No save mounted\"}"); return; }
         char sfo_path[MAX_PATH_LEN];
         snprintf(sfo_path, sizeof(sfo_path), "%s/sce_sys/param.sfo", g_mount_point);
         sfo_info_t sfo;
         if (parse_sfo(sfo_path, &sfo) < 0 || !sfo.title_id[0] || !sfo.dir_name[0]) {
             http_json(sock, "{\"exists\":false}"); return;
         }
         char uid_hex[16] = {0};
         char *uidp = strstr(url, "uid=");
         if (uidp) {
             strncpy(uid_hex, uidp + 4, sizeof(uid_hex) - 1);
             char *amp = strchr(uid_hex, '&'); if (amp) *amp = 0;
         }
         if (!uid_hex[0]) {
             int local_uid = 0; sceUserServiceGetForegroundUser(&local_uid);
             snprintf(uid_hex, sizeof(uid_hex), "%x", (uint32_t)local_uid);
         }
         char dst[MAX_PATH_LEN];
         snprintf(dst, sizeof(dst), "/user/home/%s/%s/%s/sdimg_%s",
                  uid_hex, g_enc_ps4 ? "savedata" : "savedata_prospero",
                  sfo.title_id, sfo.dir_name);
         struct stat dst_st;
         int exists = (stat(dst, &dst_st) == 0) ? 1 : 0;
         char json[256];
         snprintf(json, sizeof(json),
                  "{\"exists\":%s,\"title_id\":\"%s\",\"dir_name\":\"%s\",\"main_title\":\"%s\"}",
                  exists ? "true" : "false", sfo.title_id, sfo.dir_name, sfo.main_title);
         http_json(sock, json);
         return;
     }

     /* GET /api/import_usb_save?idx=N&uid=<hex> -> import decrypted USB save to system */
     if (strcmp(method, "GET") == 0 && strncmp(url, "/api/import_usb_save", 20) == 0) {
         scan_saves();
         int idx = -1;
         char *p = strstr(url, "idx=");
         if (p) idx = atoi(p + 4);
         if (idx < 0 || idx >= g_save_count) {
             http_json(sock, "{\"error\":\"Invalid index\"}"); return;
         }
         if (expect_refused(sock, url, &idx)) return;
         save_entry_t *s = &g_saves[idx];

         /* Check if encrypted file or decrypted folder */
         struct stat path_st;
         if (stat(s->path, &path_st) < 0) {
             http_json(sock, "{\"error\":\"Save not found\"}"); return;
         }
         int is_encrypted = S_ISREG(path_st.st_mode);

         if (is_encrypted) {
             /* Encrypted USB save: mount, then use import_finish logic */
             if (g_mounted) unmount_save();
             int ret = mount_save(idx);
             if (ret < 0) {
                 char json[128];
                 snprintf(json, sizeof(json), "{\"error\":\"Mount failed: %d\"}", ret);
                 http_json(sock, json); return;
             }

             /* Parse param.sfo from mounted save */
             char sfo_path[MAX_PATH_LEN];
             snprintf(sfo_path, sizeof(sfo_path), "%s/sce_sys/param.sfo", g_mount_point);
             /* PS5: restore real metadata from the header blob (in-PFS is zero) */
             if (ps5param_cached_for_mount(g_mount_point)) {
                 if (install_sfo_file(sfo_path, ps5param_cache_data(), ps5param_cache_size()) < 0) {
                 http_json(sock, "{\"error\":\"Cannot restore real PS5 metadata\"}"); return;
             }
             cache_params_hmac_mem(ps5param_cache_data(), ps5param_cache_size());
             }
             sfo_info_t sfo;
             int sfo_ret2 = parse_sfo(sfo_path, &sfo);
             if (sfo_ret2 == -2) {
                 /* Zeroed SFO — regenerate from DB */
                 printf("[Flan Saves] import_usb: zeroed param.sfo (encrypted), regenerating\n");
                 char uid_hex_tmp[16] = {0};
                 char *uidp_tmp = strstr(url, "uid=");
                 if (uidp_tmp) { strncpy(uid_hex_tmp, uidp_tmp + 4, sizeof(uid_hex_tmp) - 1);
                     char *amp = strchr(uid_hex_tmp, '&'); if (amp) *amp = 0; }
                 if (!uid_hex_tmp[0]) {
                     int lu = 0; sceUserServiceGetForegroundUser(&lu);
                     snprintf(uid_hex_tmp, sizeof(uid_hex_tmp), "%x", (uint32_t)lu);
                 }
                 /* Derive dir_name for DB: strip sdimg_ prefix from save_name */
                 const char *lookup_dir2 = s->save_name;
                 if (strncmp(lookup_dir2, "sdimg_", 6) == 0) lookup_dir2 += 6;

                 char db_main_title[128] = {0}, db_sub_title[128] = {0}, db_gtid[32] = {0};
                 uint64_t db_aid = 0, db_blocks = 96, db_sysblocks = 0;
                 uint32_t db_uid = (uint32_t)strtoul(uid_hex_tmp, NULL, 16);
                 int db_found = 0, db_is_ps4 = 0;
                 const char *db_types[] = {"savedata_prospero", "savedata"};
                 for (int dt = 0; dt < 2 && !db_found; dt++) {
                     char db_path[MAX_PATH_LEN];
                     snprintf(db_path, sizeof(db_path), "/system_data/%s/%s/db/user/savedata.db",
                              db_types[dt], uid_hex_tmp);
                     sqlite3 *db = NULL;
                     if (sqlite3_open_v2(db_path, &db, SQLITE_OPEN_READONLY, NULL) == SQLITE_OK) {
                         char sql[512];
                         snprintf(sql, sizeof(sql),
                             "SELECT main_title, sub_title, blocks, account_id, system_blocks, user_id, game_title_id "
                             "FROM savedata WHERE title_id='%s' AND dir_name='%s' LIMIT 1",
                             s->title_id, lookup_dir2);
                         sqlite3_stmt *stmt = NULL;
                         if (sqlite3_prepare_v2(db, sql, -1, &stmt, NULL) == SQLITE_OK &&
                             sqlite3_step(stmt) == SQLITE_ROW) {
                             const char *mt = (const char *)sqlite3_column_text(stmt, 0);
                             const char *st2 = (const char *)sqlite3_column_text(stmt, 1);
                             const char *gt = (const char *)sqlite3_column_text(stmt, 6);
                             if (mt) strncpy(db_main_title, mt, sizeof(db_main_title) - 1);
                             if (st2) strncpy(db_sub_title, st2, sizeof(db_sub_title) - 1);
                             db_blocks = sqlite3_column_int64(stmt, 2);
                             db_aid = (uint64_t)sqlite3_column_int64(stmt, 3);
                             db_sysblocks = sqlite3_column_int64(stmt, 4);
                             db_uid = (uint32_t)sqlite3_column_int(stmt, 5);
                             if (gt) strncpy(db_gtid, gt, sizeof(db_gtid) - 1);
                             db_found = 1;
                             db_is_ps4 = (dt == 1);
                         }
                         if (stmt) sqlite3_finalize(stmt);
                         sqlite3_close(db);
                     }
                 }
                 if (!db_found) strncpy(db_main_title, s->title_id, sizeof(db_main_title) - 1);
                 generate_sfo(sfo_path, s->title_id, lookup_dir2,
                              db_main_title, db_sub_title, db_aid, db_blocks, db_sysblocks,
                              db_uid, db_gtid[0] ? db_gtid : NULL,
                              db_is_ps4 || s->is_ps4,
                              params_hmac_for(db_uid));
                 sync();
                 sfo_ret2 = parse_sfo(sfo_path, &sfo);
             }
             if (sfo_ret2 < 0 || !sfo.title_id[0] || !sfo.dir_name[0]) {
                 unmount_save();
                 http_json(sock, "{\"error\":\"Cannot parse param.sfo\"}"); return;
             }

             /* Detect PS4/PS5 from FORMAT */
             g_enc_ps4 = sfo_is_ps4(&sfo, g_enc_ps4);
             printf("[Flan Saves] import_usb: encrypted %s/%s FORMAT=%s %s\n",
                    sfo.title_id, sfo.dir_name, sfo.format, g_enc_ps4 ? "PS4" : "PS5");

             /* Get user info */
             char uid_hex[16] = {0};
             char *uidp = strstr(url, "uid=");
             if (uidp) {
                 strncpy(uid_hex, uidp + 4, sizeof(uid_hex) - 1);
                 char *amp = strchr(uid_hex, '&'); if (amp) *amp = 0;
             }
             uint32_t uid;
             if (uid_hex[0]) {
                 uid = (uint32_t)strtoul(uid_hex, NULL, 16);
             } else {
                 int local_uid = 0;
                 sceUserServiceGetForegroundUser(&local_uid);
                 uid = (uint32_t)local_uid;
                 snprintf(uid_hex, sizeof(uid_hex), "%x", uid);
             }

             /* Resign */
             uint64_t local_aid = 0;
             int owner_result = patch_import_sfo_owner(sfo_path, sfo.account_id, uid_hex, uid, g_enc_ps4, &local_aid);
             const char *owner_warning = import_owner_warning(owner_result);
             if (owner_warning[0]) logprintf("[Flan Saves] WARNING: %s\n", owner_warning);
             printf("[Flan Saves] import: resigned aid=%016llX uid=0x%x\n",
                    (unsigned long long)local_aid, uid);

             /* Copy icon before unmount */
             char icon_tmp[MAX_PATH_LEN] = {0};
             {
                 char icon_src[MAX_PATH_LEN];
                 snprintf(icon_src, sizeof(icon_src), "%s/sce_sys/icon0.png", g_mount_point);
                 struct stat ist;
                 if (stat(icon_src, &ist) == 0) {
                     snprintf(icon_tmp, sizeof(icon_tmp), "/data/save_files/_tmp_icon.png");
                     copy_file(icon_src, icon_tmp);
                 }
             }

             garlic_save_usage_t import_usage;
             if (capture_save_usage(&sfo,&import_usage) < 0) {
                 http_json(sock,"{\"error\":\"Cannot measure save allocation; existing database usage was not changed\"}"); return;
             }

             /* Save path before unmount */
             char tmp_path[MAX_PATH_LEN];
             snprintf(tmp_path, sizeof(tmp_path), "%s", g_mounted_path);
             /* PS5: capture the resigned SFO for the image's header blob */
             uint8_t usb_sfo[0x8000];
             uint32_t usb_sfo_len = 0;
             if (!g_enc_ps4) {
                 int sn = read_sfo_file(sfo_path, usb_sfo, sizeof(usb_sfo) - 20);
                 if (sn <= 0) {
                     http_json(sock, "{\"error\":\"Cannot read complete final PS5 param.sfo; output was not published or installed\"}"); return;
                 }
                 usb_sfo_len = (uint32_t)sn;
             }
             if (unmount_save() < 0) {
                 http_json(sock, "{\"error\":\"Native save finalization failed; save was not installed\"}"); return;
             }
             if (usb_sfo_len) {
                 int wr = finalize_ps5_sfo(tmp_path, usb_sfo, usb_sfo_len, 0);
                 if (wr < 0) {
                     http_ps5param_failure(sock); return;
                 } else
                     logprintf("[Flan Saves] PS5PARAM: finalized imported param.sfo (%u B)\n",
                               usb_sfo_len);
             }

             /* Copy to system */
             char sd_dir[MAX_PATH_LEN], sd_dst[MAX_PATH_LEN];
             snprintf(sd_dir, sizeof(sd_dir), "/user/home/%s/%s/%s", uid_hex,
                      g_enc_ps4 ? "savedata" : "savedata_prospero", sfo.title_id);
             snprintf(sd_dst, sizeof(sd_dst), "%s/sdimg_%s", sd_dir, sfo.dir_name);
             recursive_mkdir(sd_dir);

             int from_usb = (strncmp(tmp_path, "/mnt/usb", 8) == 0);
             if (replace_file(tmp_path, sd_dst) < 0) {
                 if (!from_usb) unlink(tmp_path);
                 if (icon_tmp[0]) unlink(icon_tmp);
                 http_json(sock, "{\"error\":\"Failed to copy save\"}"); return;
             }
             if (!from_usb) unlink(tmp_path);
             save_perms(sd_dst);

             /* PS4: copy .bin key */
             if (g_enc_ps4 && strncmp(s->save_name, "sdimg_", 6) == 0) {
                 const char *savename = s->save_name + 6;
                 char src_dir[MAX_PATH_LEN];
                 strncpy(src_dir, s->path, sizeof(src_dir) - 1);
                 src_dir[sizeof(src_dir) - 1] = 0;
                 char *sl = strrchr(src_dir, '/');
                 if (sl) *(sl + 1) = 0;
                 char bin_src[MAX_PATH_LEN], bin_dst[MAX_PATH_LEN];
                 snprintf(bin_src, sizeof(bin_src), "%s%s.bin", src_dir, savename);
                 snprintf(bin_dst, sizeof(bin_dst), "%s/%s.bin", sd_dir, sfo.dir_name);
                 struct stat bst;
                 if (stat(bin_src, &bst) == 0) copy_file(bin_src, bin_dst);
             }

             /* Copy icon */
             if (icon_tmp[0]) {
                 char icon_dir[MAX_PATH_LEN], icon_dst[MAX_PATH_LEN];
                 snprintf(icon_dir, sizeof(icon_dir),
                          "/user/home/%s/savedata_prospero_meta/user/%s", uid_hex, sfo.title_id);
                 snprintf(icon_dst, sizeof(icon_dst), "%s/%s_icon0.png", icon_dir, sfo.dir_name);
                 recursive_mkdir(icon_dir);
                 copy_file(icon_tmp, icon_dst);
                 unlink(icon_tmp);
             }

             /* Update DB */
             char db_path[MAX_PATH_LEN];
             snprintf(db_path, sizeof(db_path), "/system_data/%s/%s/db/user/savedata.db",
                      g_enc_ps4 ? "savedata" : "savedata_prospero", uid_hex);
             { char db_dir[MAX_PATH_LEN];
               snprintf(db_dir, sizeof(db_dir), "/system_data/%s/%s/db/user",
                        g_enc_ps4 ? "savedata" : "savedata_prospero", uid_hex);
               recursive_mkdir(db_dir); }
             sqlite3 *db = NULL;
             if (savedata_db_open(db_path, &db) == SQLITE_OK) {
                 char *err_msg = NULL;
                 sqlite3_exec(db,
                     "CREATE TABLE IF NOT EXISTS savedata ("
                     "id INTEGER PRIMARY KEY AUTOINCREMENT NOT NULL,"
                     "title_id NOT NULL, dir_name NOT NULL, main_title NOT NULL,"
                     "sub_title, detail, tmp_dir_name, is_broken, user_param,"
                     "blocks, free_blocks, size_kib, mtime NOT NULL,"
                     "fake_broken, account_id, user_id, faked_owner,"
                     "cloud_icon_url, cloud_revision, game_title_id NOT NULL, system_blocks)",
                     NULL, 0, &err_msg);
                 if (err_msg) { sqlite3_free(err_msg); err_msg = NULL; }

                 char esc_title[256] = {0};
                 { char *src2 = sfo.main_title, *dst2 = esc_title;
                   while (*src2 && dst2 < esc_title + sizeof(esc_title) - 2) {
                       if (*src2 == '\'') *dst2++ = '\'';
                       *dst2++ = *src2++;
                   }
                   *dst2 = 0; }

                 char mtime[64];
                 { time_t now = time(NULL); struct tm *tm = gmtime(&now);
                   strftime(mtime, sizeof(mtime), "%Y-%m-%dT%H:%M:%S.00Z", tm); }

                 uint64_t aid_val = local_aid;

                 char check_sql[512];
                 snprintf(check_sql, sizeof(check_sql),
                          "SELECT COUNT(*) FROM savedata WHERE title_id='%s' AND dir_name='%s'",
                          sfo.title_id, sfo.dir_name);
                 sqlite3_stmt *stmt = NULL;
                 int db_exists = 0;
                 if (sqlite3_prepare_v2(db, check_sql, -1, &stmt, NULL) == SQLITE_OK) {
                     if (sqlite3_step(stmt) == SQLITE_ROW) db_exists = sqlite3_column_int(stmt, 0);
                     sqlite3_finalize(stmt);
                 }

                 char sql[2048];
                 if (db_exists) {
                     snprintf(sql, sizeof(sql),
                         "UPDATE savedata SET main_title='%s', mtime='%s', account_id=%lld, user_id=%u, is_broken=0, "
                         "blocks=%llu, free_blocks=%llu, size_kib=%llu, system_blocks=%llu "
                         "WHERE title_id='%s' AND dir_name='%s'",
                         esc_title, mtime, (long long)(int64_t)aid_val, uid,
                         (unsigned long long)import_usage.blocks,(unsigned long long)import_usage.free_blocks,
                         (unsigned long long)import_usage.size_kib,(unsigned long long)import_usage.system_blocks,
                         sfo.title_id, sfo.dir_name);
                 } else {
                     snprintf(sql, sizeof(sql),
                         "INSERT INTO savedata (title_id, dir_name, main_title, sub_title, detail,"
                         "is_broken, user_param, blocks, free_blocks, size_kib, mtime,"
                         "fake_broken, account_id, user_id, faked_owner, cloud_revision,"
                         "game_title_id, system_blocks) VALUES ("
                         "'%s','%s','%s','','',0,%u,%llu,%llu,%llu,'%s',0,%lld,%u,0,0,'%s',%llu)",
                         sfo.title_id, sfo.dir_name, esc_title,
                         sfo.list_param, (unsigned long long)import_usage.blocks,(unsigned long long)import_usage.free_blocks,
                         (unsigned long long)import_usage.size_kib,mtime,
                         (long long)(int64_t)aid_val, uid, sfo.title_id,(unsigned long long)import_usage.system_blocks);
                 }
                 ret = sqlite3_exec(db, sql, NULL, 0, &err_msg);
                 if (ret != SQLITE_OK) { printf("[Flan Saves] import_usb: DB error: %s\n", err_msg); sqlite3_free(err_msg); }
                 else printf("[Flan Saves] import_usb: DB %s OK\n", db_exists ? "updated" : "inserted");
                 sqlite3_close(db);
             }

             char json[1024];
             snprintf(json, sizeof(json),
                      "{\"ok\":true,\"title_id\":\"%s\",\"dir_name\":\"%s\",\"main_title\":\"%s\",\"warning\":\"%s\"}",
                      sfo.title_id, sfo.dir_name, sfo.main_title, owner_warning);
             http_json(sock, json);
             return;
         }

         /* Decrypted folder: parse param.sfo directly */
         char sfo_path[MAX_PATH_LEN];
         snprintf(sfo_path, sizeof(sfo_path), "%s/sce_sys/param.sfo", s->path);
         sfo_info_t sfo;
         int sfo_ret = parse_sfo(sfo_path, &sfo);
         if (sfo_ret == -2) {
             /* Zeroed param.sfo — regenerate from DB + save entry */
             printf("[Flan Saves] import_usb: zeroed param.sfo, regenerating from DB\n");

             /* Get uid for DB lookup */
             char uid_hex_tmp[16] = {0};
             char *uidp_tmp = strstr(url, "uid=");
             if (uidp_tmp) { strncpy(uid_hex_tmp, uidp_tmp + 4, sizeof(uid_hex_tmp) - 1);
                 char *amp = strchr(uid_hex_tmp, '&'); if (amp) *amp = 0; }
             if (!uid_hex_tmp[0]) {
                 int lu = 0; sceUserServiceGetForegroundUser(&lu);
                 snprintf(uid_hex_tmp, sizeof(uid_hex_tmp), "%x", (uint32_t)lu);
             }

             /* Derive dir_name for DB lookup: save_name is the folder name for decrypted saves */
             const char *lookup_dir = s->save_name;

             /* Try both PS5 and PS4 DBs */
             char db_main_title[128] = {0}, db_sub_title[128] = {0}, db_gtid[32] = {0};
             uint64_t db_aid = 0, db_blocks = 96, db_sysblocks = 0;
             uint32_t db_uid = (uint32_t)strtoul(uid_hex_tmp, NULL, 16);
             int db_found = 0, db_is_ps4 = 0;
             const char *db_types[] = {"savedata_prospero", "savedata"};
             for (int dt = 0; dt < 2 && !db_found; dt++) {
                 char db_path[MAX_PATH_LEN];
                 snprintf(db_path, sizeof(db_path), "/system_data/%s/%s/db/user/savedata.db",
                          db_types[dt], uid_hex_tmp);
                 sqlite3 *db = NULL;
                 if (sqlite3_open_v2(db_path, &db, SQLITE_OPEN_READONLY, NULL) == SQLITE_OK) {
                     char sql[512];
                     snprintf(sql, sizeof(sql),
                         "SELECT main_title, sub_title, blocks, account_id, system_blocks, user_id, game_title_id "
                         "FROM savedata WHERE title_id='%s' AND dir_name='%s' LIMIT 1",
                         s->title_id, lookup_dir);
                     sqlite3_stmt *stmt = NULL;
                     if (sqlite3_prepare_v2(db, sql, -1, &stmt, NULL) == SQLITE_OK &&
                         sqlite3_step(stmt) == SQLITE_ROW) {
                         const char *mt = (const char *)sqlite3_column_text(stmt, 0);
                         const char *st2 = (const char *)sqlite3_column_text(stmt, 1);
                         const char *gt = (const char *)sqlite3_column_text(stmt, 6);
                         if (mt) strncpy(db_main_title, mt, sizeof(db_main_title) - 1);
                         if (st2) strncpy(db_sub_title, st2, sizeof(db_sub_title) - 1);
                         db_blocks = sqlite3_column_int64(stmt, 2);
                         db_aid = (uint64_t)sqlite3_column_int64(stmt, 3);
                         db_sysblocks = sqlite3_column_int64(stmt, 4);
                         db_uid = (uint32_t)sqlite3_column_int(stmt, 5);
                         if (gt) strncpy(db_gtid, gt, sizeof(db_gtid) - 1);
                         db_found = 1;
                         db_is_ps4 = (dt == 1);
                     }
                     if (stmt) sqlite3_finalize(stmt);
                     sqlite3_close(db);
                 }
             }

             if (!db_found) {
                 /* No DB entry — use save entry fields with defaults */
                 strncpy(db_main_title, s->title_id, sizeof(db_main_title) - 1);
             }

             generate_sfo(sfo_path, s->title_id, lookup_dir,
                          db_main_title, db_sub_title,
                          db_aid, db_blocks, db_sysblocks,
                          db_uid, db_gtid[0] ? db_gtid : NULL,
                          db_is_ps4 || s->is_ps4,
                          params_hmac_for(db_uid));
             printf("[Flan Saves] import_usb: regenerated param.sfo for %s/%s\n",
                    s->title_id, lookup_dir);

             /* Re-parse the generated SFO */
             sfo_ret = parse_sfo(sfo_path, &sfo);
         }
         if (sfo_ret < 0 || !sfo.title_id[0] || !sfo.dir_name[0]) {
             http_json(sock, "{\"error\":\"Cannot parse param.sfo\"}"); return;
         }

         /* Detect PS4/PS5 from FORMAT */
         int is_ps4 = sfo_is_ps4(&sfo, 0);
         g_enc_ps4 = is_ps4;
         printf("[Flan Saves] import_usb: %s/%s FORMAT=%s %s\n",
                sfo.title_id, sfo.dir_name, sfo.format, is_ps4 ? "PS4" : "PS5");

         /* Get user info */
         char uid_hex[16] = {0};
         char *uidp = strstr(url, "uid=");
         if (uidp) {
             strncpy(uid_hex, uidp + 4, sizeof(uid_hex) - 1);
             char *amp = strchr(uid_hex, '&'); if (amp) *amp = 0;
         }
         uint32_t uid;
         if (uid_hex[0]) {
             uid = (uint32_t)strtoul(uid_hex, NULL, 16);
         } else {
             int local_uid = 0;
             sceUserServiceGetForegroundUser(&local_uid);
             uid = (uint32_t)local_uid;
             snprintf(uid_hex, sizeof(uid_hex), "%x", uid);
         }

         pid_t rpid = getpid();
         kernel_set_ucred_uid(rpid, 0);
         kernel_set_ucred_authid(rpid, 0x4800000000000010ULL);

         /* Calculate total size of USB save folder */
         uint64_t total_size = 0;
         {
             DIR *sd = opendir(s->path);
             if (sd) {
                 struct dirent *se;
                 while ((se = readdir(sd))) {
                     if (se->d_name[0] == '.') continue;
                     char fp[MAX_PATH_LEN];
                     snprintf(fp, sizeof(fp), "%s/%s", s->path, se->d_name);
                     struct stat fst;
                     if (stat(fp, &fst) == 0) total_size += fst.st_size;
                 }
                 closedir(sd);
             }
         }
         if (total_size == 0) total_size = 1024 * 1024;

         /* Create PFS image: size + 25% overhead + 4MB, min 32MB */
         uint64_t img_size = total_size + (total_size / 4) + (4 * 1024 * 1024);
         if (img_size < 32 * 1024 * 1024) img_size = 32 * 1024 * 1024;
         img_size = ((img_size + 32767) / 32768) * 32768;
         chives_geometry_t original;
         int preserve_geometry = is_ps4 ? 0 : chives_read_file(s->path,&original);
         if (preserve_geometry < 0 || (preserve_geometry && original.is_ps4 != is_ps4)) {
             http_json(sock,"{\"error\":\"Invalid or incompatible chives.json in USB save\"}"); return;
         }
         if (preserve_geometry)
             img_size = original.block_count * (uint64_t)original.block_size_bytes;

         if (g_mounted && unmount_save() < 0) {
             http_json(sock,"{\"error\":\"Cannot finalize the previous mount; new image was not created\"}"); return;
         }
         int native_allocation = !is_ps4 && preserve_geometry && chives_file_physical_sfo(s->path,&original);

         mkdir("/data/save_files", 0777);
         const char *tmp = "/data/save_files/_tmp_usb_import";
         unlink(tmp);

         int imgfd = open(tmp, O_CREAT | O_TRUNC | O_RDWR, 0777);
         if (imgfd < 0) {
             http_json(sock, "{\"error\":\"Cannot create temp file\"}"); return;
         }
         int ret = sceFsUfsAllocateSaveData(imgfd, img_size, native_allocation ? 0x80 : 0, NULL);
         if (ret < 0 && native_allocation) {
             int allocation_errno = errno;
             close(imgfd); unlink(tmp);
             char json[256];
             snprintf(json,sizeof(json),"{\"error\":\"Native PS5 allocation flags=0x80 failed: ret=%d (0x%x) errno=%d; ordinary-file fallback blocked\"}",ret,(unsigned)ret,allocation_errno);
             http_json(sock,json); return;
         }
         if (ret < 0) {
             if (ftruncate(imgfd, img_size) < 0) {
                 close(imgfd); unlink(tmp);
                 http_json(sock, "{\"error\":\"Cannot allocate image\"}"); return;
             }
         }
         close(imgfd);

         /* Create PFS image — PS4 and PS5 use different key/format methods */
         uint8_t ckey[0x20] = {0};

         if (is_ps4) {
             /* PS4: generate sealed key, decrypt it */
             uint8_t *kbuf = malloc(0x100);
             if (!kbuf) { unlink(tmp); http_json(sock, "{\"error\":\"Out of memory\"}"); return; }
             memset(kbuf, 0, 0x100);

             int gen_ok = 0;
             int kfd = open("/dev/sbl_srv", O_RDWR);
             if (kfd >= 0) {
                 if (ioctl(kfd, 0x40845303, kbuf) >= 0) gen_ok = 1;
                 close(kfd);
             }
             if (!gen_ok) {
                 memset(kbuf, 0, 0x100);
                 kfd = open("/dev/pfsmgr", O_RDWR);
                 if (kfd >= 0) {
                     if (ioctl(kfd, 0x40845303, kbuf) >= 0) gen_ok = 1;
                     close(kfd);
                 }
             }
             if (!gen_ok) {
                 free(kbuf); unlink(tmp);
                 http_json(sock, "{\"error\":\"Cannot generate sealed key\"}"); return;
             }
             memcpy(g_sealed_key, kbuf, 96);
             printf("[Flan Saves] import_usb: PS4 sealed key generated\n");

             /* Decrypt sealed key */
             memset(kbuf, 0, 0x100);
             memcpy(kbuf, g_sealed_key, 96);
             int pfsmgr = open("/dev/pfsmgr", O_RDWR);
             if (pfsmgr < 0) {
                 free(kbuf); unlink(tmp);
                 http_json(sock, "{\"error\":\"Cannot open pfsmgr\"}"); return;
             }
             ret = ioctl(pfsmgr, 0xc0845302, kbuf);
             close(pfsmgr);
             if (ret < 0) {
                 free(kbuf); unlink(tmp);
                 http_json(sock, "{\"error\":\"Cannot decrypt sealed key\"}"); return;
             }
             memcpy(ckey, kbuf + 0x60, 0x20);
             free(kbuf);

             /* Format with non-Ppr create */
             CreateOpt copt;
             memset(&copt, 0, sizeof(copt));
             sceFsInitCreatePfsSaveDataOpt(&copt);
             if (preserve_geometry) chives_apply_opt(&copt,&original);
             ret = sceFsCreatePfsSaveDataImage(&copt, tmp, 0, img_size, ckey);
         } else {
             /* PS5: native PPR creation generates its own sealed key. */
             CreateOpt copt;
             memset(&copt, 0, sizeof(copt));
             sceFsInitCreatePfsSaveDataOpt(&copt);
             if (preserve_geometry) chives_apply_opt(&copt,&original);
             copt.flags[1] = native_allocation ? 0 : 0x02;
            if (!g_pprCreate) {
                 unlink(tmp);
                 http_json(sock, "{\"error\":\"PprCreate not available\"}"); return;
             }
             ret = chives_ppr_create(&copt, tmp, img_size, preserve_geometry ? &original : NULL, native_allocation);
         }
         if (ret < 0) {
             unlink(tmp);
             char json[128];
             snprintf(json, sizeof(json), "{\"error\":\"Format PFS failed: 0x%x\"}", ret);
             http_json(sock, json); return;
         }
         if (preserve_geometry && chives_verify_created(tmp,&original) < 0) {
             unlink(tmp);
             http_json(sock,"{\"error\":\"Formatter geometry mismatch\"}"); return;
         }
         printf("[Flan Saves] import_usb: PFS formatted (%s)\n", is_ps4 ? "PS4" : "PS5");

         /* Mount PFS */
         snprintf(g_mount_point, sizeof(g_mount_point), "/data/mount_sd");
         mkdir(g_mount_point, 0777);
         MountOpt mopt;
         memset(&mopt, 0, sizeof(mopt));
         sceFsInitMountSaveDataOpt(&mopt);
         mopt.budgetid = "system";
         signal(SIGPIPE, SIG_DFL);
         g_mount_error[0] = 0;
         ret = is_ps4 ? sceFsMountSaveData(&mopt, tmp, g_mount_point, ckey) :
               mount_by_path_at_checked(tmp, "/data/mount_sd", 1, 1);
         signal(SIGPIPE, SIG_IGN);
         if (ret < 0) {
             unlink(tmp);
             char json[1024];
             if (g_mount_error[0]) {
                 char escaped[768]; chives_escape(g_mount_error,escaped,sizeof(escaped));
                 snprintf(json,sizeof(json),"{\"error\":\"%s\"}",escaped);
             } else snprintf(json, sizeof(json), "{\"error\":\"Mount failed: 0x%x\"}", ret);
             http_json(sock, json); return;
         }
         snprintf(g_mounted_path, sizeof(g_mounted_path), "%s", tmp);
         g_local_copy[0] = 0;
         g_mounted = 1;

         /* Copy all files from USB save into PFS */
         if (copy_dir_recursive_impl(s->path,g_mount_point,1) < 0) {
             if (unmount_save() >= 0) unlink(tmp);
             http_json(sock,"{\"error\":\"Failed to copy USB files into image capacity\"}"); return;
         }
         sync();
         printf("[Flan Saves] import_usb: copied files into PFS\n");

         /* Resign param.sfo */
         uint64_t local_aid = 0;
         char pfs_sfo[MAX_PATH_LEN];
         snprintf(pfs_sfo, sizeof(pfs_sfo), "%s/sce_sys/param.sfo", g_mount_point);
         int owner_result = patch_import_sfo_owner(pfs_sfo, sfo.account_id, uid_hex, uid, is_ps4, &local_aid);
         const char *owner_warning = import_owner_warning(owner_result);
         if (owner_warning[0]) logprintf("[Flan Saves] WARNING: %s\n", owner_warning);
         printf("[Flan Saves] import: resigned aid=%016llX uid=0x%x\n",
                (unsigned long long)local_aid, uid);

         /* Copy icon before unmount */
         char icon_tmp[MAX_PATH_LEN] = {0};
         {
             char icon_src[MAX_PATH_LEN];
             snprintf(icon_src, sizeof(icon_src), "%s/sce_sys/icon0.png", g_mount_point);
             struct stat ist;
             if (stat(icon_src, &ist) == 0) {
                 snprintf(icon_tmp, sizeof(icon_tmp), "/data/save_files/_tmp_icon.png");
                 copy_file(icon_src, icon_tmp);
             }
         }

         garlic_save_usage_t import_usage;
         if (capture_save_usage(&sfo,&import_usage) < 0) {
             http_json(sock,"{\"error\":\"Cannot measure save allocation; existing database usage was not changed\"}"); return;
         }

         /* PS5: capture the resigned SFO for the new image's header blob. */
         int usbimp_sfo_fresh = g_image_fresh;
         uint8_t usbimp_sfo[0x8000];
         uint32_t usbimp_sfo_len = 0;
         if (!is_ps4) {
             int sn = read_sfo_file(pfs_sfo, usbimp_sfo, sizeof(usbimp_sfo) - 20);
             if (sn <= 0) {
                 http_json(sock, "{\"error\":\"Cannot read complete final PS5 param.sfo; output was not published or installed\"}"); return;
             }
             usbimp_sfo_len = (uint32_t)sn;
         }

         /* Unmount (re-encrypts) */
         if (unmount_save() < 0) {
             if (icon_tmp[0]) unlink(icon_tmp);
             http_json(sock,"{\"error\":\"Native save finalization failed; save was not installed\"}"); return;
         }

         if (!is_ps4 && usbimp_sfo_len) {
             int wr = finalize_ps5_sfo(tmp, usbimp_sfo, usbimp_sfo_len, usbimp_sfo_fresh);
             if (wr < 0) {
                 http_ps5param_failure(sock); return;
             } else
                 logprintf("[Flan Saves] PS5PARAM: finalized imported param.sfo (%u B)\n",
                           usbimp_sfo_len);
         }

         char metadata_warning[1024];
         if (!is_ps4 && ps5param_warning()[0]) {
             snprintf(metadata_warning,sizeof(metadata_warning),"%s%s%s",owner_warning,
                      owner_warning[0] ? "; " : "",ps5param_warning());
             owner_warning=metadata_warning;
         }

         /* Copy encrypted image to system save location */
         char sd_dir[MAX_PATH_LEN], sd_dst[MAX_PATH_LEN];
         snprintf(sd_dir, sizeof(sd_dir), "/user/home/%s/%s/%s", uid_hex,
                  is_ps4 ? "savedata" : "savedata_prospero", sfo.title_id);
         snprintf(sd_dst, sizeof(sd_dst), "%s/sdimg_%s", sd_dir, sfo.dir_name);
         recursive_mkdir(sd_dir);

         if (copy_file(tmp, sd_dst) < 0) {
             unlink(tmp);
             if (icon_tmp[0]) unlink(icon_tmp);
             http_json(sock, "{\"error\":\"Failed to copy save\"}"); return;
         }
         unlink(tmp);
         save_perms(sd_dst);

         /* PS4: write .bin sealed key companion */
         if (is_ps4) {
             char bin_dst[MAX_PATH_LEN];
             snprintf(bin_dst, sizeof(bin_dst), "%s/%s.bin", sd_dir, sfo.dir_name);
             int bfd = open(bin_dst, O_CREAT | O_WRONLY | O_TRUNC, 0644);
             if (bfd >= 0) {
                 write(bfd, g_sealed_key, 96);
                 close(bfd);
                 printf("[Flan Saves] import_usb: wrote PS4 .bin key -> %s\n", bin_dst);
             }
         }

         /* Copy icon */
         if (icon_tmp[0]) {
             char icon_dir[MAX_PATH_LEN], icon_dst[MAX_PATH_LEN];
             snprintf(icon_dir, sizeof(icon_dir),
                      "/user/home/%s/savedata_prospero_meta/user/%s", uid_hex, sfo.title_id);
             snprintf(icon_dst, sizeof(icon_dst), "%s/%s_icon0.png", icon_dir, sfo.dir_name);
             recursive_mkdir(icon_dir);
             copy_file(icon_tmp, icon_dst);
             unlink(icon_tmp);
         }

         /* Update savedata.db */
         char db_path[MAX_PATH_LEN];
         snprintf(db_path, sizeof(db_path), "/system_data/%s/%s/db/user/savedata.db",
                  is_ps4 ? "savedata" : "savedata_prospero", uid_hex);
         {
             char db_dir[MAX_PATH_LEN];
             snprintf(db_dir, sizeof(db_dir), "/system_data/%s/%s/db/user",
                      is_ps4 ? "savedata" : "savedata_prospero", uid_hex);
             recursive_mkdir(db_dir);
         }
         sqlite3 *db = NULL;
         ret = savedata_db_open(db_path, &db);
         if (ret == SQLITE_OK) {
             char *err_msg = NULL;
             sqlite3_exec(db,
                 "CREATE TABLE IF NOT EXISTS savedata ("
                 "id INTEGER PRIMARY KEY AUTOINCREMENT NOT NULL,"
                 "title_id NOT NULL, dir_name NOT NULL, main_title NOT NULL,"
                 "sub_title, detail, tmp_dir_name, is_broken, user_param,"
                 "blocks, free_blocks, size_kib, mtime NOT NULL,"
                 "fake_broken, account_id, user_id, faked_owner,"
                 "cloud_icon_url, cloud_revision, game_title_id NOT NULL, system_blocks)",
                 NULL, 0, &err_msg);
             if (err_msg) { sqlite3_free(err_msg); err_msg = NULL; }

             /* Escape strings */
             char esc_title[256] = {0};
             {
                 char *src = sfo.main_title, *dst = esc_title;
                 while (*src && dst < esc_title + sizeof(esc_title) - 2) {
                     if (*src == '\'') *dst++ = '\'';
                     *dst++ = *src++;
                 }
                 *dst = 0;
             }

             char mtime[64];
             { time_t now = time(NULL); struct tm *tm = gmtime(&now);
               strftime(mtime, sizeof(mtime), "%Y-%m-%dT%H:%M:%S.00Z", tm); }

             uint64_t aid_val = local_aid;

             /* Check if exists */
             char check_sql[512];
             snprintf(check_sql, sizeof(check_sql),
                      "SELECT COUNT(*) FROM savedata WHERE title_id='%s' AND dir_name='%s'",
                      sfo.title_id, sfo.dir_name);
             sqlite3_stmt *stmt = NULL;
             int db_exists = 0;
             if (sqlite3_prepare_v2(db, check_sql, -1, &stmt, NULL) == SQLITE_OK) {
                 if (sqlite3_step(stmt) == SQLITE_ROW)
                     db_exists = sqlite3_column_int(stmt, 0);
                 sqlite3_finalize(stmt);
             }

             char sql[2048];
             if (db_exists) {
                 snprintf(sql, sizeof(sql),
                     "UPDATE savedata SET main_title='%s', mtime='%s', account_id=%lld, user_id=%u, is_broken=0, "
                         "blocks=%llu, free_blocks=%llu, size_kib=%llu, system_blocks=%llu "
                     "WHERE title_id='%s' AND dir_name='%s'",
                     esc_title, mtime, (long long)(int64_t)aid_val, uid,
                     (unsigned long long)import_usage.blocks,(unsigned long long)import_usage.free_blocks,
                     (unsigned long long)import_usage.size_kib,(unsigned long long)import_usage.system_blocks,
                     sfo.title_id, sfo.dir_name);
             } else {
                 snprintf(sql, sizeof(sql),
                     "INSERT INTO savedata (title_id, dir_name, main_title, sub_title, detail,"
                     "is_broken, user_param, blocks, free_blocks, size_kib, mtime,"
                     "fake_broken, account_id, user_id, faked_owner, cloud_revision,"
                     "game_title_id, system_blocks) VALUES ("
                     "'%s','%s','%s','','',0,%u,%llu,%llu,%llu,'%s',0,%lld,%u,0,0,'%s',%llu)",
                     sfo.title_id, sfo.dir_name, esc_title,
                     sfo.list_param, (unsigned long long)import_usage.blocks,(unsigned long long)import_usage.free_blocks,
                     (unsigned long long)import_usage.size_kib,mtime,
                     (long long)(int64_t)aid_val, uid, sfo.title_id,(unsigned long long)import_usage.system_blocks);
             }
             ret = sqlite3_exec(db, sql, NULL, 0, &err_msg);
             if (ret != SQLITE_OK) {
                 printf("[Flan Saves] import_usb: DB error: %s\n", err_msg);
                 sqlite3_free(err_msg);
             } else {
                 printf("[Flan Saves] import_usb: DB %s OK\n", db_exists ? "updated" : "inserted");
             }
             sqlite3_close(db);
         }

         char json[1024];
         snprintf(json, sizeof(json),
                  "{\"ok\":true,\"title_id\":\"%s\",\"dir_name\":\"%s\",\"main_title\":\"%s\",\"warning\":\"%s\"}",
                  sfo.title_id, sfo.dir_name, sfo.main_title, owner_warning);
         http_json(sock, json);
         return;
     }

     /* GET /api/import_finish -> parse SFO, resign, unmount, copy to final location, update DB */
     if (strcmp(method, "GET") == 0 && strncmp(url, "/api/import_finish", 18) == 0) {
         if (!g_mounted) {
             http_json(sock, "{\"error\":\"No save mounted\"}"); return;
         }
         /* import rewrites the mounted image and removes it afterwards: never a save in place on the console */
         if (strncmp(g_mounted_path, "/user/", 6) == 0 || strncmp(g_mounted_path, "/system_data/", 13) == 0) {
             http_json(sock, "{\"error\":\"Import needs a copy of the save, not the save itself\"}"); return;
         }

         /* Parse param.sfo from mounted save */
         char sfo_path[MAX_PATH_LEN];
         snprintf(sfo_path, sizeof(sfo_path), "%s/sce_sys/param.sfo", g_mount_point);
         /* PS5: restore real metadata from the header blob (in-PFS is zero). */
         if (ps5param_cached_for_mount(g_mount_point)) {
             if (install_sfo_file(sfo_path, ps5param_cache_data(), ps5param_cache_size()) < 0) {
                 http_json(sock, "{\"error\":\"Cannot restore real PS5 metadata\"}"); return;
             }
             cache_params_hmac_mem(ps5param_cache_data(), ps5param_cache_size());
         }
         sfo_info_t sfo;
         int sfo_ret = parse_sfo(sfo_path, &sfo);
         int force = (strstr(url, "force=1") != NULL);
         if (sfo_ret == -2 && !force) {
             /* Check if DB entry exists for regen */
             int has_db = 0;
             if (g_mounted_idx >= 0) {
                 save_entry_t *ms = &g_saves[g_mounted_idx];
                 char uid_hex_tmp[16] = {0};
                 char *uidp_tmp = strstr(url, "uid=");
                 if (uidp_tmp) { strncpy(uid_hex_tmp, uidp_tmp + 4, sizeof(uid_hex_tmp) - 1);
                     char *amp = strchr(uid_hex_tmp, '&'); if (amp) *amp = 0; }
                 if (!uid_hex_tmp[0]) {
                     int lu = 0; sceUserServiceGetForegroundUser(&lu);
                     snprintf(uid_hex_tmp, sizeof(uid_hex_tmp), "%x", (uint32_t)lu);
                 }
                 const char *db_types[] = {"savedata_prospero", "savedata"};
                 for (int dt = 0; dt < 2 && !has_db; dt++) {
                     char db_path[MAX_PATH_LEN];
                     snprintf(db_path, sizeof(db_path), "/system_data/%s/%s/db/user/savedata.db",
                              db_types[dt], uid_hex_tmp);
                     sqlite3 *db = NULL;
                     if (sqlite3_open_v2(db_path, &db, SQLITE_OPEN_READONLY, NULL) == SQLITE_OK) {
                         char sql[512];
                         snprintf(sql, sizeof(sql),
                             "SELECT 1 FROM savedata WHERE title_id='%s' AND dir_name='%s' LIMIT 1",
                             ms->title_id, ms->save_name);
                         sqlite3_stmt *st = NULL;
                         if (sqlite3_prepare_v2(db, sql, -1, &st, NULL) == SQLITE_OK &&
                             sqlite3_step(st) == SQLITE_ROW) has_db = 1;
                         if (st) sqlite3_finalize(st);
                         sqlite3_close(db);
                     }
                 }
             }
             char resp[64];
             snprintf(resp, sizeof(resp), "{\"sfo_zeroed\":true,\"db_found\":%s}",
                      has_db ? "true" : "false");
             http_json(sock, resp);
             return;
         }
         if (sfo_ret < 0 && !force) {
             http_json(sock, "{\"error\":\"Cannot parse param.sfo — is sce_sys/param.sfo present?\"}");
             return;
         }
         /* Force mode with bad SFO: use mounted save entry or query params as fallback */
         if (sfo_ret < 0 && force) {
             if (g_mounted_idx >= 0) {
                 save_entry_t *ms = &g_saves[g_mounted_idx];
                 strncpy(sfo.title_id, ms->title_id, sizeof(sfo.title_id) - 1);
                 strncpy(sfo.dir_name, ms->save_name, sizeof(sfo.dir_name) - 1);
                 if (strncmp(sfo.dir_name, "sdimg_", 6) == 0)
                     memmove(sfo.dir_name, sfo.dir_name + 6, strlen(sfo.dir_name) - 5);
                 strncpy(sfo.main_title, ms->title_id, sizeof(sfo.main_title) - 1);
                 sfo.blocks = 96;
                 strcpy(sfo.format, ms->is_ps4 ? "obs" : "ppr");
             } else {
                 /* Try query params: title_id and dir_name */
                 char *tp = strstr(url, "title_id=");
                 char *dp = strstr(url, "dir_name=");
                 if (tp) {
                     tp += 9;
                     int ti = 0;
                     while (tp[ti] && tp[ti] != '&' && ti < (int)sizeof(sfo.title_id) - 1)
                         { sfo.title_id[ti] = tp[ti]; ti++; }
                     sfo.title_id[ti] = 0;
                 }
                 if (dp) {
                     dp += 9;
                     int di = 0;
                     while (dp[di] && dp[di] != '&' && di < (int)sizeof(sfo.dir_name) - 1)
                         { sfo.dir_name[di] = dp[di]; di++; }
                     sfo.dir_name[di] = 0;
                 }
                 if (sfo.title_id[0])
                     strncpy(sfo.main_title, sfo.title_id, sizeof(sfo.main_title) - 1);
                 sfo.blocks = 96;
                 strcpy(sfo.format, "ppr");
             }
         }
         if (!sfo.title_id[0] || !sfo.dir_name[0]) {
             http_json(sock, "{\"error\":\"param.sfo missing TITLE_ID or SAVEDATA_DIRECTORY\"}");
             return;
         }
         /* tid=: install under another title ID (another region of the same game) */
         {
             char *tq = strstr(url, "tid=");
             char new_tid[16] = {0};
             int ti = 0;
             if (tq) for (tq += 4; tq[ti] && tq[ti] != '&' && ti < 15; ti++) new_tid[ti] = tq[ti];
             if (new_tid[0]) {
                 int ok = strlen(new_tid) == 9;
                 for (int i = 0; ok && i < 9; i++) ok = i < 4 ? (new_tid[i] >= 'A' && new_tid[i] <= 'Z') : (new_tid[i] >= '0' && new_tid[i] <= '9');
                 if (!ok) { http_json(sock, "{\"error\":\"Title ID must be 4 capital letters and 5 digits, like PPSA01234\"}"); return; }
                 if (strcmp(new_tid, sfo.title_id)) {
                     if (sfo_set_title_id(sfo_path, sfo.title_id, new_tid) < 0) { http_json(sock, "{\"error\":\"Could not write the new Title ID\"}"); return; }
                     logprintf("[Flan Saves] import: title %s -> %s\n", sfo.title_id, new_tid);
                     if (!strcmp(sfo.game_title_id, sfo.title_id)) snprintf(sfo.game_title_id, sizeof(sfo.game_title_id), "%s", new_tid);
                     snprintf(sfo.title_id, sizeof(sfo.title_id), "%s", new_tid);
                 }
             }
         }
         /* Detect PS4 vs PS5 from SFO FORMAT field: "obs"=PS4, "ppr"=PS5 */
         g_enc_ps4 = sfo_is_ps4(&sfo, g_enc_ps4);
         printf("[Flan Saves] import: title_id=%s dir=%s title=%s blocks=%llu FORMAT=%s %s\n",
                sfo.title_id, sfo.dir_name, sfo.main_title, (unsigned long long)sfo.blocks,
                sfo.format, g_enc_ps4 ? "(PS4)" : "(PS5)");

         if (!g_enc_ps4 && g_image_fresh &&
             strcmp(g_mounted_path, "/data/save_files/_tmp_enc") == 0) {
             char layer_err[256] = {0};
             int packed = second_layer_pack_mount(g_mount_point, sfo.title_id,
                                                  layer_err, sizeof(layer_err));
             if (packed < 0) {
                 char escaped[512], json[768];
                 chives_escape(layer_err, escaped, sizeof(escaped));
                 snprintf(json, sizeof(json), "{\"error\":\"%s\"}", escaped);
                 http_json(sock, json);
                 return;
             }
             if (packed > 0)
                 logprintf("[Flan Saves] GTA6 second layer packed for %s (%d files)\n",
                           sfo.title_id, packed);
         }

         /* Get user info — prefer uid query param, fallback to foreground user */
         char uid_hex[16] = {0};
         char *uidp = strstr(url, "uid=");
         if (uidp) {
             strncpy(uid_hex, uidp + 4, sizeof(uid_hex) - 1);
             char *amp = strchr(uid_hex, '&');
             if (amp) *amp = 0;
         }
         uint32_t uid;
         if (uid_hex[0]) {
             uid = (uint32_t)strtoul(uid_hex, NULL, 16);
         } else {
             int local_uid = 0;
             sceUserServiceGetForegroundUser(&local_uid);
             uid = (uint32_t)local_uid;
             snprintf(uid_hex, sizeof(uid_hex), "%x", uid);
         }

         /* Read local account_id from registry */
         uint64_t local_aid = 0;
         int owner_result = patch_import_sfo_owner(sfo_path, sfo.account_id, uid_hex, uid, g_enc_ps4, &local_aid);
         /* aid=: sign for an Account ID typed in by hand instead of the user's own */
         {
             char *aq = strstr(url, "aid=");
             char aid_hex[24] = {0};
             int ai = 0;
             if (aq) for (aq += 4; aq[ai] && aq[ai] != '&' && ai < 23; ai++) aid_hex[ai] = aq[ai];
             if (aid_hex[0]) {
                 uint8_t typed[8];
                 if (sfo_account_from_hex(aid_hex, typed) < 0) { http_json(sock, "{\"error\":\"Account ID must be 16 hex digits\"}"); return; }
                 if (patch_sfo_account(sfo_path, typed, &uid) < 0 && patch_sfo_account(sfo_path, typed, NULL) < 0) {
                     http_json(sock, "{\"error\":\"Could not write the Account ID\"}"); return;
                 }
                 memcpy(&local_aid, typed, 8);
                 owner_result = 0;
             }
         }
         const char *owner_warning = import_owner_warning(owner_result);
         if (owner_warning[0]) logprintf("[Flan Saves] WARNING: %s\n", owner_warning);
         printf("[Flan Saves] import: resigned aid=%016llX uid=0x%x\n",
                (unsigned long long)local_aid, uid);

         /* Copy icon before unmount */
         char icon_src[MAX_PATH_LEN];
         char icon_tmp[MAX_PATH_LEN] = {0};
         snprintf(icon_src, sizeof(icon_src), "%s/sce_sys/icon0.png", g_mount_point);
         struct stat icon_st;
         if (stat(icon_src, &icon_st) == 0) {
             snprintf(icon_tmp, sizeof(icon_tmp), "/data/save_files/_tmp_icon.png");
             copy_file(icon_src, icon_tmp);
         }

         /* Save mounted path before unmount clears it */
         char tmp_path[MAX_PATH_LEN];
         snprintf(tmp_path, sizeof(tmp_path), "%s", g_mounted_path);

         /* Decrypted PS4 imports created by create_pfs have a freshly generated
          * key, unlike encrypted imports whose companion was uploaded. Stage
          * that key before installing so we never reuse an old import's key. */
         if (g_enc_ps4 && strcmp(tmp_path, "/data/save_files/_tmp_enc") == 0) {
             const char *key_path = "/data/save_files/_tmp_import.bin";
             int key_fd = open(key_path, O_CREAT | O_WRONLY | O_TRUNC, 0600);
             ssize_t key_written = key_fd >= 0 ? write(key_fd, g_sealed_key, sizeof(g_sealed_key)) : -1;
             if (key_fd >= 0) close(key_fd);
             if (key_written != (ssize_t)sizeof(g_sealed_key)) {
                 unlink(key_path);
                 if (icon_tmp[0]) unlink(icon_tmp);
                 http_json(sock, "{\"error\":\"Cannot stage PS4 sealed key for import\"}");
                 return;
             }
         }

         /* Refuse to replace the installed image when its required key is
          * missing. A successful image copy alone is not a valid PS4 import. */
         if (g_enc_ps4) {
             struct stat key_st;
             if (stat("/data/save_files/_tmp_import.bin", &key_st) < 0 || key_st.st_size < 96) {
                 if (icon_tmp[0]) unlink(icon_tmp);
                 http_json(sock, "{\"error\":\"PS4 import key is missing or incomplete; existing save was not replaced\"}");
                 return;
             }
         }

         garlic_save_usage_t import_usage;
         if (capture_save_usage(&sfo,&import_usage) < 0) {
             http_json(sock,"{\"error\":\"Cannot measure save allocation; existing database usage was not changed\"}"); return;
         }

         /* PS5: capture the resigned SFO for the image's header blob. */
         int imp_sfo_fresh = g_image_fresh;
         uint8_t imp_sfo[0x8000];
         uint32_t imp_sfo_len = 0;
         if (!g_enc_ps4) {
             int sn = read_sfo_file(sfo_path, imp_sfo, sizeof(imp_sfo) - 20);
             if (sn <= 0) {
                 http_json(sock, "{\"error\":\"Cannot read complete final PS5 param.sfo; output was not published or installed\"}"); return;
             }
             imp_sfo_len = (uint32_t)sn;
         }

         /* Unmount (re-encrypts the PFS image) */
         if (unmount_save() < 0) {
             if (icon_tmp[0]) unlink(icon_tmp);
             http_json(sock,"{\"error\":\"Native save finalization failed; save was not installed\"}"); return;
         }

         if (!g_enc_ps4 && imp_sfo_len) {
             int wr = finalize_ps5_sfo(tmp_path, imp_sfo, imp_sfo_len, imp_sfo_fresh);
             if (wr < 0) {
                 http_ps5param_failure(sock); return;
             } else
                 logprintf("[Flan Saves] PS5PARAM: finalized imported param.sfo (%u B)\n",
                           imp_sfo_len);
         }

         char metadata_warning[1024];
         if (!g_enc_ps4 && ps5param_warning()[0]) {
             snprintf(metadata_warning,sizeof(metadata_warning),"%s%s%s",owner_warning,
                      owner_warning[0] ? "; " : "",ps5param_warning());
             owner_warning=metadata_warning;
         }

         /* usb=1: a copy signed for an account that isn't on this console goes to the USB drive, for that console */
         if (strstr(url, "usb=1")) {
             int u = writable_usb();
             char dir[MAX_PATH_LEN], dst[MAX_PATH_LEN];
             time_t now = time(NULL);
             struct tm tmv; gmtime_r(&now, &tmv);
             if (u >= 0) {
                 snprintf(dir, sizeof(dir), "/mnt/usb%d/PS5/FLAN-SAVES", u);
                 recursive_mkdir(dir);
                 snprintf(dir, sizeof(dir), "/mnt/usb%d/PS5/FLAN-SAVES/%s_%s_for_%016llX_%04d%02d%02d-%02d%02d%02d", u,
                          sfo.title_id, sfo.dir_name, (unsigned long long)local_aid, tmv.tm_year + 1900, tmv.tm_mon + 1,
                          tmv.tm_mday, tmv.tm_hour, tmv.tm_min, tmv.tm_sec);
                 for (char *c = dir + strlen("/mnt/usb0/PS5/FLAN-SAVES/"); *c; c++) if (strchr(":*?\"<>|\\", *c)) *c = '_';
                 recursive_mkdir(dir);
                 snprintf(dst, sizeof(dst), "%s/sdimg_%s", dir, sfo.dir_name);
             }
             int ok = u >= 0 && copy_file(tmp_path, dst) == 0;
             if (strncmp(tmp_path, "/mnt/usb", 8) != 0) unlink(tmp_path);
             if (icon_tmp[0]) unlink(icon_tmp);
             if (!ok) {
                 http_json(sock, u < 0 ? "{\"error\":\"No USB drive found. Connect a USB drive formatted exFAT or FAT32.\"}"
                                       : "{\"error\":\"Could not write the copy to the USB drive\"}");
                 return;
             }
             logprintf("[Flan Saves] copy for account %016llX written to %s\n", (unsigned long long)local_aid, dst);
             char json[MAX_PATH_LEN + 256], esc[MAX_PATH_LEN * 2];
             chives_escape(dir + strlen("/mnt/usb0/"), esc, sizeof(esc));
             snprintf(json, sizeof(json), "{\"ok\":true,\"usb\":true,\"note\":\"The copy is on the USB drive in %s. "
                      "Install it on the console of that account.\"}", esc);
             http_json(sock, json);
             return;
         }

         /* Build destination paths — PS4: savedata/, PS5: savedata_prospero/ */
         char sd_dir[MAX_PATH_LEN], sd_dst[MAX_PATH_LEN];
         snprintf(sd_dir, sizeof(sd_dir),
                  "/user/home/%s/%s/%s", uid_hex,
                  g_enc_ps4 ? "savedata" : "savedata_prospero", sfo.title_id);
         snprintf(sd_dst, sizeof(sd_dst),
                  "%s/sdimg_%s", sd_dir, sfo.dir_name);

         /* a copy that would go back over the save it was made from, signed for the same account: nothing to do */
         if (g_copy_src[0] && !strcmp(sd_dst, g_copy_src) && sfo.account_id == local_aid) {
             if (strncmp(tmp_path, "/mnt/usb", 8) != 0) unlink(tmp_path);
             if (icon_tmp[0]) unlink(icon_tmp);
             http_json(sock, "{\"error\":\"That copy would be the same as this save (same user, account and Title ID), so nothing was copied.\"}");
             return;
         }

         if (save_title_running(sfo.title_id)) {
             if (strncmp(tmp_path, "/mnt/usb", 8) != 0) unlink(tmp_path);
             if (icon_tmp[0]) unlink(icon_tmp);
             http_json(sock, "{\"error\":\"The game is running. Close it first, then copy the save again.\"}");
             return;
         }

         /* Create directories */
         recursive_mkdir(sd_dir);

         /* A save already there is copied to /data/flan-saves/replaced first */
         {
             struct stat dst_st;
             if (stat(sd_dst, &dst_st) == 0 && S_ISREG(dst_st.st_mode)) {
                 char bdir[MAX_PATH_LEN], bdst[MAX_PATH_LEN];
                 snprintf(bdir, sizeof(bdir), "/data/flan-saves/replaced/%s/%s", uid_hex, sfo.title_id);
                 recursive_mkdir(bdir);
                 snprintf(bdst, sizeof(bdst), "%s/sdimg_%s.%ld", bdir, sfo.dir_name, (long)time(NULL));
                 if (copy_file(sd_dst, bdst) < 0) {
                     if (strncmp(tmp_path, "/mnt/usb", 8) != 0) unlink(tmp_path);
                     if (icon_tmp[0]) unlink(icon_tmp);
                     http_json(sock, "{\"error\":\"Could not back up the save that would be replaced; nothing was changed\"}");
                     return;
                 }
                 logprintf("[Flan Saves] import: kept the replaced save at %s\n", bdst);
                 /* its row of the database too, for Bring Back a Replaced Save */
                 char brow[MAX_PATH_LEN + 8];
                 snprintf(brow, sizeof brow, "%s.row", bdst);
                 db_row_save(uid_hex, g_enc_ps4, sfo.title_id, sfo.dir_name, brow);
                 char bprefix[300];
                 snprintf(bprefix, sizeof(bprefix), "sdimg_%s.", sfo.dir_name);
                 prune_backups(bdir, bprefix, "", 5);
                 prune_backups(bdir, bprefix, ".row", 5);
             }
         }

         /* Copy encrypted image to final location */
         int from_usb = (strncmp(tmp_path, "/mnt/usb", 8) == 0);
         printf("[Flan Saves] import: copying %s -> %s\n", tmp_path, sd_dst);
         if (replace_file(tmp_path, sd_dst) < 0) {
             if (!from_usb) unlink(tmp_path);
             if (icon_tmp[0]) unlink(icon_tmp);
             http_json(sock, "{\"error\":\"Failed to copy save to destination\"}");
             return;
         }
         if (!from_usb) unlink(tmp_path);
         save_perms(sd_dst);

         /* PS4: also copy the .bin sealed key companion */
         if (g_enc_ps4) {
             char bin_src[MAX_PATH_LEN], bin_dst[MAX_PATH_LEN];
             /* tmp_path was like /data/save_files/sdimg__tmp_import
              * .bin is at /data/save_files/_tmp_import.bin */
             snprintf(bin_src, sizeof(bin_src), "/data/save_files/_tmp_import.bin");
             snprintf(bin_dst, sizeof(bin_dst), "%s/%s.bin", sd_dir, sfo.dir_name);
             if (copy_file(bin_src, bin_dst) == 0) {
                 chmod(bin_dst, 0600);
                 printf("[Flan Saves] import: PS4 .bin key -> %s\n", bin_dst);
             } else {
                 logprintf("[Flan Saves] import: failed to copy .bin key %s -> %s (errno=%d)\n", bin_src, bin_dst, errno);
                 if (icon_tmp[0]) unlink(icon_tmp);
                 http_json(sock, "{\"error\":\"PS4 save image copied but companion key installation failed. Import is incomplete; re-import the save.\"}");
                 return;
             }
             if (!from_usb) unlink(bin_src);
         }

         /* Copy icon to meta directory */
         if (icon_tmp[0]) {
             char icon_dir[MAX_PATH_LEN], icon_dst[MAX_PATH_LEN];
             snprintf(icon_dir, sizeof(icon_dir),
                      "/user/home/%s/savedata_prospero_meta/user/%s", uid_hex, sfo.title_id);
             snprintf(icon_dst, sizeof(icon_dst),
                      "%s/%s_icon0.png", icon_dir, sfo.dir_name);
             recursive_mkdir(icon_dir);
             copy_file(icon_tmp, icon_dst);
             unlink(icon_tmp);
             printf("[Flan Saves] import: icon -> %s\n", icon_dst);
         }

         /* Update savedata.db — PS4: savedata/, PS5: savedata_prospero/ */
         char db_path[MAX_PATH_LEN];
         snprintf(db_path, sizeof(db_path),
                  "/system_data/%s/%s/db/user/savedata.db",
                  g_enc_ps4 ? "savedata" : "savedata_prospero", uid_hex);

         /* Create DB dir if needed */
         {
             char db_dir[MAX_PATH_LEN];
             snprintf(db_dir, sizeof(db_dir),
                      "/system_data/%s/%s/db/user",
                      g_enc_ps4 ? "savedata" : "savedata_prospero", uid_hex);
             recursive_mkdir(db_dir);
         }

         sqlite3 *db = NULL;
         int ret = savedata_db_open(db_path, &db);
         if (ret != SQLITE_OK) {
             printf("[Flan Saves] import: cannot open savedata.db: %s\n", sqlite3_errmsg(db));
             if (db) sqlite3_close(db);
             /* Save is already copied, just DB update failed */
             char json[1024];
             snprintf(json, sizeof(json),
                      "{\"ok\":true,\"warning\":\"Save imported but DB update failed. %s\","
                      "\"title_id\":\"%s\",\"dir_name\":\"%s\"}", owner_warning, sfo.title_id, sfo.dir_name);
             http_json(sock, json);
             return;
         }

         /* Create table if it doesn't exist */
         char *err_msg = NULL;
         sqlite3_exec(db,
             "CREATE TABLE IF NOT EXISTS savedata ("
             "id INTEGER PRIMARY KEY AUTOINCREMENT NOT NULL,"
             "title_id NOT NULL, dir_name NOT NULL, main_title NOT NULL,"
             "sub_title, detail, tmp_dir_name, is_broken, user_param,"
             "blocks, free_blocks, size_kib, mtime NOT NULL,"
             "fake_broken, account_id, user_id, faked_owner,"
             "cloud_icon_url, cloud_revision, game_title_id NOT NULL, system_blocks)",
             NULL, 0, &err_msg);
         if (err_msg) { sqlite3_free(err_msg); err_msg = NULL; }

         sqlite3_exec(db,
             "CREATE INDEX IF NOT EXISTS savedata_index ON savedata"
             "(title_id, dir_name, user_param, size_kib, mtime, game_title_id)",
             NULL, 0, &err_msg);
         if (err_msg) { sqlite3_free(err_msg); err_msg = NULL; }

         /* Escape single quotes in strings */
         char esc_title[256], esc_sub[256], esc_detail[512];
         {
             char *src, *dst;
             src = sfo.main_title; dst = esc_title;
             while (*src && dst < esc_title + sizeof(esc_title) - 2) {
                 if (*src == '\'') *dst++ = '\'';
                 *dst++ = *src++;
             }
             *dst = 0;
             src = sfo.sub_title; dst = esc_sub;
             while (*src && dst < esc_sub + sizeof(esc_sub) - 2) {
                 if (*src == '\'') *dst++ = '\'';
                 *dst++ = *src++;
             }
             *dst = 0;
             src = sfo.detail; dst = esc_detail;
             while (*src && dst < esc_detail + sizeof(esc_detail) - 2) {
                 if (*src == '\'') *dst++ = '\'';
                 *dst++ = *src++;
             }
             *dst = 0;
         }

         /* Get current timestamp */
         char mtime[64];
         {
             time_t now = time(NULL);
             struct tm *tm = gmtime(&now);
             strftime(mtime, sizeof(mtime), "%Y-%m-%dT%H:%M:%S.00Z", tm);
         }

         /* Check if entry already exists */
         char check_sql[512];
         snprintf(check_sql, sizeof(check_sql),
                  "SELECT COUNT(*) FROM savedata WHERE title_id='%s' AND dir_name='%s'",
                  sfo.title_id, sfo.dir_name);
         sqlite3_stmt *stmt = NULL;
         int exists = 0;
         if (sqlite3_prepare_v2(db, check_sql, -1, &stmt, NULL) == SQLITE_OK) {
             if (sqlite3_step(stmt) == SQLITE_ROW)
                 exists = sqlite3_column_int(stmt, 0);
             sqlite3_finalize(stmt);
         }

         uint64_t aid_val = local_aid;

         char sql[2048];
         if (exists) {
             snprintf(sql, sizeof(sql),
                 "UPDATE savedata SET main_title='%s', sub_title='%s', detail='%s',"
                 "is_broken=0, user_param=%u, blocks=%llu, free_blocks=%llu, size_kib=%llu, system_blocks=%llu,"
                 "mtime='%s', account_id=%lld, user_id=%u "
                 "WHERE title_id='%s' AND dir_name='%s'",
                 esc_title, esc_sub, esc_detail,
                 sfo.list_param,(unsigned long long)import_usage.blocks,(unsigned long long)import_usage.free_blocks,
                 (unsigned long long)import_usage.size_kib,(unsigned long long)import_usage.system_blocks,
                 mtime, (long long)(int64_t)aid_val, uid,
                 sfo.title_id, sfo.dir_name);
         } else {
             snprintf(sql, sizeof(sql),
                 "INSERT INTO savedata (title_id, dir_name, main_title, sub_title, detail,"
                 "is_broken, user_param, blocks, free_blocks, size_kib, mtime,"
                 "fake_broken, account_id, user_id, faked_owner, cloud_revision,"
                 "game_title_id, system_blocks) VALUES ("
                 "'%s','%s','%s','%s','%s',"
                 "0,%u,%llu,%llu,%llu,'%s',"
                 "0,%lld,%u,0,0,"
                 "'%s',%llu)",
                 sfo.title_id, sfo.dir_name, esc_title, esc_sub, esc_detail,
                 sfo.list_param,(unsigned long long)import_usage.blocks,(unsigned long long)import_usage.free_blocks,
                 (unsigned long long)import_usage.size_kib,mtime,
                 (long long)(int64_t)aid_val, uid,
                 sfo.game_title_id,(unsigned long long)import_usage.system_blocks);
         }

         ret = sqlite3_exec(db, sql, NULL, 0, &err_msg);
         if (ret != SQLITE_OK) {
             printf("[Flan Saves] import: DB error: %s\n", err_msg);
             sqlite3_free(err_msg);
         } else {
             printf("[Flan Saves] import: DB %s OK\n", exists ? "updated" : "inserted");
         }
         sqlite3_close(db);

         char json[1024];
         snprintf(json, sizeof(json),
                  "{\"ok\":true,\"title_id\":\"%s\",\"dir_name\":\"%s\","
                  "\"main_title\":\"%s\",\"exists\":%s,\"warning\":\"%s\"}",
                  sfo.title_id, sfo.dir_name, sfo.main_title,
                  exists ? "true" : "false", owner_warning);
         http_json(sock, json);
         return;
     }

     /* GET /api/export_title?id=<title_id> -> zip all saves for a title */
     if (strcmp(method, "GET") == 0 && strncmp(url, "/api/export_title", 17) == 0 && url[17] != '_') {
         char tid[64] = {0};
         char *tp = strstr(url, "id=");
         if (tp) {
             strncpy(tid, tp + 3, sizeof(tid) - 1);
             char *amp = strchr(tid, '&');
             if (amp) *amp = 0;
             /* URL-decode */
             char *r = tid, *w = tid;
             while (*r) {
                 if (*r == '%' && r[1] && r[2]) {
                     char hex[3] = {r[1], r[2], 0};
                     *w++ = (char)strtol(hex, NULL, 16);
                     r += 3;
                 } else { *w++ = *r++; }
             }
             *w = 0;
         }
         if (!tid[0]) { http_json(sock, "{\"error\":\"Missing id\"}"); return; }

         scan_saves();
         kernel_set_ucred_authid(getpid(), 0x4800000000000010ULL);

         /* Collect all saves matching this title_id (x2 for PS4 .bin companions) */
        char uid[16];
        request_profile_uid(url, uid, sizeof(uid));
         zip_file_t *zfiles = malloc(g_save_count * 2 * sizeof(zip_file_t));
         char **names = malloc(g_save_count * 2 * sizeof(char*));
         char **allocs = malloc(g_save_count * sizeof(char*));
         int nfiles = 0, nallocs = 0;
         for (int i = 0; i < g_save_count; i++) {
             if (strcmp(g_saves[i].title_id, tid) != 0 || !save_matches_profile(&g_saves[i], uid)) continue;
             struct stat fst;
             if (stat(g_saves[i].path, &fst) < 0) continue;
             zfiles[nfiles].path = g_saves[i].path;
             names[nfiles] = malloc(512);
             if (uid[0])
                snprintf(names[nfiles], 512, "%s/%s", tid, g_saves[i].save_name);
            else
                snprintf(names[nfiles], 512, "%s/%s/%s", tid, g_saves[i].user_id, g_saves[i].save_name);
             zfiles[nfiles].name = names[nfiles];

             /* For PS4 saves, also include .bin key if it exists */
             if (g_saves[i].is_ps4 && strncmp(g_saves[i].save_name, "sdimg_", 6) == 0) {
                 const char *savename = g_saves[i].save_name + 6;
                 char dir[MAX_PATH_LEN];
                 strncpy(dir, g_saves[i].path, sizeof(dir) - 1);
                 dir[sizeof(dir) - 1] = 0;
                 char *sl = strrchr(dir, '/');
                 if (sl) *(sl + 1) = 0;
                 char *bin_path = malloc(MAX_PATH_LEN);
                 snprintf(bin_path, MAX_PATH_LEN, "%s%s.bin", dir, savename);
                 if (stat(bin_path, &fst) == 0) {
                     nfiles++;
                     zfiles[nfiles].path = bin_path;
                     allocs[nallocs++] = bin_path;
                     names[nfiles] = malloc(512);
                     if (uid[0])
                        snprintf(names[nfiles], 512, "%s/%s.bin", tid, savename);
                    else
                        snprintf(names[nfiles], 512, "%s/%s/%s.bin", tid, g_saves[i].user_id, savename);
                     zfiles[nfiles].name = names[nfiles];
                 } else {
                     free(bin_path);
                 }
             }
             nfiles++;
         }

         if (nfiles == 0) {
             free(zfiles); free(names); free(allocs);
             http_json(sock, "{\"error\":\"No saves found for this title\"}");
             return;
         }

         char zip_name[128];
         snprintf(zip_name, sizeof(zip_name), "%s_saves.zip", tid);
         char hdr[512];
         int hlen = snprintf(hdr, sizeof(hdr),
             "HTTP/1.1 200 OK\r\n"
             "Content-Type: application/zip\r\n"
             "Content-Disposition: attachment; filename=\"%s\"\r\n"
             "Access-Control-Allow-Origin: *\r\n"
             "Connection: close\r\n\r\n", zip_name);
         send(sock, hdr, hlen, 0);
         zip_send_files(sock, zfiles, nfiles, iobuf);

         for (int i = 0; i < nfiles; i++) free(names[i]);
         for (int i = 0; i < nallocs; i++) free(allocs[i]);
         free(names); free(zfiles); free(allocs);
         return;
     }

     /* GET /api/export_title_dec?id=<title_id> -> mount each save, zip decrypted contents */
     if (strcmp(method, "GET") == 0 && strncmp(url, "/api/export_title_dec", 21) == 0) {
         char tid[64] = {0};
         char *tp = strstr(url, "id=");
         if (tp) {
             strncpy(tid, tp + 3, sizeof(tid) - 1);
             char *amp = strchr(tid, '&');
             if (amp) *amp = 0;
             char *r = tid, *w = tid;
             while (*r) {
                 if (*r == '%' && r[1] && r[2]) {
                     char hex[3] = {r[1], r[2], 0};
                     *w++ = (char)strtol(hex, NULL, 16);
                     r += 3;
                 } else { *w++ = *r++; }
             }
             *w = 0;
         }
         if (!tid[0]) { http_json(sock, "{\"error\":\"Missing id\"}"); return; }

         scan_saves();
         kernel_set_ucred_authid(getpid(), 0x4800000000000010ULL);

         /* Collect indices of saves matching this title */
         char uid[16];
        request_profile_uid(url, uid, sizeof(uid));
        int *indices = malloc(g_save_count * sizeof(int));
         int nidx = 0;
         for (int i = 0; i < g_save_count; i++)
             if (strcmp(g_saves[i].title_id, tid) == 0 && save_matches_profile(&g_saves[i], uid))
                 indices[nidx++] = i;

         if (nidx == 0) {
             free(indices);
             http_json(sock, "{\"error\":\"No saves found for this title\"}");
             return;
         }

         /* For each save: mount, collect files into memory, unmount.
          * Store all entries with save_name/ prefix for the final zip. */
         typedef struct {
             char name[512];
             uint8_t *data;
             uint32_t size;
             uint32_t crc;
             uint32_t offset;
         } dec_entry_t;

         /* Sidecars have their own slots so they never displace game files. */
         int all_capacity = MAX_ZIP_ENTRIES + nidx;
         dec_entry_t *all_entries = malloc((size_t)all_capacity * sizeof(dec_entry_t));
         int total = 0, game_total = 0;
         if (!all_entries) {
             free(indices);
             http_json(sock,"{\"error\":\"Out of memory\"}"); return;
         }

         for (int n = 0; n < nidx && total < all_capacity; n++) {
             int idx = indices[n];
             if (g_mounted) unmount_save();

             int ret = mount_save(idx);
             if (ret < 0) continue;

             char metadata[3072];
             int metadata_len=chives_export_json(g_local_copy[0] ? g_local_copy : g_mounted_path,
                                                 g_mount_point,metadata,sizeof(metadata));
             if (metadata_len < 0) {
                 unmount_save();
                 for (int j=0;j<total;j++) free(all_entries[j].data);
                 free(all_entries); free(indices);
                 http_json(sock,"{\"error\":\"Cannot read original PFS geometry for title export\"}"); return;
             }
             if (metadata_len > 0) {
             dec_entry_t *meta_entry=&all_entries[total];
             memset(meta_entry,0,sizeof(*meta_entry));
             if (uid[0])
                snprintf(meta_entry->name,sizeof(meta_entry->name),"%s/%s/chives.json",tid,g_saves[idx].save_name);
            else
                snprintf(meta_entry->name,sizeof(meta_entry->name),"%s/%s/%s/chives.json",tid,g_saves[idx].user_id,g_saves[idx].save_name);
             meta_entry->size=(uint32_t)metadata_len;
             meta_entry->data=malloc((size_t)metadata_len);
             if (!meta_entry->data) {
                 unmount_save();
                 for (int j=0;j<total;j++) free(all_entries[j].data);
                 free(all_entries); free(indices);
                 http_json(sock,"{\"error\":\"Out of memory for save metadata\"}"); return;
             }
             memcpy(meta_entry->data,metadata,(size_t)metadata_len);
             meta_entry->crc=calc_crc(meta_entry->data,meta_entry->size);
             total++;
             }

             /* Collect file list from mounted save */
             zip_entry_t *tmp_entries = malloc(MAX_ZIP_ENTRIES * sizeof(zip_entry_t));
             int tmp_count = 0;
             collect_files(g_mount_point, "", tmp_entries, &tmp_count);
             if (tmp_count > MAX_ZIP_ENTRIES - game_total) {
                 free(tmp_entries); unmount_save();
                 for (int j=0;j<total;j++) free(all_entries[j].data);
                 free(all_entries); free(indices);
                 http_json(sock,"{\"error\":\"Too many files for title export\"}"); return;
             }
             game_total += tmp_count;

             const char *sname = g_saves[idx].save_name;
             for (int f = 0; f < tmp_count && total < all_capacity; f++) {
                 if (chives_is_sidecar(tmp_entries[f].name)) continue;
                 dec_entry_t *de = &all_entries[total];
                 if (uid[0])
                    snprintf(de->name, sizeof(de->name), "%s/%s/%s", tid, sname, tmp_entries[f].name);
                else
                    snprintf(de->name, sizeof(de->name), "%s/%s/%s/%s", tid, g_saves[idx].user_id, sname, tmp_entries[f].name);
                 de->size = tmp_entries[f].size;
                 de->data = NULL;

                 char fullpath[MAX_PATH_LEN];
                 snprintf(fullpath, sizeof(fullpath), "%s/%s", g_mount_point, tmp_entries[f].name);
                 if (de->size > 0) {
                     int fd = open(fullpath, O_RDONLY);
                     if (fd >= 0) {
                         de->data = malloc(de->size);
                         if (de->data) {
                             ssize_t rd = read(fd, de->data, de->size);
                             if (rd < (ssize_t)de->size) de->size = rd > 0 ? (uint32_t)rd : 0;
                         }
                         close(fd);
                     }
                 }
                 /* PS5: replace the zeroed in-PFS placeholder with the real
                  * metadata recovered from the image's PS5PARAM blob. */
                 if (ps5param_cached_for_mount(g_mount_point) &&
                     ps5param_is_sfo_name(tmp_entries[f].name)) {
                     uint32_t n2 = ps5param_cache_size();
                     uint8_t *nb = malloc(n2);
                     if (nb) {
                         memcpy(nb, ps5param_cache_data(), n2);
                         free(de->data);
                         de->data = nb;
                         de->size = n2;
                         cache_params_hmac_mem(de->data, de->size);
                     }
                 }
                 /* Cache HMAC from valid param.sfo for reuse */
                 if (de->data && de->size > 0 &&
                     ps5param_is_sfo_name(tmp_entries[f].name)) {
                     char sfo_tmp_path[MAX_PATH_LEN];
                     snprintf(sfo_tmp_path, sizeof(sfo_tmp_path), "%s/%s",
                              g_mount_point, tmp_entries[f].name);
                     cache_params_hmac(sfo_tmp_path);
                 }
                 /* Fix zeroed param.sfo: regenerate valid SFO in memory */
                 if (de->data && de->size > 0 &&
                     ps5param_is_sfo_name(tmp_entries[f].name)) {
                     int zeroed = 1;
                     for (uint32_t b = 0; b < de->size && b < 256; b++)
                         if (de->data[b]) { zeroed = 0; break; }
                     if (zeroed) {
                         logprintf("[Flan Saves] Fixing zeroed param.sfo for %s/%s\n", tid, sname);
                         /* Query savedata DB for full metadata */
                         const char *sd = g_saves[idx].is_ps4 ? "savedata" : "savedata_prospero";
                         char db_path[MAX_PATH_LEN];
                         snprintf(db_path, sizeof(db_path),
                                  "/system_data/%s/%s/db/user/savedata.db",
                                  sd, g_saves[idx].user_id);
                         sqlite3 *sdb = NULL;
                         const char *db_title = NULL, *db_sub = NULL, *db_gtid = NULL;
                         int64_t db_blocks = 96, db_aid = 0, db_sysblk = 0;
                         uint32_t db_uid = 0;
                         if (sqlite3_open_v2(db_path, &sdb, SQLITE_OPEN_READONLY, NULL) == SQLITE_OK) {
                             sqlite3_stmt *st3 = NULL;
                             const char *q = "SELECT main_title, sub_title, blocks, account_id, "
                                             "system_blocks, user_id, game_title_id "
                                             "FROM savedata WHERE title_id=? AND dir_name=? LIMIT 1";
                             if (sqlite3_prepare_v2(sdb, q, -1, &st3, NULL) == SQLITE_OK) {
                                 sqlite3_bind_text(st3, 1, tid, -1, SQLITE_STATIC);
                                 sqlite3_bind_text(st3, 2, sname, -1, SQLITE_STATIC);
                                 if (sqlite3_step(st3) == SQLITE_ROW) {
                                     db_title  = (const char *)sqlite3_column_text(st3, 0);
                                     db_sub    = (const char *)sqlite3_column_text(st3, 1);
                                     db_blocks = sqlite3_column_int64(st3, 2);
                                     db_aid    = sqlite3_column_int64(st3, 3);
                                     db_sysblk = sqlite3_column_int64(st3, 4);
                                     db_uid    = (uint32_t)sqlite3_column_int64(st3, 5);
                                     db_gtid   = (const char *)sqlite3_column_text(st3, 6);
                                 }
                             }
                             /* Generate replacement SFO in temp file, read back */
                             char tmp_sfo[128];
                             snprintf(tmp_sfo, sizeof(tmp_sfo), "/data/save_files/_tmp_sfo_%d.bin", n);
                             generate_sfo(tmp_sfo, tid, sname,
                                          db_title ? db_title : tid,
                                          db_sub ? db_sub : "",
                                          (uint64_t)db_aid, (uint64_t)db_blocks,
                                          (uint64_t)db_sysblk, db_uid,
                                          db_gtid, g_saves[idx].is_ps4,
                                          params_hmac_for(db_uid));
                             if (st3) sqlite3_finalize(st3);
                             sqlite3_close(sdb);
                             int sfd = open(tmp_sfo, O_RDONLY);
                             if (sfd >= 0) {
                                 struct stat st2;
                                 if (fstat(sfd, &st2) == 0 && st2.st_size > 0) {
                                     free(de->data);
                                     de->size = st2.st_size;
                                     de->data = malloc(de->size);
                                     if (de->data) read(sfd, de->data, de->size);
                                 }
                                 close(sfd);
                                 unlink(tmp_sfo);
                             }
                         }
                     }
                 }

                 de->crc = de->data ? calc_crc(de->data, de->size) : 0;
                 total++;
             }
             free(tmp_entries);
             unmount_save();
         }
         free(indices);

         /* Stream the combined zip */
         char zip_name[128];
         snprintf(zip_name, sizeof(zip_name), "%s_saves_dec.zip", tid);
         char hdr[512];
         int hlen = snprintf(hdr, sizeof(hdr),
             "HTTP/1.1 200 OK\r\n"
             "Content-Type: application/zip\r\n"
             "Content-Disposition: attachment; filename=\"%s\"\r\n"
             "Access-Control-Allow-Origin: *\r\n"
             "Connection: close\r\n\r\n", zip_name);
         send(sock, hdr, hlen, 0);

         uint32_t offset = 0;
         for (int i = 0; i < total; i++) {
             dec_entry_t *e = &all_entries[i];
             e->offset = offset;
             uint16_t nlen = strlen(e->name);

             uint8_t lh[30]; memset(lh, 0, 30);
             lh[0]=0x50; lh[1]=0x4b; lh[2]=0x03; lh[3]=0x04;
             lh[4]=20;
             memcpy(lh+14, &e->crc, 4);
             memcpy(lh+18, &e->size, 4);
             memcpy(lh+22, &e->size, 4);
             memcpy(lh+26, &nlen, 2);
             send(sock, lh, 30, 0);
             send(sock, e->name, nlen, 0);
             if (e->data) { send(sock, e->data, e->size, 0); free(e->data); }
             offset += 30 + nlen + e->size;
         }

         uint32_t cd_offset = offset;
         for (int i = 0; i < total; i++) {
             dec_entry_t *e = &all_entries[i];
             uint16_t nlen = strlen(e->name);
             uint8_t cd[46]; memset(cd, 0, 46);
             cd[0]=0x50; cd[1]=0x4b; cd[2]=0x01; cd[3]=0x02;
             cd[4]=20; cd[6]=20;
             memcpy(cd+16, &e->crc, 4);
             memcpy(cd+20, &e->size, 4);
             memcpy(cd+24, &e->size, 4);
             memcpy(cd+28, &nlen, 2);
             memcpy(cd+42, &e->offset, 4);
             send(sock, cd, 46, 0);
             send(sock, e->name, nlen, 0);
             offset += 46 + nlen;
         }
         uint32_t cd_size = offset - cd_offset;

         uint8_t ecd[22]; memset(ecd, 0, 22);
         ecd[0]=0x50; ecd[1]=0x4b; ecd[2]=0x05; ecd[3]=0x06;
         uint16_t cnt16 = (uint16_t)total;
         memcpy(ecd+8, &cnt16, 2);
         memcpy(ecd+10, &cnt16, 2);
         memcpy(ecd+12, &cd_size, 4);
         memcpy(ecd+16, &cd_offset, 4);
         send(sock, ecd, 22, 0);

         free(all_entries);
         return;
     }

     /* GET /api/delete_save?idx=N -> delete a single save from disk and DB */
     if (strcmp(method, "GET") == 0 && strncmp(url, "/api/delete_save", 16) == 0) {
         scan_saves();
         int idx = -1;
         char *p = strstr(url, "idx=");
         if (p) idx = atoi(p + 4);
         if (idx < 0 || idx >= g_save_count) {
             http_json(sock, "{\"error\":\"Invalid index\"}"); return;
         }

         if (expect_refused(sock, url, &idx)) return;
         pid_t rpid = getpid();
         kernel_set_ucred_uid(rpid, 0);
         kernel_set_ucred_authid(rpid, 0x4800000000000010ULL);

         char err[300] = "";
         int drc = delete_console_save(idx, err, sizeof err);
         if (drc != 0) {
             char esc[700], json[800];
             json_escape(err, esc, sizeof esc);
             snprintf(json, sizeof json, drc < 0 ? "{\"error\":\"%s\"}" : "{\"ok\":true,\"warning\":\"%s\"}", esc);
             http_json(sock, json);
             return;
         }
         http_json(sock, "{\"ok\":true}");
         return;
     }

     /* GET /api/trash : the saves in the Trash; /api/trash_restore?id=<hex> puts one back; /api/trash_delete?id=<hex>
      * deletes one for good (id "all": every one) */
     if (strcmp(method, "GET") == 0 && (strcmp(url, "/api/trash") == 0 || strncmp(url, "/api/trash?", 11) == 0)) {
         gj_buf out;
         gj_buf_init(&out);
         trash_json(&out);
         http_json(sock, out.data ? out.data : "{\"error\":\"Out of memory\"}");
         gj_buf_free(&out);
         return;
     }
     if (strcmp(method, "GET") == 0 && (strncmp(url, "/api/trash_restore?", 19) == 0 || strncmp(url, "/api/trash_delete?", 18) == 0)) {
         int restore = !strncmp(url, "/api/trash_restore", 18);
         char name[256], entry[MAX_PATH_LEN], err[300] = "";
         if (br_hex_param(url, "id=", name, sizeof name) < 0 || (!tr_safe_name(name) && strcmp(name, "all"))) {
             http_json(sock, "{\"error\":\"Not in the Trash\"}"); return;
         }
         if (!restore && !strcmp(name, "all")) {
             delete_recursive(TRASH_DIR);
             logprintf("[Flan Saves] trash: emptied\n");
             http_json(sock, "{\"ok\":true}");
             return;
         }
         snprintf(entry, sizeof entry, "%s/%s", TRASH_DIR, name);
         trash_info ti;
         if (trash_read_info(entry, &ti) < 0) {
             struct stat est;
             if (!restore && stat(entry, &est) == 0 && S_ISDIR(est.st_mode)) {   /* a damaged entry can still be deleted */
                 delete_recursive(entry);
                 rmdir(entry);
                 http_json(sock, "{\"ok\":true}");
                 return;
             }
             http_json(sock, "{\"error\":\"That save isn't in the Trash any more.\"}");
             return;
         }
         int rc = 0;
         if (restore) {
             char img[MAX_PATH_LEN], key[MAX_PATH_LEN], icon[MAX_PATH_LEN], row[MAX_PATH_LEN], home[MAX_PATH_LEN];
             struct stat st;
             snprintf(home, sizeof home, "/user/home/%s", ti.uid);
             snprintf(img, sizeof img, "%s/sdimg_%s", entry, ti.dir);
             snprintf(key, sizeof key, "%s/%s.bin", entry, ti.dir);
             snprintf(icon, sizeof icon, "%s/icon0.png", entry);
             snprintf(row, sizeof row, "%s/row", entry);
             if (stat(home, &st) != 0) { snprintf(err, sizeof err, "The user it belonged to isn't on this console any more."); rc = -1; }
             else rc = put_back_image(img, ti.ps4 ? key : NULL, stat(icon, &st) == 0 ? icon : NULL, row, ti.uid, ti.ps4, ti.title, ti.dir, err, sizeof err);
             scan_saves();
         }
         if (rc == 0 || rc == 1) { delete_recursive(entry); rmdir(entry); }
         char esc[700], json[900];
         json_escape(err, esc, sizeof esc);
         if (rc < 0) snprintf(json, sizeof json, "{\"error\":\"%s\"}", esc);
         else if (rc > 0) snprintf(json, sizeof json, "{\"ok\":true,\"warning\":\"%s\"}", esc);
         else snprintf(json, sizeof json, "{\"ok\":true}");
         http_json(sock, json);
         return;
     }

     /* GET /api/replaced : saves an install replaced; /api/replaced_restore?id=<hex user/title/file> swaps one back in */
     if (strcmp(method, "GET") == 0 && (strcmp(url, "/api/replaced") == 0 || strncmp(url, "/api/replaced?", 14) == 0)) {
         gj_buf out;
         gj_buf_init(&out);
         replaced_json(&out);
         http_json(sock, out.data ? out.data : "{\"error\":\"Out of memory\"}");
         gj_buf_free(&out);
         return;
     }
     if (strcmp(method, "GET") == 0 && strncmp(url, "/api/replaced_restore?", 22) == 0) {
         char id[600], uid[64] = "", title[32] = "", file[300] = "", dir[256] = "", err[300] = "";
         if (br_hex_param(url, "id=", id, sizeof id) < 0) { http_json(sock, "{\"error\":\"Missing id\"}"); return; }
         char *a = strchr(id, '/'), *b = a ? strchr(a + 1, '/') : NULL;
         if (a && b && !strchr(b + 1, '/')) {
             snprintf(uid, sizeof uid, "%.*s", (int)(a - id), id);
             snprintf(title, sizeof title, "%.*s", (int)(b - a - 1), a + 1);
             snprintf(file, sizeof file, "%s", b + 1);
         }
         const char *dot = strrchr(file, '.');
         char *endp = NULL;
         long when = dot ? strtol(dot + 1, &endp, 10) : 0;
         if (!tr_safe_name(uid) || strlen(title) != 9 || !is_title_id_text(title) || !tr_safe_name(file) || strncmp(file, "sdimg_", 6) ||
             !dot || dot == file + 6 || !endp || *endp || when <= 0) {
             http_json(sock, "{\"error\":\"Not a replaced save\"}"); return;
         }
         snprintf(dir, sizeof dir, "%.*s", (int)(dot - file - 6), file + 6);
         char src[MAX_PATH_LEN], row[MAX_PATH_LEN + 8], tmp[MAX_PATH_LEN], tmprow[MAX_PATH_LEN];
         snprintf(src, sizeof src, "/data/flan-saves/replaced/%s/%s/%s", uid, title, file);
         snprintf(row, sizeof row, "%s.row", src);
         struct stat st;
         if (stat(src, &st) != 0) { http_json(sock, "{\"error\":\"That save isn't there any more.\"}"); return; }
         int have_row = stat(row, &st) == 0;
         if (!have_row && !db_row_exists(uid, 0, title, dir)) {
             http_json(sock, "{\"error\":\"That save isn't on the console any more, so it can't be swapped back. Install it again from a USB drive instead.\"}");
             return;
         }
         /* the chosen copy is set aside first: keeping the save there now may prune the oldest replaced copy */
         snprintf(tmp, sizeof tmp, "/data/flan-saves/replaced/.bring-back");
         snprintf(tmprow, sizeof tmprow, "/data/flan-saves/replaced/.bring-back.row");
         unlink(tmprow);
         if (copy_file(src, tmp) < 0 || (have_row && copy_file(row, tmprow) < 0)) {
             unlink(tmp); unlink(tmprow);
             http_json(sock, "{\"error\":\"Couldn't read the replaced save.\"}"); return;
         }
         int rc = put_back_image(tmp, NULL, NULL, have_row ? tmprow : NULL, uid, 0, title, dir, err, sizeof err);
         unlink(tmp); unlink(tmprow);
         if (rc == 0 || rc == 1) { unlink(src); unlink(row); }
         scan_saves();
         char esc[700], json[900];
         json_escape(err, esc, sizeof esc);
         if (rc < 0) snprintf(json, sizeof json, "{\"error\":\"%s\"}", esc);
         else if (rc > 0) snprintf(json, sizeof json, "{\"ok\":true,\"warning\":\"%s\"}", esc);
         else snprintf(json, sizeof json, "{\"ok\":true}");
         http_json(sock, json);
         return;
     }

     /* GET /api/delete_title?id=<title_id> -> delete all saves for a title from disk and DB */
     if (strcmp(method, "GET") == 0 && strncmp(url, "/api/delete_title", 17) == 0) {
         char tid[64] = {0};
         char *tp = strstr(url, "id=");
         if (tp) {
             strncpy(tid, tp + 3, sizeof(tid) - 1);
             char *amp = strchr(tid, '&');
             if (amp) *amp = 0;
             char *r = tid, *w = tid;
             while (*r) {
                 if (*r == '%' && r[1] && r[2]) {
                     char hex[3] = {r[1], r[2], 0};
                     *w++ = (char)strtol(hex, NULL, 16);
                     r += 3;
                 } else { *w++ = *r++; }
             }
             *w = 0;
         }
         if (!tid[0]) { http_json(sock, "{\"error\":\"Missing id\"}"); return; }

         scan_saves();
         pid_t rpid = getpid();
         kernel_set_ucred_uid(rpid, 0);
         kernel_set_ucred_authid(rpid, 0x4800000000000010ULL);

         char uid[16];
        request_profile_uid(url, uid, sizeof(uid));
        int deleted = 0, failed = 0;
         /* this user's saves only: with no user named it would be every user's */
         if (!uid[0]) { http_json(sock, "{\"error\":\"No user chosen. Reload the page and try again.\"}"); return; }
         /* the Title ID goes into paths and the database: 4 capital letters and 5 digits only */
         if (strlen(tid) != 9 || !is_title_id_text(tid)) { http_json(sock, "{\"error\":\"Not a Title ID\"}"); return; }
         if (save_title_running(tid)) { http_json(sock, "{\"error\":\"The game is running. Close it first, then delete its saves.\"}"); return; }
         /* Track unique (uid, is_ps4) pairs for DB cleanup */
         typedef struct { char uid[16]; int is_ps4; } uid_entry_t;
         uid_entry_t uids[32];
         int nuid = 0;

         for (int i = 0; i < g_save_count; i++) {
             if (strcmp(g_saves[i].title_id, tid) != 0 || !save_matches_profile(&g_saves[i], uid)) continue;
             if (g_saves[i].is_usb) continue; /* don't delete USB saves */

             char derr[300] = "";
             if (delete_console_save(i, derr, sizeof derr) < 0) {
                 logprintf("[Flan Saves] delete: %s/%s kept: %s\n", g_saves[i].title_id, g_saves[i].save_name, derr);
                 failed++;
                 continue;
             }

             /* Track uid for DB cleanup */
             int found = 0;
             for (int u = 0; u < nuid; u++) {
                 if (strcmp(uids[u].uid, g_saves[i].user_id) == 0 && uids[u].is_ps4 == g_saves[i].is_ps4) {
                     found = 1; break;
                 }
             }
             if (!found && nuid < 32) {
                 strncpy(uids[nuid].uid, g_saves[i].user_id, sizeof(uids[nuid].uid) - 1);
                 uids[nuid].is_ps4 = g_saves[i].is_ps4;
                 nuid++;
             }
             deleted++;
         }

         /* Remove title directories if empty */
         for (int u = 0; u < nuid; u++) {
             const char *sd = uids[u].is_ps4 ? "savedata" : "savedata_prospero";
             char title_dir[MAX_PATH_LEN];
             snprintf(title_dir, sizeof(title_dir), "/user/home/%s/%s/%s", uids[u].uid, sd, tid);
             rmdir(title_dir); /* only succeeds if empty */

             /* Delete from savedata.db */
             char db_path[MAX_PATH_LEN];
             snprintf(db_path, sizeof(db_path),
                      "/system_data/%s/%s/db/user/savedata.db", sd, uids[u].uid);
             /* rows left without a save (each deleted save's own row is gone already); none when one was kept */
             sqlite3 *db = NULL;
             if (!failed && sqlite3_open_v2(db_path, &db, SQLITE_OPEN_READWRITE, NULL) == SQLITE_OK) {
                 sqlite3_stmt *st = NULL;
                 if (sqlite3_prepare_v2(db, "DELETE FROM savedata WHERE title_id=?1", -1, &st, NULL) == SQLITE_OK) {
                     sqlite3_bind_text(st, 1, tid, -1, SQLITE_STATIC);
                     if (sqlite3_step(st) != SQLITE_DONE) printf("[Flan Saves] delete DB error: %s\n", sqlite3_errmsg(db));
                 }
                 if (st) sqlite3_finalize(st);
             }
             if (db) sqlite3_close(db);
         }

         char json[200];
         if (!deleted && failed) snprintf(json, sizeof(json), "{\"error\":\"None of the saves could be deleted (%d kept). Save a log for the reason.\",\"deleted\":0,\"kept\":%d}", failed, failed);
         else snprintf(json, sizeof(json), "{\"ok\":true,\"deleted\":%d,\"kept\":%d}", deleted, failed);
         http_json(sock, json);
         return;
     }

     /* GET /api/dump_title_usb?id=<title_id>&usb=N -> copy all encrypted saves for a title to USB */
     if (strcmp(method, "GET") == 0 && strncmp(url, "/api/dump_title_usb", 19) == 0 && url[19] != '_') {
         char tid[64] = {0};
         int usb_num = 0;
         char *tp = strstr(url, "id=");
         if (tp) {
             strncpy(tid, tp + 3, sizeof(tid) - 1);
             char *amp = strchr(tid, '&');
             if (amp) *amp = 0;
             char *r = tid, *w = tid;
             while (*r) {
                 if (*r == '%' && r[1] && r[2]) {
                     char hex[3] = {r[1], r[2], 0};
                     *w++ = (char)strtol(hex, NULL, 16);
                     r += 3;
                 } else { *w++ = *r++; }
             }
             *w = 0;
         }
         tp = strstr(url, "usb=");
         if (tp) usb_num = atoi(tp + 4);
         if (usb_num < 0 || usb_num > 7) usb_num = 0;
         if (!tid[0]) { http_json(sock, "{\"error\":\"Missing id\"}"); return; }

         scan_saves();
         kernel_set_ucred_authid(getpid(), 0x4800000000000010ULL);

         char usb_base[64];
         char uid[16];
        request_profile_uid(url, uid, sizeof(uid));
        snprintf(usb_base, sizeof(usb_base), "/mnt/usb%d", usb_num);
         char tmp[MAX_PATH_LEN];
         snprintf(tmp, sizeof(tmp), "%s/PS5", usb_base); mkdir(tmp, 0777);
         snprintf(tmp, sizeof(tmp), "%s/PS5/SAVEDATA", usb_base); mkdir(tmp, 0777);
         snprintf(tmp, sizeof(tmp), "%s/PS5/SAVEDATA/GARLIC", usb_base); mkdir(tmp, 0777);
         char title_dir[MAX_PATH_LEN];
         snprintf(title_dir, sizeof(title_dir), "%s/PS5/SAVEDATA/GARLIC/%s", usb_base, tid);
         mkdir(title_dir, 0777);

         int copied = 0, failed = 0;
         for (int i = 0; i < g_save_count; i++) {
             if (strcmp(g_saves[i].title_id, tid) != 0 || !save_matches_profile(&g_saves[i], uid)) continue;
             char dst[MAX_PATH_LEN];
             if (uid[0])
                snprintf(dst, sizeof(dst), "%s/%s", title_dir, g_saves[i].save_name);
            else
                snprintf(dst, sizeof(dst), "%s/%s/%s", title_dir, g_saves[i].user_id, g_saves[i].save_name);
             if (!uid[0]) {
                char profile_dir[MAX_PATH_LEN];
                snprintf(profile_dir, sizeof(profile_dir), "%s/%s", title_dir, g_saves[i].user_id);
                mkdir(profile_dir, 0777);
            }
            if (copy_file(g_saves[i].path, dst) == 0) {
                 copied++;
                 /* For PS4 saves, also copy .bin key */
                 if (g_saves[i].is_ps4 && strncmp(g_saves[i].save_name, "sdimg_", 6) == 0) {
                     const char *savename = g_saves[i].save_name + 6;
                     char dir[MAX_PATH_LEN];
                     strncpy(dir, g_saves[i].path, sizeof(dir) - 1);
                     dir[sizeof(dir) - 1] = 0;
                     char *sl = strrchr(dir, '/');
                     if (sl) *(sl + 1) = 0;
                     char bin_src[MAX_PATH_LEN], bin_dst[MAX_PATH_LEN];
                     snprintf(bin_src, sizeof(bin_src), "%s%s.bin", dir, savename);
                     if (uid[0])
                        snprintf(bin_dst, sizeof(bin_dst), "%s/%s.bin", title_dir, savename);
                    else
                        snprintf(bin_dst, sizeof(bin_dst), "%s/%s/%s.bin", title_dir, g_saves[i].user_id, savename);
                     struct stat bst;
                     if (stat(bin_src, &bst) == 0) copy_file(bin_src, bin_dst);
                 }
             } else {
                 failed++;
             }
         }

         char json[256];
         snprintf(json, sizeof(json), "{\"ok\":true,\"copied\":%d,\"failed\":%d,\"path\":\"%s\"}", copied, failed, title_dir);
         http_json(sock, json);
         return;
     }

     /* GET /api/dump_title_dec_usb?id=<title_id>&usb=N -> mount each save, copy decrypted to USB */
     if (strcmp(method, "GET") == 0 && strncmp(url, "/api/dump_title_dec_usb", 23) == 0) {
         char tid[64] = {0};
         int usb_num = 0;
         char *tp = strstr(url, "id=");
         if (tp) {
             strncpy(tid, tp + 3, sizeof(tid) - 1);
             char *amp = strchr(tid, '&');
             if (amp) *amp = 0;
             char *r = tid, *w = tid;
             while (*r) {
                 if (*r == '%' && r[1] && r[2]) {
                     char hex[3] = {r[1], r[2], 0};
                     *w++ = (char)strtol(hex, NULL, 16);
                     r += 3;
                 } else { *w++ = *r++; }
             }
             *w = 0;
         }
         tp = strstr(url, "usb=");
         if (tp) usb_num = atoi(tp + 4);
         if (usb_num < 0 || usb_num > 7) usb_num = 0;
         if (!tid[0]) { http_json(sock, "{\"error\":\"Missing id\"}"); return; }

         scan_saves();
         kernel_set_ucred_authid(getpid(), 0x4800000000000010ULL);

         char usb_base[64];
         char uid[16];
        request_profile_uid(url, uid, sizeof(uid));
        snprintf(usb_base, sizeof(usb_base), "/mnt/usb%d", usb_num);
         char tmp[MAX_PATH_LEN];
         snprintf(tmp, sizeof(tmp), "%s/PS5", usb_base); mkdir(tmp, 0777);
         snprintf(tmp, sizeof(tmp), "%s/PS5/SAVEDATA", usb_base); mkdir(tmp, 0777);
         snprintf(tmp, sizeof(tmp), "%s/PS5/SAVEDATA/GARLIC", usb_base); mkdir(tmp, 0777);
         char title_dir[MAX_PATH_LEN];
         snprintf(title_dir, sizeof(title_dir), "%s/PS5/SAVEDATA/GARLIC/%s", usb_base, tid);
         mkdir(title_dir, 0777);

         int copied = 0, failed = 0;
         for (int i = 0; i < g_save_count; i++) {
             if (strcmp(g_saves[i].title_id, tid) != 0 || !save_matches_profile(&g_saves[i], uid)) continue;

             if (g_mounted) unmount_save();
             int ret = mount_save(i);
             if (ret < 0) { failed++; continue; }

             char save_dir[MAX_PATH_LEN];
             if (uid[0])
                snprintf(save_dir, sizeof(save_dir), "%s/%s", title_dir, g_saves[i].save_name);
            else
                snprintf(save_dir, sizeof(save_dir), "%s/%s/%s", title_dir, g_saves[i].user_id, g_saves[i].save_name);
             int cpret = copy_dir_recursive(g_mount_point, save_dir);
             if (cpret == 0) cpret = chives_write_export(g_local_copy[0] ? g_local_copy : g_mounted_path,
                                                        g_mount_point,save_dir);
             unmount_save();

             if (cpret == 0) copied++;
             else failed++;
         }

         char json[256];
         snprintf(json, sizeof(json), "{\"ok\":true,\"copied\":%d,\"failed\":%d,\"path\":\"%s\"}", copied, failed, title_dir);
         http_json(sock, json);
         return;
     }

     /* 404 */
     http_send(sock, "404 Not Found", "application/json", "{\"error\":\"Not found\"}", 20);
 }


 /* CMP bridge to Garlic's existing background-job state. */
 int cmp_cloud_running(void) {
     pthread_mutex_lock(&g_cloud_mtx);
     int running=g_cloud_state.running;
     pthread_mutex_unlock(&g_cloud_mtx);
     return running;
 }

 /* CMP worker draining and cleanup: CMP/lifecycle.c. */

  /* ── HTTP listener recovery ──────────────────────────────────────── */
 int g_srvfd = -1;

 uint64_t mono_ms(void) {
     struct timespec ts;
     if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0;
     return (uint64_t)ts.tv_sec * 1000 + (uint64_t)ts.tv_nsec / 1000000;
 }

 static int server_open_listener(void) {
     int fd = socket(AF_INET, SOCK_STREAM, 0);
     if (fd < 0) return -1;
     setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &(int){1}, sizeof(int));

     struct sockaddr_in addr = {0};
     addr.sin_family = AF_INET;
     addr.sin_addr.s_addr = htonl(INADDR_ANY);
     addr.sin_port = htons(PORT);

     if (bind(fd, (struct sockaddr*)&addr, sizeof(addr)) < 0 ||
         listen(fd, 16) < 0) {
         int error=errno;close(fd);errno=error;
         return -1;
     }
     return fd;
 }

 static void server_recover(const char *reason) {
     if (g_srvfd >= 0) {
         close(g_srvfd);
         g_srvfd = -1;
     }
     int fd = server_open_listener();
     if (fd < 0) {
         logprintf("[Flan Saves] listener recovery failed (%s): %s\n",
                   reason, strerror(errno));
         return;
     }
     g_srvfd = fd;
     logprintf("[Flan Saves] listener recovered (%s) on port %d\n", reason, PORT);
 }

 /* CMP polling-safe lifecycle handover: CMP/lifecycle.c. */

/* ── Main ───────────────────────────────────────────────────────── */
 int main(void) {
     /* Keep job IDs distinct across normal payload restarts as well. */
     struct timespec transfer_seed;
     if(clock_gettime(CLOCK_MONOTONIC,&transfer_seed)==0)
         g_transfer.serial=((uint64_t)transfer_seed.tv_sec<<32)^(uint64_t)transfer_seed.tv_nsec;
     else g_transfer.serial=((uint64_t)time(NULL)<<20)^(uint64_t)getpid();
     /* Zero the umask so open(..., 0777) really lands at 0777. Files inside
      * a mounted PFS need world-write to pass the game's save-verify at load;
      * default umask 022 quietly strips those bits — see garlic-worker
      * v1.1.6 for the equivalent bug in the worker. */
     umask(0);
     g_started = time(NULL);
     flanlog_crash_handlers();

     /* The payload SDK knows the kernel of firmware 1.00 to 14.42; on a newer one its addresses stay 0 and the first
      * kernel call would write through them. Stop with a notice instead. */
     if (!KERNEL_ADDRESS_ALLPROC || !KERNEL_ADDRESS_DATA_BASE) {
         uint32_t fw = kernel_get_fw_version();
         notify("Flan Saves doesn't support firmware %x.%02x yet.", (fw >> 24) & 0xff, (fw >> 16) & 0xff);
         return 1;
     }
     sceUserServiceInitialize(0);
     /* root and the system's authid from the start, whatever the loader started this payload as: the save list
      * reads every user's save folders */
     kernel_set_ucred_uid(getpid(), 0);
     kernel_set_ucred_authid(getpid(), 0x4800000000000010ULL);
     signal(SIGPIPE, SIG_IGN);
     signal(SIGHUP, SIG_IGN);
     signal(SIGTERM, SIG_IGN);
     signal(SIGALRM, SIG_IGN);
     signal(SIGCONT, handle_sigcont);
     char instance_error[256];
     if(garlic_lifecycle_start("/data/flan-saves.instance.lock",PORT,INSTANCE_HANDOVER_WAIT_MS,instance_error,sizeof(instance_error))<0){
         notify("Flan Saves: %s",instance_error);return 1;
     }
     g_srvfd=server_open_listener();
     if(g_srvfd<0){
         notify("Flan Saves: port 8082 is in use by another payload.");
         garlic_lifecycle_release_instance();return 1;
     }
     flan_data_migrate();
     mkdir("/data/flan-saves", 0777);
     flanlog_init("/data/flan-saves/logs");
     atexit(flanlog_stop);
     pc_import_clear();      /* a backup from a computer left from a run that stopped */
     {
         uint32_t fw = kernel_get_fw_version();
         struct statfs fs;
         char fr[24] = "?";
         if (statfs("/data", &fs) == 0) diag_size(fr, sizeof fr, (unsigned long long)fs.f_bavail * fs.f_bsize);
         int pc = flanlog_prev_clean();
         uint64_t au = kernel_get_ucred_authid(getpid());
         logprintf("[Flan Saves] %s started: firmware %x.%02x, uid %u, authid 0x%08x_%08x, /data %s free, last run %s\n",
                   GARLIC_VERSION, (fw >> 24) & 0xff, (fw >> 16) & 0xff, (unsigned)kernel_get_ucred_uid(getpid()),
                   (unsigned)(au >> 32), (unsigned)au, fr,
                   pc < 0 ? "(none)" : pc ? "stopped normally" : "ENDED WITHOUT STOPPING");
     }
     int app_state;
     {
         /* the app this payload carries: installed or brought up to this version */
         char m[160];
         app_state = flan_app_install(GARLIC_VERSION, m, sizeof m);
         if (app_state != 0) logprintf("[Flan Saves] app %s: %s\n", app_state == 1 ? "installed" : app_state == 2 ? "updated" : "not installed", m);
         if (app_state < 0) notify("Flan Saves: %s", m);
     }
     init_crc();
     load_app_db();
     {
         /* a game whose list was asked for (a save opened, no list yet) is read once, the next time it runs */
         catalog_watch_start();
     }

     /* Try to load sceFsCreatePprPfsSaveDataImage via dlsym */
     void *vsh = dlopen("libSceFsInternalForVsh.sprx", RTLD_LAZY);
     if (vsh) {
         g_pprCreate = (PprCreateFn)dlsym(vsh, "sceFsCreatePprPfsSaveDataImage");
         printf("[Flan Saves] PprCreate: %s\n", g_pprCreate ? "available" : "not found");
     }

     /* Force unmount any stale mounts from previous runs */
     struct stat st0;
     if (stat("/data/mount_sd", &st0) == 0) {
         UmountOpt u0; memset(&u0, 0, sizeof(u0));
         sceFsInitUmountSaveDataOpt(&u0);
         sceFsUmountSaveData(&u0, "/data/mount_sd", 0, 0);
     }
     if (stat("/data/mount_owner", &st0) == 0) {
         UmountOpt u0; memset(&u0, 0, sizeof(u0));
         sceFsInitUmountSaveDataOpt(&u0);
         sceFsUmountSaveData(&u0, "/data/mount_owner", 0, 0);
     }

     /* Get OpenPsId for PARAMS HMAC */
     SceKernelOpenPsId g_open_psid;
     memset(&g_open_psid, 0, sizeof(g_open_psid));
     if (sceKernelGetOpenPsId(&g_open_psid) == 0) {
         printf("[Flan Saves] OpenPsId read\n");
     }

     printf("=== Flan Saves ===\n");
     if (net_init_once() == 0)
         printf("[Flan Saves] sceNetInit OK (outbound FTP enabled)\n");
     else
         printf("[Flan Saves] sceNetInit failed; cloud FTP uploads may not work\n");
     if (app_state == 1) notify("Flan Saves is installed and running. Open it from the home screen.");
     else if (app_state == 2) notify("Flan Saves is updated and running.");
     else notify("Flan Saves is running");
     start_auto_watcher();

     printf("Listening on port %d\n", PORT);

     uint64_t last_mono = mono_ms();
     while (1) {
         if(garlic_lifecycle_try_exit())return 0;
         if(garlic_lifecycle_stopping())g_resume_signal=0;
         if (g_resume_signal) {
             g_resume_signal = 0;
             logprintf("[Flan Saves] resume signal (SIGCONT)\n");
             if (g_srvfd >= 0) { close(g_srvfd); g_srvfd = -1; }
             usleep(1000000);
             server_recover("SIGCONT");
             g_resume_pending = 1;
             last_mono = mono_ms();
             if (g_srvfd >= 0)
                 notify("Flan Saves: resumed\nPort: %d", PORT);
             else
                 notify("Flan Saves: resume recovery failed");
             continue;
         }

         if (g_srvfd < 0) {
             server_recover("listener unavailable");
             sleep(1);
             continue;
         }

         fd_set rfds;
         FD_ZERO(&rfds);
         FD_SET(g_srvfd, &rfds);
         struct timeval tv = { .tv_sec = 0, .tv_usec = 250000 };
         int sel = select(g_srvfd + 1, &rfds, NULL, NULL, &tv);
         int select_error = sel < 0 ? errno : 0;
         uint64_t now = mono_ms();
         /* A worker can finish during select while the next identity poll is
          * already queued. Give cleanup priority before counting that poll. */
         if(garlic_lifecycle_try_exit())return 0;

         /* A large monotonic jump means the process was suspended (rest mode).
          * Recover the listener and tell the auto watcher to rescan. */
         if (!garlic_lifecycle_stopping() && last_mono && now > last_mono + 30000) {
             logprintf("[Flan Saves] resume detected (%llu ms gap)\n",
                       (unsigned long long)(now - last_mono));
             if (g_srvfd >= 0) { close(g_srvfd); g_srvfd = -1; }
             usleep(1000000);
             server_recover("resume");
             g_resume_pending = 1;
             last_mono = now;
             if (g_srvfd >= 0)
                 notify("Flan Saves: resumed\nPort: %d", PORT);
             continue;
         }
         last_mono = now;

         if (sel < 0) {
             if (select_error == EINTR) continue;
             logprintf("[Flan Saves] select failed: %s; recreating listener\n", strerror(select_error));
             server_recover("select");
             sleep(1);
             continue;
         }
         if (sel == 0) continue;

         struct sockaddr_in client;
         socklen_t clen = sizeof(client);
         int conn = accept(g_srvfd, (struct sockaddr*)&client, &clen);
         if (conn < 0) {
             if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK) continue;
             logprintf("[Flan Saves] accept failed: %s; recreating listener\n", strerror(errno));
             server_recover("accept");
             sleep(1);
             continue;
         }

         int *fd_ptr = malloc(sizeof(int));
         if (!fd_ptr) { close(conn); continue; }
         *fd_ptr = conn;

         pthread_t tid;
         pthread_attr_t attr;
         pthread_attr_init(&attr);
         pthread_attr_setstacksize(&attr, 2 * 1024 * 1024);
         garlic_lifecycle_reserve_worker();
         if (pthread_create(&tid, &attr, garlic_lifecycle_worker, fd_ptr) != 0) {
             /* Retain transfer registration/cancellation guards in fallback. */
             garlic_lifecycle_worker(fd_ptr);
         } else {
             pthread_detach(tid);
         }
         pthread_attr_destroy(&attr);
     }

     return 0;
 }
