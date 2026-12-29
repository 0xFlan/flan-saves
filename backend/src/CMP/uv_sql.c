/* SQLite saves for the universal editor (uv_tree.h): every table's rows (by rowid, at most UV_SQL_ROWS each), each
 * cell named by its column. A change is an UPDATE on a copy of the database in memory, written out whole
 * (uv_sql_apply); the editor reads the result again like any other file. Callers keep SQLite to one thread (Save
 * Manager's request lock). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sqlite3.h"
#include "uv_tree.h"
#include "uv_sql.h"

#define UV_SQL_ROWS 5000
#define UV_SQL_TABLES 64

static sqlite3 *open_copy(const uint8_t *d, size_t n, int writable) {
    sqlite3 *db = NULL;
    if (sqlite3_open_v2(":memory:", &db, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE, NULL) != SQLITE_OK) { if (db) sqlite3_close(db); return NULL; }
    unsigned char *buf = sqlite3_malloc64(n);
    if (!buf) { sqlite3_close(db); return NULL; }
    memcpy(buf, d, n);
    unsigned flags = SQLITE_DESERIALIZE_FREEONCLOSE | (writable ? SQLITE_DESERIALIZE_RESIZEABLE : SQLITE_DESERIALIZE_READONLY);
    if (sqlite3_deserialize(db, "main", buf, (sqlite3_int64)n, (sqlite3_int64)n, flags) != SQLITE_OK) { sqlite3_close(db); return NULL; }
    return db;
}

static const char *dup_text(utree *t, const unsigned char *s, int len) {
    char *o = rd_alloc(t->a, (size_t)len + 1);
    if (!o) return "";
    memcpy(o, s, (size_t)len);
    for (int i = 0; i < len; i++) if (!o[i]) o[i] = ' ';
    o[len] = 0;
    return o;
}

int uv_read_sqlite(utree *t, const uint8_t *d, size_t n) {
    if (n < 512 || memcmp(d, "SQLite format 3", 16)) return -1;
    sqlite3 *db = open_copy(d, n, 0);
    if (!db) return -1;
    sqlite3_stmt *st = NULL;
    unode *root = un_new(t, NULL, NULL, -1, UN_OBJ);
    int rc = root ? 0 : -1;
    if (!rc && sqlite3_prepare_v2(db, "SELECT name FROM sqlite_master WHERE type='table' AND name NOT LIKE 'sqlite_%' ORDER BY name", -1, &st, NULL) != SQLITE_OK) rc = -1;
    char names[UV_SQL_TABLES][128];
    int nt = 0;
    while (!rc && nt < UV_SQL_TABLES && sqlite3_step(st) == SQLITE_ROW) {
        const unsigned char *nm = sqlite3_column_text(st, 0);
        if (nm && strlen((const char *)nm) < sizeof names[0]) snprintf(names[nt++], sizeof names[0], "%s", nm);
    }
    if (st) sqlite3_finalize(st);
    for (int i = 0; !rc && i < nt; i++) {
        char *q = sqlite3_mprintf("SELECT rowid, * FROM \"%w\" ORDER BY rowid LIMIT %d", names[i], UV_SQL_ROWS);
        sqlite3_stmt *rs = NULL;
        int ok = q && sqlite3_prepare_v2(db, q, -1, &rs, NULL) == SQLITE_OK;
        sqlite3_free(q);
        if (!ok) { if (rs) sqlite3_finalize(rs); continue; }        /* WITHOUT ROWID tables: left to Find a Value */
        unode *tb = un_new(t, root, rd_strdup(t->a, names[i]), -1, UN_ARR);
        if (!tb) { sqlite3_finalize(rs); rc = -1; break; }
        tb->type = "table";
        int cols = sqlite3_column_count(rs);
        int32_t r = 0;
        while (sqlite3_step(rs) == SQLITE_ROW) {
            unode *row = un_new(t, tb, NULL, r++, UN_OBJ);
            if (!row) { rc = -1; break; }
            row->type = "row";
            row->inum = sqlite3_column_int64(rs, 0);
            for (int c = 1; c < cols; c++) {
                const char *cn = sqlite3_column_name(rs, c);
                const char *key = rd_strdup(t->a, cn ? cn : "column");
                unode *v;
                switch (sqlite3_column_type(rs, c)) {
                case SQLITE_INTEGER:
                    v = un_new(t, row, key, -1, UN_INT);
                    if (v) { v->inum = sqlite3_column_int64(rs, c); v->num = (double)v->inum; v->is_signed = 1; v->width = 8; v->enc = UE_SQL; }
                    break;
                case SQLITE_FLOAT:
                    v = un_new(t, row, key, -1, UN_FLOAT);
                    if (v) { v->num = sqlite3_column_double(rs, c); v->width = 8; v->enc = UE_SQL; }
                    break;
                case SQLITE_TEXT: {
                    v = un_new(t, row, key, -1, UN_STR);
                    const unsigned char *s = sqlite3_column_text(rs, c);
                    if (v) { v->str = dup_text(t, s, sqlite3_column_bytes(rs, c)); v->enc = UE_SQL; }
                    break;
                }
                case SQLITE_BLOB:
                    v = un_new(t, row, key, -1, UN_OPAQUE);
                    if (v) v->str = rd_printf(t->a, "Bytes, %d", sqlite3_column_bytes(rs, c));
                    break;
                default:
                    v = un_new(t, row, key, -1, UN_NULL);
                }
                if (!v) { rc = -1; break; }
            }
            if (rc) break;
        }
        sqlite3_finalize(rs);
    }
    sqlite3_close(db);
    if (rc) return -1;
    t->root = root;
    t->engine = "SQLite";
    return 0;
}

int uv_sql_apply(const uint8_t *d, size_t n, const uv_sql_edit *e, size_t ne, uint8_t **out, size_t *out_n, char *err, size_t err_sz) {
    *out = NULL;
    *out_n = 0;
    sqlite3 *db = open_copy(d, n, 1);
    if (!db) { snprintf(err, err_sz, "the database couldn't be opened"); return -1; }
    int rc = 0;
    for (size_t i = 0; !rc && i < ne; i++) {
        char *q = sqlite3_mprintf("UPDATE \"%w\" SET \"%w\" = ?1 WHERE rowid = ?2", e[i].table, e[i].column);
        sqlite3_stmt *st = NULL;
        if (!q || sqlite3_prepare_v2(db, q, -1, &st, NULL) != SQLITE_OK) rc = -1;
        sqlite3_free(q);
        if (!rc) {
            if (e[i].kind == UN_STR) sqlite3_bind_text(st, 1, e[i].str ? e[i].str : "", -1, SQLITE_TRANSIENT);
            else if (e[i].kind == UN_FLOAT) sqlite3_bind_double(st, 1, e[i].num);
            else sqlite3_bind_int64(st, 1, e[i].inum);
            sqlite3_bind_int64(st, 2, e[i].rowid);
            if (sqlite3_step(st) != SQLITE_DONE || sqlite3_changes(db) != 1) rc = -1;
        }
        if (st) sqlite3_finalize(st);
        if (rc) snprintf(err, err_sz, "%s couldn't be changed: %s", e[i].column, sqlite3_errmsg(db));
    }
    if (!rc) {
        sqlite3_int64 sz = 0;
        unsigned char *b = sqlite3_serialize(db, "main", &sz, 0);
        if (!b || sz <= 0) { rc = -1; snprintf(err, err_sz, "the database couldn't be written"); }
        else {
            *out = malloc((size_t)sz);
            if (*out) { memcpy(*out, b, (size_t)sz); *out_n = (size_t)sz; } else rc = -1;
        }
        sqlite3_free(b);
    }
    sqlite3_close(db);
    return rc;
}
