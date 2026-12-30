/* GTA VI inventory features: ammo refill, consumables (existing rows only) and money (gta6_money.h).
 *
 * Ammo and consumables: ported from Save Garage savedit.py / consumables.py. Money: port of Save Garage money.py (scan,
 * patch and everything they call: checking's own boxes and BuckMe tiers, extra 85,000 stacks, the bank repair, Family
 * Savings, cash, the property-storage stash, BuckMe pending and its ledger queue, the stats mirrors and the ledgers).
 * Copyright (C) 2026 CoreyLyu76 (gta6-save-editor) and NotHGM / Save Garage contributors, GNU GPL v3 with the
 * additional terms in its NOTICE; see GTA6-NOTICE.txt. */
#include "gta6_internal.h"
#include "gta6_money.h"

#include <errno.h>
#include <limits.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SEC_INV 0xd3f59a5eu
#define SEC_LEDGER 0x6296c122u

typedef struct {
    size_t rows;
    long long *guid, *parent, *item, *slot, *qty;
    gj_span *qtok;
    gj_span qty_content;
    long long *parents;
    size_t n_parents;
    size_t items_count;
} inv_t;

typedef struct {
    const uint8_t *t;
    size_t n;
    size_t sec_idx;
    int n_inv;
    inv_t inv[2];
} invs_t;

static int fail(char *err, size_t err_sz, const char *msg) {
    if (err && err_sz) snprintf(err, err_sz, "%s", msg);
    return -1;
}

static void invs_free(invs_t *iv) {
    if (!iv) return;
    for (int i = 0; i < 2; i++) {
        free(iv->inv[i].guid); free(iv->inv[i].parent); free(iv->inv[i].item);
        free(iv->inv[i].slot); free(iv->inv[i].qty); free(iv->inv[i].qtok);
        free(iv->inv[i].parents);
    }
    memset(iv, 0, sizeof(*iv));
}

static int parse_i64_spans(const uint8_t *t, size_t n, gj_span content, long long **out_vals,
                           gj_span **out_spans, size_t *count, char *err, size_t err_sz) {
    size_t c = 0, cap = 0, pos = content.s;
    long long *vals = NULL;
    gj_span *spans = NULL;
    gj_span tok;
    int r;
    while ((r = gj_next_token(t, n, &pos, content.e, &tok)) == 1) {
        long long v = 0;
        if (gj_i64(t, tok, &v) < 0) goto bad;
        if (c == cap) {
            cap = cap ? cap * 2 : 32;
            long long *pv = realloc(vals, cap * sizeof(*pv));
            if (!pv) goto oom;
            vals = pv;
            if (out_spans) {
                gj_span *ps = realloc(spans, cap * sizeof(*ps));
                if (!ps) goto oom;
                spans = ps;
            }
        }
        vals[c] = v;
        if (spans) spans[c] = tok;
        c++;
    }
    if (r < 0) goto bad;
    *out_vals = vals;
    if (out_spans) *out_spans = spans;
    *count = c;
    return 0;
oom:
    free(vals); free(spans);
    return fail(err, err_sz, "out of memory");
bad:
    free(vals); free(spans);
    return fail(err, err_sz, "inventory list is malformed");
}

static int load_i64_member(const uint8_t *t, size_t n, size_t obj, const char *key,
                           long long **out, size_t *count, gj_span *content_out,
                           gj_span **spans_out, char *err, size_t err_sz) {
    gj_span v;
    int r = gj_member(t, n, obj, key, &v);
    if (r != 0) return fail(err, err_sz, "inventory column is missing");
    gj_span c;
    if (gj_data_span(t, n, v.s, &c) < 0) return fail(err, err_sz, "inventory column is malformed");
    if (content_out) *content_out = c;
    return parse_i64_spans(t, n, c, out, spans_out, count, err, err_sz);
}

static int invs_parse(const uint8_t *t, size_t n, size_t sec_idx, invs_t *iv, char *err, size_t err_sz) {
    memset(iv, 0, sizeof(*iv));
    iv->t = t;
    iv->n = n;
    iv->sec_idx = sec_idx;
    gj_span payload;
    if (g6_payload_span(t, n, SEC_INV, &payload) < 0 || t[payload.s] != '{')
        return fail(err, err_sz, "GTA VI inventory section layout is not recognized");
    gj_span root;
    if (gj_member(t, n, payload.s, G6_INV_ROOT, &root) != 0)
        return fail(err, err_sz, "inventory root $0x789bdd41 is missing");
    gj_span rc;
    if (gj_data_span(t, n, root.s, &rc) < 0)
        return fail(err, err_sz, "inventory list is malformed");
    size_t pos = rc.s, idx = 0;
    gj_span tok;
    int r;
    while ((r = gj_next_token(t, n, &pos, rc.e, &tok)) == 1) {
        if (idx >= 2) { idx++; continue; }
        if (t[tok.s] != '{') { invs_free(iv); return fail(err, err_sz, "inventory entry is not an object"); }
        inv_t *v = &iv->inv[idx];
        gj_span mainv;
        if (gj_member(t, n, tok.s, G6_INV_MAIN, &mainv) != 0 || t[mainv.s] != '{') {
            invs_free(iv);
            return fail(err, err_sz, "inventory main list is missing");
        }
        size_t nb = 0, nq = 0, no = 0, ns = 0, nqt = 0;
        if (load_i64_member(t, n, mainv.s, G6_INV_GUID, &v->guid, &nb, NULL, NULL, err, err_sz) < 0 ||
            load_i64_member(t, n, mainv.s, G6_INV_PARENT, &v->parent, &nq, NULL, NULL, err, err_sz) < 0 ||
            load_i64_member(t, n, mainv.s, G6_INV_ITEM, &v->item, &no, NULL, NULL, err, err_sz) < 0 ||
            load_i64_member(t, n, mainv.s, G6_INV_SLOT, &v->slot, &ns, NULL, NULL, err, err_sz) < 0 ||
            load_i64_member(t, n, mainv.s, G6_INV_QTY, &v->qty, &nqt, &v->qty_content, &v->qtok, err, err_sz) < 0) {
            invs_free(iv);
            return -1;
        }
        if (nb != nq || nb != no || nb != ns || nb != nqt) {
            invs_free(iv);
            return fail(err, err_sz, "inventory main columns have different lengths");
        }
        v->rows = nb;
        size_t np = 0;
        if (load_i64_member(t, n, tok.s, G6_INV_PARENTS, &v->parents, &np, NULL, NULL, err, err_sz) < 0) {
            invs_free(iv);
            return -1;
        }
        v->n_parents = np;
        gj_span itemsv, itemsc;
        v->items_count = 0;
        int ri = gj_member(t, n, tok.s, G6_INV_ITEMS, &itemsv);
        if (ri == 0 && gj_data_span(t, n, itemsv.s, &itemsc) == 0) {
            size_t ip = itemsc.s;
            gj_span it;
            int ir;
            while ((ir = gj_next_token(t, n, &ip, itemsc.e, &it)) == 1) v->items_count++;
            if (ir < 0) { invs_free(iv); return fail(err, err_sz, "inventory Items list is malformed"); }
        }
        idx++;
    }
    if (r < 0) { invs_free(iv); return fail(err, err_sz, "inventory list is malformed"); }
    iv->n_inv = idx < 2 ? (int)idx : 2;
    return 0;
}

static int invs_replace(gjsav_t *j, size_t sec_idx, const uint8_t *t, size_t n, const gj_edits *ed,
                        char *err, size_t err_sz) {
    uint8_t *nt = NULL;
    size_t nl = 0;
    if (gj_edits_apply((gj_edits *)ed, t, n, &nt, &nl) < 0) return fail(err, err_sz, "inventory edit failed");
    int r = gjsav_replace(j, sec_idx, nt, nl, err, err_sz);
    free(nt);
    return r;
}

/* ---- ammo ---- */

static const g6_ammo_type_t *ammo_type(uint32_t hash) {
    for (size_t i = 0; i < G6_AMMO_TYPE_COUNT; i++)
        if (G6_AMMO_TYPES[i].hash == hash) return &G6_AMMO_TYPES[i];
    return NULL;
}

typedef struct { int inv; size_t idx; long long oldv, newv; } aedit_t;

int g6_ammo_apply(gjsav_t *j, int refill, const g6_change_t *changes, size_t n,
                  gj_buf *log, char *err, size_t err_sz) {
    const uint8_t *t = NULL;
    size_t tn = 0, sec_idx = 0;
    if (g6_section(j, SEC_INV, &t, &tn, &sec_idx, err, err_sz) < 0) return -1;
    invs_t iv;
    if (invs_parse(t, tn, sec_idx, &iv, err, err_sz) < 0) return -1;
    gj_edits ed;
    gj_edits_init(&ed);
    aedit_t *ae = NULL;
    size_t na = 0, acap = 0;

    if (refill) {
        for (int ii = 0; ii < iv.n_inv; ii++) {
            const inv_t *v = &iv.inv[ii];
            for (size_t r = 0; r < v->rows; r++) {
                if ((uint32_t)v->slot[r] != G6K_SLOTID_AMMO) continue;
                const g6_ammo_type_t *at = ammo_type((uint32_t)v->item[r]);
                if (!at) continue;
                long long target = at->full ? at->full : 9999;
                if (v->qty[r] == target) continue;
                if (gj_edits_addf(&ed, v->qtok[r].s, v->qtok[r].e, "%lld", target) < 0) goto oom;
                if (na == acap) {
                    acap = acap ? acap * 2 : 16;
                    aedit_t *p = realloc(ae, acap * sizeof(*p));
                    if (!p) goto oom;
                    ae = p;
                }
                ae[na++] = (aedit_t){ii, r, v->qty[r], target};
            }
        }
        if (ed.n == 0) {
            free(ae); gj_edits_free(&ed); invs_free(&iv);
            return 0;
        }
    } else {
        if (n == 0) { gj_edits_free(&ed); invs_free(&iv); return fail(err, err_sz, "ammo edit names no rows"); }
        for (size_t k = 0; k < n; k++) {
            if (changes[k].inv < 0 || changes[k].inv >= iv.n_inv) { free(ae); gj_edits_free(&ed); invs_free(&iv); return fail(err, err_sz, "stale_item: bad inventory index"); }
            const inv_t *v = &iv.inv[changes[k].inv];
            if (changes[k].idx < 0 || (size_t)changes[k].idx >= v->rows) { free(ae); gj_edits_free(&ed); invs_free(&iv); return fail(err, err_sz, "stale_item: bad ammo row index"); }
            size_t r = (size_t)changes[k].idx;
            if ((uint32_t)v->slot[r] != G6K_SLOTID_AMMO) { free(ae); gj_edits_free(&ed); invs_free(&iv); return fail(err, err_sz, "stale_item: not an ammo row"); }
            const g6_ammo_type_t *at = ammo_type((uint32_t)v->item[r]);
            if (!at) { free(ae); gj_edits_free(&ed); invs_free(&iv); return fail(err, err_sz, "stale_item: not an ammo item"); }
            long long maxv = at->full ? at->full : 9999;
            if (v->qty[r] != changes[k].oldv) { free(ae); gj_edits_free(&ed); invs_free(&iv); return fail(err, err_sz, "stale_item: ammo quantity changed"); }
            if (changes[k].newv < 1 || changes[k].newv > maxv) { free(ae); gj_edits_free(&ed); invs_free(&iv); return fail(err, err_sz, "out_of_range: ammo amount is outside 1..max"); }
            if (changes[k].newv == v->qty[r]) continue;
            for (size_t q = 0; q < na; q++)
                if (ae[q].inv == changes[k].inv && ae[q].idx == r) { free(ae); gj_edits_free(&ed); invs_free(&iv); return fail(err, err_sz, "bad_request: duplicate ammo row"); }
            if (gj_edits_addf(&ed, v->qtok[r].s, v->qtok[r].e, "%lld", changes[k].newv) < 0) goto oom;
            if (na == acap) {
                acap = acap ? acap * 2 : 16;
                aedit_t *p = realloc(ae, acap * sizeof(*p));
                if (!p) goto oom;
                ae = p;
            }
            ae[na++] = (aedit_t){changes[k].inv, r, v->qty[r], changes[k].newv};
        }
        if (ed.n == 0) { free(ae); gj_edits_free(&ed); invs_free(&iv); return 0; }
    }
    if (invs_replace(j, sec_idx, t, tn, &ed, err, err_sz) < 0) { free(ae); gj_edits_free(&ed); invs_free(&iv); return -1; }
    gj_edits_free(&ed);
    invs_free(&iv);
    /* Read back */
    if (g6_section(j, SEC_INV, &t, &tn, &sec_idx, err, err_sz) < 0) { free(ae); return -1; }
    invs_t v2;
    if (invs_parse(t, tn, sec_idx, &v2, err, err_sz) < 0) { free(ae); return -1; }
    for (size_t q = 0; q < na; q++) {
        if (ae[q].inv >= v2.n_inv || ae[q].idx >= v2.inv[ae[q].inv].rows ||
            v2.inv[ae[q].inv].qty[ae[q].idx] != ae[q].newv) {
            invs_free(&v2); free(ae);
            return fail(err, err_sz, "verify_failed: ammo read-back differs");
        }
    }
    invs_free(&v2);
    if (log) gj_buf_printf(log, "ammo: %zu rows set\n", na);
    free(ae);
    return 0;
oom:
    free(ae); gj_edits_free(&ed); invs_free(&iv);
    return fail(err, err_sz, "out of memory");
}

int g6_ammo_inspect(const gjsav_t *j, gj_buf *out, char *err, size_t err_sz) {
    const uint8_t *t = NULL;
    size_t tn = 0, sec_idx = 0;
    if (g6_section((gjsav_t *)j, SEC_INV, &t, &tn, &sec_idx, err, err_sz) < 0) return -1;
    invs_t iv;
    if (invs_parse(t, tn, sec_idx, &iv, err, err_sz) < 0) return -1;
    gj_buf_putc(out, '[');
    int first = 1;
    for (int ii = 0; ii < iv.n_inv; ii++) {
        const inv_t *v = &iv.inv[ii];
        for (size_t r = 0; r < v->rows; r++) {
            if ((uint32_t)v->slot[r] != G6K_SLOTID_AMMO) continue;
            const g6_ammo_type_t *at = ammo_type((uint32_t)v->item[r]);
            if (!at) continue;
            long long maxv = at->full ? at->full : 9999;
            if (!first) gj_buf_putc(out, ',');
            first = 0;
            gj_buf_printf(out, "{\"inv\":%d,\"idx\":%zu,\"type\":\"%s\",\"value\":%lld,\"full\":%lld,\"max\":%lld}",
                          ii, r, at->type, v->qty[r], (long long)(at->full ? at->full : 9999), maxv);
        }
    }
    gj_buf_putc(out, ']');
    invs_free(&iv);
    return 0;
}

/* ---- consumables ---- */

static const g6_consumable_t *cons_item(uint32_t hash) {
    for (size_t i = 0; i < G6_CONSUMABLE_COUNT; i++)
        if (G6_CONSUMABLES[i].hash == hash) return &G6_CONSUMABLES[i];
    return NULL;
}

int g6_cons_apply(gjsav_t *j, int all, const g6_change_t *changes, size_t n,
                  gj_buf *log, char *err, size_t err_sz) {
    const uint8_t *t = NULL;
    size_t tn = 0, sec_idx = 0;
    if (g6_section(j, SEC_INV, &t, &tn, &sec_idx, err, err_sz) < 0) return -1;
    invs_t iv;
    if (invs_parse(t, tn, sec_idx, &iv, err, err_sz) < 0) return -1;
    gj_edits ed;
    gj_edits_init(&ed);
    aedit_t *ae = NULL;
    size_t na = 0, acap = 0;

    if (all) {
        for (size_t ci = 0; ci < G6_CONSUMABLE_COUNT; ci++) {
            int found = 0;
            for (int ii = 0; ii < iv.n_inv && !found; ii++) {
                const inv_t *v = &iv.inv[ii];
                for (size_t r = 0; r < v->rows; r++) {
                    if ((uint32_t)v->slot[r] != G6K_SLOTID_POCKET) continue;
                    if ((uint32_t)v->item[r] != G6_CONSUMABLES[ci].hash) continue;
                    long long most = G6_CONSUMABLES[ci].most;
                    if (v->qty[r] < most) {
                        if (gj_edits_addf(&ed, v->qtok[r].s, v->qtok[r].e, "%lld", most) < 0) goto oom;
                        if (na == acap) {
                            acap = acap ? acap * 2 : 16;
                            aedit_t *p = realloc(ae, acap * sizeof(*p));
                            if (!p) goto oom;
                            ae = p;
                        }
                        ae[na++] = (aedit_t){ii, r, v->qty[r], most};
                    }
                    found = 1;
                    break;
                }
            }
        }
        if (ed.n == 0) {
            free(ae); gj_edits_free(&ed); invs_free(&iv);
            return 0;
        }
    } else {
        if (n == 0) { gj_edits_free(&ed); invs_free(&iv); return fail(err, err_sz, "consumables edit names no items"); }
        for (size_t k = 0; k < n; k++) {
            if (changes[k].inv < 0 || changes[k].inv >= iv.n_inv) { free(ae); gj_edits_free(&ed); invs_free(&iv); return fail(err, err_sz, "stale_item: bad inventory index"); }
            const inv_t *v = &iv.inv[changes[k].inv];
            if (changes[k].idx < 0 || (size_t)changes[k].idx >= v->rows) { free(ae); gj_edits_free(&ed); invs_free(&iv); return fail(err, err_sz, "stale_item: bad consumable row index"); }
            size_t r = (size_t)changes[k].idx;
            if ((uint32_t)v->slot[r] != G6K_SLOTID_POCKET) { free(ae); gj_edits_free(&ed); invs_free(&iv); return fail(err, err_sz, "stale_item: not a pocket consumable row"); }
            const g6_consumable_t *ct = cons_item((uint32_t)v->item[r]);
            if (!ct) { free(ae); gj_edits_free(&ed); invs_free(&iv); return fail(err, err_sz, "stale_item: not a known consumable"); }
            if (v->qty[r] != changes[k].oldv) { free(ae); gj_edits_free(&ed); invs_free(&iv); return fail(err, err_sz, "stale_item: consumable quantity changed"); }
            if (changes[k].newv <= 0) { free(ae); gj_edits_free(&ed); invs_free(&iv); return fail(err, err_sz, "bad_request: removing rows is not supported; use 1..max"); }
            if (changes[k].newv > ct->most) { free(ae); gj_edits_free(&ed); invs_free(&iv); return fail(err, err_sz, "out_of_range: consumable count is above the game maximum"); }
            if (changes[k].newv == v->qty[r]) continue;
            for (size_t q = 0; q < na; q++)
                if (ae[q].inv == changes[k].inv && ae[q].idx == r) { free(ae); gj_edits_free(&ed); invs_free(&iv); return fail(err, err_sz, "bad_request: duplicate consumable row"); }
            if (gj_edits_addf(&ed, v->qtok[r].s, v->qtok[r].e, "%lld", changes[k].newv) < 0) goto oom;
            if (na == acap) {
                acap = acap ? acap * 2 : 16;
                aedit_t *p = realloc(ae, acap * sizeof(*p));
                if (!p) goto oom;
                ae = p;
            }
            ae[na++] = (aedit_t){changes[k].inv, r, v->qty[r], changes[k].newv};
        }
        if (ed.n == 0) { free(ae); gj_edits_free(&ed); invs_free(&iv); return 0; }
    }
    if (invs_replace(j, sec_idx, t, tn, &ed, err, err_sz) < 0) { free(ae); gj_edits_free(&ed); invs_free(&iv); return -1; }
    gj_edits_free(&ed);
    invs_free(&iv);
    if (g6_section(j, SEC_INV, &t, &tn, &sec_idx, err, err_sz) < 0) { free(ae); return -1; }
    invs_t v2;
    if (invs_parse(t, tn, sec_idx, &v2, err, err_sz) < 0) { free(ae); return -1; }
    for (size_t q = 0; q < na; q++) {
        if (ae[q].inv >= v2.n_inv || ae[q].idx >= v2.inv[ae[q].inv].rows ||
            v2.inv[ae[q].inv].qty[ae[q].idx] != ae[q].newv) {
            invs_free(&v2); free(ae);
            return fail(err, err_sz, "verify_failed: consumable read-back differs");
        }
    }
    invs_free(&v2);
    if (log) gj_buf_printf(log, "consumables: %zu rows set (existing rows only)\n", na);
    free(ae);
    return 0;
oom:
    free(ae); gj_edits_free(&ed); invs_free(&iv);
    return fail(err, err_sz, "out of memory");
}

int g6_cons_inspect(const gjsav_t *j, gj_buf *out, char *err, size_t err_sz) {
    const uint8_t *t = NULL;
    size_t tn = 0, sec_idx = 0;
    if (g6_section((gjsav_t *)j, SEC_INV, &t, &tn, &sec_idx, err, err_sz) < 0) return -1;
    invs_t iv;
    if (invs_parse(t, tn, sec_idx, &iv, err, err_sz) < 0) return -1;
    gj_buf_putc(out, '[');
    int first = 1;
    for (int ii = 0; ii < iv.n_inv; ii++) {
        const inv_t *v = &iv.inv[ii];
        for (size_t r = 0; r < v->rows; r++) {
            if ((uint32_t)v->slot[r] != G6K_SLOTID_POCKET) continue;
            const g6_consumable_t *ct = cons_item((uint32_t)v->item[r]);
            if (!ct) continue;
            if (!first) gj_buf_putc(out, ',');
            first = 0;
            gj_buf_printf(out, "{\"inv\":%d,\"idx\":%zu,\"key\":\"%s\",\"value\":%lld,\"max\":%d}",
                          ii, r, ct->key, v->qty[r], ct->most);
        }
    }
    gj_buf_putc(out, ']');
    invs_free(&iv);
    return 0;
}


/* ==================================================================================================================
 * Money: port of Save Garage money.py (scan, patch and everything they call). See gta6_money.h.
 *
 * Save Garage edits a section's JSON text in place and reads the inventory back (json.loads) after every step; this
 * port does the same with its own copy of each section's text (mtxt_t) and a fresh parse (mview_read) after every
 * step, so rows, GUIDs, ParentGuids and Items entries come out in the same order with the same values. Text searches
 * (_main, _array_end, _qty_span, _stat_span, _ledger_set) are the same byte searches Save Garage makes.
 * ================================================================================================================== */

#define M_MONEY_CAT 0x7c407083LL          /* currency_cash */
#define M_BANKS_SLOT 0xc83ae766LL         /* slotid_banks */
#define M_BOX_SLOT 0x58dd14daLL           /* slotid_currency_cash_container */
#define M_CASH_SLOT 0xf8248dc6LL          /* slotid_currency_cash_20000 */
#define M_PENDING_ACCOUNT 0x72151ac3LL
#define M_PENDING_SLOT 0xce548cf5LL       /* slotid_currency */
#define M_PROPERTY_STORAGE 0xbad2e902LL   /* property_storage */
/* property_jason_safehouse_cash_storage: the one property_storage box the game treats as the bed stash (stat
 * moneyownednowstash counts only this box, PS5-confirmed, GitHub #619). The other nine boxes are per-sender mailboxes
 * (uncollected fence/payout cash) and other properties: read-only here, never written (writing into them moves cash
 * the player can never see, which eats it). */
#define M_SAFEHOUSE_BOX 0xf03af3b9LL
#define M_BANK_ROOT 0x33d93b8cLL          /* bank_checking */
#define M_SAVINGS_ROOT 0x3cc125deLL       /* bank_savings */
#define M_STACK_BOX 0x33894998LL
#define M_STACK_SLOT 0x81cc2559LL
#define M_STACK_MAX 85000LL
#define M_STACK_CAP 100LL
#define M_ITEM_LIMIT 4095LL
#define M_ITEM_RESERVE 300LL
#define M_ITEM_MAX 5492LL
#define M_ITEM_HEADROOM 300LL
#define M_CASH_MAX 20000LL
#define M_BANK_CEILING 999999999LL
#define M_PENDING_MAX 100LL
#define M_SEC_STAT 0x0635cbd9u

#define K_MAIN "$0xfc8f2620"
#define K_GUID "$0xb4bfeab1"
#define K_PARENT "$0xc5730137"
#define K_ITEM "$0xbe8e255c"
#define K_SLOT "$0x12ae4287"
#define K_QTY "$0xe3fead7a"
#define K_FLAG "$0x63b44f39"
#define K_ITEMS "$0xabb1e011"
#define K_PARENTS "$0xd558e4da"
#define K_INVS "$0x789bdd41"
#define K_CODE "$0x7a47cb05"
#define K_SCRIPT "$0x24d043f2"
#define K_STAT_NAMES "$0x50983a95"
#define L_PENDING "$0x92a8e532"
#define L_CHECKING "$0x1e1e8a08"
#define L_SAVINGS "$0xf4a14422"
#define K_ENTRY "$0x9d8e7980"
#define K_OWNER "$0x6d0bd92f"
#define K_DELTA "$0xa662d8be"
#define K_BALANCE "$0x818f6f6d"

static const char *const M_SUBLISTS[4] = {"$0x6ebbccb1", "$0xc500ddf4", "$0x9098d12e", "$0x1085013f"};
static const char *const M_MAIN_KEYS[6] = {K_GUID, K_PARENT, K_ITEM, K_SLOT, K_QTY, K_FLAG};

typedef struct { long long box, slot, cap; } mdef_t;
/* Checking's own boxes in the game's fill order, one per BuckMe tier. */
static const mdef_t CHECKING_DEF[4] = {
    {0x26457c8eLL, 0x006854cfLL, 15000}, {0x33894998LL, 0x81cc2559LL, 85000},
    {0x00fc0216LL, 0x9e5f7b71LL, 400000}, {0xdb44180cLL, 0x33aff5cfLL, 1500000},
};
/* Family Savings' boxes (the last three are BIG_BOXES). */
static const mdef_t SAVINGS_DEF[5] = {
    {0xcfefdcf1LL, 0x937a1270LL, 5000}, {0xb84a2da6LL, 0x788d0627LL, 95000},
    {0xa61b8949LL, 0xa4373f43LL, 400000}, {0x6ab81283LL, 0x8d339a67LL, 500000},
    {0x88e64edfLL, 0x3afc3978LL, 1000000},
};
static const char *const M_TIERS[4] = {"standard", "silver", "gold", "black"};
/* MONEY_STATS: cash, checking, combined, savings (joaat of the name, usual index); STASH_STAT. */
static const uint32_t M_STAT_NAME[4] = {0x6cd9e9f2u, 0xf910bc27u, 0xfac57990u, 0x76ec53b8u};
static const long long M_STAT_USUAL[4] = {265, 262, 274, 275};
#define M_STASH_NAME 0xb2b08393u
#define M_STASH_USUAL 266
enum { SB_CASH, SB_CHECKING, SB_COMBINED, SB_SAVINGS };

enum { MK_BANK, MK_SAVINGS, MK_PENDING, MK_STASH, MK_CASH, MK_OTHER };
static const char *const MK_NAME[6] = {"bank", "savings", "pending", "stash", "cash", "other"};

/* Error codes are Save Garage's; a Python KeyError / ValueError / IndexError / TypeError is savedit's bad_request. */
static int mfail(char *err, size_t err_sz, const char *code) { return fail(err, err_sz, code); }

/* ---- small vectors and the mutable section text ---- */

typedef struct { long long *v; size_t n, cap; } llv_t;

static int llv_push(llv_t *a, long long x) {
    if (a->n == a->cap) {
        size_t nc = a->cap ? a->cap * 2 : 16;
        long long *p = realloc(a->v, nc * sizeof(*p));
        if (!p) return -1;
        a->v = p;
        a->cap = nc;
    }
    a->v[a->n++] = x;
    return 0;
}
static void llv_free(llv_t *a) { free(a->v); memset(a, 0, sizeof(*a)); }
static int llv_has(const llv_t *a, long long x) {
    for (size_t i = 0; i < a->n; i++) if (a->v[i] == x) return 1;
    return 0;
}
static long long llv_index(const llv_t *a, long long x) {
    for (size_t i = 0; i < a->n; i++) if (a->v[i] == x) return (long long)i;
    return -1;
}

typedef struct { uint8_t *p; size_t n; int dirty; } mtxt_t;

static int mt_init(mtxt_t *m, const uint8_t *t, size_t n) {
    m->p = malloc(n ? n : 1);
    if (!m->p) return -1;
    memcpy(m->p, t, n);
    m->n = n;
    m->dirty = 0;
    return 0;
}
static void mt_free(mtxt_t *m) { free(m->p); memset(m, 0, sizeof(*m)); }

static int mt_splice(mtxt_t *m, size_t s, size_t e, const void *rep, size_t len) {
    if (s > e || e > m->n) return -1;
    size_t nn = m->n - (e - s) + len;
    if (nn > m->n) {
        uint8_t *p = realloc(m->p, nn);
        if (!p) return -1;
        m->p = p;
    }
    memmove(m->p + s + len, m->p + e, m->n - e);
    if (len) memcpy(m->p + s, rep, len);
    m->n = nn;
    m->dirty = 1;
    return 0;
}

#define M_NPOS ((size_t)-1)

/* bytes.find(pat, from) */
static size_t mfind(const uint8_t *t, size_t n, const char *pat, size_t plen, size_t from) {
    if (plen == 0) return from <= n ? from : M_NPOS;
    if (plen > n) return M_NPOS;
    for (size_t i = from; i + plen <= n; i++) {
        const uint8_t *q = memchr(t + i, (unsigned char)pat[0], n - plen + 1 - i);
        if (!q) return M_NPOS;
        i = (size_t)(q - t);
        if (memcmp(q, pat, plen) == 0) return i;
    }
    return M_NPOS;
}
static size_t mfinds(const uint8_t *t, size_t n, const char *pat, size_t from) { return mfind(t, n, pat, strlen(pat), from); }

/* bytes.rfind(pat, from, to): the last match lying wholly inside [from, to). */
static size_t mrfind(const uint8_t *t, const char *pat, size_t plen, size_t from, size_t to) {
    if (to < from || to - from < plen) return M_NPOS;
    for (size_t i = to - plen + 1; i-- > from;)
        if (memcmp(t + i, pat, plen) == 0) return i;
    return M_NPOS;
}

/* ---- the request ---- */

static void mnum_read(const uint8_t *t, size_t n, size_t obj, const char *key, g6_money_num_t *out) {
    memset(out, 0, sizeof(*out));
    gj_span v;
    if (gj_member(t, n, obj, key, &v) != 0) return;
    out->t = 4;
    if (gj_tok_raw_eq(t, v, "true")) { out->t = 3; out->i = 1; return; }
    if (gj_tok_raw_eq(t, v, "false")) { out->t = 3; out->i = 0; return; }
    size_t len = v.e - v.s;
    if (len == 0 || len >= 64) {
        if (len >= 64 && (t[v.s] == '-' || (t[v.s] >= '0' && t[v.s] <= '9'))) { out->t = 2; out->d = (t[v.s] == '-') ? -1e300 : 1e300; }
        return;
    }
    char buf[64];
    memcpy(buf, t + v.s, len);
    buf[len] = 0;
    if (!(buf[0] == '-' || (buf[0] >= '0' && buf[0] <= '9'))) return;
    int is_int = 1;
    for (size_t i = 0; i < len; i++) if (buf[i] == '.' || buf[i] == 'e' || buf[i] == 'E') is_int = 0;
    char *end = NULL;
    if (is_int) {
        errno = 0;
        long long x = strtoll(buf, &end, 10);
        if (end && *end == 0 && errno == 0) { out->t = 1; out->i = x; return; }
    }
    double d = strtod(buf, &end);
    if (end && *end == 0) { out->t = 2; out->d = d; }
}

/* Python's int == value (an int, float or bool equals; anything else does not). */
static int mnum_eq(const g6_money_num_t *a, long long x) {
    if (a->t == 1 || a->t == 3) return a->i == x;
    if (a->t == 2) return a->d == (double)x;
    return 0;
}

int g6_money_parse(const uint8_t *t, size_t n, gj_span arr, g6_money_choice_t *out, char *err, size_t err_sz) {
    memset(out, 0, sizeof(*out));
    out->item_start[0] = out->item_start[1] = -1;
    if (arr.s >= n || t[arr.s] != '[') return mfail(err, err_sz, "bad_request: money edit is not a list");
    gj_span c;
    if (gj_data_span(t, n, arr.s, &c) < 0) return mfail(err, err_sz, "bad_request: money edit is malformed");
    size_t pos = c.s, cap = 0;
    gj_span tok;
    int r;
    while ((r = gj_next_token(t, n, &pos, c.e, &tok)) == 1) {
        g6_money_change_t ch;
        memset(&ch, 0, sizeof(ch));
        if (t[tok.s] != '{') {
            ch.not_object = 1;
        } else {
            gj_span sv;
            ch.src_ok = gj_member(t, n, tok.s, "src", &sv) != 0 || gj_tok_streq(t, sv, "inv");
            mnum_read(t, n, tok.s, "inv", &ch.inv);
            mnum_read(t, n, tok.s, "idx", &ch.idx);
            mnum_read(t, n, tok.s, "value", &ch.value);
            mnum_read(t, n, tok.s, "newValue", &ch.new_value);
            const char *bk[2] = {"stacks", "repair"};
            int *bv[2] = {&ch.stacks, &ch.repair};
            for (int k = 0; k < 2; k++) {
                gj_span b;
                if (gj_member(t, n, tok.s, bk[k], &b) != 0) *bv[k] = 0;
                else if (gj_tok_raw_eq(t, b, "true")) *bv[k] = 1;
                else if (gj_tok_raw_eq(t, b, "false")) *bv[k] = 0;
                else *bv[k] = -1;
            }
            ch.tier = -1;                               /* ch.get('tier'): missing or null is None */
            gj_span tv;
            if (gj_member(t, n, tok.s, "tier", &tv) == 0 && !gj_tok_raw_eq(t, tv, "null")) {
                ch.tier = -2;
                for (int k = 0; k < 4; k++) if (gj_tok_streq(t, tv, M_TIERS[k])) ch.tier = k;
            }
        }
        if (out->n == cap) {
            cap = cap ? cap * 2 : 8;
            g6_money_change_t *p = realloc(out->v, cap * sizeof(*p));
            if (!p) { g6_money_free(out); return mfail(err, err_sz, "out of memory"); }
            out->v = p;
        }
        out->v[out->n++] = ch;
    }
    if (r < 0) { g6_money_free(out); return mfail(err, err_sz, "bad_request: money edit is malformed"); }
    return 0;
}

void g6_money_free(g6_money_choice_t *c) {
    if (!c) return;
    free(c->v);
    c->v = NULL;
    c->n = 0;
}

/* ---- reading an inventory (money._inventory) ---- */

typedef struct {
    llv_t guid, parent, item, slot, qty, parents;
    long long *used;        /* sorted, unique: main Guids, ParentGuids and the sublists' Guids */
    size_t n_used, cap_used;
    size_t items_n;
} mview_t;

static void mview_free(mview_t *v) {
    llv_free(&v->guid); llv_free(&v->parent); llv_free(&v->item); llv_free(&v->slot); llv_free(&v->qty);
    llv_free(&v->parents);
    free(v->used);
    memset(v, 0, sizeof(*v));
}

/* _data(x): a typed {"$data":[...]} or a plain list, [] when missing / null / without $data. 0 ok, -1 not a list. */
static int mread_list(const uint8_t *t, size_t n, size_t obj, const char *key, llv_t *out, size_t *count) {
    gj_span v;
    int r = gj_member(t, n, obj, key, &v);
    if (r < 0) return -1;
    if (r == 1 || gj_tok_raw_eq(t, v, "null")) return 0;
    gj_span c;
    int d = gj_data_span(t, n, v.s, &c);
    if (d < 0) return -1;
    if (d == 1) return 0;
    size_t pos = c.s;
    gj_span tok;
    while ((r = gj_next_token(t, n, &pos, c.e, &tok)) == 1) {
        if (count) { (*count)++; continue; }
        long long x;
        if (gj_i64(t, tok, &x) < 0) return -1;
        if (llv_push(out, x) < 0) return -1;
    }
    return r < 0 ? -1 : 0;
}

static int cmp_ll_m(const void *a, const void *b) {
    long long x = *(const long long *)a, y = *(const long long *)b;
    return x < y ? -1 : x > y;
}

static int used_has_m(const mview_t *v, long long x) {
    size_t lo = 0, hi = v->n_used;
    while (lo < hi) {
        size_t mid = (lo + hi) / 2;
        if (v->used[mid] < x) lo = mid + 1;
        else hi = mid;
    }
    return lo < v->n_used && v->used[lo] == x;
}

static int used_add_m(mview_t *v, long long x) {
    size_t lo = 0, hi = v->n_used;
    while (lo < hi) {
        size_t mid = (lo + hi) / 2;
        if (v->used[mid] < x) lo = mid + 1;
        else hi = mid;
    }
    if (lo < v->n_used && v->used[lo] == x) return 0;
    if (v->n_used == v->cap_used) {
        size_t nc = v->cap_used ? v->cap_used * 2 : 64;
        long long *p = realloc(v->used, nc * sizeof(*p));
        if (!p) return -1;
        v->used = p;
        v->cap_used = nc;
    }
    memmove(v->used + lo + 1, v->used + lo, (v->n_used - lo) * sizeof(*v->used));
    v->used[lo] = x;
    v->n_used++;
    return 0;
}

/* The inventories array of an inventory section text. */
static int minvs_span(const uint8_t *t, size_t n, gj_span *arr) {
    gj_span a, b;
    if (n == 0 || t[0] != '{') return -1;
    if (gj_member(t, n, 0, K_CODE, &a) != 0 || t[a.s] != '{') return -1;
    if (gj_member(t, n, a.s, "$0xd3f59a5e", &b) != 0 || t[b.s] != '{') return -1;
    if (gj_member(t, n, b.s, K_INVS, arr) != 0 || t[arr->s] != '[') return -1;
    return 0;
}

static int mview_read(const uint8_t *t, size_t n, int nth, mview_t *v, char *err, size_t err_sz) {
    memset(v, 0, sizeof(*v));
    gj_span arr, inv;
    if (minvs_span(t, n, &arr) < 0) return mfail(err, err_sz, "bad_request: inventory section is not readable");
    if (gj_array_n(t, n, arr.s, (size_t)nth, &inv) != 0 || t[inv.s] != '{')
        return mfail(err, err_sz, "bad_request: inventory is missing");
    gj_span mainv;
    int rm = gj_member(t, n, inv.s, K_MAIN, &mainv);
    if (rm < 0) goto bad;
    if (rm == 0 && t[mainv.s] == '{') {
        if (mread_list(t, n, mainv.s, K_GUID, &v->guid, NULL) < 0 || mread_list(t, n, mainv.s, K_PARENT, &v->parent, NULL) < 0 ||
            mread_list(t, n, mainv.s, K_ITEM, &v->item, NULL) < 0 || mread_list(t, n, mainv.s, K_SLOT, &v->slot, NULL) < 0 ||
            mread_list(t, n, mainv.s, K_QTY, &v->qty, NULL) < 0)
            goto bad;
    } else if (rm == 0 && !gj_tok_raw_eq(t, mainv, "null")) {
        goto bad;
    }
    if (mread_list(t, n, inv.s, K_PARENTS, &v->parents, NULL) < 0) goto bad;
    size_t cnt = 0;
    if (mread_list(t, n, inv.s, K_ITEMS, NULL, &cnt) < 0) goto bad;
    v->items_n = cnt;
    /* the columns must line up for the row reads below (Python would raise IndexError) */
    size_t rows = v->guid.n;
    if (v->parent.n < rows || v->item.n < rows || v->slot.n < rows || v->qty.n < rows) goto bad;
    llv_t all;
    memset(&all, 0, sizeof(all));
    for (size_t i = 0; i < v->guid.n; i++) if (llv_push(&all, v->guid.v[i]) < 0) { llv_free(&all); goto oom; }
    for (size_t i = 0; i < v->parents.n; i++) if (llv_push(&all, v->parents.v[i]) < 0) { llv_free(&all); goto oom; }
    for (int k = 0; k < 4; k++) {
        gj_span sub;
        int rs = gj_member(t, n, inv.s, M_SUBLISTS[k], &sub);
        if (rs < 0) { llv_free(&all); goto bad; }
        if (rs == 0 && t[sub.s] == '{') {
            if (mread_list(t, n, sub.s, K_GUID, &all, NULL) < 0) { llv_free(&all); goto bad; }
        }
    }
    if (all.n) qsort(all.v, all.n, sizeof(*all.v), cmp_ll_m);
    size_t w = 0;
    for (size_t i = 0; i < all.n; i++) if (!w || all.v[w - 1] != all.v[i]) all.v[w++] = all.v[i];
    v->used = all.v;
    v->n_used = w;
    v->cap_used = all.cap;
    return 0;
oom:
    mview_free(v);
    return mfail(err, err_sz, "out of memory");
bad:
    mview_free(v);
    return mfail(err, err_sz, "bad_request: inventory is not readable");
}

static int minv_count(const uint8_t *t, size_t n, size_t *count) {
    gj_span arr;
    if (minvs_span(t, n, &arr) < 0) return -1;
    return gj_array_len(t, n, arr.s, count) == 0 ? 0 : -1;
}

/* _children: rows of the items under row `row`. */
static int mchildren(const mview_t *v, size_t row, llv_t *out) {
    out->n = 0;
    long long p = llv_index(&v->parents, v->guid.v[row]);
    if (p < 0) return 0;
    for (size_t r = 0; r < v->guid.n; r++)
        if (v->parent.v[r] == p && r != row && llv_push(out, (long long)r) < 0) return -1;
    return 0;
}

static long long mfirst_item(const mview_t *v, long long item) { return llv_index(&v->item, item); }

/* ---- money boxes (_account, _stash, _pending) ---- */

typedef struct {
    long long box;
    size_t box_row;
    long long money_row;    /* first money row, -1 = None */
    llv_t rows;             /* every money row */
    long long qty, first;
    int has_cap;
    long long cap;
    int foreign;
} mbox_t;
typedef struct { mbox_t *b; size_t n; int present; } mboxes_t;

static void mboxes_free(mboxes_t *b) {
    for (size_t i = 0; i < b->n; i++) llv_free(&b->b[i].rows);
    free(b->b);
    memset(b, 0, sizeof(*b));
}

static int mdef_cap(const mdef_t *d, int nd, long long box, long long *cap) {
    for (int i = 0; i < nd; i++) if (d[i].box == box) { *cap = d[i].cap; return 1; }
    return 0;
}

/* _stash_rows: every currency_cash row under every property_storage box (the safehouse box, the mailboxes and the other
 * properties). The scan keeps all of them out of the editable 'other' money list. */
static int mstash_rows(const mview_t *v, llv_t *seen) {
    long long root = mfirst_item(v, M_PROPERTY_STORAGE);
    if (root < 0) return 0;
    llv_t ch, sub;
    memset(&ch, 0, sizeof(ch));
    memset(&sub, 0, sizeof(sub));
    int rc = mchildren(v, (size_t)root, &ch);
    for (size_t i = 0; rc == 0 && i < ch.n; i++) {
        size_t r = (size_t)ch.v[i];
        if (v->slot.v[r] != M_BOX_SLOT) continue;
        if (mchildren(v, r, &sub) < 0) { rc = -1; break; }
        for (size_t q = 0; q < sub.n; q++)
            if (v->item.v[sub.v[q]] == M_MONEY_CAT && llv_push(seen, sub.v[q]) < 0) { rc = -1; break; }
    }
    llv_free(&ch);
    llv_free(&sub);
    return rc;
}

/* kind: MK_BANK, MK_SAVINGS or MK_STASH (the safehouse box only). */
static int mcollect(const mview_t *v, int kind, mboxes_t *out) {
    memset(out, 0, sizeof(*out));
    long long root_item = kind == MK_BANK ? M_BANK_ROOT : kind == MK_SAVINGS ? M_SAVINGS_ROOT : M_PROPERTY_STORAGE;
    long long root = mfirst_item(v, root_item);
    if (root < 0) return 0;
    out->present = 1;
    llv_t ch, sub;
    memset(&ch, 0, sizeof(ch));
    memset(&sub, 0, sizeof(sub));
    if (mchildren(v, (size_t)root, &ch) < 0) goto oom;
    for (size_t i = 0; i < ch.n; i++) {
        size_t r = (size_t)ch.v[i];
        if (v->slot.v[r] != M_BOX_SLOT) continue;
        if (kind == MK_STASH && v->item.v[r] != M_SAFEHOUSE_BOX) continue;     /* _safehouse_box: the bed stash only */
        mbox_t b;
        memset(&b, 0, sizeof(b));
        b.box = v->item.v[r];
        b.box_row = r;
        b.money_row = -1;
        if (mchildren(v, r, &sub) < 0) goto oom;
        for (size_t q = 0; q < sub.n; q++) {
            long long c = sub.v[q];
            if (v->item.v[c] != M_MONEY_CAT) continue;
            if (llv_push(&b.rows, c) < 0) { llv_free(&b.rows); goto oom; }
            b.qty += v->qty.v[c];
        }
        if (b.rows.n) { b.money_row = b.rows.v[0]; b.first = v->qty.v[b.money_row]; }
        if (kind == MK_BANK) {
            b.has_cap = mdef_cap(CHECKING_DEF, 4, b.box, &b.cap);
            long long dummy;
            b.foreign = mdef_cap(SAVINGS_DEF, 5, b.box, &dummy);
        } else if (kind == MK_SAVINGS) {
            b.has_cap = mdef_cap(SAVINGS_DEF, 5, b.box, &b.cap);
        } else {
            b.has_cap = 1;
            b.cap = b.first > M_CASH_MAX ? b.first : M_CASH_MAX;
        }
        mbox_t *p = realloc(out->b, (out->n + 1) * sizeof(*p));
        if (!p) { llv_free(&b.rows); goto oom; }
        out->b = p;
        out->b[out->n++] = b;
        if (kind == MK_STASH) break;                    /* the first safehouse box */
    }
    llv_free(&ch);
    llv_free(&sub);
    if (kind == MK_STASH && out->n == 0) out->present = 0;      /* None without that box */
    return 0;
oom:
    llv_free(&ch);
    llv_free(&sub);
    mboxes_free(out);
    return -1;
}

static mbox_t *mbox_find(mboxes_t *b, long long box) {
    for (size_t i = 0; i < b->n; i++) if (b->b[i].box == box) return &b->b[i];
    return NULL;
}

typedef struct { int present; size_t root_row; llv_t rows; long long money_row, qty; } mpend_t;

static int mpending(const mview_t *v, mpend_t *out) {
    memset(out, 0, sizeof(*out));
    out->money_row = -1;
    for (size_t r = 0; r < v->guid.n; r++) {
        if (v->item.v[r] == M_PENDING_ACCOUNT && v->slot.v[r] == M_BANKS_SLOT) {
            out->present = 1;
            out->root_row = r;
            break;
        }
    }
    if (!out->present) return 0;
    llv_t ch;
    memset(&ch, 0, sizeof(ch));
    if (mchildren(v, out->root_row, &ch) < 0) return -1;
    for (size_t i = 0; i < ch.n; i++) {
        long long c = ch.v[i];
        if (v->item.v[c] != M_MONEY_CAT) continue;
        if (llv_push(&out->rows, c) < 0) { llv_free(&ch); return -1; }
        out->qty += v->qty.v[c];
    }
    llv_free(&ch);
    if (out->rows.n) out->money_row = out->rows.v[0];
    return 0;
}

/* _checking_caps: {box: capacity} of checking's own boxes the save has (have[k] for CHECKING_DEF[k]). */
static void mcheck_caps(const mboxes_t *b, int have[4], long long caps[4]) {
    for (int k = 0; k < 4; k++) {
        have[k] = 0;
        caps[k] = CHECKING_DEF[k].cap;
        for (size_t i = 0; i < b->n; i++) {
            if (b->b[i].box != CHECKING_DEF[k].box) continue;
            have[k] = 1;
            /* an amount past BANK_CEILING says nothing about a box's size (it raised the limit with it) */
            if (b->b[i].first <= M_BANK_CEILING && b->b[i].first > caps[k]) caps[k] = b->b[i].first;
        }
    }
}

static long long mown_limit(const mboxes_t *b) {
    int have[4];
    long long caps[4], s = 0;
    mcheck_caps(b, have, caps);
    for (int k = 0; k < 4; k++) if (have[k]) s += caps[k];
    long long other = 0;
    for (size_t i = 0; i < b->n; i++) if (!b->b[i].has_cap && !b->b[i].foreign) other += b->b[i].qty;
    return s + (other <= M_BANK_CEILING ? other : 0);       /* as _checking_caps */
}

static long long mstack_count(const mboxes_t *b) {
    for (size_t i = 0; i < b->n; i++)
        if (b->b[i].box == M_STACK_BOX) return b->b[i].rows.n ? (long long)b->b[i].rows.n - 1 : 0;
    return 0;
}

static long long mbox_limit(const mboxes_t *b) { return mown_limit(b) + M_STACK_MAX * mstack_count(b); }

/* _new_stacks: -1 = None (no 85,000 box). */
static long long mnew_stacks(const mboxes_t *b, long long items_n) {
    int any = 0;
    for (size_t i = 0; i < b->n; i++) if (b->b[i].box == M_STACK_BOX) any = 1;
    if (!any) return -1;
    int have[4];
    long long caps[4], need = 0;
    mcheck_caps(b, have, caps);
    for (int k = 0; k < 4; k++) {
        if (!have[k]) continue;
        for (size_t i = 0; i < b->n; i++)
            if (b->b[i].box == CHECKING_DEF[k].box && b->b[i].money_row < 0) need++;
    }
    long long r = M_ITEM_LIMIT - M_ITEM_RESERVE - items_n - need;
    return r > 0 ? r : 0;
}

static long long mlimit(int kind, const mboxes_t *b, long long items_n) {
    if (kind == MK_BANK) {
        long long have = mstack_count(b);
        long long lim = mown_limit(b) + M_STACK_MAX * (have < M_STACK_CAP ? have : M_STACK_CAP);
        long long n = mnew_stacks(b, items_n);
        if (n > 0) {
            long long room = M_STACK_CAP - have > 0 ? M_STACK_CAP - have : 0;
            if (room < n) n = room;
            long long x = lim + M_STACK_MAX * n;
            if (x > M_BANK_CEILING) x = M_BANK_CEILING;
            lim = x > lim ? x : lim;
        }
        return lim;
    }
    long long s = 0;
    for (int k = 0; k < 5; k++) s += SAVINGS_DEF[k].cap;
    for (size_t i = 0; i < b->n; i++) if (!b->b[i].has_cap) s += b->b[i].qty;
    return s;
}

/* _tier_missing: checking's own boxes up to and including `tier` that the save does not have (k indexes into
 * CHECKING_DEF); returns how many. */
static int mtier_missing(const mboxes_t *b, int tier, int miss[4]) {
    int n = 0;
    for (int k = 0; k <= tier; k++) {
        int have = 0;
        for (size_t i = 0; i < b->n; i++) if (b->b[i].box == CHECKING_DEF[k].box) have = 1;
        if (!have) miss[n++] = k;
    }
    return n;
}

/* _tiers: the BuckMe tiers above the save's own. tier_of[i] / tier_max[i] for the n returned; 0 when it is at the top,
 * has none of the boxes, or lacks one below its own. */
static int mtiers(const mboxes_t *b, int tier_of[3], long long tier_max[3]) {
    int have = 0, any_gap = 0, seen_gap = 0;
    for (int k = 0; k < 4; k++) {
        int h = 0;
        for (size_t i = 0; i < b->n; i++) if (b->b[i].box == CHECKING_DEF[k].box) h = 1;
        if (h) { have++; if (seen_gap) any_gap = 1; }
        else seen_gap = 1;
    }
    if (!have || any_gap) return 0;
    int n = 0;
    long long own = mown_limit(b);
    for (int t = have; t < 4; t++) {
        int miss[4];
        int nm = mtier_missing(b, t, miss);
        long long mx = own;
        for (int q = 0; q < nm; q++) mx += CHECKING_DEF[miss[q]].cap;
        tier_of[n] = t;
        tier_max[n] = mx;
        n++;
    }
    return n;
}

/* ---- scan ---- */

typedef struct {
    int inv;
    long long idx, type;
    int kind;
    long long value;
    int has_max;
    long long max;
    int has_empty, empty, experimental;
    /* bank */
    long long max_stacks, spendable, stuck, box_max, stacks, extra_rows, foreign_boxes, extra_limit;
    int tier;
    int ntiers, tier_of[3];
    long long tier_max[3], outside;
    /* pending */
    long long chunk, entries;
} mitem_t;

typedef struct {
    mitem_t *items;
    size_t n;
    llv_t stats, ids, chars;
    int has_base[4];
    long long base[4];
    int has_stash_base;
    long long stash_base;
    int has_cash[2];
    long long cash[2];
    int has_ledger_last;
    long long ll_entry, ll_amount, ll_balance, ll_owner;
    int has_savings;
    long long sv_entry, sv_amount, sv_balance;
    int has_pending_ledger;
    long long pl_active_n, pl_active_sum, pl_total, pl_max_entry, pl_owner;
    int n_inv;
    int *has_pend_qty;
    long long *pend_qty;
} minfo_t;

static void minfo_free(minfo_t *m) {
    free(m->items);
    llv_free(&m->stats); llv_free(&m->ids); llv_free(&m->chars);
    free(m->has_pend_qty);
    free(m->pend_qty);
    memset(m, 0, sizeof(*m));
}

static int mitem_add(minfo_t *m, const mitem_t *it) {
    mitem_t *p = realloc(m->items, (m->n + 1) * sizeof(*p));
    if (!p) return -1;
    m->items = p;
    m->items[m->n++] = *it;
    return 0;
}

/* One ledger entry's numbers: 0 when it is an object with all four keys as integers. */
typedef struct { int obj; int has_entry, has_owner, has_delta, has_balance; long long entry, owner, delta, balance; int ints; } mentry_t;

static void mentry_read(const uint8_t *t, size_t n, gj_span e, mentry_t *o) {
    memset(o, 0, sizeof(*o));
    if (t[e.s] != '{') return;
    o->obj = 1;
    o->ints = 1;
    const char *keys[4] = {K_ENTRY, K_OWNER, K_DELTA, K_BALANCE};
    int *has[4] = {&o->has_entry, &o->has_owner, &o->has_delta, &o->has_balance};
    long long *val[4] = {&o->entry, &o->owner, &o->delta, &o->balance};
    for (int k = 0; k < 4; k++) {
        gj_span v;
        if (gj_member(t, n, e.s, keys[k], &v) != 0) continue;
        *has[k] = 1;
        if (gj_i64(t, v, val[k]) < 0) o->ints = 0;
    }
}
/* _is_pending_active / _is_pending_placeholder */
static int mentry_active(const mentry_t *x) {
    return x->obj && x->has_delta && x->delta > 0 && x->has_balance && x->balance == -1;
}
static int mentry_placeholder(const mentry_t *x) {
    return x->obj && (!x->has_entry || x->entry == 0) && (!x->has_delta || x->delta == 0) &&
           (!x->has_balance || x->balance == 0);
}

/* The ledger book: ScriptBankLedger's {"$0x45a134ec": {...}} object in the ledger section text. */
static int mbook_span(const uint8_t *t, size_t n, gj_span *book) {
    gj_span a, b;
    if (n == 0 || t[0] != '{') return -1;
    if (gj_member(t, n, 0, K_SCRIPT, &a) != 0 || t[a.s] != '{') return -1;
    if (gj_member(t, n, a.s, "$0x6296c122", &b) != 0 || t[b.s] != '{') return -1;
    if (gj_member(t, n, b.s, "$0x45a134ec", book) != 0) return -1;
    return 0;
}

static void mscan_ledger(const uint8_t *t, size_t n, minfo_t *m) {
    gj_span book;
    if (!t || mbook_span(t, n, &book) < 0 || t[book.s] != '{') return;
    gj_span lst, tok;
    size_t pos;
    int r;
    /* checking: the newest entry of either protagonist (the first of the largest entry id, as max() takes) */
    if (gj_member(t, n, book.s, L_CHECKING, &lst) == 0 && t[lst.s] == '[') {
        int ok = 1, any = 0;
        mentry_t best;
        memset(&best, 0, sizeof(best));
        pos = lst.s + 1;
        gj_span c;
        if (gj_data_span(t, n, lst.s, &c) == 0) {
            pos = c.s;
            while ((r = gj_next_token(t, n, &pos, c.e, &tok)) == 1) {
                mentry_t x;
                mentry_read(t, n, tok, &x);
                if (!x.obj || !x.ints || !x.has_entry || !x.has_owner || !x.has_delta || !x.has_balance) { ok = 0; break; }
                if (x.owner != 0xc0000002LL && x.owner != 0xc0000003LL) continue;
                if (!any || x.entry > best.entry) { best = x; any = 1; }
            }
            if (r < 0) ok = 0;
        } else ok = 0;
        if (ok && any) {
            m->has_ledger_last = 1;
            m->ll_entry = best.entry; m->ll_amount = best.delta; m->ll_balance = best.balance; m->ll_owner = best.owner;
        }
    }
    /* savings: the last entry */
    if (gj_member(t, n, book.s, L_SAVINGS, &lst) == 0 && t[lst.s] == '[') {
        gj_span c, last = {0, 0};
        int any = 0;
        if (gj_data_span(t, n, lst.s, &c) == 0) {
            pos = c.s;
            while ((r = gj_next_token(t, n, &pos, c.e, &tok)) == 1) { last = tok; any = 1; }
            if (r == 0 && any) {
                mentry_t x;
                mentry_read(t, n, last, &x);
                if (x.obj && x.ints && x.has_entry && x.has_delta && x.has_balance) {
                    m->has_savings = 1;
                    m->sv_entry = x.entry; m->sv_amount = x.delta; m->sv_balance = x.balance;
                }
            }
        }
    }
    /* pending queue */
    if (gj_member(t, n, book.s, L_PENDING, &lst) == 0 && t[lst.s] == '[') {
        gj_span c;
        if (gj_data_span(t, n, lst.s, &c) != 0) return;
        m->has_pending_ledger = 1;
        pos = c.s;
        while ((r = gj_next_token(t, n, &pos, c.e, &tok)) == 1) {
            mentry_t x;
            mentry_read(t, n, tok, &x);
            m->pl_total++;
            if (mentry_active(&x)) { m->pl_active_n++; m->pl_active_sum += x.delta; }
        }
        long long mx = 0;
        const char *lists[3] = {L_PENDING, L_CHECKING, L_SAVINGS};
        for (int k = 0; k < 3; k++) {
            gj_span l2, c2;
            if (gj_member(t, n, book.s, lists[k], &l2) != 0 || t[l2.s] != '[') continue;
            if (gj_data_span(t, n, l2.s, &c2) != 0) continue;
            size_t p2 = c2.s;
            while (gj_next_token(t, n, &p2, c2.e, &tok) == 1) {
                mentry_t x;
                mentry_read(t, n, tok, &x);
                if (!x.obj) continue;
                long long e = x.has_entry ? x.entry : 0;
                if (e > mx) mx = e;
            }
        }
        m->pl_max_entry = mx;
        m->pl_owner = m->has_ledger_last ? m->ll_owner : 0xc0000002LL;
    }
}

static int mscan_stats(const uint8_t *t, size_t n, minfo_t *m, char *err, size_t err_sz) {
    gj_span a, root, st, x;
    if (n == 0 || t[0] != '{' || gj_member(t, n, 0, K_CODE, &a) != 0 || t[a.s] != '{' ||
        gj_member(t, n, a.s, "$0x0635cbd9", &root) != 0 || t[root.s] != '{' ||
        gj_member(t, n, root.s, "$0x97232209", &st) != 0 || t[st.s] != '{')
        return mfail(err, err_sz, "bad_request: stats are not readable");
    const char *keys[3] = {"$0x450ce2f0", "$0x92f37a48", "$0x46be9d78"};
    llv_t *dst[3] = {&m->stats, &m->ids, &m->chars};
    for (int k = 0; k < 3; k++) {
        gj_span d;
        if (gj_member(t, n, st.s, keys[k], &x) != 0 || t[x.s] != '{' || gj_member(t, n, x.s, "$data", &d) != 0)
            return mfail(err, err_sz, "bad_request: stats are not readable");
        if (mread_list(t, n, st.s, keys[k], dst[k], NULL) < 0) return mfail(err, err_sz, "bad_request: stats are not readable");
    }
    llv_t names;
    memset(&names, 0, sizeof(names));
    if (mread_list(t, n, root.s, K_STAT_NAMES, &names, NULL) < 0) { llv_free(&names); return mfail(err, err_sz, "bad_request: stats are not readable"); }
    for (int k = 0; k < 5; k++) {
        uint32_t want = k < 4 ? M_STAT_NAME[k] : M_STASH_NAME;
        long long usual = k < 4 ? M_STAT_USUAL[k] : M_STASH_USUAL;
        long long at = -1;
        for (size_t i = 0; i < names.n; i++) if ((uint32_t)(names.v[i] & 0xffffffffLL) == want) { at = (long long)i; break; }
        int has = 1;
        if (at < 0) {
            if (usual >= (long long)names.n) at = usual;
            else has = 0;
        }
        if (k < 4) { m->has_base[k] = has; m->base[k] = at; }
        else { m->has_stash_base = has; m->stash_base = at; }
    }
    llv_free(&names);
    size_t nz = m->stats.n;
    if (m->ids.n < nz) nz = m->ids.n;
    if (m->chars.n < nz) nz = m->chars.n;
    for (int o = 0; o < 2; o++) {
        m->has_cash[o] = 0;
        if (!m->has_base[SB_CASH]) continue;
        for (size_t i = 0; i < nz; i++)
            if (m->ids.v[i] == m->base[SB_CASH] && m->chars.v[i] == o + 1) { m->has_cash[o] = 1; m->cash[o] = m->stats.v[i]; break; }
    }
    return 0;
}

/* money.scan on the three section texts (ledger may be NULL: no ledger section). */
static int mscan(const uint8_t *it, size_t itn, const uint8_t *stt, size_t stn, const uint8_t *lt, size_t ltn,
                 minfo_t *m, char *err, size_t err_sz) {
    memset(m, 0, sizeof(*m));
    size_t n_inv = 0;
    if (minv_count(it, itn, &n_inv) < 0) return mfail(err, err_sz, "bad_request: inventory section is not readable");
    m->n_inv = (int)n_inv;
    m->has_pend_qty = calloc(n_inv ? n_inv : 1, sizeof(int));
    m->pend_qty = calloc(n_inv ? n_inv : 1, sizeof(long long));
    if (!m->has_pend_qty || !m->pend_qty) { minfo_free(m); return mfail(err, err_sz, "out of memory"); }
    llv_t seen;
    memset(&seen, 0, sizeof(seen));
    for (int nth = 0; nth < (int)n_inv; nth++) {
        mview_t v;
        if (mview_read(it, itn, nth, &v, err, err_sz) < 0) { llv_free(&seen); minfo_free(m); return -1; }
        if (!v.qty.n) { mview_free(&v); continue; }
        seen.n = 0;
        size_t bank_at = (size_t)-1;
        long long bank_max = 0;
        for (int kind = MK_BANK; kind <= MK_SAVINGS; kind++) {
            mboxes_t bx;
            if (mcollect(&v, kind, &bx) < 0) goto oom_v;
            size_t nrows = 0;
            long long first_row = -1;
            for (size_t i = 0; i < bx.n; i++) if (bx.b[i].money_row >= 0) { if (first_row < 0) first_row = bx.b[i].money_row; nrows++; }
            int empty_bank = kind == MK_BANK && !nrows && bx.n && mown_limit(&bx) > 0;
            if (!nrows && !empty_bank) { mboxes_free(&bx); continue; }
            for (size_t i = 0; i < bx.n; i++)
                for (size_t q = 0; q < bx.b[i].rows.n; q++)
                    if (llv_push(&seen, bx.b[i].rows.v[q]) < 0) { mboxes_free(&bx); goto oom_v; }
            mitem_t x;
            memset(&x, 0, sizeof(x));
            x.inv = nth;
            x.kind = kind;
            x.tier = -1;
            if (empty_bank) {
                mbox_t *fo = NULL;
                for (size_t i = 0; i < bx.n && !fo; i++) if (bx.b[i].has_cap) fo = &bx.b[i];
                if (!fo) { mboxes_free(&bx); mview_free(&v); llv_free(&seen); minfo_free(m); return mfail(err, err_sz, "bad_request: checking has no box of its own"); }
                x.idx = (long long)fo->box_row;
                for (int k = 0; k < 4; k++) if (CHECKING_DEF[k].box == fo->box) x.type = CHECKING_DEF[k].slot;
                x.has_empty = 1; x.empty = 1; x.experimental = 1;
            } else {
                x.idx = first_row;
                x.type = v.slot.v[first_row];
            }
            for (size_t i = 0; i < bx.n; i++) x.value += bx.b[i].qty;
            x.has_max = 1;
            x.max = kind == MK_BANK ? mown_limit(&bx) : mlimit(kind, &bx, (long long)v.items_n);
            if (kind == MK_BANK) {
                x.max_stacks = mlimit(kind, &bx, (long long)v.items_n);
                for (size_t i = 0; i < bx.n; i++) if (!bx.b[i].foreign) x.spendable += bx.b[i].qty;
                x.stuck = x.value - x.spendable;
                x.box_max = mbox_limit(&bx);
                for (size_t i = 0; i < bx.n; i++) {
                    long long extra = bx.b[i].rows.n ? (long long)bx.b[i].rows.n - 1 : 0;
                    if (bx.b[i].box == M_STACK_BOX) x.stacks += extra;
                    if (bx.b[i].has_cap && bx.b[i].box != M_STACK_BOX) x.extra_rows += extra;
                    if (bx.b[i].foreign) {
                        long long cap = 0;
                        x.foreign_boxes++;
                        if (mdef_cap(SAVINGS_DEF, 5, bx.b[i].box, &cap)) x.extra_limit += cap;
                    }
                }
                for (int k = 0; k < 4; k++)
                    for (size_t i = 0; i < bx.n; i++) if (bx.b[i].box == CHECKING_DEF[k].box) x.tier = k;
                x.ntiers = mtiers(&bx, x.tier_of, x.tier_max);
                for (size_t i = 0; i < bx.n; i++) if (!bx.b[i].has_cap && !bx.b[i].foreign) x.outside += bx.b[i].qty;
                bank_at = m->n;
                bank_max = x.max;
            }
            mboxes_free(&bx);
            if (mitem_add(m, &x) < 0) goto oom_v;
        }
        mpend_t pd;
        if (mpending(&v, &pd) < 0) goto oom_v;
        if (pd.present) {
            for (size_t q = 0; q < pd.rows.n; q++) if (llv_push(&seen, pd.rows.v[q]) < 0) { llv_free(&pd.rows); goto oom_v; }
            m->has_pend_qty[nth] = 1;
            m->pend_qty[nth] = pd.qty;
        }
        if (pd.present && bank_at != (size_t)-1) {
            mitem_t x;
            memset(&x, 0, sizeof(x));
            x.inv = nth;
            x.kind = MK_PENDING;
            x.tier = -1;
            long long chunk = bank_max / 2 > 1 ? bank_max / 2 : 1;
            long long cap = chunk * M_PENDING_MAX < M_BANK_CEILING ? chunk * M_PENDING_MAX : M_BANK_CEILING;
            x.idx = pd.money_row >= 0 ? pd.money_row : (long long)pd.root_row;
            x.type = pd.money_row >= 0 ? v.slot.v[pd.money_row] : M_PENDING_SLOT;
            x.value = pd.qty;
            x.has_max = 1;
            x.max = cap;
            x.chunk = chunk;
            x.max_stacks = cap > M_BANK_CEILING ? cap : M_BANK_CEILING;
            x.has_empty = 1;
            x.empty = pd.money_row < 0;
            x.experimental = 1;
            if (mitem_add(m, &x) < 0) { llv_free(&pd.rows); goto oom_v; }
        }
        llv_free(&pd.rows);
        if (mstash_rows(&v, &seen) < 0) goto oom_v;      /* every property_storage money row stays read-only */
        mboxes_t sb;
        if (mcollect(&v, MK_STASH, &sb) < 0) goto oom_v;
        if (sb.present && sb.n) {
            mitem_t x;
            memset(&x, 0, sizeof(x));
            x.inv = nth;
            x.kind = MK_STASH;
            x.tier = -1;
            x.idx = sb.b[0].money_row >= 0 ? sb.b[0].money_row : (long long)sb.b[0].box_row;
            x.type = sb.b[0].money_row >= 0 ? v.slot.v[sb.b[0].money_row] : M_CASH_SLOT;
            x.value = sb.b[0].qty;
            x.max = sb.b[0].cap;
            x.has_max = 1;
            x.has_empty = 1;
            x.empty = sb.b[0].money_row < 0;
            x.experimental = 1;
            if (mitem_add(m, &x) < 0) { mboxes_free(&sb); goto oom_v; }
        }
        mboxes_free(&sb);
        for (size_t k = 0; k < v.qty.n && k < v.item.n; k++) {
            if (v.item.v[k] != M_MONEY_CAT || llv_has(&seen, (long long)k)) continue;
            mitem_t x;
            memset(&x, 0, sizeof(x));
            x.inv = nth;
            x.idx = (long long)k;
            x.type = v.slot.v[k];
            x.tier = -1;
            x.kind = x.type == M_CASH_SLOT ? MK_CASH : MK_OTHER;
            x.value = v.qty.v[k];
            if (x.kind == MK_CASH) { x.has_max = 1; x.max = M_CASH_MAX; }
            if (mitem_add(m, &x) < 0) goto oom_v;
        }
        mview_free(&v);
        continue;
    oom_v:
        mview_free(&v);
        llv_free(&seen);
        minfo_free(m);
        return mfail(err, err_sz, "out of memory");
    }
    llv_free(&seen);
    /* items.sort(key=(inv, idx)): stable */
    for (size_t i = 1; i < m->n; i++) {
        mitem_t x = m->items[i];
        size_t k = i;
        while (k > 0 && (m->items[k - 1].inv > x.inv || (m->items[k - 1].inv == x.inv && m->items[k - 1].idx > x.idx))) {
            m->items[k] = m->items[k - 1];
            k--;
        }
        m->items[k] = x;
    }
    if (mscan_stats(stt, stn, m, err, err_sz) < 0) { minfo_free(m); return -1; }
    mscan_ledger(lt, ltn, m);
    if (m->has_pending_ledger) {
        for (size_t i = 0; i < m->n; i++) if (m->items[i].kind == MK_PENDING) m->items[i].entries = m->pl_active_n;
    } else {
        size_t w = 0;
        for (size_t i = 0; i < m->n; i++) if (m->items[i].kind != MK_PENDING) m->items[w++] = m->items[i];
        m->n = w;
    }
    return 0;
}

typedef struct {
    const uint8_t *it, *st, *lt;
    size_t itn, stn, ltn;
    size_t i_inv, i_stat, i_led;
    int has_led;
} msecs_t;

static int msecs_get(const gjsav_t *j, msecs_t *s, char *err, size_t err_sz) {
    memset(s, 0, sizeof(*s));
    int a = gjsav_find(j, SEC_INV), b = gjsav_find(j, M_SEC_STAT), c = gjsav_find(j, SEC_LEDGER);
    if (a < 0 || b < 0) return mfail(err, err_sz, "layout_changed");
    s->it = j->buf + j->off[a]; s->itn = j->sz[a]; s->i_inv = (size_t)a;
    s->st = j->buf + j->off[b]; s->stn = j->sz[b]; s->i_stat = (size_t)b;
    if (c >= 0) { s->lt = j->buf + j->off[c]; s->ltn = j->sz[c]; s->i_led = (size_t)c; s->has_led = 1; }
    return 0;
}

static void mput_opt(gj_buf *o, int has, long long v) {
    if (has) gj_buf_printf(o, "%lld", v);
    else gj_buf_puts(o, "null");
}

static void mitem_json(gj_buf *o, const mitem_t *x) {
    gj_buf_printf(o, "{\"inv\":%d,\"idx\":%lld,\"type\":%lld,\"kind\":\"%s\",\"value\":%lld", x->inv, x->idx, x->type,
                  MK_NAME[x->kind], x->value);
    if (x->has_max) gj_buf_printf(o, ",\"max\":%lld", x->max);
    if (x->kind == MK_BANK) {
        if (x->has_empty) gj_buf_puts(o, ",\"empty\":true,\"experimental\":true");
        gj_buf_printf(o, ",\"maxStacks\":%lld,\"spendable\":%lld,\"stuck\":%lld,\"boxMax\":%lld,\"stacks\":%lld,"
                         "\"stackCap\":%lld,\"tier\":", x->max_stacks, x->spendable, x->stuck, x->box_max, x->stacks, M_STACK_CAP);
        if (x->tier >= 0) gj_buf_printf(o, "\"%s\"", M_TIERS[x->tier]);
        else gj_buf_puts(o, "null");
        gj_buf_printf(o, ",\"tiers\":[");
        for (int i = 0; i < x->ntiers; i++)
            gj_buf_printf(o, "%s{\"tier\":\"%s\",\"max\":%lld}", i ? "," : "", M_TIERS[x->tier_of[i]], x->tier_max[i]);
        gj_buf_printf(o, "],\"extraRows\":%lld,\"outside\":%lld,\"foreignBoxes\":%lld,\"extraLimit\":%lld", x->extra_rows,
                      x->outside, x->foreign_boxes, x->extra_limit);
    } else if (x->kind == MK_PENDING) {
        gj_buf_printf(o, ",\"chunkSize\":%lld,\"maxEntries\":%lld,\"entries\":%lld,\"maxStacks\":%lld,\"empty\":%s,"
                         "\"experimental\":true,\"tested\":true", x->chunk, M_PENDING_MAX, x->entries, x->max_stacks,
                      x->empty ? "true" : "false");
    } else if (x->kind == MK_STASH) {
        gj_buf_printf(o, ",\"empty\":%s,\"experimental\":true", x->empty ? "true" : "false");
    }
    gj_buf_putc(o, '}');
}

int g6_money_scan(const gjsav_t *j, gj_buf *out, char *err, size_t err_sz) {
    msecs_t s;
    if (msecs_get(j, &s, err, err_sz) < 0) return -1;
    minfo_t m;
    if (mscan(s.it, s.itn, s.st, s.stn, s.has_led ? s.lt : NULL, s.ltn, &m, err, err_sz) < 0) return -1;
    gj_buf_puts(out, "{\"items\":[");
    for (size_t i = 0; i < m.n; i++) {
        if (i) gj_buf_putc(out, ',');
        mitem_json(out, &m.items[i]);
    }
    gj_buf_puts(out, "],\"statBases\":{\"cash\":");
    mput_opt(out, m.has_base[SB_CASH], m.base[SB_CASH]);
    gj_buf_puts(out, ",\"checking\":");
    mput_opt(out, m.has_base[SB_CHECKING], m.base[SB_CHECKING]);
    gj_buf_puts(out, ",\"combined\":");
    mput_opt(out, m.has_base[SB_COMBINED], m.base[SB_COMBINED]);
    gj_buf_puts(out, ",\"savings\":");
    mput_opt(out, m.has_base[SB_SAVINGS], m.base[SB_SAVINGS]);
    gj_buf_puts(out, "},\"statStashBase\":");
    mput_opt(out, m.has_stash_base, m.stash_base);
    gj_buf_puts(out, ",\"statCash\":[");
    mput_opt(out, m.has_cash[0], m.cash[0]);
    gj_buf_putc(out, ',');
    mput_opt(out, m.has_cash[1], m.cash[1]);
    gj_buf_puts(out, "],\"ledgerLast\":");
    if (m.has_ledger_last)
        gj_buf_printf(out, "{\"entry\":%lld,\"amount\":%lld,\"balance\":%lld,\"owner\":%lld}", m.ll_entry, m.ll_amount,
                      m.ll_balance, m.ll_owner);
    else gj_buf_puts(out, "null");
    gj_buf_puts(out, ",\"savingsLedger\":");
    if (m.has_savings)
        gj_buf_printf(out, "{\"entry\":%lld,\"amount\":%lld,\"balance\":%lld}", m.sv_entry, m.sv_amount, m.sv_balance);
    else gj_buf_puts(out, "null");
    gj_buf_puts(out, ",\"pendingLedger\":");
    if (m.has_pending_ledger)
        gj_buf_printf(out, "{\"active\":%lld,\"activeTotal\":%lld,\"total\":%lld,\"maxEntry\":%lld,\"owner\":%lld}",
                      m.pl_active_n, m.pl_active_sum, m.pl_total, m.pl_max_entry, m.pl_owner);
    else gj_buf_puts(out, "null");
    gj_buf_putc(out, '}');
    minfo_free(&m);
    return 0;
}

void g6_money_item_counts(const gjsav_t *j, long long counts[2]) {
    counts[0] = counts[1] = -1;
    int a = gjsav_find(j, SEC_INV);
    if (a < 0) return;
    const uint8_t *t = j->buf + j->off[a];
    size_t n = j->sz[a];
    gj_span arr, inv, v;
    if (minvs_span(t, n, &arr) < 0) return;
    for (int k = 0; k < 2; k++) {
        size_t cnt = 0;
        if (gj_array_n(t, n, arr.s, (size_t)k, &inv) != 0 || t[inv.s] != '{') continue;
        if (gj_member(t, n, inv.s, K_ITEMS, &v) < 0) continue;
        if (mread_list(t, n, inv.s, K_ITEMS, NULL, &cnt) < 0) continue;
        counts[k] = (long long)cnt;
    }
}

/* ---- text edits (money._main, _array_end, _append, _set, _set_many, _qty_span) ---- */

static size_t mmain_pos(const mtxt_t *m, int nth) {
    size_t p = mfinds(m->p, m->n, "\"" K_INVS "\":", 0);
    if (p == M_NPOS) return M_NPOS;
    for (int k = 0; k <= nth; k++) {
        p = mfinds(m->p, m->n, "\"" K_MAIN "\":", p + 1);
        if (p == M_NPOS) return M_NPOS;
    }
    return p;
}

static size_t marray_end(const mtxt_t *m, int nth, const char *key) {
    size_t p = mmain_pos(m, nth);
    if (p == M_NPOS) return M_NPOS;
    char pat[32];
    snprintf(pat, sizeof(pat), "\"%s\":", key);
    p = mfinds(m->p, m->n, pat, p);
    if (p == M_NPOS) return M_NPOS;
    return mfind(m->p, m->n, "]", 1, p);
}

static int mappend(mtxt_t *m, int nth, const char *key, const char *val, size_t vlen, char *err, size_t err_sz) {
    size_t e = marray_end(m, nth, key);
    if (e == M_NPOS) return mfail(err, err_sz, "bad_request: inventory list not found");
    char *buf = malloc(vlen + 1);
    if (!buf) return mfail(err, err_sz, "out of memory");
    buf[0] = ',';
    memcpy(buf + 1, val, vlen);
    int r = mt_splice(m, e, e, buf, vlen + 1);
    free(buf);
    return r < 0 ? mfail(err, err_sz, "out of memory") : 0;
}

static int mqty_span(const mtxt_t *m, int nth, size_t *s, size_t *e) {
    size_t end = marray_end(m, nth, K_QTY);
    if (end == M_NPOS) return -1;
    size_t i = end;
    while (i > 0 && m->p[i - 1] != '[') i--;
    if (i == 0) return -1;
    *s = i;
    *e = end;
    return 0;
}

typedef struct { long long idx, oldv, newv; } mset_t;

/* _set_many over the comma list t[s:e]: each old value checked (verify_failed), in the order given. */
static int mset_many(mtxt_t *m, size_t s, size_t e, const mset_t *ch, size_t nch, char *err, size_t err_sz) {
    size_t cnt = 1;
    for (size_t i = s; i < e; i++) if (m->p[i] == ',') cnt++;
    size_t *st = malloc(cnt * sizeof(size_t)), *en = malloc(cnt * sizeof(size_t));
    if (!st || !en) { free(st); free(en); return mfail(err, err_sz, "out of memory"); }
    size_t k = 0;
    st[0] = s;
    for (size_t i = s; i < e; i++) if (m->p[i] == ',') { en[k++] = i; st[k] = i + 1; }
    en[k] = e;
    for (size_t q = 0; q < nch; q++) {
        if (ch[q].idx < 0 || (size_t)ch[q].idx >= cnt) { free(st); free(en); return mfail(err, err_sz, "bad_request: list index out of range"); }
        char buf[32];
        int bl = snprintf(buf, sizeof(buf), "%lld", ch[q].oldv);
        size_t a = st[ch[q].idx], z = en[ch[q].idx];
        if (z - a != (size_t)bl || memcmp(m->p + a, buf, (size_t)bl) != 0) { free(st); free(en); return mfail(err, err_sz, "verify_failed"); }
    }
    /* write from the highest index down so earlier positions stay valid; a later change of the same index wins */
    gj_buf nb;
    gj_buf_init(&nb);
    for (size_t i = 0; i < cnt; i++) {
        if (i) gj_buf_putc(&nb, ',');
        long long nv = 0;
        int hit = 0;
        for (size_t q = 0; q < nch; q++) if ((size_t)ch[q].idx == i) { nv = ch[q].newv; hit = 1; }
        if (hit) gj_buf_printf(&nb, "%lld", nv);
        else gj_buf_put(&nb, m->p + st[i], en[i] - st[i]);
    }
    free(st);
    free(en);
    int r = mt_splice(m, s, e, nb.data ? nb.data : "", nb.len);
    gj_buf_free(&nb);
    return r < 0 ? mfail(err, err_sz, "out of memory") : 0;
}

static int mset_qty(mtxt_t *m, int nth, const mset_t *ch, size_t nch, char *err, size_t err_sz) {
    size_t s, e;
    if (mqty_span(m, nth, &s, &e) < 0) return mfail(err, err_sz, "bad_request: quantities not found");
    return mset_many(m, s, e, ch, nch, err, err_sz);
}

static int mset_one(mtxt_t *m, int nth, long long idx, long long oldv, long long newv, char *err, size_t err_sz) {
    mset_t c = {idx, oldv, newv};
    return mset_qty(m, nth, &c, 1, err, err_sz);
}

/* ---- adding rows (_fresh_guid, _add_row, _parent_index, _add_rows) ---- */

static int mfresh_guid(mview_t *v, long long *out, char *err, size_t err_sz) {
    if (!v->guid.n) return mfail(err, err_sz, "bad_request: inventory has no rows");
    long long mx = v->guid.v[0];
    for (size_t i = 1; i < v->guid.n; i++) if (v->guid.v[i] > mx) mx = v->guid.v[i];
    if (mx == LLONG_MAX) return mfail(err, err_sz, "out_of_range");
    long long g = mx + 1;
    while (used_has_m(v, g)) {
        if (g == LLONG_MAX) return mfail(err, err_sz, "out_of_range");
        g++;
    }
    if (used_add_m(v, g) < 0) return mfail(err, err_sz, "out of memory");
    *out = g;
    return 0;
}

static int mrow_append(mtxt_t *m, int nth, const char *key, long long x, char *err, size_t err_sz) {
    char buf[32];
    int bl = snprintf(buf, sizeof(buf), "%lld", x);
    return mappend(m, nth, key, buf, (size_t)bl, err, err_sz);
}

/* _add_row on a fresh read of the text; *guid_out = the new row's Guid. */
static int madd_row(mtxt_t *m, int nth, long long parent_idx, long long item, long long slot, long long qty,
                    long long *guid_out, char *err, size_t err_sz) {
    mview_t v;
    if (mview_read(m->p, m->n, nth, &v, err, err_sz) < 0) return -1;
    long long g;
    if (mfresh_guid(&v, &g, err, err_sz) < 0) { mview_free(&v); return -1; }
    long long row = (long long)v.guid.n;
    mview_free(&v);
    const char *keys[5] = {K_GUID, K_PARENT, K_ITEM, K_SLOT, K_QTY};
    long long vals[5] = {g, parent_idx, item, slot, qty};
    for (int k = 0; k < 5; k++) if (mrow_append(m, nth, keys[k], vals[k], err, err_sz) < 0) return -1;
    if (mappend(m, nth, K_FLAG, "false", 5, err, err_sz) < 0) return -1;
    if (mrow_append(m, nth, K_ITEMS, (row << 4) | 1, err, err_sz) < 0) return -1;
    if (guid_out) *guid_out = g;
    return 0;
}

static int mparent_index(mtxt_t *m, int nth, long long guid, long long *idx, char *err, size_t err_sz) {
    mview_t v;
    if (mview_read(m->p, m->n, nth, &v, err, err_sz) < 0) return -1;
    long long p = llv_index(&v.parents, guid);
    size_t np = v.parents.n;
    mview_free(&v);
    if (p >= 0) { *idx = p; return 0; }
    if (mrow_append(m, nth, K_PARENTS, guid, err, err_sz) < 0) return -1;
    *idx = (long long)np;
    return 0;
}

static int mjoin_append(mtxt_t *m, int nth, const char *key, const long long *vals, size_t n, const char *lit,
                        char *err, size_t err_sz) {
    gj_buf b;
    gj_buf_init(&b);
    for (size_t i = 0; i < n; i++) {
        if (i) gj_buf_putc(&b, ',');
        if (lit) gj_buf_puts(&b, lit);
        else gj_buf_printf(&b, "%lld", vals[i]);
    }
    if (!b.data) return mfail(err, err_sz, "out of memory");
    int r = mappend(m, nth, key, b.data, b.len, err, err_sz);
    gj_buf_free(&b);
    return r;
}

/* _add_rows: one row per amount under parent_idx, Guids from max(used) + 1. */
static int madd_rows(mtxt_t *m, int nth, long long parent_idx, long long item, long long slot, const long long *amounts,
                     size_t n, char *err, size_t err_sz) {
    mview_t v;
    if (mview_read(m->p, m->n, nth, &v, err, err_sz) < 0) return -1;
    long long row0 = (long long)v.guid.n;
    if (!v.n_used) { mview_free(&v); return mfail(err, err_sz, "bad_request: inventory has no rows"); }
    long long g = v.used[v.n_used - 1];
    if (g == LLONG_MAX) { mview_free(&v); return mfail(err, err_sz, "out_of_range"); }
    g++;
    long long *buf = malloc((n ? n : 1) * 3 * sizeof(long long));
    if (!buf) { mview_free(&v); return mfail(err, err_sz, "out of memory"); }
    long long *guids = buf, *same = buf + n, *items = buf + 2 * n;
    for (size_t k = 0; k < n; k++) {
        while (used_has_m(&v, g)) {
            if (g == LLONG_MAX) { free(buf); mview_free(&v); return mfail(err, err_sz, "out_of_range"); }
            g++;
        }
        if (used_add_m(&v, g) < 0) { free(buf); mview_free(&v); return mfail(err, err_sz, "out of memory"); }
        guids[k] = g;
        items[k] = ((row0 + (long long)k) << 4) | 1;
    }
    mview_free(&v);
    int r = mjoin_append(m, nth, K_GUID, guids, n, NULL, err, err_sz);
    for (size_t k = 0; k < n; k++) same[k] = parent_idx;
    if (!r) r = mjoin_append(m, nth, K_PARENT, same, n, NULL, err, err_sz);
    for (size_t k = 0; k < n; k++) same[k] = item;
    if (!r) r = mjoin_append(m, nth, K_ITEM, same, n, NULL, err, err_sz);
    for (size_t k = 0; k < n; k++) same[k] = slot;
    if (!r) r = mjoin_append(m, nth, K_SLOT, same, n, NULL, err, err_sz);
    if (!r) r = mjoin_append(m, nth, K_QTY, amounts, n, NULL, err, err_sz);
    if (!r) r = mjoin_append(m, nth, K_FLAG, NULL, n, "false", err, err_sz);
    if (!r) r = mjoin_append(m, nth, K_ITEMS, items, n, NULL, err, err_sz);
    free(buf);
    return r;
}

/* ---- item cap (item_cap / item_over / _item_limit) ---- */

static int mitem_over(const g6_money_choice_t *c, int nth, long long n, long long add, char *err, size_t err_sz) {
    if (add <= 0) return 0;
    long long cap = M_ITEM_MAX + M_ITEM_HEADROOM;
    if (n > cap) cap = n;
    if ((nth == 0 || nth == 1) && c->item_start[nth] > cap) cap = c->item_start[nth];
    if (n + add <= cap) return 0;
    char msg[160];
    if (nth == 0 || nth == 1)
        snprintf(msg, sizeof(msg), "item_limit: %s: %lld in use, %lld to add, at most %lld", nth ? "jason" : "lucia", n, add, cap);
    else
        snprintf(msg, sizeof(msg), "item_limit: inventory %d: %lld in use, %lld to add, at most %lld", nth, n, add, cap);
    fail(err, err_sz, msg);
    return 1;
}

/* ---- setting an account (_set_account, _fill_stacks, _set_stash, _set_pending) ---- */

static int mread_boxes(const mtxt_t *m, int nth, int kind, mview_t *v, mboxes_t *bx, char *err, size_t err_sz) {
    if (mview_read(m->p, m->n, nth, v, err, err_sz) < 0) return -1;
    if (mcollect(v, kind, bx) < 0) { mview_free(v); return mfail(err, err_sz, "out of memory"); }
    return 0;
}

static int mfill_stacks(mtxt_t *m, int nth, long long *left, char *err, size_t err_sz) {
    mview_t v;
    mboxes_t bx;
    if (mread_boxes(m, nth, MK_BANK, &v, &bx, err, err_sz) < 0) return -1;
    mbox_t *st = mbox_find(&bx, M_STACK_BOX);
    if (!st) { mboxes_free(&bx); mview_free(&v); return 0; }
    long long box_guid = v.guid.v[st->box_row];
    mset_t *ch = malloc((st->rows.n ? st->rows.n : 1) * sizeof(*ch));
    if (!ch) { mboxes_free(&bx); mview_free(&v); return mfail(err, err_sz, "out of memory"); }
    size_t nch = 0;
    for (size_t q = 1; q < st->rows.n; q++) {
        long long r = st->rows.v[q];
        long long amount = *left < M_STACK_MAX ? *left : M_STACK_MAX;
        *left -= amount;
        if (v.qty.v[r] != amount) ch[nch++] = (mset_t){r, v.qty.v[r], amount};
    }
    mboxes_free(&bx);
    mview_free(&v);
    if (nch && mset_qty(m, nth, ch, nch, err, err_sz) < 0) { free(ch); return -1; }
    free(ch);
    /* Python: n = -(-left // STACK_MAX), floor division */
    long long L = *left;
    long long n = L >= 0 ? (L + M_STACK_MAX - 1) / M_STACK_MAX : -((-L) / M_STACK_MAX);
    if (n <= 0) return 0;
    mview_t v2;
    if (mview_read(m->p, m->n, nth, &v2, err, err_sz) < 0) return -1;
    long long items_n = (long long)v2.items_n;
    mview_free(&v2);
    if (items_n + n > M_ITEM_LIMIT - M_ITEM_RESERVE) return 0;
    long long box_idx;
    if (mparent_index(m, nth, box_guid, &box_idx, err, err_sz) < 0) return -1;
    long long *amounts = malloc((size_t)n * sizeof(long long));
    if (!amounts) return mfail(err, err_sz, "out of memory");
    for (long long k = 0; k < n - 1; k++) amounts[k] = M_STACK_MAX;
    amounts[n - 1] = L - M_STACK_MAX * (n - 1);
    int r = madd_rows(m, nth, box_idx, M_MONEY_CAT, M_STACK_SLOT, amounts, (size_t)n, err, err_sz);
    free(amounts);
    if (r < 0) return -1;
    *left = 0;
    return 0;
}

static int mset_account(mtxt_t *m, int nth, int kind, long long target, const g6_money_choice_t *c, char *err, size_t err_sz) {
    const mdef_t *table = kind == MK_BANK ? CHECKING_DEF : SAVINGS_DEF;
    int nt = kind == MK_BANK ? 4 : 5;
    long long root_item = kind == MK_BANK ? M_BANK_ROOT : M_SAVINGS_ROOT;
    mview_t v;
    mboxes_t bx;
    if (mread_boxes(m, nth, kind, &v, &bx, err, err_sz) < 0) return -1;
    if (!bx.present) { mboxes_free(&bx); mview_free(&v); return mfail(err, err_sz, "bad_request: the account is missing"); }
    long long left = target;
    for (size_t i = 0; i < bx.n; i++) if (!bx.b[i].has_cap && !bx.b[i].foreign) left -= bx.b[i].qty;
    int have[4] = {0, 0, 0, 0};
    long long caps[4] = {0, 0, 0, 0};
    if (kind == MK_BANK) mcheck_caps(&bx, have, caps);
    /* rows emptied first: the foreign boxes' money, then (checking) rows after the first under an own box but the
     * 85,000 box (zero = {...}; zero.update({...}) in insertion order) */
    size_t zcap = 1;
    for (size_t i = 0; i < bx.n; i++) zcap += bx.b[i].rows.n;
    mset_t *zero = malloc(zcap * sizeof(*zero));
    if (!zero) { mboxes_free(&bx); mview_free(&v); return mfail(err, err_sz, "out of memory"); }
    size_t nz = 0;
    for (size_t i = 0; i < bx.n; i++)
        if (bx.b[i].foreign)
            for (size_t q = 0; q < bx.b[i].rows.n; q++) {
                long long r = bx.b[i].rows.v[q];
                if (v.qty.v[r]) zero[nz++] = (mset_t){r, v.qty.v[r], 0};
            }
    if (left < 0) {
        /* a box that is not in the table keeps its money, unless that alone is more than the target: then it keeps only
         * what the account's own boxes have no room for (any lower amount, even 0, was out_of_range) */
        long long room = 0;
        for (int k = 0; k < nt; k++) {
            if (kind == MK_BANK) { if (have[k]) room += caps[k]; }
            else room += table[k].cap;
        }
        long long keep = target - room > 0 ? target - room : 0;
        left = target - keep;
        for (size_t i = 0; i < bx.n; i++) {
            if (bx.b[i].has_cap || bx.b[i].foreign) continue;
            for (size_t q = 0; q < bx.b[i].rows.n; q++) {
                long long r = bx.b[i].rows.v[q], qv = v.qty.v[r];
                long long stay = qv < keep ? qv : keep;
                keep -= stay;
                if (stay != qv) zero[nz++] = (mset_t){r, qv, stay};
            }
        }
    }
    long long need = 0, rem = left;
    for (int k = 0; k < nt; k++) {
        long long cap = table[k].cap;
        if (kind == MK_BANK) {
            if (!have[k]) continue;
            cap = caps[k];
        }
        long long amount = cap < rem ? cap : rem;
        rem -= amount;
        mbox_t *cur = mbox_find(&bx, table[k].box);
        if (amount && (!cur || cur->money_row < 0)) need += cur ? 1 : 2;
    }
    if (mitem_over(c, nth, (long long)v.items_n, need, err, err_sz)) { free(zero); mboxes_free(&bx); mview_free(&v); return -1; }
    if (kind == MK_BANK) {
        for (size_t i = 0; i < bx.n; i++) {
            int own = 0;
            for (int k = 0; k < 4; k++) if (have[k] && CHECKING_DEF[k].box == bx.b[i].box) own = 1;
            if (!own || bx.b[i].box == M_STACK_BOX) continue;
            for (size_t q = 1; q < bx.b[i].rows.n; q++) {
                long long r = bx.b[i].rows.v[q];
                if (!v.qty.v[r]) continue;
                size_t z;
                for (z = 0; z < nz; z++) if (zero[z].idx == r) break;
                if (z < nz) zero[z] = (mset_t){r, v.qty.v[r], 0};
                else zero[nz++] = (mset_t){r, v.qty.v[r], 0};
            }
        }
    }
    mboxes_free(&bx);
    mview_free(&v);
    if (nz && mset_qty(m, nth, zero, nz, err, err_sz) < 0) { free(zero); return -1; }
    free(zero);
    for (int k = 0; k < nt; k++) {
        long long cap = table[k].cap;
        if (kind == MK_BANK) {
            if (!have[k]) continue;
            cap = caps[k];
        }
        long long amount = cap < left ? cap : left;
        left -= amount;
        if (mread_boxes(m, nth, kind, &v, &bx, err, err_sz) < 0) return -1;
        mbox_t *cur = mbox_find(&bx, table[k].box);
        if (cur && cur->money_row >= 0) {
            long long mr = cur->money_row, first = cur->first;
            mboxes_free(&bx);
            mview_free(&v);
            if (first != amount && mset_one(m, nth, mr, first, amount, err, err_sz) < 0) return -1;
            continue;
        }
        if (!amount) { mboxes_free(&bx); mview_free(&v); continue; }
        long long box_guid;
        if (cur) {
            box_guid = v.guid.v[cur->box_row];
            mboxes_free(&bx);
            mview_free(&v);
        } else {
            long long root_guid = v.guid.v[mfirst_item(&v, root_item)];
            mboxes_free(&bx);
            mview_free(&v);
            long long root_idx;
            if (mparent_index(m, nth, root_guid, &root_idx, err, err_sz) < 0) return -1;
            if (madd_row(m, nth, root_idx, table[k].box, M_BOX_SLOT, 1, &box_guid, err, err_sz) < 0) return -1;
        }
        long long box_idx;
        if (mparent_index(m, nth, box_guid, &box_idx, err, err_sz) < 0) return -1;
        if (madd_row(m, nth, box_idx, M_MONEY_CAT, table[k].slot, amount, NULL, err, err_sz) < 0) return -1;
    }
    if (kind == MK_BANK && mfill_stacks(m, nth, &left, err, err_sz) < 0) return -1;
    if (left) return mfail(err, err_sz, "out_of_range");
    return 0;
}

/* _add_tier: add checking's missing own boxes up to `tier`, empty (each box is one row under the account, slot
 * BOX_SLOT, quantity 1, no money row until money goes in). *added = how many. */
static int madd_tier(mtxt_t *m, int nth, int tier, const g6_money_choice_t *c, int *added, char *err, size_t err_sz) {
    mview_t v;
    mboxes_t bx;
    *added = 0;
    if (mread_boxes(m, nth, MK_BANK, &v, &bx, err, err_sz) < 0) return -1;
    int miss[4];
    int nm = bx.present ? mtier_missing(&bx, tier, miss) : 0;
    if (!nm) { mboxes_free(&bx); mview_free(&v); return 0; }
    int tier_of[3];
    long long tier_max[3];
    int nt = mtiers(&bx, tier_of, tier_max), ok = 0;
    for (int i = 0; i < nt; i++) if (tier_of[i] == tier) ok = 1;
    if (!ok) { mboxes_free(&bx); mview_free(&v); return mfail(err, err_sz, "layout_changed"); }
    if (mitem_over(c, nth, (long long)v.items_n, nm, err, err_sz)) { mboxes_free(&bx); mview_free(&v); return -1; }
    long long root_guid = v.guid.v[mfirst_item(&v, M_BANK_ROOT)];
    mboxes_free(&bx);
    mview_free(&v);
    long long root_idx;
    if (mparent_index(m, nth, root_guid, &root_idx, err, err_sz) < 0) return -1;
    for (int q = 0; q < nm; q++)
        if (madd_row(m, nth, root_idx, CHECKING_DEF[miss[q]].box, M_BOX_SLOT, 1, NULL, err, err_sz) < 0) return -1;
    if (mread_boxes(m, nth, MK_BANK, &v, &bx, err, err_sz) < 0) return -1;
    int own = 0, miss2[4];
    for (size_t i = 0; i < bx.n; i++) if (bx.b[i].has_cap) own++;
    int bad = own != tier + 1 || mtier_missing(&bx, tier, miss2) != 0;
    mboxes_free(&bx);
    mview_free(&v);
    if (bad) return mfail(err, err_sz, "verify_failed");
    *added = nm;
    return 0;
}

/* _set_stash: set the safehouse bed stash (property_jason_safehouse_cash_storage) to target. Writes only that one box,
 * capped at $20,000, and creates its currency_cash row when the box has none. Never touches the mailbox or other
 * property_storage boxes, so a stash edit cannot move cash into a box the game never shows and eat it (GitHub #619). */
static int mset_stash(mtxt_t *m, int nth, long long target, const g6_money_choice_t *c, char *err, size_t err_sz) {
    mview_t v;
    mboxes_t bx;
    if (mread_boxes(m, nth, MK_STASH, &v, &bx, err, err_sz) < 0) return -1;
    if (!bx.present || !bx.n) { mboxes_free(&bx); mview_free(&v); return mfail(err, err_sz, "layout_changed"); }
    mbox_t *box = &bx.b[0];
    if (target > box->cap) { mboxes_free(&bx); mview_free(&v); return mfail(err, err_sz, "out_of_range"); }
    if (box->money_row < 0) {
        if (!target) { mboxes_free(&bx); mview_free(&v); return 0; }
        if (mitem_over(c, nth, (long long)v.items_n, 1, err, err_sz)) { mboxes_free(&bx); mview_free(&v); return -1; }
        long long box_guid = v.guid.v[box->box_row];
        mboxes_free(&bx);
        mview_free(&v);
        long long box_idx;
        if (mparent_index(m, nth, box_guid, &box_idx, err, err_sz) < 0) return -1;
        return madd_row(m, nth, box_idx, M_MONEY_CAT, M_CASH_SLOT, target, NULL, err, err_sz) < 0 ? -1 : 0;
    }
    /* any extra rows under the safehouse box only */
    mset_t *zero = malloc((box->rows.n ? box->rows.n : 1) * sizeof(*zero));
    if (!zero) { mboxes_free(&bx); mview_free(&v); return mfail(err, err_sz, "out of memory"); }
    size_t nz = 0;
    for (size_t q = 1; q < box->rows.n; q++) {
        long long r = box->rows.v[q];
        if (v.qty.v[r]) zero[nz++] = (mset_t){r, v.qty.v[r], 0};
    }
    long long mr = box->money_row, first = box->first;
    mboxes_free(&bx);
    mview_free(&v);
    int rc = 0;
    if (nz && mset_qty(m, nth, zero, nz, err, err_sz) < 0) rc = -1;
    free(zero);
    if (rc) return -1;
    if (first != target && mset_one(m, nth, mr, first, target, err, err_sz) < 0) return -1;
    return 0;
}

static int mset_pending(mtxt_t *m, int nth, long long target, const g6_money_choice_t *c, char *err, size_t err_sz) {
    mview_t v;
    if (mview_read(m->p, m->n, nth, &v, err, err_sz) < 0) return -1;
    mpend_t pd;
    if (mpending(&v, &pd) < 0) { mview_free(&v); return mfail(err, err_sz, "out of memory"); }
    if (!pd.present) { mview_free(&v); return mfail(err, err_sz, "layout_changed"); }
    mset_t *zero = malloc((pd.rows.n ? pd.rows.n : 1) * sizeof(*zero));
    if (!zero) { llv_free(&pd.rows); mview_free(&v); return mfail(err, err_sz, "out of memory"); }
    size_t nz = 0;
    for (size_t q = 1; q < pd.rows.n; q++) {
        long long r = pd.rows.v[q];
        if (v.qty.v[r]) zero[nz++] = (mset_t){r, v.qty.v[r], 0};
    }
    long long cur = pd.money_row >= 0 ? v.qty.v[pd.money_row] : 0;
    long long items_n = (long long)v.items_n, root_guid = v.guid.v[pd.root_row], mr = pd.money_row;
    llv_free(&pd.rows);
    mview_free(&v);
    if (nz && mset_qty(m, nth, zero, nz, err, err_sz) < 0) { free(zero); return -1; }
    free(zero);
    if (mr >= 0) {
        if (cur != target && mset_one(m, nth, mr, cur, target, err, err_sz) < 0) return -1;
        return 0;
    }
    if (!target) return 0;
    if (mitem_over(c, nth, items_n, 1, err, err_sz)) return -1;
    long long root_idx;
    if (mparent_index(m, nth, root_guid, &root_idx, err, err_sz) < 0) return -1;
    return madd_row(m, nth, root_idx, M_MONEY_CAT, M_PENDING_SLOT, target, NULL, err, err_sz);
}

/* ---- the bank repair (_remove_rows, _remove_foreign) ---- */

/* fl.members: up to max members of the object at obj. */
typedef struct { gj_span key; gj_span val; } mmember_t;

static int mmembers(const uint8_t *t, size_t n, size_t obj, mmember_t *out, size_t max, size_t *cnt) {
    *cnt = 0;
    if (obj >= n || t[obj] != '{') return -1;
    for (size_t i = 0;; i++) {
        gj_span k, v;
        int r = gj_member_n(t, n, obj, i, &k, &v);
        if (r == 1) return 0;
        if (r < 0 || *cnt >= max) return -1;
        out[(*cnt)++] = (mmember_t){k, v};
    }
}

static int mkey_is(const uint8_t *t, gj_span k, const char *lit) {
    size_t l = strlen(lit);
    return k.e - k.s == l && memcmp(t + k.s, lit, l) == 0;
}

/* span(vs, ve): the comma list of a plain list or a typed {"$data": [...]}; 0 ok, 1 None, -1 layout_changed. */
static int mlist_span(const uint8_t *t, size_t n, gj_span v, gj_span *out) {
    if (t[v.s] == '[') { out->s = v.s + 1; out->e = v.e - 1; return 0; }
    mmember_t mem[16];
    size_t cnt;
    if (mmembers(t, n, v.s, mem, 16, &cnt) < 0) return -1;
    for (size_t i = 0; i < cnt; i++)
        if (mkey_is(t, mem[i].key, "$data")) {
            if (t[mem[i].val.s] != '[') return -1;
            out->s = mem[i].val.s + 1;
            out->e = mem[i].val.e - 1;
            return 0;
        }
    return 1;
}

typedef struct { size_t *s, *e; size_t n; } mtoks_t;

static void mtoks_free(mtoks_t *x) { free(x->s); free(x->e); memset(x, 0, sizeof(*x)); }

static int mtoks(const uint8_t *t, gj_span sp, int none, mtoks_t *out) {
    memset(out, 0, sizeof(*out));
    if (none || sp.s == sp.e) return 0;
    size_t cnt = 1;
    for (size_t i = sp.s; i < sp.e; i++) if (t[i] == ',') cnt++;
    out->s = malloc(cnt * sizeof(size_t));
    out->e = malloc(cnt * sizeof(size_t));
    if (!out->s || !out->e) { mtoks_free(out); return -1; }
    size_t k = 0;
    out->s[0] = sp.s;
    for (size_t i = sp.s; i < sp.e; i++) if (t[i] == ',') { out->e[k++] = i; out->s[k] = i + 1; }
    out->e[k] = sp.e;
    out->n = cnt;
    return 0;
}

/* int(token) as Python reads it (surrounding spaces allowed); -1 when not an integer. */
static int mtok_int(const uint8_t *t, size_t s, size_t e, long long *out) {
    while (s < e && (t[s] == ' ' || t[s] == '\t' || t[s] == '\n' || t[s] == '\r')) s++;
    while (e > s && (t[e - 1] == ' ' || t[e - 1] == '\t' || t[e - 1] == '\n' || t[e - 1] == '\r')) e--;
    gj_span sp = {s, e};
    return gj_i64(t, sp, out);
}

typedef struct { size_t s, e; gj_buf rep; } medit_t;

static int cmp_edit_desc(const void *a, const void *b) {
    const medit_t *x = a, *y = b;
    return x->s < y->s ? 1 : x->s > y->s ? -1 : 0;
}

static int mremove_rows(mtxt_t *m, int nth, const llv_t *rows_in, char *err, size_t err_sz) {
    if (!rows_in->n) return 0;
    const uint8_t *t = m->p;
    size_t n = m->n;
    int rc = -1;
    gj_span arr, inv;
    if (minvs_span(t, n, &arr) < 0) return mfail(err, err_sz, "layout_changed");
    if (gj_array_n(t, n, arr.s, (size_t)nth, &inv) != 0) return mfail(err, err_sz, "bad_request: inventory is missing");
    mmember_t im[32], mm[32];
    size_t ni, nmm;
    if (mmembers(t, n, inv.s, im, 32, &ni) < 0) return mfail(err, err_sz, "layout_changed");
    gj_span mainv = {0, 0}, itemsv = {0, 0}, parentsv = {0, 0};
    int have_main = 0, have_items = 0, have_parents = 0;
    for (size_t i = 0; i < ni; i++) {
        if (mkey_is(t, im[i].key, K_MAIN)) { mainv = im[i].val; have_main = 1; }
        if (mkey_is(t, im[i].key, K_ITEMS)) { itemsv = im[i].val; have_items = 1; }
        if (mkey_is(t, im[i].key, K_PARENTS)) { parentsv = im[i].val; have_parents = 1; }
    }
    if (!have_main) return mfail(err, err_sz, "bad_request: inventory has no main list");
    if (mmembers(t, n, mainv.s, mm, 32, &nmm) < 0) return mfail(err, err_sz, "layout_changed");
    gj_span colsp[6];
    int colhave[6] = {0, 0, 0, 0, 0, 0};
    for (size_t i = 0; i < nmm; i++) {
        int which = -1;
        for (int k = 0; k < 6; k++) if (mkey_is(t, mm[i].key, M_MAIN_KEYS[k])) which = k;
        if (which < 0) return mfail(err, err_sz, "layout_changed");
        int r = mlist_span(t, n, mm[i].val, &colsp[which]);
        if (r < 0) return mfail(err, err_sz, "layout_changed");
        if (r == 1) return mfail(err, err_sz, "layout_changed");
        colhave[which] = 1;
    }
    for (int k = 0; k < 6; k++) if (!colhave[k]) return mfail(err, err_sz, "layout_changed");
    mtoks_t cols[6], subs[4], items, parents;
    memset(cols, 0, sizeof(cols));
    memset(subs, 0, sizeof(subs));
    memset(&items, 0, sizeof(items));
    memset(&parents, 0, sizeof(parents));
    gj_span subsp[4];
    int subhave[4] = {0, 0, 0, 0}, subnone[4] = {0, 0, 0, 0};
    long long *pidx = NULL, *keep = NULL, *new_idx = NULL;
    unsigned char *isrow = NULL, *gone_idx = NULL, *kept_ref = NULL, *before = NULL;
    medit_t *eds = NULL;
    size_t ned = 0;
    for (int k = 0; k < 6; k++) if (mtoks(t, colsp[k], 0, &cols[k]) < 0) goto oom;
    size_t rows = cols[0].n;
    for (int k = 1; k < 6; k++) if (cols[k].n != rows) { rc = mfail(err, err_sz, "layout_changed"); goto out; }
    isrow = calloc(rows ? rows : 1, 1);
    if (!isrow) goto oom;
    for (size_t i = 0; i < rows_in->n; i++) {
        long long r = rows_in->v[i];
        if (r < 0 || (size_t)r >= rows) { rc = mfail(err, err_sz, "layout_changed"); goto out; }
        isrow[r] = 1;
    }
    for (int k = 0; k < 4; k++) {
        for (size_t i = 0; i < ni; i++) {
            if (!mkey_is(t, im[i].key, M_SUBLISTS[k])) continue;
            if (t[im[i].val.s] != '{') break;
            mmember_t sm[32];
            size_t ns;
            if (mmembers(t, n, im[i].val.s, sm, 32, &ns) < 0) { rc = mfail(err, err_sz, "layout_changed"); goto out; }
            for (size_t q = 0; q < ns; q++) {
                if (!mkey_is(t, sm[q].key, K_PARENT)) continue;
                int r = mlist_span(t, n, sm[q].val, &subsp[k]);
                if (r < 0) { rc = mfail(err, err_sz, "layout_changed"); goto out; }
                subhave[k] = 1;
                subnone[k] = r == 1;
                if (mtoks(t, subsp[k], subnone[k], &subs[k]) < 0) goto oom;
            }
            break;
        }
    }
    if (!have_items || !have_parents) { rc = mfail(err, err_sz, "bad_request: inventory lists are missing"); goto out; }
    gj_span itsp, pasp;
    int itnone = 0, panone = 0, r1 = mlist_span(t, n, itemsv, &itsp), r2 = mlist_span(t, n, parentsv, &pasp);
    if (r1 < 0 || r2 < 0) { rc = mfail(err, err_sz, "layout_changed"); goto out; }
    itnone = r1 == 1;
    panone = r2 == 1;
    if (mtoks(t, itsp, itnone, &items) < 0 || mtoks(t, pasp, panone, &parents) < 0) goto oom;
    size_t np = parents.n;
    gone_idx = calloc(np ? np : 1, 1);
    kept_ref = calloc(np ? np : 1, 1);
    before = calloc(np ? np : 1, 1);
    pidx = malloc((rows ? rows : 1) * sizeof(long long));
    if (!gone_idx || !kept_ref || !before || !pidx) goto oom;
    /* gone: the removed rows' Guids; gone_idx: ParentGuids entries holding one */
    for (size_t i = 0; i < np; i++) {
        long long g;
        if (mtok_int(t, parents.s[i], parents.e[i], &g) < 0) { rc = mfail(err, err_sz, "bad_request: bad ParentGuids entry"); goto out; }
        for (size_t q = 0; q < rows_in->n; q++) {
            long long gg;
            size_t r = (size_t)rows_in->v[q];
            if (mtok_int(t, cols[0].s[r], cols[0].e[r], &gg) < 0) { rc = mfail(err, err_sz, "bad_request: bad Guid"); goto out; }
            if (gg == g) { gone_idx[i] = 1; break; }
        }
    }
    int bad_ref = 0;
    for (size_t r = 0; r < rows; r++) {
        if (mtok_int(t, cols[1].s[r], cols[1].e[r], &pidx[r]) < 0) { rc = mfail(err, err_sz, "bad_request: bad parent index"); goto out; }
        if (pidx[r] < 0 || (size_t)pidx[r] >= np) { if (!isrow[r]) bad_ref = 1; continue; }
        if (!isrow[r]) kept_ref[pidx[r]] = 1;
        before[pidx[r]] = 1;
    }
    for (int k = 0; k < 4; k++)
        for (size_t i = 0; i < subs[k].n; i++) {
            long long x;
            if (mtok_int(t, subs[k].s[i], subs[k].e[i], &x) < 0) { rc = mfail(err, err_sz, "bad_request: bad parent index"); goto out; }
            if (x < 0 || (size_t)x >= np) { bad_ref = 1; continue; }
            kept_ref[x] = 1;
            before[x] = 1;
        }
    for (size_t i = 0; i < np && !bad_ref; i++) if (kept_ref[i] && gone_idx[i]) bad_ref = 1;
    if (bad_ref) { rc = mfail(err, err_sz, "layout_changed"); goto out; }
    /* removed rows pointing outside ParentGuids: Python's new_idx lookup would fail later only for kept rows */
    new_idx = malloc((np ? np : 1) * sizeof(long long));
    if (!new_idx) goto oom;
    long long kk = 0;
    for (size_t i = 0; i < np; i++) {
        int drop = gone_idx[i] || (before[i] && !kept_ref[i]);
        new_idx[i] = drop ? -1 : kk++;
    }
    /* new_row(r): r less the removed rows before it */
    keep = malloc((rows + 1) * sizeof(long long));
    if (!keep) goto oom;
    long long removed = 0;
    for (size_t r = 0; r < rows; r++) { keep[r] = (long long)r - removed; if (isrow[r]) removed++; }
    size_t nkeep = rows - (size_t)removed;
    eds = calloc(6 + 4 + 2, sizeof(*eds));
    if (!eds) goto oom;
    for (int k = 0; k < 6; k++) {
        medit_t *ed = &eds[ned++];
        ed->s = colsp[k].s;
        ed->e = colsp[k].e;
        gj_buf_init(&ed->rep);
        int first = 1;
        for (size_t r = 0; r < rows; r++) {
            if (isrow[r]) continue;
            if (!first) gj_buf_putc(&ed->rep, ',');
            first = 0;
            if (k == 1) gj_buf_printf(&ed->rep, "%lld", new_idx[pidx[r]]);
            else gj_buf_put(&ed->rep, t + cols[k].s[r], cols[k].e[r] - cols[k].s[r]);
        }
    }
    for (int k = 0; k < 4; k++) {
        if (!subhave[k] || subnone[k]) continue;
        medit_t *ed = &eds[ned++];
        ed->s = subsp[k].s;
        ed->e = subsp[k].e;
        gj_buf_init(&ed->rep);
        for (size_t i = 0; i < subs[k].n; i++) {
            long long x;
            mtok_int(t, subs[k].s[i], subs[k].e[i], &x);
            if (i) gj_buf_putc(&ed->rep, ',');
            gj_buf_printf(&ed->rep, "%lld", new_idx[x]);
        }
    }
    {
        medit_t *ed = &eds[ned++];
        if (itnone) { rc = mfail(err, err_sz, "bad_request: Items has no list"); goto out; }
        ed->s = itsp.s;
        ed->e = itsp.e;
        gj_buf_init(&ed->rep);
        unsigned char *seen = calloc(nkeep ? nkeep : 1, 1);
        if (!seen) goto oom;
        size_t nseen = 0;
        int first = 1, dup = 0;
        for (size_t i = 0; i < items.n; i++) {
            long long x;
            if (mtok_int(t, items.s[i], items.e[i], &x) < 0) { free(seen); rc = mfail(err, err_sz, "bad_request: bad Items entry"); goto out; }
            if ((x & 0xf) == 1) {
                long long row = x >> 4;
                if (row >= 0 && (size_t)row < rows && isrow[row]) continue;
                /* new_row for a row past the list: bisect over the removed rows */
                long long nr;
                if (row >= 0 && (size_t)row < rows) nr = keep[row];
                else nr = row - (row < 0 ? 0 : removed);
                if (nr < 0 || (size_t)nr >= nkeep || seen[nr]) dup = 1;
                else { seen[nr] = 1; nseen++; }
                if (!first) gj_buf_putc(&ed->rep, ',');
                first = 0;
                gj_buf_printf(&ed->rep, "%lld", (nr << 4) | 1);
            } else {
                if (!first) gj_buf_putc(&ed->rep, ',');
                first = 0;
                gj_buf_put(&ed->rep, t + items.s[i], items.e[i] - items.s[i]);
            }
        }
        free(seen);
        if (dup || nseen != nkeep) { rc = mfail(err, err_sz, "layout_changed"); goto out; }
    }
    {
        medit_t *ed = &eds[ned++];
        if (panone) { rc = mfail(err, err_sz, "bad_request: ParentGuids has no list"); goto out; }
        ed->s = pasp.s;
        ed->e = pasp.e;
        gj_buf_init(&ed->rep);
        int first = 1;
        for (size_t i = 0; i < np; i++) {
            if (new_idx[i] < 0) continue;
            if (!first) gj_buf_putc(&ed->rep, ',');
            first = 0;
            gj_buf_put(&ed->rep, t + parents.s[i], parents.e[i] - parents.s[i]);
        }
    }
    qsort(eds, ned, sizeof(*eds), cmp_edit_desc);
    rc = 0;
    for (size_t i = 0; i < ned && !rc; i++)
        if (mt_splice(m, eds[i].s, eds[i].e, eds[i].rep.data ? eds[i].rep.data : "", eds[i].rep.len) < 0)
            rc = mfail(err, err_sz, "out of memory");
    goto out;
oom:
    rc = mfail(err, err_sz, "out of memory");
out:
    for (int k = 0; k < 6; k++) mtoks_free(&cols[k]);
    for (int k = 0; k < 4; k++) mtoks_free(&subs[k]);
    mtoks_free(&items);
    mtoks_free(&parents);
    for (size_t i = 0; i < ned; i++) gj_buf_free(&eds[i].rep);
    free(eds);
    free(pidx); free(keep); free(new_idx);
    free(isrow); free(gone_idx); free(kept_ref); free(before);
    return rc;
}

/* _remove_foreign: *gone = the boxes taken out. */
static int mremove_foreign(mtxt_t *m, int nth, long long *gone, char *err, size_t err_sz) {
    *gone = 0;
    mview_t v;
    mboxes_t bx;
    if (mread_boxes(m, nth, MK_BANK, &v, &bx, err, err_sz) < 0) return -1;
    llv_t rows, ch;
    memset(&rows, 0, sizeof(rows));
    memset(&ch, 0, sizeof(ch));
    long long nb = 0;
    int rc = 0;
    for (size_t i = 0; i < bx.n; i++) if (bx.b[i].foreign) nb++;
    if (!nb) goto done;
    for (size_t i = 0; i < bx.n; i++)
        if (bx.b[i].foreign)
            for (size_t q = 0; q < bx.b[i].rows.n; q++)
                if (v.qty.v[bx.b[i].rows.v[q]]) { rc = mfail(err, err_sz, "verify_failed"); goto done; }
    for (size_t i = 0; i < bx.n; i++) {
        if (!bx.b[i].foreign) continue;
        if (mchildren(&v, bx.b[i].box_row, &ch) < 0) { rc = mfail(err, err_sz, "out of memory"); goto done; }
        for (size_t q = 0; q < ch.n; q++)
            if (!llv_has(&bx.b[i].rows, ch.v[q])) { rc = mfail(err, err_sz, "layout_changed"); goto done; }
    }
    for (size_t i = 0; i < bx.n; i++) if (bx.b[i].foreign && llv_push(&rows, (long long)bx.b[i].box_row) < 0) { rc = mfail(err, err_sz, "out of memory"); goto done; }
    for (size_t i = 0; i < bx.n; i++)
        if (bx.b[i].foreign)
            for (size_t q = 0; q < bx.b[i].rows.n; q++)
                if (llv_push(&rows, bx.b[i].rows.v[q]) < 0) { rc = mfail(err, err_sz, "out of memory"); goto done; }
    mboxes_free(&bx);
    mview_free(&v);
    rc = mremove_rows(m, nth, &rows, err, err_sz);
    llv_free(&rows);
    llv_free(&ch);
    if (!rc) *gone = nb;
    return rc;
done:
    mboxes_free(&bx);
    mview_free(&v);
    llv_free(&rows);
    llv_free(&ch);
    return rc;
}

/* ---- ledgers (_ledger_set, _ledger_set_pending) ---- */

static int mledger_set(mtxt_t *m, const char *list_key, long long entry, long long delta, long long balance,
                       long long new_delta, long long new_balance, char *err, size_t err_sz) {
    char pat[96];
    snprintf(pat, sizeof(pat), "\"%s\":[", list_key);
    size_t s = mfinds(m->p, m->n, pat, 0);
    if (s == M_NPOS) return mfail(err, err_sz, "bad_request: ledger list not found");
    size_t e = mfind(m->p, m->n, "]", 1, s);
    if (e == M_NPOS) return mfail(err, err_sz, "bad_request: ledger list not found");
    int pl = snprintf(pat, sizeof(pat), "\"%s\":%lld,", K_ENTRY, entry);
    size_t k = mrfind(m->p, pat, (size_t)pl, s, e);
    char old[128], neu[128];
    int ol = snprintf(old, sizeof(old), "\"%s\":%lld,\"%s\":%lld}", K_DELTA, delta, K_BALANCE, balance);
    int nl = snprintf(neu, sizeof(neu), "\"%s\":%lld,\"%s\":%lld}", K_DELTA, new_delta, K_BALANCE, new_balance);
    if (k != M_NPOS) {
        size_t f = mfind(m->p, e, old, (size_t)ol, k);
        k = f;
    }
    if (k == M_NPOS) return mfail(err, err_sz, "ledger_not_found");
    if (mt_splice(m, k, k + (size_t)ol, neu, (size_t)nl) < 0) return mfail(err, err_sz, "out of memory");
    return 0;
}

/* SHA-1 for uuid5. */
typedef struct { uint32_t h[5]; uint64_t len; uint8_t buf[64]; size_t bl; } msha1_t;

static uint32_t mrol(uint32_t x, int k) { return (x << k) | (x >> (32 - k)); }

static void msha1_block(msha1_t *s, const uint8_t *p) {
    uint32_t w[80];
    for (int i = 0; i < 16; i++) w[i] = (uint32_t)p[4 * i] << 24 | (uint32_t)p[4 * i + 1] << 16 | (uint32_t)p[4 * i + 2] << 8 | p[4 * i + 3];
    for (int i = 16; i < 80; i++) w[i] = mrol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
    uint32_t a = s->h[0], b = s->h[1], c = s->h[2], d = s->h[3], e = s->h[4];
    for (int i = 0; i < 80; i++) {
        uint32_t f, k;
        if (i < 20) { f = (b & c) | (~b & d); k = 0x5a827999u; }
        else if (i < 40) { f = b ^ c ^ d; k = 0x6ed9eba1u; }
        else if (i < 60) { f = (b & c) | (b & d) | (c & d); k = 0x8f1bbcdcu; }
        else { f = b ^ c ^ d; k = 0xca62c1d6u; }
        uint32_t tmp = mrol(a, 5) + f + e + k + w[i];
        e = d; d = c; c = mrol(b, 30); b = a; a = tmp;
    }
    s->h[0] += a; s->h[1] += b; s->h[2] += c; s->h[3] += d; s->h[4] += e;
}

static void msha1(const uint8_t *data, size_t n, uint8_t out[20]) {
    msha1_t s = {{0x67452301u, 0xefcdab89u, 0x98badcfeu, 0x10325476u, 0xc3d2e1f0u}, 0, {0}, 0};
    s.len = (uint64_t)n * 8;
    size_t i = 0;
    for (; i + 64 <= n; i += 64) msha1_block(&s, data + i);
    uint8_t tail[128];
    size_t r = n - i;
    memcpy(tail, data + i, r);
    tail[r++] = 0x80;
    size_t tl = r <= 56 ? 64 : 128;
    memset(tail + r, 0, tl - r);
    for (int k = 0; k < 8; k++) tail[tl - 1 - k] = (uint8_t)(s.len >> (8 * k));
    msha1_block(&s, tail);
    if (tl == 128) msha1_block(&s, tail + 64);
    for (int k = 0; k < 5; k++) {
        out[4 * k] = (uint8_t)(s.h[k] >> 24); out[4 * k + 1] = (uint8_t)(s.h[k] >> 16);
        out[4 * k + 2] = (uint8_t)(s.h[k] >> 8); out[4 * k + 3] = (uint8_t)s.h[k];
    }
}

/* uuid.uuid5(uuid.NAMESPACE_OID, name) as text. */
static void muuid5(const char *name, char out[37]) {
    static const uint8_t ns[16] = {0x6b, 0xa7, 0xb8, 0x12, 0x9d, 0xad, 0x11, 0xd1, 0x80, 0xb4, 0x00, 0xc0, 0x4f, 0xd4, 0x30, 0xc8};
    uint8_t buf[160], h[20];
    size_t nl = strlen(name);
    if (nl > sizeof(buf) - 16) nl = sizeof(buf) - 16;
    memcpy(buf, ns, 16);
    memcpy(buf + 16, name, nl);
    msha1(buf, 16 + nl, h);
    h[6] = (uint8_t)((h[6] & 0x0f) | 0x50);
    h[8] = (uint8_t)((h[8] & 0x3f) | 0x80);
    snprintf(out, 37, "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x", h[0], h[1], h[2], h[3], h[4],
             h[5], h[6], h[7], h[8], h[9], h[10], h[11], h[12], h[13], h[14], h[15]);
}

/* _pending_chunks: count and the sizes (step, then the last). */
static long long mceil_div(long long a, long long b) { return a >= 0 ? (a + b - 1) / b : -((-a) / b); }

static size_t mpending_chunks(long long amount, long long chunk, long long *step, long long *last) {
    if (amount <= 0) return 0;
    long long s = 1;
    if (chunk > s) s = chunk;
    long long c = mceil_div(amount, M_PENDING_MAX);
    if (c > s) s = c;
    long long n = mceil_div(amount, s);
    *step = s;
    *last = amount - s * (n - 1);
    return (size_t)n;
}

static const char M_PENDING_ZERO[] =
    "{\"$0x9d8e7980\":0,\"$0x6d0bd92f\":0,\"$0xf0e40798\":{\"$data\":\"0x00000000\"},\"$0x37f7ebed\":{\"$data\":\"0x00000000\"},"
    "\"$0xd876c338\":{\"$data\":\"0x00000000\"},\"$0xcfcdc72c\":0,\"$0x706a1287\":0,\"$0xa662d8be\":0,\"$0x818f6f6d\":0,"
    "\"$0x1d8ea5ae\":{\"$data\":\"00000000-0000-0000-0000-000000000000\"}}";

static int mledger_set_pending(mtxt_t *m, long long target, long long chunk_size, const minfo_t *info, long long old,
                               long long *count, char *err, size_t err_sz) {
    const uint8_t *t = m->p;
    size_t n = m->n;
    gj_span book, arr;
    if (mbook_span(t, n, &book) < 0 || t[book.s] != '{' || gj_member(t, n, book.s, L_PENDING, &arr) != 0 || t[arr.s] != '[')
        return mfail(err, err_sz, "ledger_not_found");
    /* elements */
    size_t cap = 0, nel = 0;
    gj_span *els = NULL;
    unsigned char *nonact = NULL;
    {
        size_t pos = arr.s + 1;
        gj_ws(t, n, pos, &pos);
        if (t[pos] != ']') {
            for (;;) {
                gj_span v;
                if (gj_value(t, n, pos, &v) < 0) { free(els); return mfail(err, err_sz, "layout_changed"); }
                if (nel == cap) {
                    cap = cap ? cap * 2 : 32;
                    gj_span *p = realloc(els, cap * sizeof(*p));
                    if (!p) { free(els); return mfail(err, err_sz, "out of memory"); }
                    els = p;
                }
                els[nel++] = v;
                pos = v.e;
                if (t[pos] == ',') { pos++; continue; }
                if (t[pos] == ']') break;
                free(els);
                return mfail(err, err_sz, "layout_changed");
            }
        }
    }
    nonact = calloc(nel ? nel : 1, 1);
    if (!nonact) { free(els); return mfail(err, err_sz, "out of memory"); }
    size_t n_non = 0;
    for (size_t i = 0; i < nel; i++) {
        mentry_t x;
        mentry_read(t, n, els[i], &x);
        if (!mentry_active(&x) && !mentry_placeholder(&x)) { nonact[i] = 1; n_non++; }
    }
    size_t inner_s = arr.s + 1, e = arr.e - 1;
    gj_buf body;
    gj_buf_init(&body);
    int rc = 0;
    /* the non-active entries, the last `keep` of them, joined */
#define PUT_NONACTIVE(keepn)                                                         \
    do {                                                                             \
        size_t skip_ = n_non > (keepn) ? n_non - (keepn) : 0, seen_ = 0, first_ = 1;  \
        for (size_t i_ = 0; i_ < nel; i_++) {                                        \
            if (!nonact[i_]) continue;                                               \
            if (seen_++ < skip_) continue;                                           \
            if (!first_) gj_buf_putc(&body, ',');                                    \
            first_ = 0;                                                              \
            gj_buf_put(&body, t + els[i_].s, els[i_].e - els[i_].s);                 \
        }                                                                            \
    } while (0)
    if (target == 0) {
        if (n_non) PUT_NONACTIVE((size_t)M_PENDING_MAX);
        else gj_buf_puts(&body, M_PENDING_ZERO);
        *count = 0;
    } else {
        long long existing_n = info->pl_active_n, existing_sum = info->pl_active_sum;
        long long next_id = info->pl_max_entry + 1, owner = info->pl_owner;
        int keep_whole = 0, have_keep = 0;
        size_t nch = 0;
        long long step = 0, last = 0;
        int rem = 1;
        if (existing_n && target > existing_sum && existing_sum == old) {
            long long st2, la2;
            size_t ne = mpending_chunks(target - existing_sum, chunk_size, &st2, &la2);
            int all_le = (ne == 0) || (st2 <= chunk_size && la2 <= chunk_size);
            if ((long long)(nel + ne) <= M_PENDING_MAX && all_le) {
                keep_whole = 1;
                have_keep = 1;
                nch = ne; step = st2; last = la2;
                rem = 0;
            }
        }
        if (rem) {
            nch = mpending_chunks(target, chunk_size, &step, &last);
            if ((long long)nch < M_PENDING_MAX) {
                size_t k = (size_t)(M_PENDING_MAX - (long long)nch);
                if (n_non && k) { PUT_NONACTIVE(k); have_keep = 1; }
            }
        }
        if (keep_whole) gj_buf_put(&body, t + inner_s, e - inner_s);
        if (have_keep && keep_whole && inner_s == e) have_keep = 0;     /* an empty queue kept verbatim is b'' */
        if (have_keep && body.len == 0) have_keep = 0;
        for (size_t k = 0; k < nch; k++) {
            long long amt = k + 1 < nch ? step : last;
            long long eid = next_id + (long long)k;
            char name[96], uid[37];
            snprintf(name, sizeof(name), "save-garage:pending:%lld:%lld:%zu", eid, amt, k);
            muuid5(name, uid);
            if (have_keep || k) gj_buf_putc(&body, ',');
            gj_buf_printf(&body,
                          "{\"$0x9d8e7980\":%lld,\"$0x6d0bd92f\":%lld,\"$0xf0e40798\":{\"$data\":\"0x00000000\"},"
                          "\"$0x37f7ebed\":{\"$data\":\"0x00000000\"},\"$0xd876c338\":{\"$data\":\"0x00000000\"},"
                          "\"$0xcfcdc72c\":0,\"$0x706a1287\":0,\"$0xa662d8be\":%lld,\"$0x818f6f6d\":-1,"
                          "\"$0x1d8ea5ae\":{\"$data\":\"%s\"}}",
                          eid, owner, amt, uid);
        }
        *count = (rem ? 0 : existing_n) + (long long)nch;
    }
#undef PUT_NONACTIVE
    free(els);
    free(nonact);
    if (mt_splice(m, inner_s, e, body.data ? body.data : "", body.len) < 0) rc = mfail(err, err_sz, "out of memory");
    gj_buf_free(&body);
    return rc;
}

/* ---- the stats mirrors ---- */

typedef struct {
    mtxt_t *st;
    const minfo_t *info;
    long long *vals;
} mstats_t;

static int mstat_set(mstats_t *s, size_t si, long long nv, char *err, size_t err_sz) {
    size_t p = mfinds(s->st->p, s->st->n, "\"$0x97232209\":", 0);
    if (p != M_NPOS) p = mfinds(s->st->p, s->st->n, "\"$0x450ce2f0\":", p);
    size_t a = p == M_NPOS ? M_NPOS : mfind(s->st->p, s->st->n, "[", 1, p);
    size_t z = a == M_NPOS ? M_NPOS : mfind(s->st->p, s->st->n, "]", 1, a + 1);
    if (z == M_NPOS) return mfail(err, err_sz, "bad_request: stats not found");
    mset_t c = {(long long)si, s->vals[si], nv};
    if (mset_many(s->st, a + 1, z, &c, 1, err, err_sz) < 0) return -1;
    s->vals[si] = nv;
    return 0;
}

/* own_rows(base, inv) */
static size_t mown_rows(const minfo_t *m, int has_base, long long base, int inv, size_t *out, size_t max) {
    size_t k = 0;
    if (!has_base) return 0;
    size_t nz = m->ids.n < m->chars.n ? m->ids.n : m->chars.n;
    for (size_t i = 0; i < nz && k < max; i++)
        if (m->ids.v[i] == base && m->chars.v[i] == inv + 1) out[k++] = i;
    return k;
}

#define M_ROWS_MAX 64

/* ---- patch ---- */

static int msame_item(const mitem_t *x, const g6_money_change_t *ch, int *keyerr) {
    if (!ch->src_ok) return 0;
    if (ch->inv.t == 0) { *keyerr = 1; return 0; }
    if (!mnum_eq(&ch->inv, x->inv)) return 0;
    if (ch->idx.t == 0) { *keyerr = 1; return 0; }
    return mnum_eq(&ch->idx, x->idx);
}

static void mlog_line(gj_buf *log, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void mlog_line(gj_buf *log, const char *fmt, ...) {
    if (!log) return;
    char buf[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    gj_buf_puts(log, buf);
}

static const char *mwho(int inv) { return inv == 0 ? "Lucia" : inv == 1 ? "Jason" : "inventory"; }

int g6_money_patch(gjsav_t *j, const g6_money_choice_t *c, gj_buf *log, char *err, size_t err_sz) {
    msecs_t s;
    if (msecs_get(j, &s, err, err_sz) < 0) return -1;
    minfo_t info;
    if (mscan(s.it, s.itn, s.st, s.stn, s.has_led ? s.lt : NULL, s.ltn, &info, err, err_sz) < 0) return -1;
    mtxt_t inv, st, led;
    memset(&inv, 0, sizeof(inv));
    memset(&st, 0, sizeof(st));
    memset(&led, 0, sizeof(led));
    long long *vals = NULL;
    size_t *order = NULL;
    long long *found = NULL;
    long long *eff_lim = NULL;          /* per change: the limit its readback is checked against (after a tier added boxes) */
    unsigned char *skip_check = NULL;   /* per change: a limit-only change leaves the amount as it is */
    int rc = -1;
    /* bank_now / pend_now */
    long long *bank_v = NULL, *bank_s = NULL, *bank_m = NULL;
    int *bank_has = NULL;
    int ninv = info.n_inv > 2 ? info.n_inv : 2;
    if (mt_init(&inv, s.it, s.itn) < 0 || mt_init(&st, s.st, s.stn) < 0 || (s.has_led && mt_init(&led, s.lt, s.ltn) < 0)) {
        fail(err, err_sz, "out of memory");
        goto out;
    }
    vals = malloc((info.stats.n ? info.stats.n : 1) * sizeof(long long));
    order = malloc((c->n ? c->n : 1) * sizeof(size_t));
    found = malloc((c->n ? c->n : 1) * sizeof(long long));
    eff_lim = calloc(c->n ? c->n : 1, sizeof(long long));
    skip_check = calloc(c->n ? c->n : 1, 1);
    bank_v = calloc((size_t)ninv, sizeof(long long));
    bank_s = calloc((size_t)ninv, sizeof(long long));
    bank_m = calloc((size_t)ninv, sizeof(long long));
    bank_has = calloc((size_t)ninv, sizeof(int));
    if (!vals || !order || !found || !eff_lim || !skip_check || !bank_v || !bank_s || !bank_m || !bank_has) { fail(err, err_sz, "out of memory"); goto out; }
    if (info.stats.n) memcpy(vals, info.stats.v, info.stats.n * sizeof(long long));
    for (size_t i = 0; i < info.n; i++) {
        const mitem_t *x = &info.items[i];
        if (x->kind != MK_BANK) continue;
        bank_v[x->inv] = x->value; bank_s[x->inv] = x->spendable; bank_m[x->inv] = x->max; bank_has[x->inv] = 1;
    }
    mstats_t ms = {&st, &info, vals};
    /* sorted(changes, key=account): the cash / other changes first, then the accounts (stable) */
    for (size_t k = 0; k < c->n; k++) {
        const g6_money_change_t *ch = &c->v[k];
        found[k] = -1;
        if (ch->not_object) { fail(err, err_sz, "bad_request: a money change is not an object"); goto out; }
        for (size_t i = 0; i < info.n; i++) {
            int keyerr = 0;
            int same = msame_item(&info.items[i], ch, &keyerr);
            if (keyerr) { fail(err, err_sz, "bad_request: a money change names no inv / idx"); goto out; }
            if (same) { found[k] = (long long)i; break; }
        }
    }
    size_t no = 0;
    for (int pass = 0; pass < 2; pass++)
        for (size_t k = 0; k < c->n; k++) {
            int acct = found[k] >= 0 && info.items[found[k]].kind <= MK_STASH;
            if (acct == pass) order[no++] = k;
        }
    for (size_t oi = 0; oi < no; oi++) {
        const g6_money_change_t *ch = &c->v[order[oi]];
        if (found[order[oi]] < 0) { fail(err, err_sz, "stale_item"); goto out; }
        mitem_t cur = info.items[found[order[oi]]];     /* a copy: a tier changes its limits */
        const mitem_t *it = &cur;
        if (ch->value.t == 0) { fail(err, err_sz, "bad_request: a money change has no value"); goto out; }
        if (!mnum_eq(&ch->value, it->value)) { fail(err, err_sz, "stale_item"); goto out; }
        if (ch->stacks < 0 || ch->repair < 0 || (ch->repair && it->kind != MK_BANK)) { fail(err, err_sz, "bad_request: stacks / repair"); goto out; }
        long long nv;
        const g6_money_num_t *q = &ch->new_value;
        if (q->t == 1 || q->t == 3) nv = q->i;
        else if (q->t == 2) {
            if (isnan(q->d) || isinf(q->d)) { fail(err, err_sz, "bad_request: newValue is not a number"); goto out; }
            double r = nearbyint(q->d);
            nv = r < -4e18 ? -4000000000000000000LL : r > 4e18 ? 4000000000000000000LL : (long long)r;
        } else { fail(err, err_sz, "bad_request: newValue is not a number"); goto out; }
        /* a change with a tier and the same amount only raises the limit (an amount above it, in extra stacks, stays) */
        int limit_only = ch->tier != -1 && nv == it->value && !ch->repair && !(it->kind == MK_BANK && it->stuck);
        if (!limit_only && (nv < 0 || nv > 2147483647LL)) { fail(err, err_sz, "out_of_range"); goto out; }
        if (ch->tier != -1) {
            if (ch->tier < 0 || it->kind != MK_BANK) { fail(err, err_sz, "bad_request: tier"); goto out; }
            int added = 0;
            if (madd_tier(&inv, it->inv, ch->tier, c, &added, err, err_sz) < 0) goto out;
            if (added) {
                mview_t tv;
                mboxes_t tb;
                if (mread_boxes(&inv, it->inv, MK_BANK, &tv, &tb, err, err_sz) < 0) goto out;
                long long to = mown_limit(&tb);
                cur.max = to;
                cur.max_stacks = mlimit(MK_BANK, &tb, (long long)tv.items_n);
                mboxes_free(&tb);
                mview_free(&tv);
                mlog_line(log, "money: BuckMe limit %lld -> %lld (%s, %d boxes added up to %s)\n", info.items[found[order[oi]]].max, to,
                          mwho(it->inv), added, M_TIERS[ch->tier]);
            }
        }
        long long lim = it->has_max ? it->max : nv;
        if (ch->stacks && (it->kind == MK_BANK || it->kind == MK_PENDING)) lim = it->max_stacks;
        eff_lim[order[oi]] = lim;
        if (limit_only) { skip_check[order[oi]] = 1; continue; }
        if (nv > lim) nv = lim;
        long long old = it->value;
        int nth = it->inv;
        if (nv == old && !(it->kind == MK_BANK && it->stuck)) {
            if (ch->repair) {
                long long gone = 0;
                if (mremove_foreign(&inv, nth, &gone, err, err_sz) < 0) goto out;
                if (gone) mlog_line(log, "money: BuckMe limit fixed (%s, %lld boxes)\n", mwho(nth), gone);
            }
            continue;
        }
        if (it->kind == MK_BANK || it->kind == MK_SAVINGS) {
            if (mset_account(&inv, nth, it->kind, nv, c, err, err_sz) < 0) goto out;
            if (ch->repair) {
                long long gone = 0;
                if (mremove_foreign(&inv, nth, &gone, err, err_sz) < 0) goto out;
                if (gone) mlog_line(log, "money: BuckMe limit fixed (%s, %lld boxes)\n", mwho(nth), gone);
            }
        } else if (it->kind == MK_STASH) {
            if (mset_stash(&inv, nth, nv, c, err, err_sz) < 0) goto out;
        } else if (it->kind == MK_PENDING) {
            if (!info.has_pending_ledger) { fail(err, err_sz, "ledger_not_found"); goto out; }
            if (mset_pending(&inv, nth, nv, c, err, err_sz) < 0) goto out;
        } else {
            if (mset_one(&inv, nth, it->idx, old, nv, err, err_sz) < 0) goto out;
        }
        mlog_line(log, "money: %s (%s) %lld -> %lld\n", MK_NAME[it->kind], mwho(nth), old, nv);
        size_t rows[M_ROWS_MAX], nr;
        if (it->kind == MK_BANK) {
            long long spend = it->spendable;
            long long p_cur = (nth < info.n_inv && info.has_pend_qty[nth]) ? info.pend_qty[nth] : 0;
            int has_basis = 0;
            long long bank_basis = 0;
            nr = mown_rows(&info, info.has_base[SB_CHECKING], info.base[SB_CHECKING], nth, rows, M_ROWS_MAX);
            for (size_t r = 0; r < nr; r++) {
                long long x = vals[rows[r]], basis;
                if (x == spend + p_cur) basis = spend;
                else if (x == old + p_cur) basis = old;
                else if (x == spend) basis = spend;
                else if (x == old) basis = old;
                else continue;
                has_basis = 1;
                bank_basis = basis;
                if (mstat_set(&ms, rows[r], x - basis + nv, err, err_sz) < 0) goto out;
            }
            nr = mown_rows(&info, info.has_base[SB_COMBINED], info.base[SB_COMBINED], nth, rows, M_ROWS_MAX);
            for (size_t r = 0; r < nr; r++) {
                long long x = vals[rows[r]];
                if (x < spend) continue;
                long long basis = has_basis ? bank_basis : (x >= old + p_cur ? old : spend);
                if (x >= basis && mstat_set(&ms, rows[r], x - basis + nv, err, err_sz) < 0) goto out;
            }
            bank_v[nth] = nv; bank_s[nth] = nv; bank_m[nth] = it->max; bank_has[nth] = 1;
            if (info.has_ledger_last) {
                if (!s.has_led) { fail(err, err_sz, "layout_changed"); goto out; }
                if (mledger_set(&led, L_CHECKING, info.ll_entry, info.ll_amount, info.ll_balance,
                                info.ll_amount + nv - info.ll_balance, nv, err, err_sz) < 0) goto out;
            } else {
                mlog_line(log, "money: checking ledger entry not found, skipped\n");
            }
        } else if (it->kind == MK_PENDING) {
            long long bo = bank_has[nth] ? bank_v[nth] : 0, bs = bank_has[nth] ? bank_s[nth] : 0, bm = bank_has[nth] ? bank_m[nth] : 0;
            int moved = 0;
            nr = mown_rows(&info, info.has_base[SB_CHECKING], info.base[SB_CHECKING], nth, rows, M_ROWS_MAX);
            for (size_t r = 0; r < nr; r++) {
                long long x = vals[rows[r]];
                if ((x == bo + old || x == bs + old || x == bm + old) && x >= old) {
                    if (mstat_set(&ms, rows[r], x - old + nv, err, err_sz) < 0) goto out;
                    moved = 1;
                }
            }
            if (moved) {
                nr = mown_rows(&info, info.has_base[SB_COMBINED], info.base[SB_COMBINED], nth, rows, M_ROWS_MAX);
                for (size_t r = 0; r < nr; r++) {
                    long long x = vals[rows[r]];
                    if (x >= old && mstat_set(&ms, rows[r], x - old + nv, err, err_sz) < 0) goto out;
                }
            }
            if (nth < info.n_inv) { info.has_pend_qty[nth] = 1; info.pend_qty[nth] = nv; }
            if (!s.has_led) { fail(err, err_sz, "layout_changed"); goto out; }
            long long cnt = 0;
            if (mledger_set_pending(&led, nv, it->chunk, &info, old, &cnt, err, err_sz) < 0) goto out;
            mlog_line(log, "money: pending queue %lld entries\n", cnt);
        } else if (it->kind == MK_SAVINGS) {
            size_t nz = info.ids.n;
            for (size_t si = 0; si < nz; si++) {
                if (info.has_base[SB_SAVINGS] && info.ids.v[si] == info.base[SB_SAVINGS] && si < info.stats.n && vals[si] == old)
                    if (mstat_set(&ms, si, nv, err, err_sz) < 0) goto out;
            }
            if (info.has_savings) {
                if (!s.has_led) { fail(err, err_sz, "layout_changed"); goto out; }
                if (mledger_set(&led, L_SAVINGS, info.sv_entry, info.sv_amount, info.sv_balance,
                                info.sv_amount + nv - info.sv_balance, nv, err, err_sz) < 0) goto out;
            }
        } else if (it->kind == MK_STASH) {
            for (int ii = 0; ii < 2; ii++) {
                int moved = 0;
                nr = mown_rows(&info, info.has_stash_base, info.stash_base, ii, rows, M_ROWS_MAX);
                for (size_t r = 0; r < nr; r++) {
                    if (vals[rows[r]] == old) {
                        if (mstat_set(&ms, rows[r], nv, err, err_sz) < 0) goto out;
                        moved = 1;
                    }
                }
                if (moved) {
                    nr = mown_rows(&info, info.has_base[SB_COMBINED], info.base[SB_COMBINED], ii, rows, M_ROWS_MAX);
                    for (size_t r = 0; r < nr; r++) {
                        long long x = vals[rows[r]];
                        if (x >= old && mstat_set(&ms, rows[r], x - old + nv, err, err_sz) < 0) goto out;
                    }
                }
            }
        } else if (it->kind == MK_CASH) {
            int moved = 0;
            nr = mown_rows(&info, info.has_base[SB_CASH], info.base[SB_CASH], nth, rows, M_ROWS_MAX);
            for (size_t r = 0; r < nr; r++) {
                if (vals[rows[r]] == old) {
                    if (mstat_set(&ms, rows[r], nv, err, err_sz) < 0) goto out;
                    moved = 1;
                }
            }
            if (moved) {
                nr = mown_rows(&info, info.has_base[SB_COMBINED], info.base[SB_COMBINED], nth, rows, M_ROWS_MAX);
                for (size_t r = 0; r < nr; r++) {
                    long long x = vals[rows[r]];
                    if (x >= old && mstat_set(&ms, rows[r], x - old + nv, err, err_sz) < 0) goto out;
                }
            }
        }
    }
    /* one rebuild, as money._rebuild: every changed section, or the inventory as it was when nothing changed */
    {
        size_t i_inv = s.i_inv, i_stat = s.i_stat, i_led = s.i_led;
        int any = inv.dirty || st.dirty || (s.has_led && led.dirty);
        if (inv.dirty || !any) { if (gjsav_replace(j, i_inv, inv.p, inv.n, err, err_sz) < 0) goto out; }
        if (st.dirty) { if (gjsav_replace(j, i_stat, st.p, st.n, err, err_sz) < 0) goto out; }
        if (s.has_led && led.dirty) { if (gjsav_replace(j, i_led, led.p, led.n, err, err_sz) < 0) goto out; }
    }
    /* read back: each account changed now holds its new total */
    {
        msecs_t s2;
        minfo_t after;
        if (msecs_get(j, &s2, err, err_sz) < 0) goto out;
        if (mscan(s2.it, s2.itn, s2.st, s2.stn, s2.has_led ? s2.lt : NULL, s2.ltn, &after, err, err_sz) < 0) goto out;
        int bad = 0;
        for (size_t oi = 0; oi < no && !bad; oi++) {
            const g6_money_change_t *ch = &c->v[order[oi]];
            const mitem_t *it = &info.items[found[order[oi]]];
            if (it->kind > MK_STASH) continue;
            int later = 0;          /* only the last change of an account is checked */
            for (size_t o2 = oi + 1; o2 < no; o2++) {
                const mitem_t *i2 = &info.items[found[order[o2]]];
                if (i2->inv == it->inv && i2->kind == it->kind) later = 1;
            }
            if (later) continue;
            long long want = 0;
            const g6_money_num_t *q = &ch->new_value;
            want = (q->t == 2) ? (long long)nearbyint(q->d) : q->i;
            if (skip_check[order[oi]]) continue;
            long long lim = it->has_max ? eff_lim[order[oi]] : want;
            if (want > lim) want = lim;
            const mitem_t *a = NULL;
            for (size_t i = 0; i < after.n; i++) if (after.items[i].inv == it->inv && after.items[i].kind == it->kind) { a = &after.items[i]; break; }
            if (a ? a->value != want : want != 0) bad = 1;
        }
        minfo_free(&after);
        if (bad) { fail(err, err_sz, "verify_failed: money read-back differs"); goto out; }
    }
    rc = 0;
out:
    mt_free(&inv);
    mt_free(&st);
    mt_free(&led);
    free(vals); free(order); free(found); free(eff_lim); free(skip_check);
    free(bank_v); free(bank_s); free(bank_m); free(bank_has);
    minfo_free(&info);
    return rc;
}

/* ---- the entry points wired today (gta6_internal.h) ---- */

int g6_money_inspect(const gjsav_t *j, gj_buf *out, char *err, size_t err_sz) { return g6_money_scan(j, out, err, err_sz); }

/* The older request shape ({inv, idx, value, newValue}, no stacks or repair): money.patch with those changes. */
int g6_money_apply(gjsav_t *j, const g6_change_t *changes, size_t n, gj_buf *log, char *err, size_t err_sz) {
    if (n == 0) return fail(err, err_sz, "bad_request: money edit names no items");
    g6_money_choice_t c;
    memset(&c, 0, sizeof(c));
    c.item_start[0] = c.item_start[1] = -1;
    c.v = calloc(n, sizeof(*c.v));
    if (!c.v) return fail(err, err_sz, "out of memory");
    c.n = n;
    for (size_t i = 0; i < n; i++) {
        g6_money_change_t *x = &c.v[i];
        x->src_ok = 1;
        x->inv.t = x->idx.t = x->value.t = x->new_value.t = 1;
        x->inv.i = changes[i].inv;
        x->idx.i = changes[i].idx;
        x->value.i = changes[i].oldv;
        x->new_value.i = changes[i].newv;
    }
    int r = g6_money_patch(j, &c, log, err, err_sz);
    g6_money_free(&c);
    return r;
}
