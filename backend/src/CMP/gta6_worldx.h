/* GTA VI World extras: radio.py (radio track unlocks, The Vault Radio) and newsapp.py (news articles read).
 * Port of Save Garage (GPL-3.0 with its NOTICE terms; see GTA6-NOTICE.txt). */
#ifndef GARLIC_GTA6_WORLDX_H
#define GARLIC_GTA6_WORLDX_H

#include <stddef.h>
#include <stdint.h>

#include "gta6_json.h"
#include "gta6_jsav.h"

/* radio.py: {"unlock": "music" | "all", "vault": true}; unlock 1 music, 2 all */
typedef struct { int unlock, vault; } g6_radio_t;
int g6_radio_parse(const uint8_t *t, size_t n, gj_span obj, g6_radio_t *out, char *err, size_t err_sz);
int g6_radio_apply(gjsav_t *j, const g6_radio_t *c, gj_buf *log, char *err, size_t err_sz);
int g6_radio_inspect(const gjsav_t *j, gj_buf *out);
/* newsapp.py: {"read": "all"} */
typedef struct { int read_all; } g6_news_t;
int g6_news_parse(const uint8_t *t, size_t n, gj_span obj, g6_news_t *out, char *err, size_t err_sz);
int g6_news_apply(gjsav_t *j, const g6_news_t *c, gj_buf *log, char *err, size_t err_sz);
int g6_news_inspect(const gjsav_t *j, gj_buf *out);

/* phonecontacts.py: {"restore": [ids], "add": [ids]} */
typedef struct { uint32_t restore[64], add[64]; size_t n_restore, n_add; } g6_contacts_t;
int g6_contacts_parse(const uint8_t *t, size_t n, gj_span obj, g6_contacts_t *out, char *err, size_t err_sz);
int g6_contacts_apply(gjsav_t *j, const g6_contacts_t *c, gj_buf *log, char *err, size_t err_sz);
int g6_contacts_inspect(const gjsav_t *j, gj_buf *out);
/* teleport.py: {"spot": id} (the map marker and custom positions need the ground grid: refused, not ported) */
typedef struct { int spot; } g6_teleport_t;
int g6_teleport_parse(const uint8_t *t, size_t n, gj_span obj, g6_teleport_t *out, char *err, size_t err_sz);
int g6_teleport_apply(gjsav_t *j, const g6_teleport_t *c, gj_buf *log, char *err, size_t err_sz);
int g6_teleport_inspect(const gjsav_t *j, gj_buf *out);

#endif
