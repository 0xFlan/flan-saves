#include <cstdlib>
// Mock SaveMgr for host previews. Save names mirror the console's real list
// (2026-12-25); GTA VI values are samples.
#include "../src/backend.hpp"
#include "../src/util.hpp"
#include <cstdio>
#include <cstring>

namespace se
{
namespace
{
struct MockSave { const char *title_id, *title_name, *save_name; bool backup; };
const MockSave kSaves[] = {
    {"PPSA18605", "Ready or Not", "sdimg_MissionPresets", false},
    {"PPSA18605", "Ready or Not", "sdimg_Achievements", false},
    {"PPSA18605", "Ready or Not", "sdimg_MetaGameProfile", false},
    {"PPSA18605", "Ready or Not", "sdimg_GameUserSettings", false},
    {"PPSA18605", "Ready or Not", "sdimg_LevelStats", false},
    {"PPSA18605", "Ready or Not", "sdimg_CommanderSlot002", false},
    {"PPSA18605", "Ready or Not", "sdimg_CommanderSlot002LevelStats", false},
    {"PPSA18605", "Ready or Not", "sdimg_SessionData", false},
    {"PPSA18605", "Ready or Not", "sdimg_sce_bu_CommanderSlot002", true},
    {"PPSA01547", "Grand Theft Auto VI", "sdimg_SAVEDATAPlayer", false},
    {"PPSA01547", "Grand Theft Auto VI", "sdimg_SAVEDATASettingsProfileSettings", false},
    {"PPSA01547", "Grand Theft Auto VI", "sdimg_SAVEDATASARC0000", false},
    {"PPSA01547", "Grand Theft Auto VI", "sdimg_sce_sdmemory", false}, // Autosave
    {"PPSA01547", "Grand Theft Auto VI", "sdimg_SAVEDATASARC0001", false},
    {"PPSA01547", "Grand Theft Auto VI", "sdimg_SAVEDATASARC0002", false},
    {"PPSA01547", "Grand Theft Auto VI", "sdimg_SAVEDATASARC0003", false},
    {"PPSA09663", "Dragon's Dogma 2", "sdimg_SAVESERVICE-LINE-0--1", false},
    {"PPSA09663", "Dragon's Dogma 2", "sdimg_SAVESERVICE-LINE-0-1Slot", false},
    {"PPSA09663", "Dragon's Dogma 2", "sdimg_SAVESERVICE-LINE-0-4Slot", false},
    {"PPSA09663", "Dragon's Dogma 2", "sdimg_SAVESERVICE-LINE-0-0", false},
};
// FLAN_DEMO=1: neutral made-up titles for README screenshots
const MockSave kDemo[] = {
    {"PPSA90001", "Starfall Frontier", "sdimg_SaveSlot_01", false},
    {"PPSA90001", "Starfall Frontier", "sdimg_SaveSlot_02", false},
    {"PPSA90001", "Starfall Frontier", "sdimg_Settings", false},
    {"PPSA90002", "Harbor Kingdoms", "sdimg_Profile", false},
    {"PPSA90002", "Harbor Kingdoms", "sdimg_World_A", false},
    {"PPSA90003", "Neon Drift Racing", "sdimg_Garage", false},
    {"PPSA90003", "Neon Drift Racing", "sdimg_Career", false},
    {"PPSA90004", "Pixel Farmstead", "sdimg_Farm1", false},
    {"PPSA90004", "Pixel Farmstead", "sdimg_sce_bu_Farm1", true},
};
bool demo() { return std::getenv("FLAN_DEMO") != nullptr; }
// FLAN_REAL=DIR: a save list and save_meta pulled read-only from a console (saves.tsv, meta.json)
const char *real_dir() { return std::getenv("FLAN_REAL"); }
int read_all(const char *path, char *buf, int cap)
{
    std::FILE *f = std::fopen(path, "rb");
    if (!f) return -1;
    const int n = static_cast<int>(std::fread(buf, 1, static_cast<size_t>(cap - 1), f));
    std::fclose(f);
    buf[n > 0 ? n : 0] = 0;
    return n;
}
bool g_mounted = false;
bool g_offline = false;
int g_applies = 0;
} // namespace

void mock_set_offline(bool offline) { g_offline = offline; }

bool api_list_saves(SaveList &out)
{
    out = SaveList{};
    if (g_offline) return false;
    out.online = true;
    int i = 0;
    if (real_dir())
    {
        char path[1024], line[512];
        std::snprintf(path, sizeof path, "%s/saves.tsv", real_dir());
        std::FILE *f = std::fopen(path, "rb");
        while (f && out.count < kMaxSaves && std::fgets(line, sizeof line, f))
        {
            char *t[4] = {line, nullptr, nullptr, nullptr};
            for (int k = 1; k < 4; ++k) { t[k] = std::strchr(t[k - 1], '\t'); if (!t[k]) break; *t[k]++ = 0; }
            if (!t[3]) continue;
            SaveEntry &e = out.items[out.count++];
            copy_text(e.title_id, sizeof e.title_id, t[0]);
            copy_text(e.title_name, sizeof e.title_name, t[1]);
            copy_text(e.save_name, sizeof e.save_name, t[2]);
            e.backup = t[3][0] == '1';
            copy_text(e.user_id, sizeof e.user_id, "1000000a");
            e.list_index = i++;
        }
        if (f) std::fclose(f);
        return true;
    }
    const MockSave *list = demo() ? kDemo : kSaves;
    const int count = demo() ? int(sizeof kDemo / sizeof *kDemo) : int(sizeof kSaves / sizeof *kSaves);
    for (int k = 0; k < count; ++k)
    {
        const MockSave &m = list[k];
        SaveEntry &e = out.items[out.count++];
        copy_text(e.title_id, sizeof e.title_id, m.title_id);
        copy_text(e.title_name, sizeof e.title_name, m.title_name);
        copy_text(e.save_name, sizeof e.save_name, m.save_name);
        e.backup = m.backup;
        copy_text(e.user_id, sizeof e.user_id, "1000000a");
        e.list_index = i++;
    }
    // FLAN_SHARE=1: a shared console (a second user's save) and a save on a USB drive
    int sarc = 0;
    while (sarc < out.count && std::strcmp(out.items[sarc].save_name, "sdimg_SAVEDATASARC0000") != 0) ++sarc;
    if (std::getenv("FLAN_SHARE") && !demo() && sarc < out.count)
    {
        SaveEntry &b = out.items[out.count++];
        b = out.items[sarc];
        copy_text(b.user_id, sizeof b.user_id, "1000000b");
        b.list_index = i++;
        SaveEntry &u = out.items[out.count++];
        u = out.items[sarc];
        copy_text(u.save_name, sizeof u.save_name, "sdimg_SAVEDATASARC0004");
        u.user_id[0] = 0;
        u.usb = true;
        copy_text(u.path, sizeof u.path, "/mnt/usb0/PS5/FLAN-SAVES/PPSA90001_SAVEDATASARC0004_20261230-101500/encrypted/sdimg_SAVEDATASARC0004");
        u.list_index = i++;
    }
    return true;
}
bool api_users(UserList &out)
{
    out = UserList{};
    UserEntry &a = out.items[out.count++];
    copy_text(a.id, sizeof a.id, "1000000a"); copy_text(a.name, sizeof a.name, "Player One"); copy_text(a.account_id, sizeof a.account_id, "0123456789ABCDEF");
    UserEntry &b = out.items[out.count++];
    copy_text(b.id, sizeof b.id, "1000000b"); copy_text(b.name, sizeof b.name, "Player Two");
    return true;
}
bool api_export_usb(int, const char *, char *path, int cap, char *, int, bool one_file) { copy_text(path, cap, one_file ? "/mnt/usb0/PS5/FLAN-SAVES/Shared/PPSA90001_SaveSlot_01_20261230-101500.zip" : "/mnt/usb0/PS5/FLAN-SAVES/PPSA90001_SaveSlot_01_20261230-101500"); return true; }
bool api_transfer(int idx, const char *expect, const char *uid, const char *aid, const char *tid, char *msg, int)
{
    std::printf("[mock] transfer idx=%d expect=%s uid=%s aid=%s tid=%s\n", idx, expect, uid, aid, tid);
    msg[0] = 0;
    return true;
}
bool api_bring_sources(int, const char *, char *out, int cap, char *, int)
{
    copy_text(out, cap, "753a2f6d6e742f7573623000\tSaveGames (USB)\n753a2f646174610000\tMy PC save\n703a2f00\tPS4 \xC2\xB7 Sample Game \xC2\xB7 SAVEDATA00\n");
    return true;
}
bool api_bring_in(int idx, const char *, const char *src, bool dry, char *text, int cap, char *, int)
{
    std::printf("[mock] bring in idx=%d src=%s dry=%d\n", idx, src, dry ? 1 : 0);
    copy_text(text, cap, dry ? "3 files go into 3 saves of this game. Each file replaced is backed up first, so Restore a Backup puts it back.\n"
                               "SaveSlot_01: ue4savegame.dpx.sav from SaveGames/SaveSlot_01.sav\n"
                               "SaveSlot_02: ue4savegame.dpx.sav from SaveGames/SaveSlot_02.sav\n"
                               "Settings: ue4savegame.dpx.sav from SaveGames/Settings.sav\n"
                               "Not used: steam_autocloud.vdf"
                             : "Brought in 3 files to 3 saves. Restore a Backup in a save's editor puts its files back.\n"
                               "SaveSlot_01: ue4savegame.dpx.sav from SaveGames/SaveSlot_01.sav\n"
                               "SaveSlot_02: ue4savegame.dpx.sav from SaveGames/SaveSlot_02.sav\n"
                               "Settings: ue4savegame.dpx.sav from SaveGames/Settings.sav");
    return true;
}
bool api_status(bool *mounted) { *mounted = g_mounted; return !g_offline; }
bool api_get_json(const char *path, char *out, int cap, char *, int)
{
    std::printf("[mock] get %s\n", path);
    if (!std::strcmp(path, "/api/trash"))
        copy_text(out, cap, "{\"items\":[{\"id\":\"1767100000_1a2b3c4d_PPSA90001_SaveSlot_02\",\"title_id\":\"PPSA90001\",\"title_name\":\"Sample Game\","
                            "\"save\":\"SaveSlot_02\",\"uid\":\"10000001\",\"ps4\":false,\"time\":1767100000,\"size\":1048576},"
                            "{\"id\":\"1767000000_1a2b3c4d_CUSA00001_SAVEDATA00\",\"title_id\":\"CUSA00001\",\"title_name\":\"Older Game\","
                            "\"save\":\"SAVEDATA00\",\"uid\":\"10000001\",\"ps4\":true,\"time\":1767000000,\"size\":524288}]}");
    else if (!std::strcmp(path, "/api/replaced"))
        copy_text(out, cap, "{\"items\":[{\"id\":\"10000001/PPSA90001/sdimg_SaveSlot_01.1767150000\",\"title_id\":\"PPSA90001\","
                            "\"title_name\":\"Sample Game\",\"save\":\"SaveSlot_01\",\"uid\":\"10000001\",\"time\":1767150000,\"size\":1048576}]}");
    else if (!std::strcmp(path, "/api/pc/computers"))
        copy_text(out, cap, std::getenv("FLAN_PC") ? "{\"ok\":true,\"address\":\"http://10.0.0.20:8082/pc\",\"computers\":["
                                                    "{\"id\":\"abc123def\",\"name\":\"Windows PC\"},{\"id\":\"zz9988xx\",\"name\":\"Mac\"}]}"
                                                  : "{\"ok\":true,\"address\":\"http://10.0.0.20:8082/pc\",\"computers\":[]}");
    else if (!std::strcmp(path, "/api/pc/status"))
        copy_text(out, cap, "{\"ok\":true,\"status\":{\"state\":\"done\",\"computer\":\"Windows PC\",\"computer_id\":\"abc123def\","
                            "\"total\":37,\"done\":37,\"skipped\":1,\"changed\":0,\"sent\":1288490188,\"size\":1288490188,"
                            "\"current\":\"\",\"file\":\"Flan Saves Backup 2026-12-31 1215.zip\",\"why\":\"\"}}");
    else
        copy_text(out, cap, "{\"ok\":true}");
    return true;
}
void app_log(const char *text) { std::fprintf(stderr, "[app] %s\n", text); }
void app_log_flush() {}
unsigned long long app_ms() { return 0; }
bool api_save_log(char *place, int cap, bool *on_usb, char *, int)
{
    *on_usb = !std::getenv("FLAN_NOUSB");
    copy_text(place, cap, *on_usb ? "/mnt/usb0/flan-saves-log.txt" : "http://10.0.0.20:8082/api/diag");
    return true;
}
bool api_mount(int, const char *, char *, int) { g_mounted = true; return true; }
bool api_unmount(char *, int) { g_mounted = false; return true; }

bool api_gta_inspect(GtaState &state, char *error, int capacity)
{
    // Prefer a real inspect captured with backend/tests/g6tool when present.
    if (std::FILE *f = std::fopen("/tmp/flan-saves/g6/insp.json", "rb"))
    {
        static char real[1048576];
        const int n = static_cast<int>(std::fread(real, 1, sizeof real - 1, f));
        std::fclose(f);
        real[n] = 0;
        if (n > 0 && gta_parse_inspect(real, n, state)) return true;
    }
    char body[4096];
    int n = std::snprintf(body, sizeof body,
        "{\"ok\":true,\"selected\":\"SARC0000\",\"money\":{\"items\":["
        "{\"inv\":0,\"idx\":3,\"kind\":\"cash\",\"value\":%d,\"max\":9999999},"
        "{\"inv\":0,\"idx\":7,\"kind\":\"bank\",\"value\":2480310,\"max\":999999999},"
        "{\"inv\":1,\"idx\":2,\"kind\":\"savings\",\"value\":0,\"max\":50000000},"
        "{\"inv\":1,\"idx\":9,\"kind\":\"stash\",\"value\":15000,\"max\":250000}]},"
        "\"cheats\":{\"list\":[{\"unlock\":\"7f287fc1\",\"unlocked\":true},{\"unlock\":\"aa4633e9\",\"unlocked\":true}]},"
        "\"world\":{\"clock\":{\"hour\":14,\"minute\":35,\"second\":0,\"day\":12,\"month\":6,\"year\":2026},"
        "\"health\":180.0,\"healthMax\":250.0,\"armour\":40,\"armourMax\":100}}",
        g_applies ? 9999999 : 48250);
    if (!gta_parse_inspect(body, n, state)) { copy_text(error, capacity, "parse"); return false; }
    return true;
}
bool api_gta_stat_present(const char *base, const char *, const char *owner)
{
    return !(std::strcmp(base, "buffs_stamina") == 0 && std::strcmp(owner, "jason") == 0);
}
bool api_gta_apply(const char *body, char *message, int capacity)
{
    std::fprintf(stderr, "[mock] apply %s\n", body);
    ++g_applies;
    message[0] = '\0';
    (void)capacity;
    return true;
}
bool api_gta_snapshots(SnapshotList &out)
{
    const char *body = "{\"ok\":true,\"save_name\":\"sdimg_SAVEDATASARC0000\",\"snapshots\":["
        "{\"id\":\"20261225-184600\",\"file\":\"SARC0000\",\"label\":\"save-editor\",\"bytes\":812345,\"created\":1798224360},"
        "{\"id\":\"20261224-101500\",\"file\":\"SARC0000\",\"label\":\"auto-before-restore\",\"bytes\":812001,\"created\":1798107300}]}";
    return parse_snapshots(body, static_cast<int>(std::strlen(body)), out);
}
bool api_gta_restore(const char *, char *, int) { return true; }

bool api_start_backend() { return false; }
bool api_save_meta(SaveList &list)
{
    if (real_dir())
    {
        static char m[262144];
        char path[1024];
        std::snprintf(path, sizeof path, "%s/meta.json", real_dir());
        const int n = read_all(path, m, sizeof m);
        if (n > 0) merge_save_meta(list, m, n, "1000000a");
        return true;
    }
    if (demo())
    {
        const char *d = "{\"ok\":true,\"utc_offset\":0,\"saves\":["
            "{\"title_id\":\"PPSA90001\",\"dir\":\"SaveSlot_01\",\"subtitle\":\"Chapter 4 - The Long Road\",\"mtime\":\"2026-12-27T21:14:05.00Z\"},"
            "{\"title_id\":\"PPSA90001\",\"dir\":\"SaveSlot_02\",\"subtitle\":\"Chapter 2 - Outpost\",\"mtime\":\"2026-12-20T18:02:41.00Z\"},"
            "{\"title_id\":\"PPSA90002\",\"dir\":\"World_A\",\"subtitle\":\"Year 3, Spring\",\"mtime\":\"2026-12-26T09:45:12.00Z\"},"
            "{\"title_id\":\"PPSA90003\",\"dir\":\"Career\",\"subtitle\":\"Season 2\",\"mtime\":\"2026-12-24T16:30:00.00Z\"},"
            "{\"title_id\":\"PPSA90004\",\"dir\":\"Farm1\",\"subtitle\":\"Day 112\",\"mtime\":\"2026-12-28T11:05:33.00Z\"}]}";
        merge_save_meta(list, d, static_cast<int>(std::strlen(d)), "1000000a");
        return true;
    }
    const char *body = "{\"ok\":true,\"saves\":["
        "{\"title_id\":\"PPSA01547\",\"dir\":\"SAVEDATASARC0000\",\"subtitle\":\"Afternoon Delight\",\"mtime\":\"2026-12-01T02:17:53.00Z\"},"
        "{\"title_id\":\"PPSA01547\",\"dir\":\"SAVEDATASARC0001\",\"subtitle\":\"Afternoon Delight\",\"mtime\":\"2026-11-22T18:51:18.00Z\"},"
        "{\"title_id\":\"PPSA01547\",\"dir\":\"SAVEDATASARC0002\",\"subtitle\":\"Afternoon Delight\",\"mtime\":\"2026-12-01T01:41:17.00Z\"},"
        "{\"title_id\":\"PPSA01547\",\"dir\":\"SAVEDATASARC0003\",\"subtitle\":\"Photo/Shoot\",\"mtime\":\"2026-12-15T17:58:19.00Z\"},"
        "{\"title_id\":\"PPSA01547\",\"dir\":\"sce_sdmemory\",\"subtitle\":\"(Autosave) Too Much Baggage\",\"mtime\":\"2026-12-25T18:27:28.00Z\"},"
        "{\"title_id\":\"PPSA09663\",\"dir\":\"SAVESERVICE-LINE-0-0\",\"subtitle\":\"GameData 1/4\",\"mtime\":\"2026-12-15T07:03:40.00Z\"}]}";
    merge_save_meta(list, body, static_cast<int>(std::strlen(body)), "1000000a");
    const char *other = "{\"ok\":true,\"saves\":["
        "{\"title_id\":\"PPSA01547\",\"dir\":\"SAVEDATASARC0000\",\"subtitle\":\"Ride Along\",\"mtime\":\"2026-12-29T20:05:00.00Z\"}]}";
    merge_save_meta(list, other, static_cast<int>(std::strlen(other)), "1000000b");
    return true;
}
bool api_gta_named_stats(GtaState &state)
{
    std::FILE *f = std::fopen("/tmp/flan-saves/g6/named.json", "rb");
    if (!f) return false;
    static char buf[65536];
    const int n = static_cast<int>(std::fread(buf, 1, sizeof buf - 1, f));
    std::fclose(f);
    buf[n] = 0;
    return parse_named_stats(buf, n, state);
}
bool api_gta_stat_value(const char *, const char *, const char *owner, long long *value)
{
    *value = std::strcmp(owner, "lucia") == 0 ? 97200000LL : 59400000LL; // 27 h + 16.5 h
    return true;
}
static char g_cache[4096];
static int g_cache_len = 0;
bool api_game_inspect(GenericState &state, char *error, int capacity)
{
    static char buf[1048576];
    const char *game = std::getenv("FLAN_GAME_JSON");
    std::FILE *f = std::fopen(game ? game : "/tmp/flan-saves/mock_game.json", "rb");
    if (!f) { std::snprintf(error, capacity, "editing for this game needs the latest Flan Saves payload"); return false; }
    const int n = static_cast<int>(std::fread(buf, 1, sizeof buf - 1, f));
    std::fclose(f);
    buf[n] = 0;
    if (!generic_parse(buf, n, state)) { std::snprintf(error, capacity, "%s", state.error); return false; }
    return true;
}
bool api_game_raw(const char *section, const char *path, int offset, char *out, int capacity, int *len, char *error, int error_cap)
{
    // the host preview browses the universal fixtures through uv_tool (backend/tests/uv_tool.c)
    char cmd[2048];
    if (section && std::strcmp(section, "?find") == 0)
    {
        if (!path || std::strchr(path, '\'')) { copy_text(error, error_cap, "bad search text"); return false; }
        std::snprintf(cmd, sizeof cmd, "/tmp/flan-saves/uv_tool find '%s' /tmp/flan-saves/uvfx2/*", path);
    }
    else
        std::snprintf(cmd, sizeof cmd, "/tmp/flan-saves/uv_tool browse '%s' '%s' %d /tmp/flan-saves/uvfx2/*", section ? section : "", path && path[0] ? path : "[]", offset);
    std::FILE *p = popen(cmd, "r");
    if (!p) { copy_text(error, error_cap, "no uv_tool"); return false; }
    const int n = static_cast<int>(std::fread(out, 1, static_cast<size_t>(capacity - 1), p));
    pclose(p);
    out[n > 0 ? n : 0] = 0;
    *len = n > 0 ? n : 0;
    return n > 0;
}
bool api_gta_raw(const char *section, const char *path, int offset, char *out, int capacity, int *len, char *error, int error_cap)
{
    // the host preview reads the test save through g6tool's raw browser (backend/tests/g6tool.c jraw)
    char cmd[2048];
    if (section && section[0])
        std::snprintf(cmd, sizeof cmd, "/tmp/flan-saves/g6tool-raw jraw /tmp/flan-saves/g6/diag/now.jsav %s '%s' %d", section, path && path[0] ? path : "[]", offset);
    else
        std::snprintf(cmd, sizeof cmd, "/tmp/flan-saves/g6tool-raw jraw /tmp/flan-saves/g6/diag/now.jsav");
    std::FILE *p = popen(cmd, "r");
    if (!p) { copy_text(error, error_cap, "no g6tool"); return false; }
    int n = static_cast<int>(std::fread(out, 1, static_cast<size_t>(capacity - 1), p));
    pclose(p);
    if (n <= 0) { copy_text(error, error_cap, "g6tool failed"); return false; }
    out[n] = '\0';
    *len = n;
    return true;
}

bool api_game_apply(const char *body, char *message, int capacity)
{
    std::printf("[mock] game apply %s\n", body);
    message[0] = 0;
    (void)capacity;
    return true;
}
int cache_read(char *buffer, int capacity) { int n = g_cache_len < capacity ? g_cache_len : capacity; std::memcpy(buffer, g_cache, n); return n; }
int file_read(const char *name, char *buffer, int capacity)
{
    char path[256];
    std::snprintf(path, sizeof path, "/tmp/flan-saves/mockfs-%s", name);
    std::FILE *f = std::fopen(path, "rb");
    if (!f) return 0;
    const int n = static_cast<int>(std::fread(buffer, 1, capacity, f));
    std::fclose(f);
    return n;
}
int file_read_at(const char *name, long long offset, char *buffer, int length)
{
    char path[256];
    if (std::strcmp(name, "faces.pak") == 0)
        std::snprintf(path, sizeof path, "%s/Documents/PS5 UI Reference/faces.pak", std::getenv("HOME"));
    else if (std::strcmp(name, "cars.pak") == 0 || std::strcmp(name, "titles.pak") == 0)
        std::snprintf(path, sizeof path, "%s/Developer/ps5-save-manager/save-editor/packs/%s", std::getenv("HOME"), name);
    else
        std::snprintf(path, sizeof path, "/tmp/flan-saves/mockfs-%s", name);
    std::FILE *f = std::fopen(path, "rb");
    if (!f) return -1;
    std::fseek(f, static_cast<long>(offset), SEEK_SET);
    const int n = static_cast<int>(std::fread(buffer, 1, length, f));
    std::fclose(f);
    return n;
}
bool file_write(const char *name, const char *buffer, int length)
{
    char path[256];
    std::snprintf(path, sizeof path, "/tmp/flan-saves/mockfs-%s", name);
    std::FILE *f = std::fopen(path, "wb");
    if (!f) return false;
    const bool ok = std::fwrite(buffer, 1, length, f) == static_cast<size_t>(length);
    std::fclose(f);
    return ok;
}
bool cache_write(const char *buffer, int length) { g_cache_len = length < 4096 ? length : 4096; std::memcpy(g_cache, buffer, g_cache_len); return true; }
long long to_local_time(long long utc) { return utc - 5 * 3600; }
void set_utc_offset(long long) {}
void sleep_ms(int) {}
void log_text(const char *text) { std::fputs(text, stderr); }
} // namespace se
