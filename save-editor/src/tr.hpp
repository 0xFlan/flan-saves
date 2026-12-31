#pragma once

namespace se
{
// Picks the language from the console's system language number (sceSystemServiceParamGetInt, parameter 1).
void tr_init(int system_language);
// The text in that language when the table has it, else the English text as given.
const char *tr(const char *english);
} // namespace se

namespace se
{
// tr(english) into out, with k1 ("{n}", "{name}", ...) replaced by v1 and k2 by v2.
void tr_fill(char *out, int capacity, const char *english, const char *k1, const char *v1, const char *k2 = nullptr,
             const char *v2 = nullptr);
} // namespace se
