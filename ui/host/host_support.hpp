// Host-only helpers for previews: load fonts from disk, write PPM images.
#pragma once
#include "../ps5ui.hpp"
#include <cstdio>
#include <cstdlib>

namespace ps5ui_host
{
inline unsigned char *read_file(const char *path, std::size_t *size)
{
    FILE *f = std::fopen(path, "rb");
    if (!f) return nullptr;
    std::fseek(f, 0, SEEK_END);
    long n = std::ftell(f);
    std::fseek(f, 0, SEEK_SET);
    auto *data = static_cast<unsigned char *>(std::malloc(static_cast<std::size_t>(n)));
    if (data && std::fread(data, 1, static_cast<std::size_t>(n), f) != static_cast<std::size_t>(n)) { std::free(data); data = nullptr; }
    std::fclose(f);
    if (size) *size = static_cast<std::size_t>(n);
    return data;
}

inline bool load_fonts(const char *dir)
{
    const char *names[4] = {"SST-Light.otf", "SST-Roman.otf", "SST-Medium.otf", "SST-Bold.otf"};
    ps5ui::Font *slots[4] = {&ps5ui::fonts().light, &ps5ui::fonts().roman, &ps5ui::fonts().medium, &ps5ui::fonts().bold};
    bool any = false;
    for (int i = 0; i < 4; ++i)
    {
        char path[1024];
        std::snprintf(path, sizeof path, "%s/%s", dir, names[i]);
        std::size_t size = 0;
        unsigned char *data = read_file(path, &size);
        if (data && ps5ui::font_load(*slots[i], data, size)) any = true;
    }
    return any;
}

#ifdef PS5UI_CHECK
} // namespace ps5ui_host
namespace ps5ui { namespace check { int report(const char *label); } }
namespace ps5ui_host {
#endif
inline bool write_ppm(const char *path, const ps5ui::Surface &s)
{
#ifdef PS5UI_CHECK
    ps5ui::check::report(path);
#endif
    FILE *f = std::fopen(path, "wb");
    if (!f) return false;
    std::fprintf(f, "P6\n%d %d\n255\n", s.width, s.height);
    for (int y = 0; y < s.height; ++y)
        for (int x = 0; x < s.width; ++x)
        {
            const unsigned p = s.pixels[y * s.stride + x];
            const unsigned char rgb[3] = {static_cast<unsigned char>(p & 0xff), static_cast<unsigned char>((p >> 8) & 0xff), static_cast<unsigned char>((p >> 16) & 0xff)};
            std::fwrite(rgb, 1, 3, f);
        }
    std::fclose(f);
    return true;
}
} // namespace ps5ui_host
