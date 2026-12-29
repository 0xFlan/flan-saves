/* SQLite saves for the universal editor: see uv_sql.c. */
#ifndef GARLIC_UV_SQL_H
#define GARLIC_UV_SQL_H

#include <stddef.h>
#include <stdint.h>

#include "uv_tree.h"

typedef struct {
    const char *table, *column;
    long long rowid;
    int kind;               /* UN_INT, UN_FLOAT, UN_STR */
    long long inum;
    double num;
    const char *str;
} uv_sql_edit;

int uv_read_sqlite(utree *t, const uint8_t *d, size_t n);
/* the database with the edits made, whole (*out malloc'ed); 0 ok, -1 (err says) */
int uv_sql_apply(const uint8_t *d, size_t n, const uv_sql_edit *e, size_t ne, uint8_t **out, size_t *out_n, char *err,
                 size_t err_sz);

#endif
