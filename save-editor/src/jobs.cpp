// Background job logic shared by the console and host builds.

#include "backend.hpp"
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
} // namespace

void run_job(const Job &job, JobResult &r, void (*progress)(const char *))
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
        if (!api_mount(job.list_index, error, sizeof error))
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
        if (!ensure_unmounted(error, sizeof error) || !api_mount(job.list_index, error, sizeof error))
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
    {
        char error[240] = {0};
        say("Copying the save to the USB drive\xE2\x80\xA6");
        if (!ensure_unmounted(error, sizeof error))
        {
            fail_with(r, "Couldn't close the previous save.", error);
            return;
        }
        char path[200] = {0};
        if (!api_export_usb(job.list_index, path, sizeof path, error, sizeof error))
        {
            fail_with(r, "Couldn't export this save.", error);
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
        if (!ensure_unmounted(error, sizeof error) || !api_mount(job.list_index, error, sizeof error))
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

    case JobKind::None:
        r.ok = true;
        return;
    }
}

} // namespace se
