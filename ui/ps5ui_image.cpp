// Small JPEG pictures for the toolkit (portraits): decoded by stb_image (public domain, third_party/stb_image.h)
// into a fixed arena, so nothing touches the title's small libc heap.
#include "ps5ui.hpp"

#include <cstddef>
#include <cstring>

namespace
{
alignas(16) unsigned char g_arena[1 << 20];
std::size_t g_used = 0;

void *arena_alloc(std::size_t n)
{
    n = (n + 15) & ~static_cast<std::size_t>(15);
    if (g_used + n > sizeof g_arena)
    {
        return nullptr;
    }
    void *p = g_arena + g_used;
    g_used += n;
    return p;
}

void *arena_realloc(void *p, std::size_t old_n, std::size_t new_n)
{
    void *q = arena_alloc(new_n);
    if (q && p)
    {
        std::memcpy(q, p, old_n < new_n ? old_n : new_n);
    }
    return q;
}
} // namespace

#define STBI_ONLY_JPEG
#define STBI_NO_STDIO
#define STBI_NO_HDR
#define STBI_NO_LINEAR
#define STBI_NO_THREAD_LOCALS
#define STBI_ASSERT(x) ((void)0)
#define STBI_MALLOC(sz) arena_alloc(sz)
#define STBI_REALLOC_SIZED(p, oldsz, newsz) arena_realloc(p, oldsz, newsz)
#define STBI_FREE(p) ((void)(p))
#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunused-function"
#pragma clang diagnostic ignored "-Wsign-compare"
#endif
#include "third_party/stb_image.h"
#if defined(__clang__)
#pragma clang diagnostic pop
#endif

namespace ps5ui
{
bool decode_jpeg(const unsigned char *data, int length, unsigned char *rgb, int width, int height)
{
    g_used = 0;
    int w = 0, h = 0, n = 0;
    unsigned char *px = stbi_load_from_memory(data, length, &w, &h, &n, 3);
    if (!px || w != width || h != height)
    {
        return false;
    }
    std::memcpy(rgb, px, static_cast<std::size_t>(w) * h * 3);
    return true;
}
} // namespace ps5ui
