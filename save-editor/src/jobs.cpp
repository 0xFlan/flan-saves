// Background job logic shared by the console and host builds.

#include "backend.hpp"
#include "tr.hpp"
#include "util.hpp"

namespace se
{
void sleep_ms(int ms); // platform
namespace
{
void fail(JobResult &r, const char *text)
{
    r.ok = false;
    copy_text(r.message, sizeof r.message, text);
}

void fail_with(JobResult &r, const char *lead, const char *detail)
{
    r.ok = false;
    char *at = append_text(r.message, r.message + sizeof r.message, lead);
    if (detail && detail[0])
    {
        at = append_text(at, r.message + sizeof r.message, " (");
        at = append_text(at, r.message + sizeof r.message, detail);
        append_text(at, r.message + sizeof r.message, ")");
    }
}

bool ensure_unmounted(char *error, int capacity)
{
    bool mounted = false;
    if (!api_status(&mounted))
    {
        copy_text(error, capacity, "Flan Saves isn't responding.");
        return false;
    }
    return !mounted || api_unmount(error, capacity);
}

// Reads everything the GTA VI editor shows from the mounted save.
bool read_gta(JobResult &r, char *error, int capacity)
{
    if (!api_gta_inspect(r.gta, error, capacity))
    {
        return false;
    }
    const char *owners[2] = {"lucia", "jason"};
    for (int p = 0; p < kStatPresetCount; ++p)
    {
        for (int o = 0; o < 2; ++o)
        {
            const StatPreset &preset = gta_stat_preset(p);
            r.gta.stat_present[p][o] = api_gta_stat_present(preset.base, preset.qualifier, owners[o]);
        }
    }
    api_gta_named_stats(r.gta); // optional: older Save Manager builds lack the route
    // Time played, shown in the game as TIME PLAYED (Lucia + Jason, ms).
    long long lucia = 0, jason = 0;
    const bool have_lucia = api_gta_stat_value("totalplayingtimems", "0", "lucia", &lucia);
    const bool have_jason = api_gta_stat_value("totalplayingtimems", "0", "jason", &jason);
    r.gta.play_known = have_lucia || have_jason;
    r.gta.play_ms = (have_lucia ? lucia : 0) + (have_jason ? jason : 0);
    api_gta_snapshots(r.snapshots);
    return true;
}

int text_compare(const char *a, const char *b)
{
    while (*a && *a == *b) { ++a; ++b; }
    return static_cast<unsigned char>(*a) - static_cast<unsigned char>(*b);
}

// "TITLE/save" of a listed save, as Save Manager checks it
void expect_of(const SaveEntry &e, char *out, int cap)
{
    append_text(append_text(append_text(out, out + cap, e.title_id), out + cap, "/"), out + cap, e.save_name);
}

// the end of a summary: how many failed and the first of them
void add_failures(char *at, char *end, int failed, const char *first_name, const char *first_error)
{
    if (!failed) return;
    char num[16], who[320], line[400];
    append_uint(num, num + sizeof num, static_cast<unsigned long long>(failed));
    char *w = append_text(who, who + sizeof who, first_name);
    if (first_error[0]) append_text(append_text(append_text(w, who + sizeof who, " ("), who + sizeof who, first_error), who + sizeof who, ")");
    tr_fill(line, sizeof line, failed == 1 ? " {n} didn't: {name}." : " {n} didn't, the first: {name}.", "{n}", num, "{name}", who);
    at = append_text(at, end, line);
    if (failed > 1) append_text(at, end, tr(" Save a Log for the rest."));
}

// a step of a long job: "Backing up 3 of 37…"
void say_step(void (*progress)(const char *), const char *lead, int k, int n)
{
    if (!progress) return;
    char text[96];
    char *end = text + sizeof text;
    char *at = append_text(text, end, tr(lead));
    at = append_uint(at, end, static_cast<unsigned long long>(k));
    at = append_text(at, end, tr(" of "));
    at = append_uint(at, end, static_cast<unsigned long long>(n));
    append_text(at, end, "\xE2\x80\xA6");
    progress(text);
}

// the paths of the jobs' saves, found again in a fresh list by path
char g_paths[kMaxSaves][256];
int g_first[kMaxSaves]; // InstallAll: the list row of the first copy of each save
char g_owner[kMaxSaves][16]; // InstallAll: the user each chosen copy was exported from

// the time an Export to USB folder ends in ("..._20261230-101500/encrypted/sdimg_x" -> "20261230-101500"), "" if none
void export_stamp(const char *path, char out[16])
{
    out[0] = 0;
    const char *enc = find_text(path, path + text_length(path), "/encrypted/");
    const char *end = enc ? enc : path + text_length(path);
    if (!enc)
    {
        // a save straight in its folder: the folder is the part before the last '/'
        while (end > path && *end != '/') --end;
    }
    if (end - path < 15) return;
    const char *st = end - 15;
    for (int k = 0; k < 15; ++k)
        if (k == 8 ? st[k] != '-' : (st[k] < '0' || st[k] > '9')) return;
    for (int k = 0; k < 15; ++k) out[k] = st[k];
    out[15] = 0;
}
} // namespace

const char *job_name(JobKind kind)
{
    switch (kind)
    {
    case JobKind::LoadSaves: return "load the save list";
    case JobKind::OpenSave: return "open a save";
    case JobKind::SaveChanges: return "save changes";
    case JobKind::Restore: return "restore a backup";
    case JobKind::RawNode: return "read save data";
    case JobKind::ExportUsb: return "export to USB";
    case JobKind::Transfer: return "copy a save";
    case JobKind::SaveLog: return "save a log";
    case JobKind::ExportAll: return "back up everything to USB";
    case JobKind::ShareUsb: return "share a save as one file";
    case JobKind::InstallAll: return "install everything from USB";
    case JobKind::BringSources: return "look for files to bring in";
    case JobKind::BringPlan: return "match files to bring in";
    case JobKind::BringIn: return "bring files in";
    case JobKind::Fetch: return "load a list";
    case JobKind::Act: return "change saves";
    case JobKind::PcBackup: return "back up everything to a computer";
    case JobKind::PcImport: return "install everything from a computer";
    case JobKind::None: break;
    }
    return "job";
}

void run_job_inner(const Job &job, JobResult &r, void (*progress)(const char *));

namespace
{
volatile int g_pc_stop = 0;
// "1.2 GB" / "340 MB"
char *append_size(char *at, char *end, unsigned long long n)
{
    const bool gb = n >= 1073741824ull;
    const unsigned long long unit = gb ? 1073741824ull : 1048576ull;
    const unsigned long long tenths = (n * 10 + unit / 2) / unit;
    at = append_uint(at, end, tenths / 10);
    if (tenths < 1000)
    {
        at = append_text(at, end, ".");
        at = append_uint(at, end, tenths % 10);
    }
    return append_text(at, end, gb ? " GB" : " MB");
}
} // namespace

volatile int g_pc_can_stop = 0;
void pc_backup_stop() { __atomic_store_n(&g_pc_stop, 1, __ATOMIC_SEQ_CST); }
bool pc_backup_can_stop() { return __atomic_load_n(&g_pc_can_stop, __ATOMIC_SEQ_CST) != 0; }

namespace
{
const char kPcImportDir[] = "/data/flan-saves/from-computer/";
bool from_computer(const char *path)
{
    for (int i = 0; kPcImportDir[i]; ++i)
        if (path[i] != kPcImportDir[i]) return false;
    return true;
}
// Install Everything from a Computer: the computer's page sends a backup and Flan Saves unpacks it; true once it's in
bool pc_receive(const Job &job, JobResult &r, void (*progress)(const char *))
{
    __atomic_store_n(&g_pc_stop, 0, __ATOMIC_SEQ_CST);
    char url[120], why[240] = {0};
    append_text(append_text(url, url + sizeof url, "/api/pc/start?kind=import&id="), url + sizeof url, job.body);
    if (!api_get_json(url, r.raw, sizeof r.raw, why, sizeof why))
    {
        fail_with(r, "Couldn't ask the computer for the backup.", why);
        return false;
    }
    if (progress) progress(tr("Choose the backup on the computer\xE2\x80\xA6"));
    __atomic_store_n(&g_pc_can_stop, 1, __ATOMIC_SEQ_CST);
    bool asked_stop = false;
    int misses = 0;
    for (;;)
    {
        sleep_ms(600);
        if (__atomic_load_n(&g_pc_stop, __ATOMIC_SEQ_CST) && !asked_stop)
        {
            char ignore[240];
            api_get_json("/api/pc/cancel", ignore, sizeof ignore, why, sizeof why);
            asked_stop = true;
            if (progress) progress(tr("Stopping\xE2\x80\xA6"));
        }
        if (!api_get_json("/api/pc/status", r.raw, sizeof r.raw, why, sizeof why))
        {
            if (++misses < 30) continue;
            __atomic_store_n(&g_pc_can_stop, 0, __ATOMIC_SEQ_CST);
            fail_with(r, "Flan Saves stopped answering.", why);
            return false;
        }
        misses = 0;
        const char *lim = r.raw + text_length(r.raw);
        char state[16] = {0}, error[200] = {0};
        unsigned long long sent = 0, size = 0;
        read_string(r.raw, lim, "\"state\":", state, sizeof state);
        read_string(r.raw, lim, "\"why\":", error, sizeof error);
        read_uint(r.raw, lim, "\"sent\":", &sent);
        read_uint(r.raw, lim, "\"size\":", &size);
        r.raw[0] = 0;
        if (same_text(state, "asked")) continue;
        if (same_text(state, "running") || same_text(state, "unpacking"))
        {
            if (asked_stop || !progress) continue;
            char line[96];
            char *end = line + sizeof line;
            char *at = append_text(line, end, tr(same_text(state, "running") ? "Receiving the backup" : "Unpacking the backup"));
            if (size)
            {
                at = append_text(at, end, "  \xC2\xB7  ");
                at = append_size(at, end, sent);
                at = append_text(at, end, " / ");
                at = append_size(at, end, size);
            }
            progress(line);
            continue;
        }
        __atomic_store_n(&g_pc_can_stop, 0, __ATOMIC_SEQ_CST);
        if (same_text(state, "done")) return true;
        fail(r, same_text(state, "stopped") ? "The backup was stopped." : error[0] ? error : "The backup didn't come in.");
        return false;
    }
}
} // namespace

// Each job: its failures (with the save it was for and how long it ran) go to the support log, then the app's lines
// are sent to Flan Saves.
void run_job(const Job &job, JobResult &r, void (*progress)(const char *))
{
    const unsigned long long t0 = app_ms();
    run_job_inner(job, r, progress);
    if (!r.ok && job.kind != JobKind::None)
    {
        char line[480];
        char *end = line + sizeof line;
        char *at = append_text(line, end, "couldn't ");
        at = append_text(at, end, job_name(job.kind));
        if (job.expect[0])
        {
            at = append_text(at, end, " (");
            at = append_text(at, end, job.expect);
            at = append_text(at, end, ")");
        }
        at = append_text(at, end, ": ");
        at = append_text(at, end, r.message);
        at = append_text(at, end, ", ");
        at = append_uint(at, end, app_ms() - t0);
        append_text(at, end, " ms");
        app_log(line);
    }
    if (job.kind != JobKind::SaveLog)
    {
        app_log_flush();
    }
}

void run_job_inner(const Job &job, JobResult &r, void (*progress)(const char *))
{
    r.kind = job.kind;
    r.ok = false;
    r.message[0] = '\0';
    char error[200] = {0};
    auto say = [&](const char *text) {
        if (progress)
        {
            progress(text);
        }
    };

    switch (job.kind)
    {
    case JobKind::LoadSaves:
    {
        r.ok = api_list_saves(r.saves);
        if (r.ok)
        {
            api_save_meta(r.saves);
            api_users(r.users);
            return;
        }
        // Start Save Manager ourselves (once per app run), then wait for it.
        static bool tried_start = false;
        if (!tried_start && api_start_backend())
        {
            tried_start = true;
            say("Starting Flan Saves\xE2\x80\xA6");
            for (int attempt = 0; attempt < 20 && !r.ok; ++attempt)
            {
                sleep_ms(500);
                bool mounted = false;
                if (api_status(&mounted))
                {
                    r.ok = api_list_saves(r.saves);
                }
            }
        }
        if (r.ok)
        {
            api_save_meta(r.saves);
        }
        else
        {
            fail(r, "Load Flan Saves in Payload Manager.");
        }
        return;
    }

    case JobKind::OpenSave:
    {
        say("Opening save\xE2\x80\xA6");
        if (!ensure_unmounted(error, sizeof error))
        {
            fail_with(r, "Couldn't close the previous save.", error);
            return;
        }
        if (!api_mount(job.list_index, job.expect, error, sizeof error))
        {
            fail_with(r, "Couldn't open this save.", error);
            return;
        }
        bool read_ok = true;
        if (job.game == GameKind::Gta6)
        {
            say("Reading save\xE2\x80\xA6");
            read_ok = read_gta(r, error, sizeof error);
        }
        else if (game_editable(job.game))
        {
            say("Reading save\xE2\x80\xA6");
            read_ok = api_game_inspect(r.generic, error, sizeof error);
            api_gta_snapshots(r.snapshots);
        }
        char unmount_error[200] = {0};
        const bool closed = api_unmount(unmount_error, sizeof unmount_error);
        if (!read_ok)
        {
            fail_with(r, "Couldn't read this save.", error);
            return;
        }
        if (!closed)
        {
            fail_with(r, "Couldn't close the save.", unmount_error);
            return;
        }
        r.ok = true;
        return;
    }

    case JobKind::SaveChanges:
    case JobKind::Restore:
    {
        const bool restore = job.kind == JobKind::Restore;
        say("Opening save\xE2\x80\xA6");
        if (!ensure_unmounted(error, sizeof error) || !api_mount(job.list_index, job.expect, error, sizeof error))
        {
            fail_with(r, "Couldn't open this save. Nothing was changed.", error);
            return;
        }
        say(restore ? "Restoring backup\xE2\x80\xA6" : "Saving changes\xE2\x80\xA6");
        char message[200] = {0};
        const bool gta = job.game == GameKind::Gta6;
        const bool applied = restore ? api_gta_restore(job.snapshot_id, message, sizeof message)
                             : gta   ? api_gta_apply(job.body, message, sizeof message)
                                     : api_game_apply(job.body, message, sizeof message);
        bool reread = false;
        if (applied)
        {
            say("Checking\xE2\x80\xA6");
            reread = gta ? read_gta(r, error, sizeof error) : api_game_inspect(r.generic, error, sizeof error);
        }
        say("Finishing up\xE2\x80\xA6");
        char unmount_error[200] = {0};
        const bool closed = api_unmount(unmount_error, sizeof unmount_error);
        if (!applied)
        {
            fail_with(r, restore ? "The backup couldn't be restored. Nothing was changed."
                                 : "Your changes couldn't be saved. Nothing was changed.",
                      message);
            return;
        }
        if (!closed)
        {
            fail_with(r, "Saved, but the save couldn't be closed. Open it again before playing.",
                      unmount_error);
            return;
        }
        r.ok = true;
        if (!reread)
        {
            copy_text(r.message, sizeof r.message, "Saved. Reopen the save to see the new values.");
        }
        return;
    }

    case JobKind::ExportUsb:
    case JobKind::ShareUsb:
    {
        char error[240] = {0};
        say("Copying the save to the USB drive\xE2\x80\xA6");
        if (!ensure_unmounted(error, sizeof error))
        {
            fail_with(r, "Couldn't close the previous save.", error);
            return;
        }
        char path[200] = {0};
        if (!api_export_usb(job.list_index, job.expect, path, sizeof path, error, sizeof error, job.kind == JobKind::ShareUsb))
        {
            fail_with(r, job.kind == JobKind::ShareUsb ? "Couldn't share this save." : "Couldn't export this save.", error);
            return;
        }
        copy_text(r.message, sizeof r.message, path);
        r.ok = true;
        return;
    }
    case JobKind::Transfer:
    {
        char error[240] = {0};
        say("Copying the save\xE2\x80\xA6");
        if (!ensure_unmounted(error, sizeof error))
        {
            fail_with(r, "Couldn't close the previous save.", error);
            return;
        }
        char note[240] = {0};
        if (!api_transfer(job.list_index, job.expect, job.uid, job.aid, job.tid, note, sizeof note))
        {
            fail_with(r, "Couldn't copy this save.", note);
            return;
        }
        copy_text(r.message, sizeof r.message, note);
        r.ok = true;
        if (api_list_saves(r.saves))
        {
            api_save_meta(r.saves);
            api_users(r.users);
        }
        return;
    }
    case JobKind::RawNode:
    {
        if (!ensure_unmounted(error, sizeof error) || !api_mount(job.list_index, job.expect, error, sizeof error))
        {
            fail_with(r, "Couldn't open this save.", error);
            return;
        }
        const bool ok = job.game == GameKind::Gta6 ? api_gta_raw(job.raw_section, job.raw_path, job.raw_offset, r.raw, sizeof r.raw, &r.raw_len, error, sizeof error)
                                                   : api_game_raw(job.raw_section, job.raw_path, job.raw_offset, r.raw, sizeof r.raw, &r.raw_len, error, sizeof error);
        char unmount_error[200] = {0};
        api_unmount(unmount_error, sizeof unmount_error);
        if (!ok)
        {
            fail_with(r, "Couldn't read the save data.", error);
            return;
        }
        r.ok = true;
        return;
    }

    case JobKind::ExportAll:
    {
        // every save on the console, each the way Export to USB writes it; the console's own backups are left out
        if (!ensure_unmounted(error, sizeof error))
        {
            fail_with(r, "Couldn't close the previous save.", error);
            return;
        }
        SaveList &list = r.saves;
        if (!api_list_saves(list))
        {
            fail(r, "Couldn't read the save list.");
            return;
        }
        int total = 0;
        for (int i = 0; i < list.count; ++i) total += !list.items[i].usb && !list.items[i].backup;
        if (!total)
        {
            fail(r, "There are no saves on this console to back up.");
            return;
        }
        int done = 0, failed = 0, k = 0;
        char first_name[96] = {0}, first_error[200] = {0};
        for (int i = 0; i < list.count; ++i)
        {
            const SaveEntry &e = list.items[i];
            if (e.usb || e.backup) continue;
            say_step(progress, "Backing up ", ++k, total);
            char expect[128] = {0}, path[200] = {0}, err[200] = {0};
            expect_of(e, expect, sizeof expect);
            // the console's saves come before the USB drive's in the list, so exports don't move them
            if (api_export_usb(e.list_index, expect, path, sizeof path, err, sizeof err)) ++done;
            else
            {
                if (!failed++)
                {
                    copy_text(first_name, sizeof first_name, expect);
                    copy_text(first_error, sizeof first_error, err);
                }
                char line[400];
                append_text(append_text(append_text(append_text(line, line + sizeof line, "back up everything: "), line + sizeof line, expect),
                                        line + sizeof line, ": "), line + sizeof line, err);
                app_log(line);
                if (err[0] && find_text(err, err + text_length(err), "USB") && !done) break; // no drive: the rest would fail too
            }
        }
        char *end = r.message + sizeof r.message;
        char nd[16], nt[16];
        append_uint(nd, nd + sizeof nd, static_cast<unsigned long long>(done));
        append_uint(nt, nt + sizeof nt, static_cast<unsigned long long>(total));
        tr_fill(r.message, sizeof r.message, "Backed up {n} of {total} saves to PS5/FLAN-SAVES on the USB drive.", "{n}", nd, "{total}", nt);
        add_failures(r.message + text_length(r.message), end, failed, first_name, first_error);
        r.ok = done > 0;
        if (api_list_saves(r.saves))
        {
            api_save_meta(r.saves);
            api_users(r.users);
        }
        return;
    }
    case JobKind::InstallAll:
    case JobKind::PcImport:
    {
        // the saves on the USB drive (or in the backup from a computer), the newest copy of each (Export to USB
        // folders end in the time), for one user
        const bool pc = job.kind == JobKind::PcImport;
        if (!ensure_unmounted(error, sizeof error))
        {
            fail_with(r, "Couldn't close the previous save.", error);
            return;
        }
        if (pc && !pc_receive(job, r, progress)) return;
        auto clear = [&]() {
            char ignore[240], why[240];
            if (pc) api_get_json("/api/pc/import_clear", ignore, sizeof ignore, why, sizeof why);
        };
        SaveList &list = r.saves;
        if (!api_list_saves(list))
        {
            clear();
            fail(r, "Couldn't read the save list.");
            return;
        }
        int total = 0;
        for (int i = 0; i < list.count; ++i)
        {
            const SaveEntry &e = list.items[i];
            if (!e.usb || !e.path[0] || from_computer(e.path) != pc) continue;
            int same = -1;
            for (int k = 0; k < i && same < 0; ++k)
            {
                const SaveEntry &o = list.items[k];
                if (o.usb && from_computer(o.path) == pc && same_text(o.title_id, e.title_id) && same_text(o.save_name, e.save_name)) same = k;
            }
            if (same >= 0)
            {
                // another export of a save already taken: the user's own export wins, then the newer one
                for (int t = 0; t < total; ++t)
                {
                    if (g_first[t] != same) continue;
                    const bool mine = same_text(e.owner, job.uid), was_mine = same_text(g_owner[t], job.uid);
                    char now[16], had[16];
                    export_stamp(e.path, now);
                    export_stamp(g_paths[t], had);
                    if ((mine && !was_mine) || (mine == was_mine && text_compare(now, had) > 0))
                    {
                        copy_text(g_paths[t], sizeof g_paths[t], e.path);
                        copy_text(g_owner[t], sizeof g_owner[t], e.owner);
                    }
                }
                continue;
            }
            g_first[total] = i;
            copy_text(g_owner[total], sizeof g_owner[0], e.owner);
            copy_text(g_paths[total++], sizeof g_paths[0], e.path);
        }
        if (!total)
        {
            clear();
            fail(r, pc ? "There are no saves in the backup to install." : "There are no saves on the USB drive to install.");
            return;
        }
        int done = 0, failed = 0;
        char first_name[96] = {0}, first_error[200] = {0};
        for (int t = 0; t < total; ++t)
        {
            say_step(progress, "Installing ", t + 1, total);
            // installing adds saves to the list, so each one is found again by where it is
            bool listed = api_list_saves(list);
            for (int tries = 0; !listed && tries < 3; ++tries)
            {
                sleep_ms(1000);
                listed = api_list_saves(list);
            }
            if (!listed)
            {
                // the rest can't be found: they count as not installed, and the summary says why
                const int left = total - t;
                if (!failed)
                {
                    copy_text(first_name, sizeof first_name, g_paths[t]);
                    copy_text(first_error, sizeof first_error, "Flan Saves stopped answering");
                }
                failed += left;
                app_log("install everything: the save list couldn't be read; the rest weren't installed");
                break;
            }
            int at_index = -1;
            for (int i = 0; i < list.count && at_index < 0; ++i)
                if (list.items[i].usb && same_text(list.items[i].path, g_paths[t])) at_index = i;
            char expect[128] = {0}, note[240] = {0};
            if (at_index < 0)
            {
                copy_text(note, sizeof note, pc ? "it's no longer there" : "it's no longer on the USB drive");
            }
            else
            {
                expect_of(list.items[at_index], expect, sizeof expect);
                if (api_transfer(list.items[at_index].list_index, expect, job.uid, "", "", note, sizeof note))
                {
                    ++done;
                    continue;
                }
            }
            if (!failed++)
            {
                copy_text(first_name, sizeof first_name, expect[0] ? expect : g_paths[t]);
                copy_text(first_error, sizeof first_error, note);
            }
            char line[480];
            append_text(append_text(append_text(append_text(line, line + sizeof line, "install everything: "), line + sizeof line,
                                                expect[0] ? expect : g_paths[t]), line + sizeof line, ": "), line + sizeof line, note);
            app_log(line);
        }
        char *end = r.message + sizeof r.message;
        char nd[16], nt[16];
        append_uint(nd, nd + sizeof nd, static_cast<unsigned long long>(done));
        append_uint(nt, nt + sizeof nt, static_cast<unsigned long long>(total));
        tr_fill(r.message, sizeof r.message, "Installed {n} of {total} saves. A save already there with the same name was kept as a backup first.",
                "{n}", nd, "{total}", nt);
        add_failures(r.message + text_length(r.message), end, failed, first_name, first_error);
        r.ok = done > 0;
        clear();
        if (api_list_saves(r.saves))
        {
            api_save_meta(r.saves);
            api_users(r.users);
        }
        return;
    }
    case JobKind::BringSources:
    case JobKind::BringPlan:
    case JobKind::BringIn:
    {
        const bool sources = job.kind == JobKind::BringSources, dry = job.kind == JobKind::BringPlan;
        say(sources ? tr("Looking for files\xE2\x80\xA6") : dry ? tr("Matching the files\xE2\x80\xA6") : tr("Bringing the files in\xE2\x80\xA6"));
        if (!ensure_unmounted(error, sizeof error))
        {
            fail_with(r, "Couldn't close the previous save.", error);
            return;
        }
        char why[240] = {0};
        const bool ok = sources ? api_bring_sources(job.list_index, job.expect, r.raw, sizeof r.raw, why, sizeof why)
                                : api_bring_in(job.list_index, job.expect, job.body, dry, r.raw, sizeof r.raw, why, sizeof why);
        if (!ok)
        {
            fail_with(r, sources ? "Couldn't look for files." : dry ? "Couldn't match the files." : "Couldn't bring the files in.", why);
            return;
        }
        r.raw_len = text_length(r.raw);
        r.ok = true;
        return;
    }
    case JobKind::Fetch:
    case JobKind::Act:
    {
        const bool act = job.kind == JobKind::Act;
        if (act && !ensure_unmounted(error, sizeof error))
        {
            fail_with(r, "Couldn't close the previous save.", error);
            return;
        }
        char why[240] = {0};
        if (!api_get_json(job.body, r.raw, sizeof r.raw, why, sizeof why))
        {
            if (act) copy_text(r.message, sizeof r.message, why[0] ? why : "Flan Saves didn't answer.");
            else fail_with(r, "Couldn't load the list.", why);
            if (act && api_list_saves(r.saves))
            {
                api_save_meta(r.saves);
                api_users(r.users);
            }
            return;
        }
        r.raw_len = text_length(r.raw);
        if (act)
        {
            read_string(r.raw, r.raw + r.raw_len, "\"warning\":", r.message, sizeof r.message);
            if (api_list_saves(r.saves))
            {
                api_save_meta(r.saves);
                api_users(r.users);
            }
        }
        r.ok = true;
        return;
    }
    case JobKind::PcBackup:
    {
        // Flan Saves asks the computer's page to download the .zip; this follows it until it's done
        __atomic_store_n(&g_pc_stop, 0, __ATOMIC_SEQ_CST);
        char url[96], why[240] = {0};
        append_text(append_text(url, url + sizeof url, "/api/pc/start?id="), url + sizeof url, job.body);
        if (!api_get_json(url, r.raw, sizeof r.raw, why, sizeof why))
        {
            fail_with(r, "Couldn't start the backup.", why);
            return;
        }
        say("Waiting for the computer\xE2\x80\xA6");
        bool asked_stop = false;
        int misses = 0;
        for (;;)
        {
            sleep_ms(600);
            if (__atomic_load_n(&g_pc_stop, __ATOMIC_SEQ_CST) && !asked_stop)
            {
                char ignore[240];
                api_get_json("/api/pc/cancel", ignore, sizeof ignore, why, sizeof why);
                asked_stop = true;
                say("Stopping\xE2\x80\xA6");
            }
            if (!api_get_json("/api/pc/status", r.raw, sizeof r.raw, why, sizeof why))
            {
                if (++misses < 30) continue;
                fail_with(r, "Flan Saves stopped answering.", why);
                return;
            }
            misses = 0;
            const char *lim = r.raw + text_length(r.raw);
            char state[16] = {0}, who[64] = {0}, file[128] = {0}, error[200] = {0};
            unsigned long long total = 0, done = 0, skipped = 0, changed = 0, sent = 0, size = 0;
            read_string(r.raw, lim, "\"state\":", state, sizeof state);
            read_string(r.raw, lim, "\"computer\":", who, sizeof who);
            read_string(r.raw, lim, "\"file\":", file, sizeof file);
            read_string(r.raw, lim, "\"why\":", error, sizeof error);
            read_uint(r.raw, lim, "\"total\":", &total);
            read_uint(r.raw, lim, "\"done\":", &done);
            read_uint(r.raw, lim, "\"skipped\":", &skipped);
            read_uint(r.raw, lim, "\"changed\":", &changed);
            read_uint(r.raw, lim, "\"sent\":", &sent);
            read_uint(r.raw, lim, "\"size\":", &size);
            r.raw[0] = 0;
            if (same_text(state, "asked")) continue;
            if (same_text(state, "running"))
            {
                if (asked_stop) continue;
                char line[96];
                char *end = line + sizeof line;
                char *at = append_text(line, end, tr("Backing up "));
                at = append_uint(at, end, done < total ? done + 1 : total);
                at = append_text(at, end, tr(" of "));
                at = append_uint(at, end, total);
                if (size)
                {
                    at = append_text(at, end, "  \xC2\xB7  ");
                    at = append_size(at, end, sent);
                    at = append_text(at, end, " / ");
                    at = append_size(at, end, size);
                }
                say(line);
                continue;
            }
            if (same_text(state, "done"))
            {
                char num[16];
                append_uint(num, num + sizeof num, total);
                char lead[240];
                tr_fill(lead, sizeof lead, "{n} saves were sent to {name} as \xE2\x80\x9C{file}\xE2\x80\x9D.", "{n}", num, "{name}", who);
                tr_fill(r.message, sizeof r.message, lead, "{file}", file);
                char *at = r.message + text_length(r.message);
                char *end = r.message + sizeof r.message;
                if (skipped)
                {
                    append_uint(num, num + sizeof num, skipped);
                    char more[160];
                    tr_fill(more, sizeof more, " Left out because the game was running: {n}.", "{n}", num);
                    at = append_text(at, end, more);
                }
                if (changed) append_text(at, end, tr(" A save changed while it was sent: back up again to get it whole."));
                r.ok = true;
                return;
            }
            if (same_text(state, "stopped"))
            {
                fail(r, "The backup was stopped.");
                return;
            }
            fail(r, error[0] ? error : "The backup didn't finish.");
            return;
        }
    }
    case JobKind::SaveLog:
    {
        say("Saving a log\xE2\x80\xA6");
        char place[200] = {0}, error[200] = {0};
        bool usb = false;
        if (!api_save_log(place, sizeof place, &usb, error, sizeof error))
        {
            fail_with(r, "Couldn't save a log.", error);
            return;
        }
        char *end = r.message + sizeof r.message;
        if (usb)
        {
            append_text(r.message, end, "It's on the USB drive as flan-saves-log.txt. Send that file with your report.");
        }
        else
        {
            char *at = append_text(r.message, end, "No USB drive is connected. On a phone or computer on the same network, open ");
            at = append_text(at, end, place);
            append_text(at, end, " and save the page.");
        }
        r.ok = true;
        return;
    }

    case JobKind::None:
        r.ok = true;
        return;
    }
}

} // namespace se
