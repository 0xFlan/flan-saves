// SaveMgr access and background jobs.
//
// api_* calls are synchronous and only ever run on the worker thread (the
// console HTTP client uses one shared receive buffer). The editor posts one
// Job at a time and polls for its JobResult.
//
// Every job leaves the save unmounted: opening reads values and closes the
// save again; saving mounts, writes (SaveMgr snapshots the file first),
// re-reads and unmounts so the save is always re-encrypted for the game.

#pragma once

#include "generic_game.hpp"

#include "model.hpp"

namespace se
{
// --- SaveMgr calls (implemented by backend_http.cpp or backend_mock.cpp) ---
// The users on the console, with their PSN Account IDs (hex, "" when unknown).
struct UserEntry
{
    char id[16];
    char name[24];
    char account_id[20];
};
struct UserList
{
    int count;
    UserEntry items[16];
};

bool api_list_saves(SaveList &out);
bool api_users(UserList &out);
bool api_export_usb(int list_index, const char *expect, char *path, int path_cap, char *error, int capacity,
                    bool one_file = false);
// expect: "TITLE/save" of the save at list_index when the list was read (Save Manager refuses a copy of another save)
bool api_transfer(int list_index, const char *expect, const char *uid, const char *aid, const char *tid, char *message,
                  int capacity);
// Bring In Files: where files can come from for the save at list_index, as lines "id<TAB>label" into out
bool api_bring_sources(int list_index, const char *expect, char *out, int capacity, char *error, int error_cap);
// which file goes where (dry) or the files brought in: Flan Saves' text for it (lines) into text
bool api_bring_in(int list_index, const char *expect, const char *src, bool dry, char *text, int text_cap, char *error,
                  int error_cap);
// any GET that Flan Saves answers with JSON: the reply into out; false with its "error" (or what went wrong)
bool api_get_json(const char *path, char *out, int capacity, char *error, int error_cap);
bool api_status(bool *mounted);
// expect: "TITLE/save" of the save at list_index (Save Manager refuses another save there)
bool api_mount(int list_index, const char *expect, char *error, int capacity);
bool api_unmount(char *error, int capacity);
bool api_gta_inspect(GtaState &state, char *error, int capacity);
bool api_gta_stat_present(const char *base, const char *qualifier, const char *owner);
bool api_gta_apply(const char *body, char *message, int capacity);
bool api_gta_snapshots(SnapshotList &out);
bool api_gta_restore(const char *id, char *message, int capacity);
// Asks the console's payload manager (PLDMGR, 127.0.0.1:8084) to load Save
// Manager. Returns true if the request was accepted.
bool api_start_backend();
// System save metadata (titles, subtitles, save times) merged into `list`.
bool api_save_meta(SaveList &list);
bool api_gta_named_stats(GtaState &state);
bool api_gta_stat_value(const char *base, const char *qualifier, const char *owner, long long *value);
// Any other game's editor (Save Manager's generic game module): the mounted save's values, and edits to them.
bool api_game_inspect(GenericState &state, char *error, int capacity);
bool api_game_apply(const char *body, char *message, int capacity);
// The raw save browser (GET /api/gta6/raw): the section list (section "") or one node; the "raw" object into out
bool api_gta_raw(const char *section, const char *path, int offset, char *out, int capacity, int *len, char *error, int error_cap);
// the Save Data browser of every other game (the universal editor's tree of the save's files)
bool api_game_raw(const char *section, const char *path, int offset, char *out, int capacity, int *len, char *error, int error_cap);

// --- Platform hooks (main_ps5.cpp / host mock) ---
// Small key/value text cache in the app's own folder (e.g. hours played).
int cache_read(char *buffer, int capacity);
bool cache_write(const char *buffer, int length);
// A named file in the app's own folder (letters, digits, '-', '_' and '.' only). Returns bytes read, or 0.
int file_read(const char *name, char *buffer, int capacity);
bool file_write(const char *name, const char *buffer, int length);
// Reads length bytes at offset of a named file in the app's folder; returns bytes read, or -1.
int file_read_at(const char *name, long long offset, char *buffer, int length);
// Converts UTC Unix seconds to the console's local time (same scale).
long long to_local_time(long long utc);
// the console's offset from UTC in seconds, as Flan Saves reports it with the save times (used by to_local_time)
void set_utc_offset(long long seconds);

// --- Jobs ---
enum class JobKind
{
    None,
    LoadSaves,
    OpenSave,
    SaveChanges,
    Restore,
    RawNode,    // the raw save browser: one section listing or one node (mounted, read, closed)
    ExportUsb,  // the save, encrypted and decrypted, with an info file, to a USB drive
    Transfer,   // a copy of the save for another user / Account ID / Title ID
    SaveLog,    // the support log to a USB drive (or where to open it)
    ShareUsb,   // the save as one .zip on a USB drive (PS5/FLAN-SAVES/Shared), to send to someone
    ExportAll,  // every save on the console to a USB drive, each as Export to USB writes it
    InstallAll, // every save on the USB drive (the newest copy of each) installed for one user
    BringSources, // Bring In Files: the folders and PS4 saves files can come from (lines into raw)
    BringPlan,    // which file goes where (text into raw); body = the source's id
    BringIn,      // the files brought in (text into raw); body = the source's id
    Fetch,        // body = a Flan Saves path; its JSON reply into raw (the Trash, the replaced saves)
    Act,          // body = a Flan Saves path that changes saves (delete, put back); then the save list again
    PcBackup,     // body = a computer's id: every save to that computer as one .zip, followed until it's done
    PcImport      // body = a computer's id, uid = the user: a backup from that computer, every save in it installed
};

// Circle while a PcBackup runs: the job asks Flan Saves to stop the backup (safe from the drawing thread)
void pc_backup_stop();
// a PcBackup, or a PcImport still receiving, can be stopped with Circle
bool pc_backup_can_stop();


struct Job
{
    JobKind kind;
    int list_index;
    GameKind game;
    char body[131072];
    char snapshot_id[64];
    char raw_section[16];   // RawNode: "" for the section list
    char raw_path[1024];    // RawNode: the node's path as a JSON array
    int raw_offset;
    char uid[16];           // Transfer: the user to install for ("" = the save's own)
    char aid[20];           // Transfer: an Account ID typed in by hand ("" = the user's own)
    char tid[16];           // Transfer: another Title ID ("" = the same)
    char expect[128];       // Transfer: "TITLE/save" of the listed save, checked by Save Manager before it copies
};

struct JobResult
{
    JobKind kind;
    bool ok;
    char message[240];
    SaveList saves;
    UserList users;
    GtaState gta;
    GenericState generic;
    SnapshotList snapshots;
    char raw[98304];        // RawNode: the "raw" object Save Manager sent
    int raw_len;
};

// Runs a job to completion. `progress` receives short status lines.
void run_job(const Job &job, JobResult &result, void (*progress)(const char *));

// The support log: the app's own events (failed requests and jobs, what the save list hides) are kept here and sent
// to Flan Saves after each job, which puts them in its log with everything else.
void app_log(const char *text);
void app_log_flush();
unsigned long long app_ms();
// Flan Saves writes the support log to a USB drive (on_usb, place = the file) or says where to open it (place = URL).
bool api_save_log(char *place, int place_cap, bool *on_usb, char *error, int error_cap);

} // namespace se
