// Host check for the body figure: renders both builds over the Settings backdrop.
#include "../../ui/host/host_support.hpp"
#include "../src/body3d.hpp"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <chrono>
using namespace ps5ui;
int main(int argc, char **argv)
{
    if (argc < 3) return 2;
    Surface bg, s;
    surface_alloc(bg, 1920, 1080);
    surface_alloc(s, 1920, 1080);
    render_background(bg);
    copy_surface(s, bg);
    se::BodyLook look;
    look.female = !std::strcmp(argv[2], "f");
    if (!look.female) { look.skin = rgb(206, 156, 122); look.hair = rgb(52, 40, 32); }
    for (int i = 3; i < argc; ++i)
    {
        char name[64];
        const char *eq = std::strchr(argv[i], '=');
        if (!std::strncmp(argv[i], "yaw=", 4)) { look.yaw = std::atof(argv[i] + 4); continue; }
        if (!std::strncmp(argv[i], "hl=", 3)) { look.highlight = se::body_control(argv[i] + 3); continue; }
        if (!eq) continue;
        std::snprintf(name, sizeof name, "%.*s", int(eq - argv[i]), argv[i]);
        const int c = se::body_control(name);
        if (c >= 0) look.amount[c] = std::atof(eq + 1);
        else std::fprintf(stderr, "unknown %s\n", name);
    }
    auto t0 = std::chrono::steady_clock::now();
    se::body_draw(s, 1920 / 2 - 300, 60, 600, 960, look, 1.0f);
    auto t1 = std::chrono::steady_clock::now();
    std::fprintf(stderr, "render %.1f ms\n", std::chrono::duration<double, std::milli>(t1 - t0).count());
    ps5ui_host::write_ppm(argv[1], s);
    return 0;
}
