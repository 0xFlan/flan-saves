/* A game's catalog from its own .pak files: see ue_catalog.h. */
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "ue_catalog.h"
#include "ue_pak.h"

int ue_catalog_stamp(const char *paks_dir, char *out, size_t cap) {
    DIR *d = opendir(paks_dir);
    if (!d) return -1;
    int n = 0;
    unsigned long long total = 0;
    long long newest = 0;
    struct dirent *de;
    char p[1024];
    while ((de = readdir(d)) != NULL) {
        size_t l = strlen(de->d_name);
        if ((l < 5 || strcmp(de->d_name + l - 4, ".pak")) && (l < 6 || strcmp(de->d_name + l - 5, ".utoc"))) continue;
        snprintf(p, sizeof p, "%s/%s", paks_dir, de->d_name);
        struct stat st;
        if (stat(p, &st) < 0) continue;
        n++;
        total += (unsigned long long)st.st_size;
        if ((long long)st.st_mtime > newest) newest = (long long)st.st_mtime;
    }
    closedir(d);
    snprintf(out, cap, "# catalog 1 paks %d bytes %llu newest %lld", n, total, newest);
    return n ? 0 : -1;
}

int ue_catalog_fresh(const char *paks_dir, const char *path) {
    char now[160], line[200] = "";
    if (ue_catalog_stamp(paks_dir, now, sizeof now) < 0) return 0;
    FILE *f = fopen(path, "r");
    if (!f) return 0;
    if (!fgets(line, sizeof line, f)) line[0] = 0;
    fclose(f);
    char *nl = strpbrk(line, "\r\n");
    if (nl) *nl = 0;
    return !strcmp(line, now);
}

typedef struct {
    const char *const *folders;
    size_t nfolders;
    char **out;
    size_t n, cap;
} cat_ctx;

/* skipped inside the folders: pieces that aren't things a save picks */
static int unwanted(const char *rest, const char *name) {
    static const char *const DIRS[] = {"/SoundData/", "/DamageCurves/", "/Projectiles/", "/Textures/", "/Materials/", "/Meshes/",
                                       "/Animations/", "/Assets/", "/Test/", "/Tests/", "/Debug/", "/Dev/", "/Icons/", NULL};
    for (int i = 0; DIRS[i]; i++) if (strstr(rest, DIRS[i])) return 1;
    static const char *const PRE[] = {"T_", "M_", "MI_", "SM_", "SK_", "ABP_", "ANIMBP_", "Base", "BP_Base", "MF_", "NS_", "PS_", "DT_", NULL};
    for (int i = 0; PRE[i]; i++) if (!strncmp(name, PRE[i], strlen(PRE[i]))) return 1;
    return 0;
}

static int has_blueprint(const uint8_t *b, size_t n) {
    static const char W[] = "BlueprintGeneratedClass";
    for (size_t i = 0; i + sizeof W - 1 <= n; i++) if (b[i] == 'B' && !memcmp(b + i, W, sizeof W - 1)) return 1;
    return 0;
}

static int on_file(void *vctx, const char *pak, const char *path, const ue_entry *e) {
    cat_ctx *c = vctx;
    size_t l = strlen(path);
    if (l < 8 || strcmp(path + l - 7, ".uasset")) return 0;
    /* <Project>/Content/<rest> -> /Game/<rest>; .../Plugins/.../<Plugin>/Content/<rest> -> /<Plugin>/<rest> */
    const char *content = strstr(path, "/Content/");
    if (!content) return 0;
    const char *rest = content + 9;
    char root[128] = "Game";
    const char *plug = strstr(path, "/Plugins/");
    if (plug && plug < content) {
        const char *s = content;
        while (s > plug && s[-1] != '/') s--;
        snprintf(root, sizeof root, "%.*s", (int)(content - s), s);
    } else if (!strncmp(path, "Engine/", 7)) {
        snprintf(root, sizeof root, "Engine");
    }
    int want = 0;
    for (size_t i = 0; i < c->nfolders && !want; i++) want = !strncmp(rest, c->folders[i], strlen(c->folders[i]));
    if (!want) return 0;
    const char *slash = strrchr(rest, '/');
    const char *name = slash ? slash + 1 : rest;
    size_t nl = strlen(name) - 7;
    char nm[256];
    snprintf(nm, sizeof nm, "%.*s", (int)nl, name);
    if (unwanted(rest, nm)) return 0;
    /* a blueprint class is referred to as Name_C */
    int bp = 0;
    uint8_t *b = NULL;
    size_t bl = 0;
    if (e && ue_pak_read(pak, e, 512 * 1024, &b, &bl) == 0) { bp = has_blueprint(b, bl); free(b); }
    else bp = !strncmp(rest, "Blueprints/Items/", 17);   /* compressed (or IoStore): the folder decides */
    char obj[700];
    snprintf(obj, sizeof obj, "/%s/%.*s.%s%s", root, (int)(strlen(rest) - 7), rest, nm, bp ? "_C" : "");
    if (c->n == c->cap) {
        size_t cap = c->cap ? c->cap * 2 : 512;
        char **nv = realloc(c->out, cap * sizeof *nv);
        if (!nv) return 1;
        c->out = nv;
        c->cap = cap;
    }
    c->out[c->n] = strdup(obj);
    if (c->out[c->n]) c->n++;
    return 0;
}

static int cmp_str(const void *a, const void *b) { return strcmp(*(char *const *)a, *(char *const *)b); }

/* sorted, each once (the same asset in two paks, a patch over the base game) */
static size_t sort_unique(char **v, size_t n) {
    if (!n) return 0;
    qsort(v, n, sizeof *v, cmp_str);
    size_t w = 1;
    for (size_t i = 1; i < n; i++) {
        if (!strcmp(v[i], v[w - 1])) { free(v[i]); continue; }
        v[w++] = v[i];
    }
    return w;
}

int ue_catalog_build(const char *paks_dir, const char *const *folders, size_t nfolders, const char *path, char *err,
                     size_t err_sz) {
    char stamp[160];
    if (ue_catalog_stamp(paks_dir, stamp, sizeof stamp) < 0) { snprintf(err, err_sz, "no .pak files in %s", paks_dir); return -1; }
    cat_ctx c = {folders, nfolders, NULL, 0, 0};
    int skipped = 0;
    if (ue_pak_scan(paks_dir, on_file, &c, &skipped, err, err_sz) < 0) return -1;
    if (!c.n) {
        snprintf(err, err_sz, skipped ? "the game's file lists are encrypted" : "nothing found in the game's files");
        free(c.out);
        return -1;
    }
    c.n = sort_unique(c.out, c.n);
    char tmp[1100];
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    FILE *f = fopen(tmp, "w");
    int rc = (int)c.n;
    if (!f) { snprintf(err, err_sz, "can't write %s", tmp); rc = -1; }
    else {
        fprintf(f, "%s\n", stamp);
        for (size_t i = 0; i < c.n; i++) fprintf(f, "%s\n", c.out[i]);
        if (fclose(f) != 0 || rename(tmp, path) != 0) { snprintf(err, err_sz, "can't write %s", path); rc = -1; }
    }
    for (size_t i = 0; i < c.n; i++) free(c.out[i]);
    free(c.out);
    return rc;
}

/* ---------------------------------------------------------------- every asset of a game */
typedef struct {
    char **out;
    size_t n, cap;
    int full;
} all_ctx;

static int ci_prefix(const char *s, const char *p) {
    for (; *p; s++, p++) {
        char a = *s >= 'A' && *s <= 'Z' ? (char)(*s + 32) : *s, b = *p >= 'A' && *p <= 'Z' ? (char)(*p + 32) : *p;
        if (a != b) return 0;
    }
    return 1;
}

/* what no save picks: art, sound, animation, effects, interface, editor and per-actor files */
static int not_a_pick(const char *rest, const char *name) {
    static const char *const DIRS[] = {"textures/", "texture/", "materials/", "material/", "meshes/", "mesh/", "animations/", "animation/",
                                       "anims/", "anim/", "audio/", "sound/", "sounds/", "sfx/", "music/", "vfx/", "fx/", "effects/",
                                       "particles/", "niagara/", "movies/", "media/", "fonts/", "font/", "shaders/", "developers/",
                                       "collections/", "__externalactors__/", "__externalobjects__/", "splash/", "localization/",
                                       "cinematics/", "sequences/", "sequencer/", "test/", "tests/", "debug/", "dev/", "icons/",
                                       "ui/", "umg/", "widgets/", "hud/", "physics/", "decals/", "landscape/", "foliage/",
                                       "lighting/", "postprocess/", "environment/", "megascans/", NULL};
    for (const char *p = rest; p && *p; ) {
        for (int i = 0; DIRS[i]; i++) if (ci_prefix(p, DIRS[i])) return 1;
        p = strchr(p, '/');
        if (p) p++;
    }
    static const char *const PRE[] = {"T_", "M_", "MI_", "MF_", "MM_", "MPC_", "SM_", "SK_", "SKM_", "SKEL_", "PHYS_", "PA_", "ABP_", "AM_",
                                      "AS_", "BS_", "AO_", "NS_", "NE_", "PS_", "P_FX", "FX_", "VFX_", "SFX_", "SW_", "SC_", "MS_", "WBP_",
                                      "WB_", "W_UI", "UI_", "LS_", "LUT_", "TC_", "RT_", "HDR_", "CR_", "IK_", "RTG_", "Mat_", "Tex_", NULL};
    for (int i = 0; PRE[i]; i++) if (!strncmp(name, PRE[i], strlen(PRE[i]))) return 1;
    static const char *const SUF[] = {"_BuiltData", "_HLOD", "_Skeleton", "_PhysicsAsset", "_Physics", "_Anim", NULL};
    const char *dot = strrchr(name, '.');
    size_t nl = dot ? (size_t)(dot - name) : strlen(name);
    for (int i = 0; SUF[i]; i++) {
        size_t sl = strlen(SUF[i]);
        if (nl > sl && !strncmp(name + nl - sl, SUF[i], sl)) return 1;
    }
    return 0;
}

static int on_any(void *vctx, const char *pak, const char *path, const ue_entry *e) {
    (void)pak;
    (void)e;
    all_ctx *c = vctx;
    size_t l = strlen(path);
    size_t ext = l > 7 && !strcmp(path + l - 7, ".uasset") ? 7 : l > 5 && !strcmp(path + l - 5, ".umap") ? 5 : 0;
    if (!ext || !strncmp(path, "Engine/", 7)) return 0;
    /* <Project>/Content/<rest> -> /Game/<rest>; .../Plugins/.../<Plugin>/Content/<rest> -> /<Plugin>/<rest> */
    const char *content = strstr(path, "/Content/");
    if (!content) return 0;
    const char *rest = content + 9;
    char root[128] = "Game";
    const char *plug = strstr(path, "/Plugins/");
    if (plug && plug < content) {
        const char *s = content;
        while (s > plug && s[-1] != '/') s--;
        snprintf(root, sizeof root, "%.*s", (int)(content - s), s);
    }
    const char *slash = strrchr(rest, '/');
    const char *name = slash ? slash + 1 : rest;
    if (not_a_pick(rest, name)) return 0;
    char pkg[700];
    int k = snprintf(pkg, sizeof pkg, "/%s/%.*s", root, (int)(strlen(rest) - ext), rest);
    if (k <= 0 || (size_t)k >= sizeof pkg || k > 190 || strchr(pkg, ' ')) return 0;
    if (c->n == c->cap) {
        size_t cap = c->cap ? c->cap * 2 : 4096;
        char **nv = realloc(c->out, cap * sizeof *nv);
        if (!nv) return 1;
        c->out = nv;
        c->cap = cap;
    }
    c->out[c->n] = strdup(pkg);
    if (c->out[c->n]) c->n++;
    if (c->n >= UE_CATALOG_MAX) { c->full = 1; return 1; }
    return 0;
}

int ue_catalog_build_all(const char *paks_dir, const char *path, char *err, size_t err_sz) {
    char stamp[160];
    if (ue_catalog_stamp(paks_dir, stamp, sizeof stamp) < 0) { snprintf(err, err_sz, "no game files in %s", paks_dir); return -1; }
    all_ctx c = {NULL, 0, 0, 0};
    int skipped = 0;
    if (ue_pak_scan(paks_dir, on_any, &c, &skipped, err, err_sz) < 0) return -1;
    c.n = sort_unique(c.out, c.n);
    if (!c.n) {
        snprintf(err, err_sz, skipped ? "the game's file lists are encrypted" : "nothing found in the game's files");
        free(c.out);
        return -1;
    }
    char tmp[1100];
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    FILE *f = fopen(tmp, "w");
    int rc = (int)c.n;
    if (!f) { snprintf(err, err_sz, "can't write %s", tmp); rc = -1; }
    else {
        /* "# catalog 2 ...", then each folder ("/Game/Items/") and the assets in it, one per line */
        fprintf(f, "# catalog 2 %s%s%s\n", stamp + 12, skipped ? " encrypted-skipped" : "", c.full ? " truncated" : "");
        const char *cur = "";
        size_t cl = 0;
        for (size_t i = 0; i < c.n; i++) {
            const char *sl = strrchr(c.out[i], '/');
            size_t dl = (size_t)(sl - c.out[i]) + 1;
            if (dl != cl || strncmp(c.out[i], cur, dl)) { fprintf(f, "%.*s\n", (int)dl, c.out[i]); cur = c.out[i]; cl = dl; }
            fprintf(f, "%s\n", sl + 1);
        }
        if (fclose(f) != 0 || rename(tmp, path) != 0) { snprintf(err, err_sz, "can't write %s", path); rc = -1; }
    }
    for (size_t i = 0; i < c.n; i++) free(c.out[i]);
    free(c.out);
    return rc;
}

int ue_catalog_load(const char *path, char ***paths) {
    *paths = NULL;
    FILE *f = fopen(path, "r");
    if (!f) return -1;
    char line[800], dir[800] = "";
    char **v = NULL;
    int n = 0, cap = 0;
    while (fgets(line, sizeof line, f)) {
        char *nl = strpbrk(line, "\r\n");
        if (nl) *nl = 0;
        if (!line[0] || line[0] == '#') continue;
        size_t ll = strlen(line);
        if (line[0] == '/' && line[ll - 1] == '/') { snprintf(dir, sizeof dir, "%s", line); continue; }   /* a folder */
        if (n == cap) {
            cap = cap ? cap * 2 : 256;
            char **nv = realloc(v, (size_t)cap * sizeof *nv);
            if (!nv) break;
            v = nv;
        }
        if (line[0] == '/') v[n] = strdup(line);                       /* a whole path */
        else {
            size_t dl = strlen(dir);
            v[n] = malloc(dl + ll + 1);
            if (v[n]) { memcpy(v[n], dir, dl); memcpy(v[n] + dl, line, ll + 1); }
        }
        if (v[n]) n++;
    }
    fclose(f);
    *paths = v;
    return n;
}

void ue_catalog_free(char **paths, int n) {
    for (int i = 0; i < n; i++) free(paths[i]);
    free(paths);
}
