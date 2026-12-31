#ifndef FLANLOG_H
#define FLANLOG_H

#include <stddef.h>

/* Flan Saves' log: every line goes to a ring in memory (the newest FLANLOG_RING bytes) and to a log file that is
 * capped. The files are temporary: flan-saves.log is this run, flan-saves.prev.log the run before it (or this run's
 * earlier lines once flan-saves.log reached FLANLOG_FILE_CAP), flan-saves.crash.log the newest run that ended without
 * stopping. Nothing else is kept, so the logs never take more than three caps of storage. */

#define FLANLOG_RING (256 * 1024)
#define FLANLOG_FILE_CAP (512 * 1024)

/* Opens <dir>/flan-saves.log, after moving the last run's log to flan-saves.prev.log; the lines logged before this
 * are written to it first. */
void flanlog_init(const char *dir);

/* Text of any length, any number of lines; each line is stamped with the time it starts. */
void flanlog_write(const char *text, size_t len);

/* The ring, oldest line first, NUL-terminated. Returns its length. */
size_t flanlog_ring(char *out, size_t cap);

/* The end of the previous run's log (at most cap - 1 bytes, from a line start), NUL-terminated. Returns its length. */
size_t flanlog_prev(char *out, size_t cap);

/* The end of the newest run that ended without stopping, when that wasn't the previous run (else empty). */
size_t flanlog_crashed(char *out, size_t cap);

/* 1: the previous run stopped normally, 0: it ended without stopping (a crash, the console turned off, or the
 * payload killed), -1: there was no previous run's log. */
int flanlog_prev_clean(void);

/* What the payload is doing now, written with a crash. */
void flanlog_context(const char *text);

/* Writes a line with the signal, the address and the context to the log file when the payload crashes. */
void flanlog_crash_handlers(void);

/* Marks the log as stopped normally. */
void flanlog_stop(void);

/* Copies in to out with personal data replaced: each from[] (case-insensitive, as a whole word) by to[]; IPv4
 * addresses but 127.0.0.1 and 0.0.0.0 by <ip>; e-mail addresses by <email>; hex numbers of 15, 16 or 32 digits (Account
 * IDs, console IDs) by <id>. Returns the length written (out NUL-terminated). */
typedef struct {
    const char *from;
    const char *to;
} flanlog_sub;
size_t flanlog_redact(const char *in, size_t len, char *out, size_t cap, const flanlog_sub *subs, int nsubs);

#endif
