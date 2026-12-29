/* Host test for the GTA VI JSAV editor backend.
 * usage: gta6_test <fixture_dir> <out_dir>
 * Copies fixture_dir/SARC0000 and SARC0001 into a temp mounted-save root,
 * calls the public API, and saves stageN.asav files in out_dir for the
 * SaveGarage-engine verifier (verify_fixture.py). */
#include "CMP/gta6_save.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static char g_root[512];
static char g_out[512];
static char g_snaps[600];

#define CHECK(cond, ...) do { \
    if (!(cond)) { fprintf(stderr, "FAIL %s:%d: ", __FILE__, __LINE__); fprintf(stderr, __VA_ARGS__); fprintf(stderr, "\n"); return 1; } \
} while (0)

static int copy_file(const char *src, const char *dst) {
    int in = open(src, O_RDONLY);
    if (in < 0) return -1;
    int out = open(dst, O_CREAT | O_WRONLY | O_TRUNC, 0644);
    if (out < 0) { close(in); return -1; }
    char buf[65536];
    ssize_t r;
    while ((r = read(in, buf, sizeof(buf))) > 0) {
        ssize_t off = 0;
        while (off < r) {
            ssize_t w = write(out, buf + off, (size_t)(r - off));
            if (w <= 0) { close(in); close(out); return -1; }
            off += w;
        }
    }
    close(in);
    return close(out);
}

static void stage_dump(int n) {
    char src[700], dst[700];
    snprintf(src, sizeof(src), "%s/SARC0000", g_root);
    snprintf(dst, sizeof(dst), "%s/stage%d.asav", g_out, n);
    if (copy_file(src, dst) < 0) fprintf(stderr, "warning: could not dump stage %d\n", n);
}

static int json_field(const char *json, const char *key, char *out, size_t out_sz) {
    char pat[128];
    snprintf(pat, sizeof(pat), "\"%s\":\"", key);
    const char *p = strstr(json, pat);
    if (!p) return -1;
    p += strlen(pat);
    const char *e = strchr(p, '"');
    if (!e || (size_t)(e - p) >= out_sz) return -1;
    memcpy(out, p, (size_t)(e - p));
    out[e - p] = 0;
    return 0;
}

static int count_substr(const char *s, const char *sub) {
    int n = 0;
    size_t len = strlen(sub);
    for (const char *p = s; (p = strstr(p, sub)) != NULL; p += len) n++;
    return n;
}

static int run_apply(const char *body, char **out, char *err, size_t err_sz) {
    return gta6_apply_json(g_root, "PPSA01547", g_snaps, "sdimg_test", body, out, err, err_sz);
}

static int run_inspect(const char *file, char **out, char *err, size_t err_sz) {
    return gta6_inspect_json(g_root, file, "PPSA01547", "sdimg_test", out, err, err_sz);
}

int main(int argc, char **argv) {
    if (argc != 3) {
        fprintf(stderr, "usage: %s <fixture_dir> <out_dir>\n", argv[0]);
        return 2;
    }
    const char *fixture = argv[1];
    snprintf(g_out, sizeof(g_out), "%s", argv[2]);
    mkdir(g_out, 0755);
    char tmp[] = "/tmp/gta6-root-XXXXXX";
    if (!mkdtemp(tmp)) { perror("mkdtemp"); return 1; }
    snprintf(g_root, sizeof(g_root), "%s", tmp);
    snprintf(g_snaps, sizeof(g_snaps), "%s/snaps", g_out);
    char src[700], dst[700];
    snprintf(src, sizeof(src), "%s/SARC0000", fixture);
    snprintf(dst, sizeof(dst), "%s/SARC0000", g_root);
    CHECK(copy_file(src, dst) == 0, "copy SARC0000");
    snprintf(src, sizeof(src), "%s/SARC0001", fixture);
    snprintf(dst, sizeof(dst), "%s/SARC0001", g_root);
    CHECK(copy_file(src, dst) == 0, "copy SARC0001");
    stage_dump(0);

    char err[512] = {0};
    char *json = NULL;

    /* 1. Default file is the newest story save (SARC0001). */
    err[0] = 0;
    CHECK(run_inspect(NULL, &json, err, sizeof(err)) == 0, "inspect default: %s", err);
    CHECK(strstr(json, "\"selected\":\"SARC0001\"") != NULL, "default selection should be SARC0001: %.200s", json);
    CHECK(strstr(json, "\"total\":62") && strstr(json, "\"unlocked\":0") && strstr(json, "\"trackers_done\":0"),
          "cheat inspect original");
    CHECK(strstr(json, "\"story_flag\":false") != NULL, "story flag original");
    CHECK(strstr(json, "\"kind\":\"bank\",\"value\":10000,\"max\":85000") != NULL, "bank item original");
    CHECK(strstr(json, "\"kind\":\"cash\",\"value\":5000,\"max\":20000") != NULL, "cash item original");
    CHECK(strstr(json, "\"type\":\"pistol\",\"value\":12,\"full\":100,\"max\":100") != NULL, "ammo item original");
    CHECK(strstr(json, "\"key\":\"cigarettes\",\"value\":20,\"max\":40") != NULL, "cigarettes original");
    free(json);
    json = NULL;

    /* 2. Inspect a specific file and the stat endpoint. */
    err[0] = 0;
    CHECK(run_inspect("SARC0000", &json, err, sizeof(err)) == 0, "inspect SARC0000: %s", err);
    CHECK(strstr(json, "\"selected\":\"SARC0000\"") != NULL, "selected SARC0000");
    CHECK(strstr(json, "\"slot\":\"SARC0000\"") != NULL, "slot name");
    free(json);
    json = NULL;
    CHECK(gta6_stat_json(g_root, "SARC0000", "studied", "animals", "lucia", &json, err, sizeof(err)) == 0,
          "stat get: %s", err);
    CHECK(strstr(json, "\"value\":4") != NULL && strstr(json, "\"type\":\"int32\"") != NULL, "stat lucia value: %s", json);
    free(json);
    json = NULL;
    CHECK(gta6_stat_json(g_root, "SARC0000", "moneyownednowbank", "0", "lucia", &json, err, sizeof(err)) == 0,
          "stat get money: %s", err);
    CHECK(strstr(json, "\"value\":10000") != NULL && strstr(json, "\"protected\":true") != NULL, "money stat: %s", json);
    free(json);
    json = NULL;

    /* 2b. Native-app story-flag-only request: empty ids array + story_flag:true.
     * This is what the Save Editor sends when only the allow-before-ending
     * toggle is selected. It must change only the marker, not unlock a cheat. */
    err[0] = 0;
    const char *flag_body = "{\"confirm\":true,\"file\":\"SARC0001\",\"label\":\"story flag only\","
                            "\"edits\":{\"cheats\":{\"ids\":[],\"story_flag\":true}}}";
    CHECK(run_apply(flag_body, &json, err, sizeof(err)) == 0, "apply story flag only: %s", err);
    CHECK(strstr(json, "\"changed\":[\"cheats: 0 unlocked, 0 trackers completed, story flag set\"]") != NULL,
          "story flag only log: %s", json);
    free(json);
    json = NULL;
    CHECK(run_inspect("SARC0001", &json, err, sizeof(err)) == 0, "inspect story flag only: %s", err);
    CHECK(strstr(json, "\"unlocked\":0") != NULL && strstr(json, "\"trackers_done\":0") != NULL &&
          strstr(json, "\"story_flag\":true") != NULL, "story flag only result: %.300s", json);
    free(json);
    json = NULL;
    const char *flag_none = "{\"confirm\":true,\"file\":\"SARC0001\","
                            "\"edits\":{\"cheats\":{\"ids\":[],\"story_flag\":false}}}";
    err[0] = 0;
    CHECK(run_apply(flag_none, &json, err, sizeof(err)) < 0 && strstr(err, "bad_request") != NULL,
          "empty cheats edit refused: err=%s", err);
    json = NULL;

    /* 3. Cheats: unlock all 62 and set the story flag. */
    err[0] = 0;
    const char *cheat_body = "{\"confirm\":true,\"file\":\"SARC0000\",\"label\":\"cheat test\","
                             "\"edits\":{\"cheats\":{\"all\":true,\"story_flag\":true}}}";
    CHECK(run_apply(cheat_body, &json, err, sizeof(err)) == 0, "apply cheats: %s", err);
    CHECK(strstr(json, "\"ok\":true") && strstr(json, "\"no_change\":false"), "cheat response: %s", json);
    CHECK(strstr(json, "\"changed\":[\"cheats: 62 unlocked, 62 trackers completed, story flag set\"]") != NULL,
          "cheat log: %s", json);
    char snap1[96] = {0};
    CHECK(json_field(json, "snapshot", snap1, sizeof(snap1)) == 0, "cheat snapshot id: %s", json);
    free(json);
    json = NULL;
    stage_dump(1);

    CHECK(run_inspect("SARC0000", &json, err, sizeof(err)) == 0, "inspect after cheats");
    CHECK(strstr(json, "\"unlocked\":62") && strstr(json, "\"trackers_done\":62") && strstr(json, "\"story_flag\":true"),
          "cheats after apply: %.300s", json);
    free(json);
    json = NULL;

    /* Idempotent second apply: no write, no snapshot. */
    CHECK(gta6_snapshots_json(g_snaps, "sdimg_test", &json, err, sizeof(err)) == 0, "snapshots list: %s", err);
    int snaps_before = count_substr(json, "\"created\":");
    free(json);
    json = NULL;
    CHECK(run_apply(cheat_body, &json, err, sizeof(err)) == 0, "apply cheats again: %s", err);
    CHECK(strstr(json, "\"no_change\":true") != NULL, "cheat idempotent: %s", json);
    free(json);
    json = NULL;
    CHECK(gta6_snapshots_json(g_snaps, "sdimg_test", &json, err, sizeof(err)) == 0, "snapshots list 2");
    CHECK(count_substr(json, "\"created\":") == snaps_before, "no new snapshot for no-change apply");
    free(json);
    json = NULL;

    /* 4. Stats: edit one protagonist; owner-0 total follows; protected money stat refused. */
    const char *stats_body = "{\"confirm\":true,\"file\":\"SARC0000\",\"edits\":{\"stats\":["
                             "{\"base\":\"studied\",\"qualifier\":\"animals\",\"owner\":\"lucia\",\"value\":10}]}}";
    CHECK(run_apply(stats_body, &json, err, sizeof(err)) == 0, "apply stats: %s", err);
    CHECK(strstr(json, "\"changed\":[\"stats: 2 changed\"]") != NULL, "stats log (row + total): %s", json);
    free(json);
    json = NULL;
    CHECK(gta6_stat_json(g_root, "SARC0000", "studied", "animals", "lucia", &json, err, sizeof(err)) == 0, "stat lucia after");
    CHECK(strstr(json, "\"value\":10") != NULL, "lucia stat 10: %s", json);
    free(json);
    json = NULL;
    CHECK(gta6_stat_json(g_root, "SARC0000", "studied", "animals", "story000", &json, err, sizeof(err)) == 0, "stat total after");
    CHECK(strstr(json, "\"value\":18") != NULL, "total stat 18: %s", json);
    free(json);
    json = NULL;
    CHECK(gta6_stat_json(g_root, "SARC0000", "studied", "animals", "jason", &json, err, sizeof(err)) == 0, "stat jason after");
    CHECK(strstr(json, "\"value\":8") != NULL, "jason stat unchanged: %s", json);
    free(json);
    json = NULL;
    const char *prot_body = "{\"confirm\":true,\"file\":\"SARC0000\",\"edits\":{\"stats\":["
                            "{\"base\":\"moneyownednowbank\",\"owner\":\"lucia\",\"value\":1}]}}";
    err[0] = 0;
    CHECK(run_apply(prot_body, &json, err, sizeof(err)) < 0 && strstr(err, "protected_stat") != NULL,
          "protected money stat refused: err=%s", err);
    json = NULL;
    stage_dump(2);

    /* 5. Ammo refill. */
    const char *ammo_body = "{\"confirm\":true,\"file\":\"SARC0000\",\"edits\":{\"ammo\":{\"refill\":true}}}";
    CHECK(run_apply(ammo_body, &json, err, sizeof(err)) == 0, "apply ammo: %s", err);
    CHECK(strstr(json, "\"changed\":[\"ammo: 2 rows set\"]") != NULL, "ammo log: %s", json);
    free(json);
    json = NULL;
    CHECK(run_inspect("SARC0000", &json, err, sizeof(err)) == 0, "inspect after ammo");
    CHECK(strstr(json, "\"inv\":0,\"idx\":5,\"type\":\"pistol\",\"value\":100") != NULL &&
          strstr(json, "\"inv\":1,\"idx\":5,\"type\":\"pistol\",\"value\":100") != NULL, "ammo full: %.400s", json);
    free(json);
    json = NULL;
    stage_dump(3);

    /* 6. Consumables: only existing rows are raised to the game maximum. */
    const char *cons_body = "{\"confirm\":true,\"file\":\"SARC0000\",\"edits\":{\"consumables\":{\"all\":true}}}";
    CHECK(run_apply(cons_body, &json, err, sizeof(err)) == 0, "apply consumables: %s", err);
    CHECK(strstr(json, "\"changed\":[\"consumables: 1 rows set (existing rows only)\"]") != NULL, "cons log: %s", json);
    free(json);
    json = NULL;
    CHECK(run_inspect("SARC0000", &json, err, sizeof(err)) == 0, "inspect after consumables");
    CHECK(strstr(json, "\"inv\":0,\"idx\":6,\"key\":\"cigarettes\",\"value\":40") != NULL &&
          strstr(json, "\"inv\":1,\"idx\":6,\"key\":\"cigarettes\",\"value\":40") != NULL, "cigarettes 40: %.500s", json);
    free(json);
    json = NULL;
    stage_dump(4);

    /* 7. Money: cash edit moves the cash stat and the combined stat. */
    const char *cash_body = "{\"confirm\":true,\"file\":\"SARC0000\",\"edits\":{\"money\":["
                            "{\"inv\":0,\"idx\":1,\"kind\":\"cash\",\"value\":5000,\"newValue\":12345}]}}";
    CHECK(run_apply(cash_body, &json, err, sizeof(err)) == 0, "apply cash: %s", err);
    CHECK(strstr(json, "\"changed\":[\"money: cash 5000 -> 12345 (stats mirrors updated)\"]") != NULL, "cash log: %s", json);
    free(json);
    json = NULL;
    CHECK(run_inspect("SARC0000", &json, err, sizeof(err)) == 0, "inspect after cash");
    CHECK(strstr(json, "\"idx\":1,\"kind\":\"cash\",\"value\":12345") != NULL, "cash 12345: %.500s", json);
    free(json);
    json = NULL;
    CHECK(gta6_stat_json(g_root, "SARC0000", "moneyownednowpocket", "0", "lucia", &json, err, sizeof(err)) == 0, "cash stat");
    CHECK(strstr(json, "\"value\":12345") != NULL, "cash stat 12345: %s", json);
    free(json);
    json = NULL;
    CHECK(gta6_stat_json(g_root, "SARC0000", "moneyownednow", "0", "lucia", &json, err, sizeof(err)) == 0, "combined stat");
    CHECK(strstr(json, "\"value\":22345") != NULL, "combined stat 22345: %s", json);
    free(json);
    json = NULL;
    CHECK(gta6_stat_json(g_root, "SARC0000", "moneyownednow", "0", "jason", &json, err, sizeof(err)) == 0, "jason stat");
    CHECK(strstr(json, "\"value\":20100") != NULL, "jason unchanged: %s", json);
    free(json);
    json = NULL;
    stage_dump(5);

    /* 8. Money: bank edit moves checking + combined stats and the ledger balance. */
    const char *bank_body = "{\"confirm\":true,\"file\":\"SARC0000\",\"edits\":{\"money\":["
                            "{\"inv\":0,\"idx\":4,\"kind\":\"bank\",\"value\":10000,\"newValue\":60000}]}}";
    CHECK(run_apply(bank_body, &json, err, sizeof(err)) == 0, "apply bank: %s", err);
    free(json);
    json = NULL;
    CHECK(run_inspect("SARC0000", &json, err, sizeof(err)) == 0, "inspect after bank");
    CHECK(strstr(json, "\"idx\":4,\"kind\":\"bank\",\"value\":60000,\"max\":85000,\"spendable\":60000,\"tier\":\"silver\"") != NULL,
          "bank 60000: %.600s", json);
    free(json);
    json = NULL;
    CHECK(gta6_stat_json(g_root, "SARC0000", "moneyownednowbank", "0", "lucia", &json, err, sizeof(err)) == 0, "bank stat");
    CHECK(strstr(json, "\"value\":60000") != NULL, "bank stat 60000: %s", json);
    free(json);
    json = NULL;
    CHECK(gta6_stat_json(g_root, "SARC0000", "moneyownednow", "0", "lucia", &json, err, sizeof(err)) == 0, "combined stat 2");
    CHECK(strstr(json, "\"value\":72345") != NULL, "combined stat 72345: %s", json);
    free(json);
    json = NULL;
    stage_dump(6);

    /* 9. Stale value refused. */
    const char *stale_body = "{\"confirm\":true,\"file\":\"SARC0000\",\"edits\":{\"money\":["
                             "{\"inv\":0,\"idx\":1,\"kind\":\"cash\",\"value\":5000,\"newValue\":13000}]}}";
    err[0] = 0;
    CHECK(run_apply(stale_body, &json, err, sizeof(err)) < 0 && strstr(err, "stale_item") != NULL,
          "stale money change refused: err=%s", err);
    json = NULL;

    /* 10. Bank value above the existing box capacity is clamped to 85,000. */
    const char *clamp_body = "{\"confirm\":true,\"file\":\"SARC0000\",\"edits\":{\"money\":["
                             "{\"inv\":0,\"idx\":4,\"kind\":\"bank\",\"value\":60000,\"newValue\":90000}]}}";
    CHECK(run_apply(clamp_body, &json, err, sizeof(err)) == 0, "apply bank clamp: %s", err);
    CHECK(strstr(json, "money: bank 60000 -> 85000") != NULL, "clamped log: %s", json);
    free(json);
    json = NULL;
    CHECK(gta6_stat_json(g_root, "SARC0000", "moneyownednowbank", "0", "lucia", &json, err, sizeof(err)) == 0, "bank stat 2");
    CHECK(strstr(json, "\"value\":85000") != NULL, "bank stat 85000: %s", json);
    free(json);
    json = NULL;
    CHECK(gta6_stat_json(g_root, "SARC0000", "moneyownednow", "0", "lucia", &json, err, sizeof(err)) == 0, "combined stat 3");
    CHECK(strstr(json, "\"value\":97345") != NULL, "combined stat 97345: %s", json);
    free(json);
    json = NULL;
    stage_dump(7);

    /* 11. confirm:true is required. */
    const char *noconfirm = "{\"file\":\"SARC0000\",\"edits\":{\"ammo\":{\"refill\":true}}}";
    err[0] = 0;
    CHECK(run_apply(noconfirm, &json, err, sizeof(err)) < 0 && strstr(err, "confirm_required") != NULL,
          "confirm required: err=%s", err);
    json = NULL;

    /* 12. Snapshots list, restore, and undo of the restore. */
    CHECK(gta6_snapshots_json(g_snaps, "sdimg_test", &json, err, sizeof(err)) == 0, "snapshots list 3: %s", err);
    CHECK(strstr(json, "\"id\":\"") != NULL && strstr(json, "\"label\":\"cheat test\"") != NULL, "snapshot list content: %.300s", json);
    int ns = count_substr(json, "\"created\":");
    CHECK(ns >= 7, "expected at least 7 snapshots, got %d", ns);
    free(json);
    json = NULL;
    char restore_body[512];
    snprintf(restore_body, sizeof(restore_body),
             "{\"confirm\":true,\"id\":\"%s\",\"file\":\"SARC0000\"}", snap1);
    CHECK(gta6_restore_json(g_root, g_snaps, "sdimg_test", restore_body, &json, err, sizeof(err)) == 0, "restore: %s", err);
    CHECK(strstr(json, "\"restored\":true") != NULL && strstr(json, "\"previous_snapshot\":\"") != NULL, "restore response: %s", json);
    free(json);
    json = NULL;
    stage_dump(8);
    CHECK(run_inspect("SARC0000", &json, err, sizeof(err)) == 0, "inspect after restore");
    CHECK(strstr(json, "\"unlocked\":0") && strstr(json, "\"story_flag\":false"), "cheats back to original after restore: %.300s", json);
    CHECK(strstr(json, "\"kind\":\"cash\",\"value\":5000") != NULL && strstr(json, "\"kind\":\"bank\",\"value\":10000") != NULL,
          "money restored: %.600s", json);
    CHECK(strstr(json, "\"inv\":0,\"idx\":5,\"type\":\"pistol\",\"value\":12") != NULL, "ammo restored: %.600s", json);
    CHECK(strstr(json, "\"inv\":0,\"idx\":6,\"key\":\"cigarettes\",\"value\":20") != NULL, "consumables restored: %.600s", json);
    free(json);
    json = NULL;
    CHECK(gta6_stat_json(g_root, "SARC0000", "studied", "animals", "lucia", &json, err, sizeof(err)) == 0, "stat after restore");
    CHECK(strstr(json, "\"value\":4") != NULL, "stats restored: %s", json);
    free(json);
    json = NULL;
    CHECK(gta6_stat_json(g_root, "SARC0000", "studied", "animals", "story000", &json, err, sizeof(err)) == 0, "total after restore");
    CHECK(strstr(json, "\"value\":12") != NULL, "stats total restored: %s", json);
    free(json);
    json = NULL;

    /* 13. World inspect and edit: time of day, health and armour. */
    CHECK(run_inspect("SARC0000", &json, err, sizeof(err)) == 0, "inspect before world: %s", err);
    CHECK(strstr(json, "\"world\":{\"clock\":{\"hour\":12,\"minute\":34,\"second\":56,\"day\":25,\"month\":12,\"year\":2026},"
                     "\"health\":100.000000,\"healthMax\":250.0,\"armour\":30.000000,\"armourMax\":200.000000}") != NULL,
          "world inspect original: %.1000s", json);
    free(json);
    json = NULL;
    const char *world_body = "{\"confirm\":true,\"file\":\"SARC0000\",\"label\":\"world test\",\"edits\":{\"world\":{"
                             "\"time\":{\"hour\":21,\"minute\":30},\"health\":250,\"armour\":\"full\"}}}";
    err[0] = 0;
    CHECK(run_apply(world_body, &json, err, sizeof(err)) == 0, "apply world: %s", err);
    CHECK(strstr(json, "world: time 12:34 -> 21:30") != NULL &&
          strstr(json, "world: health 100.00 -> 250.00") != NULL &&
          strstr(json, "world: armour 30.00 -> 200.00") != NULL, "world log: %s", json);
    free(json);
    json = NULL;
    CHECK(run_inspect("SARC0000", &json, err, sizeof(err)) == 0, "inspect after world");
    CHECK(strstr(json, "\"world\":{\"clock\":{\"hour\":21,\"minute\":30,\"second\":0,\"day\":25,\"month\":12,\"year\":2026},"
                     "\"health\":250.000000,\"healthMax\":250.0,\"armour\":200.000000,\"armourMax\":200.000000}") != NULL,
          "world inspect after apply: %.1000s", json);
    free(json);
    json = NULL;
    stage_dump(9);

    /* 14. Max all stats: SaveGarage featured-stat limits, auto totals and earned totals. */
    const char *max_body = "{\"confirm\":true,\"file\":\"SARC0000\",\"label\":\"max stats\",\"edits\":{\"max_stats\":true}}";
    err[0] = 0;
    CHECK(run_apply(max_body, &json, err, sizeof(err)) == 0, "apply max_stats: %s", err);
    CHECK(strstr(json, "max_stats: 9 values raised to SaveGarage limits") != NULL, "max_stats log: %s", json);
    free(json);
    json = NULL;
    CHECK(gta6_stat_json(g_root, "SARC0000", "challengescompleted", "0", "story000", &json, err, sizeof(err)) == 0, "stat challenges");
    CHECK(strstr(json, "\"value\":80") != NULL, "challengescompleted 80: %s", json);
    free(json);
    json = NULL;
    CHECK(gta6_stat_json(g_root, "SARC0000", "totalplayingtimems", "0", "lucia", &json, err, sizeof(err)) == 0, "stat time_played");
    CHECK(strstr(json, "\"value\":2145600000.000000") != NULL, "time played cap: %s", json);
    free(json);
    json = NULL;
    CHECK(gta6_stat_json(g_root, "SARC0000", "0xd5188146", "tasks", "lucia", &json, err, sizeof(err)) == 0, "stat earned tasks");
    CHECK(strstr(json, "\"value\":99999999") != NULL, "earned tasks cap: %s", json);
    free(json);
    json = NULL;
    CHECK(gta6_stat_json(g_root, "SARC0000", "0xd5188146", "0", "lucia", &json, err, sizeof(err)) == 0, "stat earned total");
    CHECK(strstr(json, "\"value\":100000299") != NULL, "earned total delta: %s", json);
    free(json);
    json = NULL;
    stage_dump(10);
    /* Idempotent second apply: nothing left below its limit -> no change. */
    CHECK(run_apply(max_body, &json, err, sizeof(err)) == 0, "apply max_stats again: %s", err);
    CHECK(strstr(json, "\"no_change\":true") != NULL, "max_stats idempotent: %s", json);
    free(json);
    json = NULL;

    /* 15. New edit validation errors leave the save unchanged. */
    const char *bad_time = "{\"confirm\":true,\"file\":\"SARC0000\",\"edits\":{\"world\":{\"time\":{\"hour\":24,\"minute\":0}}}}";
    err[0] = 0;
    CHECK(run_apply(bad_time, &json, err, sizeof(err)) < 0 && strstr(err, "bad_time") != NULL,
          "bad world time refused: err=%s", err);
    json = NULL;
    const char *bad_health = "{\"confirm\":true,\"file\":\"SARC0000\",\"edits\":{\"world\":{\"health\":0}}}";
    err[0] = 0;
    CHECK(run_apply(bad_health, &json, err, sizeof(err)) < 0 && strstr(err, "out_of_range") != NULL,
          "bad world health refused: err=%s", err);
    json = NULL;
    const char *bad_armour = "{\"confirm\":true,\"file\":\"SARC0000\",\"edits\":{\"world\":{\"armour\":\"half\"}}}";
    err[0] = 0;
    CHECK(run_apply(bad_armour, &json, err, sizeof(err)) < 0 && strstr(err, "bad_request") != NULL,
          "bad world armour refused: err=%s", err);
    json = NULL;
    const char *bad_world_key = "{\"confirm\":true,\"file\":\"SARC0000\",\"edits\":{\"world\":{\"fog\":\"known\"}}}";
    err[0] = 0;
    CHECK(run_apply(bad_world_key, &json, err, sizeof(err)) < 0 && strstr(err, "unsupported_world") != NULL,
          "unsupported world key refused: err=%s", err);
    json = NULL;
    const char *empty_world = "{\"confirm\":true,\"file\":\"SARC0000\",\"edits\":{\"world\":{}}}";
    err[0] = 0;
    CHECK(run_apply(empty_world, &json, err, sizeof(err)) < 0 && strstr(err, "bad_request") != NULL,
          "empty world edit refused: err=%s", err);
    json = NULL;
    const char *max_false = "{\"confirm\":true,\"file\":\"SARC0000\",\"edits\":{\"max_stats\":false}}";
    err[0] = 0;
    CHECK(run_apply(max_false, &json, err, sizeof(err)) < 0 && strstr(err, "bad_request") != NULL,
          "max_stats:false refused: err=%s", err);
    json = NULL;

    /* Bad snapshot id / missing confirm. */
    const char *bad_restore = "{\"confirm\":true,\"id\":\"../evil\",\"file\":\"SARC0000\"}";
    err[0] = 0;
    CHECK(gta6_restore_json(g_root, g_snaps, "sdimg_test", bad_restore, &json, err, sizeof(err)) < 0, "bad snapshot id refused");
    json = NULL;
    const char *noconf_restore = "{\"id\":\"x\",\"file\":\"SARC0000\"}";
    err[0] = 0;
    CHECK(gta6_restore_json(g_root, g_snaps, "sdimg_test", noconf_restore, &json, err, sizeof(err)) < 0 &&
          strstr(err, "confirm_required") != NULL, "restore confirm required");
    json = NULL;

    /* 16. A snapshot holds one save file. Restore must use that recorded file
     * even when the native app sends a different inspected file in `file`. */
    const char *snap_other_body = "{\"file\":\"SARC0001\",\"label\":\"other slot\"}";
    err[0] = 0;
    CHECK(gta6_snapshot_json(g_root, g_snaps, "sdimg_test", snap_other_body, &json, err, sizeof(err)) == 0,
          "snapshot SARC0001: %s", err);
    CHECK(strstr(json, "\"file\":\"SARC0001\"") != NULL, "snapshot SARC0001 response: %s", json);
    char snap_other[96] = {0};
    CHECK(json_field(json, "id", snap_other, sizeof(snap_other)) == 0, "snapshot SARC0001 id: %s", json);
    free(json);
    json = NULL;
    const char *other_edit = "{\"confirm\":true,\"file\":\"SARC0001\",\"edits\":{\"world\":{\"health\":111}}}";
    CHECK(run_apply(other_edit, &json, err, sizeof(err)) == 0, "apply SARC0001 health: %s", err);
    free(json);
    json = NULL;
    CHECK(run_inspect("SARC0001", &json, err, sizeof(err)) == 0, "inspect SARC0001 after health");
    CHECK(strstr(json, "\"health\":111.000000") != NULL, "SARC0001 health 111: %.500s", json);
    free(json);
    json = NULL;
    char wrong_file_restore[512];
    snprintf(wrong_file_restore, sizeof(wrong_file_restore),
             "{\"confirm\":true,\"id\":\"%s\",\"file\":\"SARC0000\"}", snap_other);
    err[0] = 0;
    CHECK(gta6_restore_json(g_root, g_snaps, "sdimg_test", wrong_file_restore, &json, err, sizeof(err)) == 0,
          "restore with another file uses snapshot file: %s", err);
    CHECK(strstr(json, "\"restored\":true") != NULL && strstr(json, "\"file\":\"SARC0001\"") != NULL &&
          strstr(json, "\"previous_snapshot\":\"") != NULL, "restore file fallback response: %s", json);
    free(json);
    json = NULL;
    CHECK(run_inspect("SARC0001", &json, err, sizeof(err)) == 0, "inspect SARC0001 restored");
    CHECK(strstr(json, "\"health\":100.000000") != NULL, "SARC0001 restored to snapshot: %.500s", json);
    free(json);
    json = NULL;
    CHECK(run_inspect("SARC0000", &json, err, sizeof(err)) == 0, "inspect SARC0000 untouched");
    CHECK(strstr(json, "\"health\":250.000000") != NULL && strstr(json, "\"unlocked\":0") != NULL &&
          strstr(json, "\"story_flag\":false") != NULL,
          "SARC0000 untouched by SARC0001 restore: %.600s", json);
    free(json);
    json = NULL;

    printf("GTA6 host tests passed (root %s, output %s)\n", g_root, g_out);
    return 0;
}
