/* GTA VI raw save browser (savebrowse.py): browse every section, change single numbers or true/false values in place.
 * Port of Save Garage (GPL-3.0 with its NOTICE terms; see GTA6-NOTICE.txt). */
#ifndef GARLIC_GTA6_RAW_H
#define GARLIC_GTA6_RAW_H

#include <stddef.h>
#include <stdint.h>

#include "gta6_json.h"
#include "gta6_jsav.h"

typedef struct {
    uint32_t sec;
    struct { int is_index; long long index; char key[64]; } path[32];
    int depth;
    char old[256];                  /* the value's raw text when it was read (savedit compares str(value)) */
    int nv_bool, b, nv_float, nv_bad, is_unsigned_big;
    long long i;
    unsigned long long u;
    double d;
} g6_raw_edit;
typedef struct { g6_raw_edit *e; size_t n; } g6_raw_t;

/* the 'raw' edit key: [{"section": hex, "path": [...], "value": old raw text, "newValue": number | bool}] */
int g6_raw_parse(const uint8_t *t, size_t n, gj_span obj, g6_raw_t *out, char *err, size_t err_sz);
void g6_raw_free(g6_raw_t *c);
int g6_raw_apply(gjsav_t *j, const g6_raw_t *c, gj_buf *log, char *err, size_t err_sz);
/* {"sections":[{hash,name,bytes,readOnly,risky}]} */
int g6_raw_sections(const gjsav_t *j, gj_buf *out);
/* one object or array of a section: {"section","total","offset","readOnly","risky","items":[{key,label,kind,count|raw,
 * readOnly,min,max}]}; path is a JSON array (keys and indexes), pn 0 for the section's root */
int g6_raw_node(const gjsav_t *j, uint32_t sec, const uint8_t *path, size_t pn, size_t offset, size_t limit, gj_buf *out,
                char *err, size_t err_sz);

#endif
