// Generic game editor model (see generic_game.hpp).
#include "generic_game.hpp"

#include "util.hpp"

namespace se
{
namespace
{
// A tiny JSON reader over the response text: enough for the generic schema (objects, arrays, strings, numbers,
// true/false/null). No allocation.
struct Reader
{
    const char *p, *end;
};

void ws(Reader &r)
{
    while (r.p < r.end && (*r.p == ' ' || *r.p == '\n' || *r.p == '\r' || *r.p == '\t'))
    {
        ++r.p;
    }
}

bool str(Reader &r, char *out, int cap)
{
    ws(r);
    if (r.p >= r.end || *r.p != '"')
    {
        return false;
    }
    ++r.p;
    int n = 0;
    while (r.p < r.end && *r.p != '"')
    {
        char c = *r.p++;
        if (c == '\\' && r.p < r.end)
        {
            const char e = *r.p++;
            if (e == 'u')
            {
                // \uXXXX (and a surrogate pair) as UTF-8
                char buf[5];
                const int k = utf8_from_escape(r.p, r.end, buf);
                r.p += k ? (k > 0 ? k : -k) : (4 <= r.end - r.p ? 4 : r.end - r.p);
                for (int i = 0; k && buf[i] && out && n < cap - 1; ++i)
                {
                    out[n++] = buf[i];
                }
                if (!k && out && n < cap - 1)
                {
                    out[n++] = '?';
                }
                continue;
            }
            c = e == 'n' ? ' ' : e == 't' ? ' ' : e;
        }
        if (out && n < cap - 1)
        {
            out[n++] = c;
        }
    }
    if (out && cap > 0)
    {
        out[n] = '\0';
    }
    if (r.p < r.end)
    {
        ++r.p;
    }
    return true;
}

bool num(Reader &r, double *out)
{
    ws(r);
    const char *s = r.p;
    bool neg = false;
    if (r.p < r.end && (*r.p == '-' || *r.p == '+'))
    {
        neg = *r.p == '-';
        ++r.p;
    }
    double v = 0.0;
    bool any = false;
    while (r.p < r.end && *r.p >= '0' && *r.p <= '9')
    {
        v = v * 10.0 + (*r.p++ - '0');
        any = true;
    }
    if (r.p < r.end && *r.p == '.')
    {
        ++r.p;
        double f = 0.1;
        while (r.p < r.end && *r.p >= '0' && *r.p <= '9')
        {
            v += (*r.p++ - '0') * f;
            f *= 0.1;
            any = true;
        }
    }
    if (r.p < r.end && (*r.p == 'e' || *r.p == 'E'))
    {
        ++r.p;
        bool en = false;
        if (r.p < r.end && (*r.p == '-' || *r.p == '+'))
        {
            en = *r.p == '-';
            ++r.p;
        }
        int ex = 0;
        while (r.p < r.end && *r.p >= '0' && *r.p <= '9')
        {
            ex = ex * 10 + (*r.p++ - '0');
        }
        for (int i = 0; i < ex; ++i)
        {
            v = en ? v / 10.0 : v * 10.0;
        }
    }
    if (!any)
    {
        r.p = s;
        return false;
    }
    *out = neg ? -v : v;
    return true;
}

bool lit(Reader &r, const char *word)
{
    ws(r);
    const char *q = r.p;
    for (const char *w = word; *w; ++w, ++q)
    {
        if (q >= r.end || *q != *w)
        {
            return false;
        }
    }
    r.p = q;
    return true;
}

void skip(Reader &r);

void skip_container(Reader &r, char open, char close)
{
    ++r.p;
    int depth = 1;
    while (r.p < r.end && depth)
    {
        if (*r.p == '"')
        {
            str(r, nullptr, 0);
            continue;
        }
        depth += *r.p == open ? 1 : (*r.p == close ? -1 : 0);
        ++r.p;
    }
}

void skip(Reader &r)
{
    ws(r);
    if (r.p >= r.end)
    {
        return;
    }
    if (*r.p == '"')
    {
        str(r, nullptr, 0);
    }
    else if (*r.p == '{')
    {
        skip_container(r, '{', '}');
    }
    else if (*r.p == '[')
    {
        skip_container(r, '[', ']');
    }
    else
    {
        while (r.p < r.end && *r.p != ',' && *r.p != '}' && *r.p != ']')
        {
            ++r.p;
        }
    }
}

// Iterates an object's members: returns false at its end. key gets the member name; the reader sits on the value.
bool member(Reader &r, char *key, int cap, bool first)
{
    ws(r);
    if (first)
    {
        if (r.p >= r.end || *r.p != '{')
        {
            return false;
        }
        ++r.p;
    }
    else
    {
        ws(r);
        if (r.p < r.end && *r.p == ',')
        {
            ++r.p;
        }
    }
    ws(r);
    if (r.p >= r.end || *r.p == '}')
    {
        if (r.p < r.end)
        {
            ++r.p;
        }
        return false;
    }
    if (!str(r, key, cap))
    {
        return false;
    }
    ws(r);
    if (r.p < r.end && *r.p == ':')
    {
        ++r.p;
    }
    return true;
}

// Iterates an array's elements: returns false at its end; the reader sits on the element.
bool element(Reader &r, bool first)
{
    ws(r);
    if (first)
    {
        if (r.p >= r.end || *r.p != '[')
        {
            return false;
        }
        ++r.p;
    }
    else if (r.p < r.end && *r.p == ',')
    {
        ++r.p;
    }
    ws(r);
    if (r.p >= r.end || *r.p == ']')
    {
        if (r.p < r.end)
        {
            ++r.p;
        }
        return false;
    }
    return true;
}

void scalar_text(Reader &r, char *out, int cap, double *v)
{
    ws(r);
    out[0] = '\0';
    if (r.p < r.end && *r.p == '"')
    {
        str(r, out, cap);
    }
    else if (lit(r, "true"))
    {
        *v = 1.0;
        copy_text(out, cap, "true");
    }
    else if (lit(r, "false"))
    {
        *v = 0.0;
        copy_text(out, cap, "false");
    }
    else if (lit(r, "null"))
    {
    }
    else if (!num(r, v))
    {
        skip(r);
    }
}

// one {"value","label","group"} option into the pool; false when the pool is full (the option is skipped)
bool read_option(Reader &r, GenericState &pool)
{
    if (pool.option_total >= kGenOptionPool)
    {
        return false;
    }
    GenOption &o = pool.options[pool.option_total];
    o = GenOption{};
    char ok[16];
    bool fo = true;
    double dv = 0;
    while (member(r, ok, sizeof ok, fo))
    {
        fo = false;
        if (same_text(ok, "value"))
        {
            scalar_text(r, o.value, sizeof o.value, &dv);
        }
        else if (same_text(ok, "label"))
        {
            str(r, o.label, sizeof o.label);
        }
        else if (same_text(ok, "group"))
        {
            str(r, o.group, sizeof o.group);
        }
        else
        {
            skip(r);
        }
    }
    if (!o.label[0])
    {
        copy_text(o.label, sizeof o.label, o.value);
    }
    ++pool.option_total;
    return true;
}

void parse_field(Reader &r, GenField &f, GenericState *pool)
{
    char key[32];
    bool first = true;
    while (member(r, key, sizeof key, first))
    {
        first = false;
        if (same_text(key, "id"))
        {
            str(r, f.id, sizeof f.id);
        }
        else if (same_text(key, "label"))
        {
            str(r, f.label, sizeof f.label);
        }
        else if (same_text(key, "desc"))
        {
            str(r, f.desc, sizeof f.desc);
        }
        else if (same_text(key, "unit"))
        {
            str(r, f.unit, sizeof f.unit);
        }
        else if (same_text(key, "type"))
        {
            char t[16];
            str(r, t, sizeof t);
            f.type = same_text(t, "int") ? GenType::Int : same_text(t, "float") ? GenType::Float
                   : same_text(t, "bool") ? GenType::Bool : same_text(t, "enum") ? GenType::Enum
                   : same_text(t, "string") ? GenType::String : GenType::Info;
        }
        else if (same_text(key, "value"))
        {
            scalar_text(r, f.text, sizeof f.text, &f.value);
        }
        else if (same_text(key, "min"))
        {
            num(r, &f.min) || (skip(r), true);
        }
        else if (same_text(key, "max"))
        {
            num(r, &f.max) || (skip(r), true);
        }
        else if (same_text(key, "step"))
        {
            num(r, &f.step) || (skip(r), true);
        }
        else if (same_text(key, "experimental"))
        {
            f.experimental = lit(r, "true") || (skip(r), false);
        }
        else if (same_text(key, "maxLength"))
        {
            double ml = 0;
            if (num(r, &ml)) f.max_length = static_cast<int>(ml);
            else skip(r);
        }
        else if (same_text(key, "readonly"))
        {
            f.readonly = lit(r, "true") || (skip(r), false);
        }
        else if (same_text(key, "options"))
        {
            f.option_first = pool ? pool->option_total : 0;
            f.option_count = 0;
            bool fe = true;
            while (element(r, fe))
            {
                fe = false;
                if (!pool || !read_option(r, *pool))
                {
                    skip(r);
                    continue;
                }
                ++f.option_count;
            }
        }
        else if (same_text(key, "list"))
        {
            str(r, f.list, sizeof f.list);
        }
        else
        {
            skip(r);
        }
    }
}

} // namespace

// "text" with its quotes and backslashes escaped
char *append_json_string(char *at, char *limit, const char *text)
{
    at = append_text(at, limit, "\"");
    for (const char *p = text; *p && at < limit - 2; ++p)
    {
        const unsigned char c = static_cast<unsigned char>(*p);
        if (c == '"' || c == '\\') { *at++ = '\\'; *at++ = static_cast<char>(c); }
        else if (c >= 0x20) *at++ = static_cast<char>(c);
    }
    *at = '\0';
    return append_text(at, limit, "\"");
}

namespace
{
char *fmt_num(char *at, char *limit, double v, bool integer)
{
    if (integer)
    {
        long long n = static_cast<long long>(v < 0 ? v - 0.5 : v + 0.5);
        if (n < 0)
        {
            at = append_text(at, limit, "-");
            n = -n;
        }
        return append_uint(at, limit, static_cast<unsigned long long>(n));
    }
    // floats: six decimals, trailing zeros trimmed
    long long scaled = static_cast<long long>((v < 0 ? -v : v) * 1000000.0 + 0.5);
    if (v < 0)
    {
        at = append_text(at, limit, "-");
    }
    at = append_uint(at, limit, static_cast<unsigned long long>(scaled / 1000000));
    long long frac = scaled % 1000000;
    if (frac)
    {
        char digits[8];
        for (int i = 5; i >= 0; --i)
        {
            digits[i] = static_cast<char>('0' + frac % 10);
            frac /= 10;
        }
        int n = 6;
        while (n > 1 && digits[n - 1] == '0')
        {
            --n;
        }
        digits[n] = '\0';
        at = append_text(at, limit, ".");
        at = append_text(at, limit, digits);
    }
    return at;
}
} // namespace

bool generic_parse(const char *body, int length, GenericState &out)
{
    out = GenericState{};
    Reader r{body, body + length};
    char key[32];
    bool first = true;
    bool ok = false;
    while (member(r, key, sizeof key, first))
    {
        first = false;
        if (same_text(key, "ok"))
        {
            ok = lit(r, "true") || (skip(r), false);
        }
        else if (same_text(key, "game"))
        {
            str(r, out.game, sizeof out.game);
        }
        else if (same_text(key, "title"))
        {
            str(r, out.title, sizeof out.title);
        }
        else if (same_text(key, "file"))
        {
            str(r, out.file, sizeof out.file);
        }
        else if (same_text(key, "problem") || same_text(key, "error"))
        {
            ws(r);
            if (r.p < r.end && *r.p == '"')
            {
                str(r, out.problem, sizeof out.problem);
            }
            else
            {
                skip(r);
            }
        }
        else if (same_text(key, "lists"))
        {
            char lk[32];
            bool fl = true;
            while (member(r, lk, sizeof lk, fl))
            {
                fl = false;
                if (out.list_count >= kGenLists)
                {
                    skip(r);
                    continue;
                }
                GenList &l = out.lists[out.list_count++];
                copy_text(l.id, sizeof l.id, lk);
                l.first = out.option_total;
                l.count = 0;
                bool fe = true;
                while (element(r, fe))
                {
                    fe = false;
                    if (!read_option(r, out))
                    {
                        skip(r);
                        continue;
                    }
                    ++l.count;
                }
            }
        }
        else if (same_text(key, "groups"))
        {
            bool fg = true;
            while (element(r, fg))
            {
                fg = false;
                const int gi = out.group_count < kGenGroups ? out.group_count++ : kGenGroups - 1;
                char gk[16];
                bool fm = true;
                while (member(r, gk, sizeof gk, fm))
                {
                    fm = false;
                    if (same_text(gk, "name"))
                    {
                        str(r, out.group_name[gi], sizeof out.group_name[gi]);
                    }
                    else if (same_text(gk, "fields"))
                    {
                        bool ff = true;
                        while (element(r, ff))
                        {
                            ff = false;
                            if (out.field_count >= kGenFields)
                            {
                                skip(r);
                                continue;
                            }
                            GenField &f = out.fields[out.field_count];
                            f = GenField{};
                            f.max = 2147483647.0;
                            parse_field(r, f, &out);
                            f.group = gi;
                            if (f.id[0])
                            {
                                ++out.field_count;
                            }
                        }
                    }
                    else
                    {
                        skip(r);
                    }
                }
            }
        }
        else
        {
            skip(r);
        }
    }
    // fields that use a shared list
    for (int i = 0; i < out.field_count; ++i)
    {
        GenField &f = out.fields[i];
        if (!f.list[0])
        {
            continue;
        }
        for (int k = 0; k < out.list_count; ++k)
        {
            if (same_text(out.lists[k].id, f.list))
            {
                f.option_first = out.lists[k].first;
                f.option_count = out.lists[k].count;
            }
        }
    }
    out.ok = ok;
    if (!ok)
    {
        copy_text(out.error, sizeof out.error, out.problem[0] ? out.problem : "This save couldn't be read.");
    }
    return ok;
}

const GenOption &generic_option(const GenericState &s, const GenField &f, int k)
{
    static const GenOption none{};
    const int i = f.option_first + k;
    return k >= 0 && k < f.option_count && i >= 0 && i < s.option_total ? s.options[i] : none;
}

const char *generic_option_label(const GenericState &s, const GenField &f, const char *value)
{
    for (int k = 0; k < f.option_count; ++k)
    {
        const GenOption &o = generic_option(s, f, k);
        if (same_text(o.value, value))
        {
            return o.label;
        }
    }
    return "";
}

bool generic_needs_picker(const GenericState &s, const GenField &f)
{
    if (f.option_count > 8)
    {
        return true;
    }
    for (int k = 0; k < f.option_count; ++k)
    {
        if (generic_option(s, f, k).group[0])
        {
            return true;
        }
    }
    return false;
}

int generic_count(const GenericState &s, const GenericEdits &e)
{
    int n = 0;
    for (int i = 0; i < s.field_count; ++i)
    {
        if (!e.set[i])
        {
            continue;
        }
        const GenField &f = s.fields[i];
        n += (f.type == GenType::Enum || f.type == GenType::String) ? !same_text(e.text[i], f.text) : e.value[i] != f.value;
    }
    return n;
}

bool generic_build_apply(const GenericState &s, const GenericEdits &e, char *out, int capacity)
{
    char *at = out;
    char *limit = out + capacity;
    at = append_text(at, limit, "{\"confirm\":true,\"file\":\"");
    at = append_text(at, limit, s.file);
    at = append_text(at, limit, "\",\"edits\":[");
    bool first = true;
    for (int i = 0; i < s.field_count; ++i)
    {
        const GenField &f = s.fields[i];
        const bool textual = f.type == GenType::Enum || f.type == GenType::String;
        if (!e.set[i] || (textual ? same_text(e.text[i], f.text) : e.value[i] == f.value))
        {
            continue;
        }
        at = append_text(at, limit, first ? "{\"id\":\"" : ",{\"id\":\"");
        first = false;
        at = append_text(at, limit, f.id);
        at = append_text(at, limit, "\",\"old\":");
        if (textual)
        {
            at = append_json_string(at, limit, f.text);
            at = append_text(at, limit, ",\"value\":");
            at = append_json_string(at, limit, e.text[i]);
            at = append_text(at, limit, "}");
        }
        else if (f.type == GenType::Bool)
        {
            at = append_text(at, limit, f.value != 0.0 ? "true" : "false");
            at = append_text(at, limit, ",\"value\":");
            at = append_text(at, limit, e.value[i] != 0.0 ? "true}" : "false}");
        }
        else
        {
            const bool integer = f.type == GenType::Int;
            at = fmt_num(at, limit, f.value, integer);
            at = append_text(at, limit, ",\"value\":");
            at = fmt_num(at, limit, e.value[i], integer);
            at = append_text(at, limit, "}");
        }
    }
    at = append_text(at, limit, "]}");
    return !first && at < limit - 1;
}
} // namespace se
