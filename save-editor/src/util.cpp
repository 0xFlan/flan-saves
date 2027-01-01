// Freestanding text and JSON helpers shared by the Save Editor.
// Taken from the original app (no libc string functions are available on
// the console app's minimal runtime).

#include "util.hpp"

namespace se
{
unsigned text_length(const char *text)
{
    unsigned length = 0;
    while (text && text[length])
    {
        ++length;
    }
    return length;
}

bool same_text(const char *left, const char *right)
{
    if (!left || !right)
    {
        return false;
    }
    while (*left && *right)
    {
        if (*left != *right)
        {
            return false;
        }
        ++left;
        ++right;
    }
    return *left == *right;
}

void copy_text(char *destination, int capacity, const char *source)
{
    int index = 0;
    if (capacity <= 0)
    {
        return;
    }
    while (source && source[index] && index < capacity - 1)
    {
        destination[index] = source[index];
        ++index;
    }
    // Cut short: don't leave half of a multi-byte character at the end.
    if (source && source[index] && index > 0)
    {
        int lead = index - 1;
        while (lead > 0 && (static_cast<unsigned char>(destination[lead]) & 0xC0) == 0x80) --lead;
        const unsigned char b = static_cast<unsigned char>(destination[lead]);
        const int need = b >= 0xF0 ? 4 : b >= 0xE0 ? 3 : b >= 0xC0 ? 2 : 1;
        if (index - lead < need) index = lead;
    }
    destination[index] = '\0';
}

const char *find_text(const char *start, const char *limit, const char *needle)
{
    if (!start || !needle || !needle[0])
    {
        return nullptr;
    }
    const unsigned needle_length = text_length(needle);
    for (const char *at = start; at + needle_length <= limit; ++at)
    {
        unsigned index = 0;
        while (index < needle_length && at[index] == needle[index])
        {
            ++index;
        }
        if (index == needle_length)
        {
            return at;
        }
    }
    return nullptr;
}

char *append_text(char *at, char *limit, const char *text)
{
    while (text && *text && at < limit - 1)
    {
        *at++ = *text++;
    }
    *at = '\0';
    return at;
}

char *append_uint(char *at, char *limit, unsigned long long value)
{
    char digits[24];
    int count = 0;
    if (value == 0)
    {
        digits[count++] = '0';
    }
    while (value > 0 && count < 24)
    {
        digits[count++] = static_cast<char>('0' + (value % 10));
        value /= 10;
    }
    while (count > 0 && at < limit - 1)
    {
        *at++ = digits[--count];
    }
    *at = '\0';
    return at;
}

char *append_int(char *at, char *limit, int value)
{
    unsigned long long magnitude;
    if (value < 0)
    {
        if (at < limit - 1)
        {
            *at++ = '-';
        }
        magnitude = static_cast<unsigned long long>(-(static_cast<long long>(value)));
    }
    else
    {
        magnitude = static_cast<unsigned long long>(value);
    }
    return append_uint(at, limit, magnitude);
}

char *append_comma_uint(char *at, char *limit, unsigned long long value)
{
    char digits[24];
    int count = 0;
    if (value == 0)
    {
        digits[count++] = '0';
    }
    while (value > 0 && count < 24)
    {
        digits[count++] = static_cast<char>('0' + (value % 10));
        value /= 10;
    }
    for (int index = count - 1; index >= 0; --index)
    {
        if (index < count - 1 && ((index + 1) % 3) == 0 && at < limit - 1)
        {
            *at++ = ',';
        }
        if (at < limit - 1)
        {
            *at++ = digits[index];
        }
    }
    *at = '\0';
    return at;
}

char *append_hex8(char *at, char *limit, unsigned int value)
{
    static const char digits[] = "0123456789abcdef";
    for (int shift = 28; shift >= 0; shift -= 4)
    {
        if (at < limit - 1)
        {
            *at++ = digits[(value >> shift) & 0xfu];
        }
    }
    *at = '\0';
    return at;
}

void format_size(char *out, int capacity, unsigned long long value)
{
    char *at = out;
    char *limit = out + capacity;
    const unsigned long long gigabyte = 1024ull * 1024ull * 1024ull;
    const unsigned long long megabyte = 1024ull * 1024ull;
    const unsigned long long kilobyte = 1024ull;
    if (value >= gigabyte)
    {
        const unsigned long long tenths = value / (gigabyte / 10ull);
        at = append_uint(at, limit, tenths / 10ull);
        at = append_text(at, limit, ".");
        at = append_uint(at, limit, tenths % 10ull);
        append_text(at, limit, " GB");
    }
    else if (value >= megabyte)
    {
        const unsigned long long tenths = value / (megabyte / 10ull);
        at = append_uint(at, limit, tenths / 10ull);
        at = append_text(at, limit, ".");
        at = append_uint(at, limit, tenths % 10ull);
        append_text(at, limit, " MB");
    }
    else if (value >= kilobyte)
    {
        at = append_uint(at, limit, value / kilobyte);
        append_text(at, limit, " KB");
    }
    else
    {
        at = append_uint(at, limit, value);
        append_text(at, limit, " B");
    }
}

void format_epoch(char *out, int capacity, unsigned long long epoch)
{
    if (!out || capacity <= 0)
    {
        return;
    }
    if (epoch == 0)
    {
        copy_text(out, capacity, "UNKNOWN TIME");
        return;
    }
    const unsigned long long days = epoch / 86400ull;
    const unsigned seconds = static_cast<unsigned>(epoch % 86400ull);
    const unsigned long long z = days + 719468ull;
    const unsigned long long era = z / 146097ull;
    const unsigned long long doe = z - era * 146097ull;
    const unsigned long long yoe =
        (doe - doe / 1460ull + doe / 36524ull - doe / 146096ull) / 365ull;
    unsigned long long year = yoe + era * 400ull;
    const unsigned long long doy = doe - (365ull * yoe + yoe / 4ull - yoe / 100ull);
    const unsigned long long mp = (5ull * doy + 2ull) / 153ull;
    const unsigned day = static_cast<unsigned>(doy - (153ull * mp + 2ull) / 5ull + 1ull);
    const unsigned month = static_cast<unsigned>(mp < 10ull ? mp + 3ull : mp - 9ull);
    if (month <= 2u)
    {
        ++year;
    }
    char *at = out;
    char *limit = out + capacity;
    at = append_uint(at, limit, year);
    at = append_text(at, limit, "-");
    if (month < 10u)
    {
        at = append_text(at, limit, "0");
    }
    at = append_uint(at, limit, month);
    at = append_text(at, limit, "-");
    if (day < 10u)
    {
        at = append_text(at, limit, "0");
    }
    at = append_uint(at, limit, day);
    at = append_text(at, limit, " ");
    const unsigned hour = seconds / 3600u;
    const unsigned minute = (seconds % 3600u) / 60u;
    if (hour < 10u)
    {
        at = append_text(at, limit, "0");
    }
    at = append_uint(at, limit, hour);
    at = append_text(at, limit, ":");
    if (minute < 10u)
    {
        at = append_text(at, limit, "0");
    }
    at = append_uint(at, limit, minute);
    append_text(at, limit, " UTC");
}


// ---------------------------------------------------------------------------
// JSON helpers (compact responses from the SaveMgr HTTP server)
// ---------------------------------------------------------------------------

bool read_string(const char *start, const char *limit, const char *key, char *out, int capacity)
{
    const char *at = find_text(start, limit, key);
    if (!at || capacity <= 0)
    {
        return false;
    }
    at += text_length(key);
    while (at < limit && (*at == ' ' || *at == '\t' || *at == '\n' || *at == '\r'))
    {
        ++at;
    }
    if (at >= limit || *at != '"')
    {
        return false;
    }
    ++at;
    int index = 0;
    while (at < limit && *at && *at != '"' && index < capacity - 1)
    {
        if (*at == '\\' && at + 1 < limit)
        {
            ++at;
            if (*at == 'u')
            {
                char buf[5];
                const int k = utf8_from_escape(at + 1, limit, buf);
                if (k)
                {
                    for (int i = 0; buf[i] && index < capacity - 1; ++i) out[index++] = buf[i];
                    at += 1 + (k > 0 ? k : -k);
                    continue;
                }
            }
            else if (*at == 'n' || *at == 't')
            {
                out[index++] = ' ';
                ++at;
                continue;
            }
        }
        out[index++] = *at++;
    }
    out[index] = '\0';
    return true;
}

// "00b7" after a \u (and a following \uDC00 for a pair): UTF-8 into out (NUL-ended); returns the hex digits used
// (positive), or 0 when they aren't hex
int utf8_from_escape(const char *p, const char *limit, char out[5])
{
    auto hex4 = [](const char *s, const char *lim, unsigned *v) {
        if (lim - s < 4) return false;
        unsigned x = 0;
        for (int i = 0; i < 4; ++i)
        {
            const char c = s[i];
            const int d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
            if (d < 0) return false;
            x = x << 4 | static_cast<unsigned>(d);
        }
        *v = x;
        return true;
    };
    unsigned u = 0;
    if (!hex4(p, limit, &u)) return 0;
    int used = 4;
    if (u >= 0xD800 && u < 0xDC00 && limit - p >= 10 && p[4] == '\\' && p[5] == 'u')
    {
        unsigned lo = 0;
        if (hex4(p + 6, limit, &lo) && lo >= 0xDC00 && lo < 0xE000)
        {
            u = 0x10000 + ((u - 0xD800) << 10) + (lo - 0xDC00);
            used = 10;
        }
    }
    int w = 0;
    if (u < 0x80) out[w++] = static_cast<char>(u ? u : '?');
    else if (u < 0x800) { out[w++] = static_cast<char>(0xC0 | (u >> 6)); out[w++] = static_cast<char>(0x80 | (u & 0x3F)); }
    else if (u < 0x10000) { out[w++] = static_cast<char>(0xE0 | (u >> 12)); out[w++] = static_cast<char>(0x80 | ((u >> 6) & 0x3F)); out[w++] = static_cast<char>(0x80 | (u & 0x3F)); }
    else { out[w++] = static_cast<char>(0xF0 | (u >> 18)); out[w++] = static_cast<char>(0x80 | ((u >> 12) & 0x3F)); out[w++] = static_cast<char>(0x80 | ((u >> 6) & 0x3F)); out[w++] = static_cast<char>(0x80 | (u & 0x3F)); }
    out[w] = '\0';
    return used;
}

bool read_bool(const char *start, const char *limit, const char *key)
{
    const char *at = find_text(start, limit, key);
    if (!at)
    {
        return false;
    }
    at += text_length(key);
    while (at < limit && (*at == ' ' || *at == '\t' || *at == '\n' || *at == '\r'))
    {
        ++at;
    }
    return at < limit && *at == 't';
}

bool read_uint(const char *start, const char *limit, const char *key, unsigned long long *out)
{
    const char *at = find_text(start, limit, key);
    if (!at || !out)
    {
        return false;
    }
    at += text_length(key);
    while (at < limit && (*at == ' ' || *at == '\t' || *at == '\n' || *at == '\r' || *at == '"'))
    {
        ++at;
    }
    int base = 10;
    if (at + 1 < limit && at[0] == '0' && (at[1] == 'x' || at[1] == 'X'))
    {
        base = 16;
        at += 2;
    }
    unsigned long long value = 0;
    int digits = 0;
    while (at < limit)
    {
        const char character = *at;
        int digit = -1;
        if (character >= '0' && character <= '9')
        {
            digit = character - '0';
        }
        else if (base == 16 && character >= 'a' && character <= 'f')
        {
            digit = character - 'a' + 10;
        }
        else if (base == 16 && character >= 'A' && character <= 'F')
        {
            digit = character - 'A' + 10;
        }
        if (digit < 0)
        {
            break;
        }
        value = value * static_cast<unsigned>(base) + static_cast<unsigned>(digit);
        ++digits;
        ++at;
    }
    if (digits == 0)
    {
        return false;
    }
    *out = value;
    return true;
}

bool read_number_text(const char *start, const char *limit, const char *key, char *out,
                      int capacity)
{
    if (!out || capacity <= 0)
    {
        return false;
    }
    const char *at = find_text(start, limit, key);
    if (!at)
    {
        return false;
    }
    at += text_length(key);
    while (at < limit && (*at == ' ' || *at == '\t' || *at == '\n' || *at == '\r' || *at == '"'))
    {
        ++at;
    }
    int count = 0;
    while (at < limit && count < capacity - 1)
    {
        const char character = *at;
        if ((character >= '0' && character <= '9') || character == '-' || character == '+' ||
            character == '.' || character == 'e' || character == 'E')
        {
            out[count++] = character;
            ++at;
        }
        else
        {
            break;
        }
    }
    out[count] = '\0';
    return count > 0;
}

bool read_int_value(const char *start, const char *limit, const char *key, int *out)
{
    if (!out)
    {
        return false;
    }
    char text[32];
    if (!read_number_text(start, limit, key, text, sizeof text))
    {
        return false;
    }
    int sign = 1;
    int index = 0;
    if (text[index] == '-')
    {
        sign = -1;
        ++index;
    }
    int value = 0;
    int digits = 0;
    while (text[index] >= '0' && text[index] <= '9')
    {
        value = value * 10 + (text[index] - '0');
        ++index;
        ++digits;
    }
    if (digits == 0)
    {
        return false;
    }
    *out = sign * value;
    return true;
}

void normalize_number(const char *in, char *out, int capacity)
{
    if (!out || capacity <= 0)
    {
        return;
    }
    copy_text(out, capacity, in ? in : "");
    int length = static_cast<int>(text_length(out));
    bool has_dot = false;
    for (int index = 0; index < length; ++index)
    {
        if (out[index] == '.')
        {
            has_dot = true;
            break;
        }
    }
    if (has_dot)
    {
        while (length > 0 && out[length - 1] == '0')
        {
            out[--length] = '\0';
        }
        if (length > 0 && out[length - 1] == '.')
        {
            out[--length] = '\0';
        }
    }
    if (length == 0)
    {
        copy_text(out, capacity, "0");
    }
}

const char *find_array(const char *start, const char *limit, const char *quoted_key)
{
    const char *at = find_text(start, limit, quoted_key);
    if (!at)
    {
        return nullptr;
    }
    at += text_length(quoted_key);
    while (at < limit && *at != '[')
    {
        if (*at != ':' && *at != ' ' && *at != '\t' && *at != '\n' && *at != '\r')
        {
            return nullptr;
        }
        ++at;
    }
    return at < limit ? at + 1 : nullptr;
}

// ---------------------------------------------------------------------------
// Network helpers
// ---------------------------------------------------------------------------

bool read_hex_ident(const char *start, const char *limit, const char *key, unsigned int *out)
{
    const char *at = find_text(start, limit, key);
    if (!at || !out)
    {
        return false;
    }
    at += text_length(key);
    while (at < limit && (*at == ' ' || *at == '\t' || *at == '\n' || *at == '\r' || *at == '"'))
    {
        ++at;
    }
    if (at + 1 < limit && at[0] == '0' && (at[1] == 'x' || at[1] == 'X'))
    {
        at += 2;
    }
    unsigned int value = 0;
    int digits = 0;
    while (at < limit)
    {
        const char character = *at;
        int digit = -1;
        if (character >= '0' && character <= '9')
        {
            digit = character - '0';
        }
        else if (character >= 'a' && character <= 'f')
        {
            digit = character - 'a' + 10;
        }
        else if (character >= 'A' && character <= 'F')
        {
            digit = character - 'A' + 10;
        }
        if (digit < 0)
        {
            break;
        }
        value = value * 16u + static_cast<unsigned>(digit);
        ++digits;
        ++at;
    }
    if (digits == 0)
    {
        return false;
    }
    *out = value;
    return true;
}


} // namespace se
