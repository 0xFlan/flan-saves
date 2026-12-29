// Freestanding text and JSON helpers shared by the Save Editor.
#pragma once

namespace se
{
unsigned text_length(const char *text);
bool same_text(const char *left, const char *right);
void copy_text(char *destination, int capacity, const char *source);
const char *find_text(const char *start, const char *limit, const char *needle);
char *append_text(char *at, char *limit, const char *text);
char *append_uint(char *at, char *limit, unsigned long long value);
char *append_int(char *at, char *limit, int value);
char *append_comma_uint(char *at, char *limit, unsigned long long value);
char *append_hex8(char *at, char *limit, unsigned int value);
void format_size(char *out, int capacity, unsigned long long value);
void format_epoch(char *out, int capacity, unsigned long long epoch);

int utf8_from_escape(const char *p, const char *limit, char out[5]);
bool read_string(const char *start, const char *limit, const char *key, char *out, int capacity);
bool read_bool(const char *start, const char *limit, const char *key);
bool read_uint(const char *start, const char *limit, const char *key, unsigned long long *out);
bool read_number_text(const char *start, const char *limit, const char *key, char *out,
                      int capacity);
bool read_int_value(const char *start, const char *limit, const char *key, int *out);
void normalize_number(const char *in, char *out, int capacity);
const char *find_array(const char *start, const char *limit, const char *quoted_key);
bool read_hex_ident(const char *start, const char *limit, const char *key, unsigned int *out);

// Implemented per platform (console debug output / stderr).
void log_text(const char *text);
} // namespace se
