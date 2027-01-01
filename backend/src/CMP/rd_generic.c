/* Generic Flan Saves editor schema for the Ready or Not / Dragon's Dogma 2 editors:
 * GameField list -> {"groups":[...]} rows, lead apply bodies -> edit texts, and the
 * verify-by-reread check (see rd_common.h). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "rd_common.h"

static int put_str(gj_buf *b, const char *s) {
    if (gj_buf_putc(b, '"') < 0 || gj_buf_esc(b, s ? s : "") < 0) return -1;
    return gj_buf_putc(b, '"');
}

static int put_kv(gj_buf *b, const char *k, const char *v) {
    if (gj_buf_printf(b, "\"%s\":", k) < 0) return -1;
    return v ? put_str(b, v) : gj_buf_puts(b, "null");
}

static int write_options(gj_buf *b, const gf_option *o, size_t n) {
    for (size_t k = 0; k < n; k++) {
        if (k && gj_buf_putc(b, ',') < 0) return -1;
        if (gj_buf_putc(b, '{') < 0 || put_kv(b, "value", o[k].value) < 0 || gj_buf_putc(b, ',') < 0 ||
            put_kv(b, "label", o[k].label) < 0)
            return -1;
        if (o[k].group && (gj_buf_putc(b, ',') < 0 || put_kv(b, "group", o[k].group) < 0)) return -1;
        if (gj_buf_putc(b, '}') < 0) return -1;
    }
    return 0;
}

static const char *group_of(const gf_field *f) { return f->group ? f->group : f->section; }

static int write_field(gj_buf *b, const gf_field *f) {
    static const char *types[] = {"int", "string", "bool", "enum", "bool", "info"};
    const char *desc = f->desc ? f->desc : (f->detail ? f->detail : "");
    if (gj_buf_putc(b, '{') < 0 || put_kv(b, "id", f->id) < 0 || gj_buf_putc(b, ',') < 0 ||
        put_kv(b, "label", f->label) < 0 || gj_buf_printf(b, ",\"type\":\"%s\",\"value\":", types[f->kind]) < 0)
        return -1;
    if (f->kind == GF_ACTION) { if (gj_buf_puts(b, "false") < 0) return -1; }
    else if (gf_write_value(b, f) < 0) return -1;
    if (f->kind == GF_INTEGER && gj_buf_printf(b, ",\"min\":%lld,\"max\":%lld,\"step\":1", f->min, f->max) < 0) return -1;
    if (f->kind == GF_TEXT && gj_buf_printf(b, ",\"maxLength\":%d", f->max_len) < 0) return -1;
    if (f->kind == GF_CHOICE && f->list) {
        if (gj_buf_putc(b, ',') < 0 || put_kv(b, "list", f->list) < 0) return -1;
    } else if (f->kind == GF_CHOICE) {
        if (gj_buf_puts(b, ",\"options\":[") < 0 || write_options(b, f->opts, f->n_opts) < 0) return -1;
        if (gj_buf_putc(b, ']') < 0) return -1;
    }
    if (gj_buf_putc(b, ',') < 0 || put_kv(b, "unit", f->unit ? f->unit : "") < 0 || gj_buf_putc(b, ',') < 0 ||
        put_kv(b, "desc", desc) < 0)
        return -1;
    return gj_buf_printf(b, ",\"experimental\":%s,\"readonly\":%s}", f->experimental ? "true" : "false",
                         f->kind == GF_READONLY ? "true" : "false");
}

int rd_generic_inspect(gj_buf *out, const char *game, const char *title, const char *file,
                       const gf_list *fields, const char *const *notes, size_t n_notes, const char *problem) {
    return rd_generic_inspect_lists(out, game, title, file, fields, notes, n_notes, problem, NULL, 0);
}

int rd_generic_inspect_lists(gj_buf *out, const char *game, const char *title, const char *file, const gf_list *fields,
                             const char *const *notes, size_t n_notes, const char *problem, const gf_listdef *lists,
                             size_t n_lists) {
    if (gj_buf_puts(out, "{\"ok\":true,") < 0 || put_kv(out, "game", game) < 0 || gj_buf_putc(out, ',') < 0 ||
        put_kv(out, "title", title) < 0 || gj_buf_putc(out, ',') < 0 || put_kv(out, "file", file) < 0)
        return -1;
    if (n_lists) {
        if (gj_buf_puts(out, ",\"lists\":{") < 0) return -1;
        for (size_t i = 0; i < n_lists; i++) {
            if ((i && gj_buf_putc(out, ',') < 0) || put_str(out, lists[i].id) < 0 || gj_buf_puts(out, ":[") < 0 ||
                write_options(out, lists[i].opts, lists[i].n) < 0 || gj_buf_putc(out, ']') < 0)
                return -1;
        }
        if (gj_buf_putc(out, '}') < 0) return -1;
    }
    if (gj_buf_puts(out, ",\"groups\":[") < 0) return -1;
    /* groups in order of first appearance */
    char *done = calloc(fields->n ? fields->n : 1, 1);
    if (!done) return -1;
    int first_group = 1;
    for (size_t i = 0; i < fields->n; i++) {
        if (done[i] || fields->v[i].hidden) continue;
        const char *g = group_of(&fields->v[i]);
        if (!first_group && gj_buf_putc(out, ',') < 0) goto oom;
        first_group = 0;
        if (gj_buf_putc(out, '{') < 0 || put_kv(out, "name", g) < 0 || gj_buf_puts(out, ",\"fields\":[") < 0) goto oom;
        int first = 1;
        for (size_t j = i; j < fields->n; j++) {
            if (done[j] || fields->v[j].hidden || strcmp(group_of(&fields->v[j]), g)) continue;
            done[j] = 1;
            if (!first && gj_buf_putc(out, ',') < 0) goto oom;
            first = 0;
            if (write_field(out, &fields->v[j]) < 0) goto oom;
        }
        if (gj_buf_puts(out, "]}") < 0) goto oom;
    }
    free(done);
    if (gj_buf_puts(out, "],\"notes\":[") < 0) return -1;
    for (size_t i = 0; i < n_notes; i++) {
        if (i && gj_buf_putc(out, ',') < 0) return -1;
        if (put_str(out, notes[i]) < 0) return -1;
    }
    if (gj_buf_puts(out, "],") < 0 || put_kv(out, "problem", problem) < 0) return -1;
    return gj_buf_putc(out, '}');
oom:
    free(done);
    return -1;
}

static int json_bool(const uint8_t *t, gj_span v, int *out) {
    size_t n = v.e - v.s;
    if (n == 4 && !memcmp(t + v.s, "true", 4)) { *out = 1; return 0; }
    if (n == 5 && !memcmp(t + v.s, "false", 5)) { *out = 0; return 0; }
    if (n == 1 && (t[v.s] == '1' || t[v.s] == '0')) { *out = t[v.s] == '1'; return 0; }
    if (n == 6 && !memcmp(t + v.s, "\"true\"", 6)) { *out = 1; return 0; }
    if (n == 7 && !memcmp(t + v.s, "\"false\"", 7)) { *out = 0; return 0; }
    return -1;
}

int rd_format_value(gj_buf *b, const gf_field *f, const char *text) {
    switch (f->kind) {
    case GF_INTEGER: {
        long long v;
        if (rd_parse_int(text, &v) < 0) return gj_buf_puts(b, text);
        char digits[32], out[48];
        unsigned long long u = v < 0 ? 0ULL - (unsigned long long)v : (unsigned long long)v;
        snprintf(digits, sizeof(digits), "%llu", u);
        size_t n = strlen(digits), w = 0;
        if (v < 0) out[w++] = '-';
        for (size_t i = 0; i < n; i++) {
            if (i && (n - i) % 3 == 0) out[w++] = ',';
            out[w++] = digits[i];
        }
        out[w] = 0;
        return gj_buf_puts(b, out);
    }
    case GF_TOGGLE: return gj_buf_puts(b, !strcmp(text, "true") ? "On" : "Off");
    case GF_ACTION: return gj_buf_puts(b, "done");
    case GF_CHOICE:
        for (size_t k = 0; k < f->n_opts; k++)
            if (!strcmp(f->opts[k].value, text)) return gj_buf_puts(b, f->opts[k].label);
        return gj_buf_puts(b, text);
    default: return gj_buf_puts(b, text);
    }
}

static const char *field_text(rd_arena *a, const gf_field *f) {
    switch (f->vkind) {
    case GV_INTEGER: return rd_printf(a, "%lld", f->ival);
    case GV_TOGGLE: return f->bval ? "true" : "false";
    case GV_ACTION: return "";
    default: return f->sval ? f->sval : "";
    }
}

int rd_generic_edits(rd_arena *a, const char *body, size_t len, const gf_list *fields, rd_edits *out,
                     char *err, size_t err_sz) {
    const uint8_t *t = (const uint8_t *)body;
    gj_span root, v, ed;
    memset(out, 0, sizeof(*out));
    if (!body || gj_value(t, len, 0, &root) < 0 || t[root.s] != '{')
        return rd_fail(err, err_sz, "bad_request: body must be a JSON object");
    int yes = 0;
    if (gj_member(t, len, root.s, "confirm", &v) != 0 || json_bool(t, v, &yes) < 0 || !yes)
        return rd_fail(err, err_sz, "confirm_required: set \"confirm\":true to write the save");
    if (gj_member(t, len, root.s, "edits", &ed) != 0 || t[ed.s] != '[')
        return rd_fail(err, err_sz, "bad_request: \"edits\" must be an array");
    size_t count = 0;
    if (gj_array_len(t, len, ed.s, &count) < 0) return rd_fail(err, err_sz, "bad_request: bad edits array");
    if (!count) return rd_fail(err, err_sz, "bad_request: no edits");
    out->v = rd_alloc(a, count * sizeof(rd_edit));
    if (!out->v) return rd_fail(err, err_sz, "out_of_memory");
    for (size_t i = 0; i < count; i++) {
        gj_span el, idv, vv, ov;
        if (gj_array_n(t, len, ed.s, i, &el) != 0 || t[el.s] != '{')
            return rd_fail(err, err_sz, "bad_request: edit %zu is not an object", i);
        if (gj_member(t, len, el.s, "id", &idv) != 0 || gj_member(t, len, el.s, "value", &vv) != 0)
            return rd_fail(err, err_sz, "bad_request: each edit needs \"id\" and \"value\"");
        const char *id = rd_json_str(a, t, idv);
        if (!id) return rd_fail(err, err_sz, "bad_request: edit %zu has a bad id", i);
        const gf_field *f = gf_find(fields, id);
        if (!f || f->hidden) return rd_fail(err, err_sz, "unknown_field: %s", id);
        if (f->kind == GF_READONLY) return rd_fail(err, err_sz, "read_only: %s cannot be changed", f->label);
        const char *text;
        int b;
        if (f->kind == GF_TOGGLE || f->kind == GF_ACTION) {
            if (json_bool(t, vv, &b) < 0) return rd_fail(err, err_sz, "bad_request: %s must be true or false", f->label);
            if (f->kind == GF_ACTION && !b) continue;
            text = f->kind == GF_ACTION ? "1" : (b ? "true" : "false");
        } else {
            text = rd_json_text(a, t, vv);
            if (!text) return rd_fail(err, err_sz, "bad_request: %s has a bad value", f->label);
        }
        if (gj_member(t, len, el.s, "old", &ov) == 0 && !(ov.e - ov.s == 4 && !memcmp(t + ov.s, "null", 4)) &&
            f->kind != GF_ACTION) {
            int stale = 0;
            if (f->kind == GF_TOGGLE) {
                stale = json_bool(t, ov, &b) < 0 || b != f->bval;
            } else if (f->kind == GF_INTEGER) {
                const char *ot = rd_json_text(a, t, ov);
                long long o;
                double od;
                if (ot && rd_parse_int(ot, &o) == 0) stale = o != f->ival;
                else stale = !ot || rd_parse_double(ot, &od) < 0 || od != (double)f->ival;
            } else {
                const char *ot = rd_json_text(a, t, ov);
                stale = !ot || strcmp(ot, f->sval ? f->sval : "");
            }
            if (stale) {
                gj_buf m;
                gj_buf_init(&m);
                rd_format_value(&m, f, field_text(a, f));
                rd_fail(err, err_sz, "stale_value: %s is now %s", f->label, m.data ? m.data : "");
                gj_buf_free(&m);
                return -1;
            }
        }
        out->v[out->n].id = id;
        out->v[out->n].text = text;
        out->n++;
    }
    if (!out->n) return rd_fail(err, err_sz, "bad_request: nothing to change");
    return 0;
}

int rd_generic_verify(const gf_list *before, const gf_list *after, const rd_edits *edits, gj_buf *changed,
                      char *err, size_t err_sz) {
    rd_arena a;
    rd_arena_init(&a);
    int first = 1, rc = 0;
    for (size_t i = 0; i < edits->n && rc == 0; i++) {
        const char *id = edits->v[i].id;
        int later = 0;
        for (size_t j = i + 1; j < edits->n; j++) if (!strcmp(edits->v[j].id, id)) later = 1;
        if (later) continue;               /* the last edit of an id is the one that counts */
        const gf_field *b = gf_find(before, id);
        if (!b) continue;
        const char *want = edits->v[i].text;
        if (b->kind != GF_ACTION) {
            const gf_field *f = gf_find(after, id);
            int ok;
            if (!f) {
                ok = b->kind == GF_TOGGLE && !strcmp(want, "false");
            } else if (f->vkind == GV_INTEGER) {
                long long w;
                ok = rd_parse_int(want, &w) == 0 && w == f->ival;
            } else if (f->vkind == GV_TOGGLE) {
                ok = (!strcmp(want, "true") && f->bval) || (!strcmp(want, "false") && !f->bval);
            } else {
                ok = !strcmp(f->sval ? f->sval : "", want);
            }
            if (!ok) {
                rc = rd_fail(err, err_sz, "verify_failed: %s did not read back as %s", b->label, want);
                break;
            }
        }
        if (changed) {
            if (!first && gj_buf_putc(changed, ',') < 0) { rc = -1; break; }
            first = 0;
            gj_buf_putc(changed, '"');
            gj_buf m;
            gj_buf_init(&m);
            if (b->kind == GF_ACTION) {
                gj_buf_printf(&m, "%s: done", b->label);
            } else {
                gj_buf_printf(&m, "%s ", b->label);
                rd_format_value(&m, b, field_text(&a, b));
                gj_buf_puts(&m, " -> ");
                rd_format_value(&m, b, want);
            }
            gj_buf_esc(changed, m.data ? m.data : "");
            gj_buf_free(&m);
            gj_buf_putc(changed, '"');
        }
    }
    rd_arena_free(&a);
    return rc;
}

int rd_split_edits(const char *body, size_t len, const char *prefix, gj_buf *mine, size_t *n_mine, gj_buf *rest,
                   size_t *n_rest, char *err, size_t err_sz) {
    const uint8_t *t = (const uint8_t *)body;
    gj_span root, yes, ed;
    size_t n = 0;
    *n_mine = *n_rest = 0;
    if (!body || gj_value(t, len, 0, &root) < 0 || t[root.s] != '{' || gj_member(t, len, root.s, "edits", &ed) != 0 ||
        t[ed.s] != '[' || gj_array_len(t, len, ed.s, &n) < 0)
        return rd_fail(err, err_sz, "bad_request: \"edits\" must be an array");
    /* the caller's confirmation is passed on as it was given, never made up */
    int confirmed = gj_member(t, len, root.s, "confirm", &yes) == 0 && yes.e - yes.s == 4 && !memcmp(t + yes.s, "true", 4);
    gj_buf_printf(mine, "{\"confirm\":%s,\"edits\":[", confirmed ? "true" : "false");
    gj_buf_printf(rest, "{\"confirm\":%s,\"edits\":[", confirmed ? "true" : "false");
    for (size_t i = 0; i < n; i++) {
        gj_span el, id;
        char start[64] = {0};
        if (gj_array_n(t, len, ed.s, i, &el) != 0 || t[el.s] != '{' || gj_member(t, len, el.s, "id", &id) != 0 || t[id.s] != '"')
            return rd_fail(err, err_sz, "bad_request: edit %zu has no id", i);
        size_t l = id.e - id.s - 1;
        if (l >= sizeof start) l = sizeof start - 1;
        memcpy(start, t + id.s + 1, l);
        int m = !strncmp(start, prefix, strlen(prefix));
        size_t *count = m ? n_mine : n_rest;
        gj_buf *b = m ? mine : rest;
        if ((*count)++) gj_buf_putc(b, ',');
        gj_buf_put(b, t + el.s, el.e - el.s);
    }
    if (gj_buf_puts(mine, "]}") < 0 || gj_buf_puts(rest, "]}") < 0) return rd_fail(err, err_sz, "out_of_memory");
    return 0;
}
