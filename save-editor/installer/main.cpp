// Save Editor title installer payload.
//
// One-shot elfldr payload: embeds an uncompressed tar of the title folder and
// writes it to /data/homebrew/PPSA99801 with the 0777 modes ShadowMountPlus
// requires. Adapted from Prospero Vault's installer (MIT).

#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>

extern "C"
{
    int sceLncUtilInitialize();
    int sceLncUtilGetAppIdOfRunningBigApp();
    int sceLncUtilGetAppTitleId(unsigned int app_id, char *title_id);
    int sceLncUtilKillApp(unsigned int app_id);
}

namespace
{
constexpr const char *kTitleId = "PPSA99801";
constexpr const char *kRoot = "/data/homebrew/PPSA99801";

bool write_all(int fd, const char *data, std::size_t size)
{
    while (size > 0)
    {
        const ssize_t written = ::write(fd, data, size);
        if (written <= 0)
        {
            return false;
        }
        data += written;
        size -= static_cast<std::size_t>(written);
    }
    return true;
}

// Copies the console's own UI sound clips (VAG, named psfx_*) out of the
// shell's resource pack into the title folder. The title's sandbox cannot read
// /system_ex, but this payload can. Nothing from the system is bundled with
// the app; the clips come from this console at install time.
int extract_system_sounds()
{
    static const char *const kNames[] = {
        "psfx_focus_move", "psfx_enter", "psfx_cancel", "psfx_switch_on", "psfx_switch_off",
        "psfx_error", "psfx_open_option", "psfx_close_optio", "psfx_open_dialog", "psfx_yes_in_dial",
        "psfx_no_in_dialo", "psfx_change_pane", "psfx_cannot_move", "psfx_informative"};
    constexpr int kCount = sizeof kNames / sizeof kNames[0];
    std::FILE *in = std::fopen("/system_ex/vsh_asset/Sce.PlayStation.PUI_UI3.rco", "rb");
    if (!in)
    {
        std::printf("installer: system sound pack not readable\n");
        return 0;
    }
    std::fseek(in, 0, SEEK_END);
    const long length = std::ftell(in);
    std::fseek(in, 0, SEEK_SET);
    auto *data = static_cast<unsigned char *>(std::malloc(static_cast<std::size_t>(length)));
    if (!data || std::fread(data, 1, static_cast<std::size_t>(length), in) != static_cast<std::size_t>(length))
    {
        std::fclose(in);
        std::free(data);
        return 0;
    }
    std::fclose(in);
    char dir[256];
    std::snprintf(dir, sizeof dir, "%s/sounds", kRoot);
    ::mkdir(dir, 0777);
    ::chmod(dir, 0777);
    bool done[kCount] = {};
    int written = 0;
    for (long i = 0; i + 48 <= length && written < kCount; ++i)
    {
        if (std::memcmp(data + i, "VAGp", 4) != 0)
        {
            continue;
        }
        char name[17] = {0};
        std::memcpy(name, data + i + 32, 16);
        for (int c = 0; c < kCount; ++c)
        {
            if (done[c] || std::strcmp(name, kNames[c]) != 0)
            {
                continue;
            }
            done[c] = true; // first match is the audio clip; later ones are haptics
            const unsigned size = (unsigned(data[i + 12]) << 24) | (unsigned(data[i + 13]) << 16) |
                                  (unsigned(data[i + 14]) << 8) | unsigned(data[i + 15]);
            const long total = static_cast<long>(size) + 48;
            if (i + total > length)
            {
                break;
            }
            char path[320];
            std::snprintf(path, sizeof path, "%s/%s.vag", dir, kNames[c]);
            const int fd = ::open(path, O_CREAT | O_WRONLY | O_TRUNC, 0666);
            if (fd >= 0)
            {
                if (write_all(fd, reinterpret_cast<const char *>(data + i), static_cast<std::size_t>(total)))
                {
                    ++written;
                }
                ::close(fd);
                ::chmod(path, 0666);
            }
            break;
        }
    }
    std::free(data);
    std::printf("installer: copied %d system UI sounds\n", written);
    return written;
}

void make_parents(const char *path)
{
    char buffer[512];
    std::snprintf(buffer, sizeof buffer, "%s", path);
    for (char *p = buffer + 1; *p; ++p)
    {
        if (*p != '/')
        {
            continue;
        }
        *p = '\0';
        ::mkdir(buffer, 0777);
        *p = '/';
    }
}

bool store_file(const char *relative, const char *data, std::size_t size)
{
    if (relative[0] == '\0' || std::strstr(relative, "..") != nullptr)
    {
        return false;
    }
    char path[512];
    std::snprintf(path, sizeof path, "%s/%s", kRoot, relative);
    make_parents(path);
    const int fd = ::open(path, O_CREAT | O_WRONLY | O_TRUNC, 0777);
    if (fd < 0)
    {
        std::printf("installer: open failed: %s\n", path);
        return false;
    }
    const bool ok = write_all(fd, data, size);
    ::close(fd);
    ::chmod(path, 0777);
    std::printf("installer: %s (%zu bytes) %s\n", path, size, ok ? "ok" : "short write");
    return ok;
}
} // namespace

extern "C"
{
    extern const unsigned char title_tar[];
    extern const unsigned char title_tar_end[];
}

int main()
{
    // Stop a running copy first so the next launch maps the new eboot.
    sceLncUtilInitialize();
    const int running = sceLncUtilGetAppIdOfRunningBigApp();
    if (running >= 0)
    {
        char title[32] = {0};
        sceLncUtilGetAppTitleId(static_cast<unsigned int>(running), title);
        if (std::strcmp(title, kTitleId) == 0)
        {
            std::printf("installer: stopping running title 0x%08x\n", running);
            sceLncUtilKillApp(static_cast<unsigned int>(running));
            sleep(3);
        }
    }

    ::mkdir("/data/homebrew", 0777);
    ::chmod("/data/homebrew", 0777);
    ::mkdir(kRoot, 0777);
    ::chmod(kRoot, 0777);

    const char *tar = reinterpret_cast<const char *>(title_tar);
    const std::size_t used = static_cast<std::size_t>(title_tar_end - title_tar);
    const char *cursor = tar;
    const char *end = tar + used;
    std::printf("installer: embedded tar %zu bytes\n", used);

    int files = 0;
    while (cursor + 512 <= end)
    {
        char name[101] = {0};
        std::memcpy(name, cursor, 100);
        if (name[0] == '\0')
        {
            break;
        }

        char size_text[13] = {0};
        std::memcpy(size_text, cursor + 124, 12);
        const std::size_t size = std::strtoul(size_text, nullptr, 8);
        const char type = cursor[156];
        const char *data = cursor + 512;

        if (data + size > end)
        {
            std::printf("installer: truncated entry %s\n", name);
            break;
        }

        const char *relative = name;
        if (std::strncmp(relative, "PPSA99801/", 10) == 0)
        {
            relative += 10;
        }
        if (relative[0] != '\0')
        {
            if (type == '5')
            {
                char path[512];
                std::snprintf(path, sizeof path, "%s/%s", kRoot, relative);
                make_parents(path);
                ::mkdir(path, 0777);
                ::chmod(path, 0777);
            }
            else if (type == '0' || type == '\0')
            {
                if (store_file(relative, data, size))
                {
                    ++files;
                }
            }
        }

        cursor = data + ((size + 511) / 512) * 512;
    }

    ::chmod(kRoot, 0777);
    std::printf("installer: wrote %d files to %s\n", files, kRoot);
    extract_system_sounds();
    std::printf("installer: launch Flan Saves from the home row once ShadowMountPlus scans /data/homebrew\n");
    return files > 0 ? 0 : 1;
}
