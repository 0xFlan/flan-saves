// Save Editor native title (PPSA99801): console platform layer.
//
// VideoOut presentation, DualSense input, AudioOut cues, font loading from
// the console's own system fonts, the SaveMgr worker thread and the :8086
// debug status endpoint. The UI itself lives in editor.cpp.

#include "../../ui/ps5ui.hpp"
#include "backend.hpp"
#include "editor.hpp"
#include "tr.hpp"
#include "util.hpp"

#include <cstddef>
#include <cstdint>

extern "C"
{
    // Kernel / system
    std::size_t sceKernelGetDirectMemorySize();
    int sceKernelAllocateDirectMemory(long long search_start, long long search_end, std::size_t length,
                                      std::size_t alignment, int memory_type, long long *physical_address);
    int sceKernelMapDirectMemory(void **address, std::size_t length, int protection, int flags,
                                 long long physical_address, std::size_t alignment);
    int sceKernelUsleep(unsigned int microseconds);
    int sceKernelDebugOutText(int channel, const char *text);
    unsigned long long sceKernelGetProcessTime();
    int sceKernelOpen(const char *path, int flags, int mode);
    long sceKernelRead(int fd, void *buffer, std::size_t size);
    long sceKernelLseek(int fd, long offset, int whence);
    int sceKernelClose(int fd);
    int scePthreadAttrInit(void **attr);
    int scePthreadAttrSetstacksize(void **attr, std::size_t size);
    int scePthreadCreate(void **thread, void **attr, void *(*entry)(void *), void *arg, const char *name);
    int sceSystemServiceHideSplashScreen();
    int sceSystemServiceParamGetInt(int param_id, int *value);

    // Video
    int sceVideoOutOpen(int user_id, int bus_type, int index, const void *param);
    int sceVideoOutSetFlipRate(int handle, int rate);
    int sceVideoOutSubmitFlip(int handle, int buffer_index, unsigned int flip_mode, long long flip_argument);
    int sceVideoOutWaitVblank(int handle);
    int sceVideoOutSetBufferAttribute2(void *attribute, unsigned long long pixel_format, unsigned int tiling_mode,
                                       unsigned int width, unsigned int height, unsigned long long option,
                                       unsigned int dcc_control, unsigned long long dcc_clear_color);
    int sceVideoOutRegisterBuffers2(int handle, int set_index, int buffer_index_start, void *buffers,
                                    int buffer_count, void *attribute, int category, void *option);

    // Network (status endpoint)
    int sceNetInit();
    int sceNetSocket(const char *name, int domain, int type, int protocol);
    int sceNetSend(int socket, const void *buffer, unsigned long length, int flags);
    int sceNetRecv(int socket, void *buffer, unsigned long length, int flags);
    int sceNetSocketClose(int socket);
    int sceNetSetsockopt(int socket, int level, int option, const void *value, unsigned int length);
    int sceNetBind(int socket, const void *address, unsigned int length);
    int sceNetListen(int socket, int backlog);
    int sceNetAccept(int socket, void *address, unsigned int *length);

    // Input
    int sceUserServiceInitialize(void *param);
    int sceUserServiceGetInitialUser(int *user);
    int sceUserServiceGetForegroundUser(int *user);
    int scePadInit();
    int scePadOpen(int user_id, int type, int index, void *param);
    int scePadReadState(int handle, void *data);
    int scePadClose(int handle);

    long sceKernelWrite(int fd, const void *buffer, std::size_t size);
    int sceKernelConvertUtcToLocaltime(long long utc, long long *local_time, void *timezone, int *dst_seconds);

    // Audio
    int sceAudioOutInit();
    int sceAudioOutOpen(int user_id, int type, int index, unsigned int length, unsigned int frequency,
                        unsigned int format);
    int sceAudioOutOutput(int handle, const void *buffer);

    void *malloc(std::size_t size);
    void free(void *address);

}

// Freestanding memory routines: the compiler may emit calls to these. Kept
// hidden so the title exports nothing.
extern "C" __attribute__((visibility("hidden"))) void *memcpy(void *dst, const void *src, std::size_t n)
{
    void *d = dst;
    __asm__ volatile("rep movsb" : "+D"(d), "+S"(src), "+c"(n) : : "memory");
    return dst;
}

extern "C" __attribute__((visibility("hidden"))) void *memmove(void *dst, const void *src, std::size_t n)
{
    auto *d = static_cast<unsigned char *>(dst);
    const auto *s = static_cast<const unsigned char *>(src);
    if (d < s || d >= s + n)
    {
        return memcpy(dst, src, n);
    }
    for (std::size_t i = n; i > 0; --i)
    {
        d[i - 1] = s[i - 1];
    }
    return dst;
}

extern "C" __attribute__((visibility("hidden"))) void *memset(void *dst, int value, std::size_t n)
{
    void *d = dst;
    __asm__ volatile("rep stosb" : "+D"(d), "+c"(n) : "a"(value) : "memory");
    return dst;
}

namespace se
{
void log_text(const char *text) { sceKernelDebugOutText(0, text); }

// Hours-played cache, kept next to the title (the installer never removes it).
int cache_read(char *buffer, int capacity)
{
    const int fd = sceKernelOpen("/data/homebrew/PPSA99801/hours.txt", 0, 0);
    if (fd < 0)
    {
        return 0;
    }
    long have = 0;
    while (have < capacity)
    {
        const long n = sceKernelRead(fd, buffer + have, static_cast<std::size_t>(capacity - have));
        if (n <= 0)
        {
            break;
        }
        have += n;
    }
    sceKernelClose(fd);
    return static_cast<int>(have);
}

bool cache_write(const char *buffer, int length)
{
    const int fd = sceKernelOpen("/data/homebrew/PPSA99801/hours.txt", 0x0001 | 0x0200 | 0x0400, 0666);
    if (fd < 0)
    {
        return false;
    }
    const long n = sceKernelWrite(fd, buffer, static_cast<std::size_t>(length));
    sceKernelClose(fd);
    return n == length;
}

static bool app_path(const char *name, char *out, int capacity)
{
    for (const char *p = name; *p; ++p)
    {
        const char c = *p;
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.'))
        {
            return false;
        }
    }
    append_text(append_text(out, out + capacity, "/data/homebrew/PPSA99801/"), out + capacity, name);
    return true;
}

int file_read(const char *name, char *buffer, int capacity)
{
    char path[160];
    if (!app_path(name, path, sizeof path))
    {
        return 0;
    }
    const int fd = sceKernelOpen(path, 0, 0);
    if (fd < 0)
    {
        return 0;
    }
    long have = 0;
    while (have < capacity)
    {
        const long n = sceKernelRead(fd, buffer + have, static_cast<std::size_t>(capacity - have));
        if (n <= 0)
        {
            break;
        }
        have += n;
    }
    sceKernelClose(fd);
    return static_cast<int>(have);
}

int file_read_at(const char *name, long long offset, char *buffer, int length)
{
    char path[160];
    if (!app_path(name, path, sizeof path))
    {
        return -1;
    }
    const int fd = sceKernelOpen(path, 0, 0);
    if (fd < 0)
    {
        return -1;
    }
    long have = -1;
    if (sceKernelLseek(fd, static_cast<long>(offset), 0) == static_cast<long>(offset))
    {
        have = 0;
        while (have < length)
        {
            const long n = sceKernelRead(fd, buffer + have, static_cast<std::size_t>(length - have));
            if (n <= 0)
            {
                break;
            }
            have += n;
        }
    }
    sceKernelClose(fd);
    return static_cast<int>(have);
}

bool file_write(const char *name, const char *buffer, int length)
{
    char path[160];
    if (!app_path(name, path, sizeof path))
    {
        return false;
    }
    const int fd = sceKernelOpen(path, 0x0001 | 0x0200 | 0x0400, 0666);
    if (fd < 0)
    {
        return false;
    }
    const long n = sceKernelWrite(fd, buffer, static_cast<std::size_t>(length));
    sceKernelClose(fd);
    return n == length;
}

namespace
{
long long g_utc_offset = 0;
bool g_has_offset = false;
} // namespace

void set_utc_offset(long long seconds)
{
    g_utc_offset = seconds;
    g_has_offset = true;
}

long long to_local_time(long long utc)
{
    if (g_has_offset)
    {
        return utc + g_utc_offset;
    }
    long long local = 0;
    int tz[4] = {0, 0, 0, 0};
    int dst = 0;
    // a conversion that lands more than 14 hours away isn't a time zone
    if (sceKernelConvertUtcToLocaltime(utc, &local, tz, &dst) == 0 && local - utc <= 14 * 3600 && utc - local <= 14 * 3600)
    {
        return local;
    }
    return utc;
}
} // namespace se

using namespace se;

namespace
{
constexpr unsigned kWidth = 1920;
constexpr unsigned kHeight = 1080;
constexpr std::size_t kFrameBytes = 0x1000000;
constexpr std::size_t kSurfaceBytes = 0x800000; // one 1920x1080x4 linear surface (8,294,400 B)
// Two scan-out framebuffers plus the background and frame surfaces. The large
// surfaces come from direct memory: the title's libc heap is small.
constexpr std::size_t kMemoryBytes = kFrameBytes * 2;          // scan-out, write-combined (type 3)
constexpr std::size_t kSurfaceMemoryBytes = kSurfaceBytes * 2; // drawing, CPU-cached (type 0)
constexpr std::size_t kMemoryAlignment = 0x200000;
constexpr std::size_t kFlushBytes = 1920ull * 1080ull * 4ull;
constexpr unsigned long long kPixelFormat = 0x8000000022000000ull;
constexpr int kStatusPort = 8086;

int atomic_load(const volatile int *p) { return __atomic_load_n(p, __ATOMIC_ACQUIRE); }
void atomic_store(volatile int *p, int v) { __atomic_store_n(p, v, __ATOMIC_RELEASE); }

void boot_log(const char *text);
void hang()
{
    boot_log("fatal: start-up step failed\n");
    for (;;)
    {
        sceKernelUsleep(1000000);
    }
}

// ---------------------------------------------------------------------------
// Files and fonts
// ---------------------------------------------------------------------------

unsigned char *read_file(const char *path, std::size_t *size)
{
    const int fd = sceKernelOpen(path, 0 /* O_RDONLY */, 0);
    if (fd < 0)
    {
        return nullptr;
    }
    const long length = sceKernelLseek(fd, 0, 2 /* SEEK_END */);
    if (length <= 0 || length > 32 * 1024 * 1024 || sceKernelLseek(fd, 0, 0) != 0)
    {
        sceKernelClose(fd);
        return nullptr;
    }
    auto *data = static_cast<unsigned char *>(malloc(static_cast<std::size_t>(length)));
    long got = 0;
    while (data && got < length)
    {
        const long n = sceKernelRead(fd, data + got, static_cast<std::size_t>(length - got));
        if (n <= 0)
        {
            break;
        }
        got += n;
    }
    sceKernelClose(fd);
    if (!data || got != length)
    {
        free(data);
        return nullptr;
    }
    *size = static_cast<std::size_t>(length);
    return data;
}

char g_font_source[96] = "built-in";

// Start-up trace next to the title, readable over FTP when diagnosing.
int g_boot_log = -2;
void boot_log(const char *text)
{
    log_text(text);
    if (g_boot_log == -2)
    {
        g_boot_log = sceKernelOpen("/data/homebrew/PPSA99801/boot.log", 0x0001 | 0x0200 | 0x0400, 0666);
    }
    if (g_boot_log >= 0)
    {
        sceKernelWrite(g_boot_log, text, text_length(text));
    }
}

// The console's own SST faces; never bundled. A copy placed next to the app
// is used if the system path cannot be read.
void load_fonts()
{
    const char *dirs[] = {"/preinst/common/font/", "/system_ex/app/NPXS40087/ugc/",
                          "/data/homebrew/PPSA99801/fonts/", "/app0/fonts/"};
    const char *names[4] = {"SST-Light.otf", "SST-Roman.otf", "SST-Medium.otf", "SST-Bold.otf"};
    ps5ui::Font *slots[4] = {&ps5ui::fonts().light, &ps5ui::fonts().roman, &ps5ui::fonts().medium,
                             &ps5ui::fonts().bold};
    for (int i = 0; i < 4; ++i)
    {
        for (const char *dir : dirs)
        {
            char path[160];
            append_text(append_text(path, path + sizeof path, dir), path + sizeof path, names[i]);
            std::size_t size = 0;
            unsigned char *data = read_file(path, &size);
            if (data && ps5ui::font_load(*slots[i], data, size))
            {
                if (i == 1)
                {
                    copy_text(g_font_source, sizeof g_font_source, dir);
                }
                break;
            }
        }
    }
    log_text(ps5ui::fonts().roman.ok() || ps5ui::fonts().light.ok() ? "save-editor: SST fonts loaded\n"
                                                                     : "save-editor: no SST font, bitmap fallback\n");
}

// ---------------------------------------------------------------------------
// Audio: one mixer thread, cues queued from the UI thread.
// ---------------------------------------------------------------------------

constexpr int kAudioFrames = 256;
constexpr int kVoices = 4;
constexpr int kPoolSamples = 3 * 1024 * 1024; // int16 pool, interleaved stereo (~32 s)
constexpr int kVagMax = 512 * 1024;       // largest single VAG clip read from disk
constexpr float kCueGain = 1.0f;          // play the system clips at their own level

std::int16_t g_pool[kPoolSamples];
int g_pool_used = 0;
struct CueClip
{
    const std::int16_t *data; // mono, or interleaved stereo for synth fallback
    int frames;
    bool stereo;
    bool system;
};
CueClip g_clips[ps5ui::kCueCount];
int g_audio_handle = -1;
int g_audio_rc = 0;
int g_system_sounds = 0; // how many cues came from the console's own sounds
int g_sound_open_rc = 0;
int g_sound_source = 0;  // 1 = system pack, 2 = clips copied by the installer

// Single-producer/single-consumer request ring (UI thread -> audio thread).
volatile int g_cue_ring[16];
volatile int g_cue_head = 0;
volatile int g_cue_tail = 0;

// Clips the installer copied from this console's sound pack into the title
// folder (the title sandbox cannot read /system_ex directly).
void load_copied_sounds()
{
    static unsigned char clip[kVagMax];
    for (int c = 0; c < ps5ui::kCueCount; ++c)
    {
        char path[160];
        char *at = append_text(path, path + sizeof path, "/data/homebrew/PPSA99801/sounds/");
        at = append_text(at, path + sizeof path, ps5ui::cue_system_name(static_cast<ps5ui::Cue>(c)));
        append_text(at, path + sizeof path, ".vag");
        const int fd = sceKernelOpen(path, 0, 0);
        if (fd < 0)
        {
            continue;
        }
        long have = 0;
        for (;;)
        {
            const long n = sceKernelRead(fd, clip + have, kVagMax - have);
            if (n <= 0)
            {
                break;
            }
            have += n;
        }
        sceKernelClose(fd);
        int rate = 0;
        const int frames = ps5ui::decode_vag(clip, static_cast<std::size_t>(have), g_pool + g_pool_used,
                                             (kPoolSamples - g_pool_used) / 2, &rate);
        if (frames > 0 && rate == ps5ui::kCueRate)
        {
            g_clips[c] = CueClip{g_pool + g_pool_used, frames, true, true};
            __atomic_thread_fence(__ATOMIC_RELEASE);
            g_pool_used += frames * 2;
            ++g_system_sounds;
        }
    }
    if (g_system_sounds > 0)
    {
        g_sound_source = 2;
    }
}

// Finds the PS5's own UI sounds (VAG clips named psfx_*) inside the shell's
// resource pack and decodes them. Runs on the audio thread, so start-up is
// not delayed; until a clip is ready, its synthesised stand-in plays.
void load_system_sounds()
{
    const int fd = sceKernelOpen("/system_ex/vsh_asset/Sce.PlayStation.PUI_UI3.rco", 0, 0);
    g_sound_open_rc = fd;
    if (fd < 0)
    {
        load_copied_sounds();
        return;
    }
    static unsigned char chunk[1024 * 1024 + 64];
    static unsigned char clip[kVagMax];
    long base = 0;
    int carried = 0;
    bool done[ps5ui::kCueCount] = {};
    int remaining = ps5ui::kCueCount;
    for (;;)
    {
        const long got = sceKernelRead(fd, chunk + carried, sizeof chunk - 64 - carried);
        if (got <= 0)
        {
            break;
        }
        const int total = carried + static_cast<int>(got);
        for (int i = 0; i + 48 <= total; ++i)
        {
            if (chunk[i] != 'V' || chunk[i + 1] != 'A' || chunk[i + 2] != 'G' || chunk[i + 3] != 'p')
            {
                continue;
            }
            char name[17];
            for (int k = 0; k < 16; ++k)
            {
                name[k] = static_cast<char>(chunk[i + 32 + k]);
            }
            name[16] = '\0';
            for (int c = 0; c < ps5ui::kCueCount; ++c)
            {
                if (done[c] || !same_text(name, ps5ui::cue_system_name(static_cast<ps5ui::Cue>(c))))
                {
                    continue;
                }
                done[c] = true; // first occurrence = the audio (not haptic) clip
                --remaining;
                const unsigned size = (unsigned(chunk[i + 12]) << 24) | (unsigned(chunk[i + 13]) << 16) |
                                      (unsigned(chunk[i + 14]) << 8) | unsigned(chunk[i + 15]);
                const unsigned want = size + 48 > kVagMax ? kVagMax : size + 48;
                const long here = base + i - carried;
                const long resume = sceKernelLseek(fd, 0, 1 /* SEEK_CUR */);
                long have = 0;
                if (sceKernelLseek(fd, here, 0) == here)
                {
                    while (have < static_cast<long>(want))
                    {
                        const long n = sceKernelRead(fd, clip + have, want - have);
                        if (n <= 0)
                        {
                            break;
                        }
                        have += n;
                    }
                }
                sceKernelLseek(fd, resume, 0);
                int rate = 0;
                const int frames = ps5ui::decode_vag(clip, static_cast<std::size_t>(have), g_pool + g_pool_used,
                                                     (kPoolSamples - g_pool_used) / 2, &rate);
                if (frames > 0 && rate == ps5ui::kCueRate)
                {
                    g_clips[c] = CueClip{g_pool + g_pool_used, frames, true, true};
                    __atomic_thread_fence(__ATOMIC_RELEASE);
                    g_pool_used += frames * 2;
                    ++g_system_sounds;
                }
                break;
            }
        }
        if (remaining == 0)
        {
            break;
        }
        // Keep the last 47 bytes so a header split across reads is still seen.
        const int keep = total < 47 ? total : 47;
        for (int k = 0; k < keep; ++k)
        {
            chunk[k] = chunk[total - keep + k];
        }
        base += got;
        carried = keep;
    }
    sceKernelClose(fd);
    if (g_system_sounds > 0)
    {
        g_sound_source = 1;
    }
    else
    {
        load_copied_sounds();
    }
}

void *audio_thread(void *)
{
    load_system_sounds();
    static std::int16_t buffer[kAudioFrames * 2];
    struct Voice
    {
        int cue;
        int pos;
    } voices[kVoices];
    for (Voice &v : voices)
    {
        v.cue = -1;
        v.pos = 0;
    }
    int next_voice = 0;
    for (;;)
    {
        while (atomic_load(&g_cue_tail) != atomic_load(&g_cue_head))
        {
            const int tail = atomic_load(&g_cue_tail);
            const int cue = g_cue_ring[tail & 15];
            atomic_store(&g_cue_tail, tail + 1);
            // A new focus move replaces a still-playing one instead of stacking.
            int slot = -1;
            for (int v = 0; v < kVoices; ++v)
            {
                if (voices[v].cue == cue && cue == static_cast<int>(ps5ui::Cue::Move))
                {
                    slot = v;
                }
            }
            for (int v = 0; v < kVoices && slot < 0; ++v)
            {
                if (voices[v].cue < 0)
                {
                    slot = v;
                }
            }
            if (slot < 0)
            {
                slot = next_voice;
                next_voice = (next_voice + 1) % kVoices;
            }
            voices[slot].cue = cue;
            voices[slot].pos = 0;
        }
        for (int i = 0; i < kAudioFrames; ++i)
        {
            int l = 0, r = 0;
            for (Voice &v : voices)
            {
                if (v.cue < 0)
                {
                    continue;
                }
                const CueClip &clip = g_clips[v.cue];
                if (v.pos >= clip.frames)
                {
                    v.cue = -1;
                    continue;
                }
                const float gain = clip.system ? kCueGain : 1.0f;
                if (clip.stereo)
                {
                    l += static_cast<int>(clip.data[v.pos * 2] * gain);
                    r += static_cast<int>(clip.data[v.pos * 2 + 1] * gain);
                }
                else
                {
                    const int sample = static_cast<int>(clip.data[v.pos] * gain);
                    l += sample;
                    r += sample;
                }
                ++v.pos;
            }
            buffer[i * 2] = static_cast<std::int16_t>(l > 32767 ? 32767 : (l < -32768 ? -32768 : l));
            buffer[i * 2 + 1] = static_cast<std::int16_t>(r > 32767 ? 32767 : (r < -32768 ? -32768 : r));
        }
        if (sceAudioOutOutput(g_audio_handle, buffer) < 0)
        {
            sceKernelUsleep(5000);
        }
    }
    return nullptr;
}

void audio_start()
{
    // Synthesised stand-ins first; the console's own sounds replace them as
    // the audio thread finds them.
    static std::int16_t synth[ps5ui::kCueCount][ps5ui::kCueRate / 2 * 2];
    for (int c = 0; c < ps5ui::kCueCount; ++c)
    {
        const int frames = ps5ui::synth_cue(static_cast<ps5ui::Cue>(c), synth[c], ps5ui::kCueRate / 2);
        g_clips[c] = CueClip{synth[c], frames, true, false};
    }
    g_audio_rc = sceAudioOutInit();
    int user = -1;
    sceUserServiceGetInitialUser(&user);
    g_audio_handle = sceAudioOutOpen(0xff, 0 /* MAIN */, 0, kAudioFrames, ps5ui::kCueRate, 1 /* S16 stereo */);
    if (g_audio_handle < 0 && user >= 0)
    {
        g_audio_handle = sceAudioOutOpen(user, 0, 0, kAudioFrames, ps5ui::kCueRate, 1);
    }
    if (g_audio_handle < 0)
    {
        g_audio_rc = g_audio_handle;
        log_text("save-editor: audio unavailable\n");
        return;
    }
    void *attr = nullptr;
    void *thread = nullptr;
    scePthreadAttrInit(&attr);
    scePthreadAttrSetstacksize(&attr, 128 * 1024);
    scePthreadCreate(&thread, &attr, audio_thread, nullptr, "se-audio");
}

void play_cue(ps5ui::Cue cue)
{
    if (g_audio_handle < 0)
    {
        return;
    }
    const int head = atomic_load(&g_cue_head);
    if (head - atomic_load(&g_cue_tail) >= 16)
    {
        return;
    }
    g_cue_ring[head & 15] = static_cast<int>(cue);
    atomic_store(&g_cue_head, head + 1);
}

// ---------------------------------------------------------------------------
// Worker thread for SaveMgr jobs
// ---------------------------------------------------------------------------

Job g_job;
JobResult g_result;
volatile int g_job_state = 0; // 0 idle, 1 queued, 2 running, 3 done
char g_progress[96];
volatile int g_progress_seq = 0;

void set_progress(const char *text)
{
    copy_text(g_progress, sizeof g_progress, text);
    atomic_store(&g_progress_seq, g_progress_seq + 1);
}

void *worker_thread(void *)
{
    for (;;)
    {
        if (atomic_load(&g_job_state) == 1)
        {
            atomic_store(&g_job_state, 2);
            g_result = JobResult{};
            run_job(g_job, g_result, set_progress);
            g_progress[0] = '\0';
            atomic_store(&g_job_state, 3);
        }
        sceKernelUsleep(4000);
    }
    return nullptr;
}

bool submit_job(const Job &job)
{
    if (atomic_load(&g_job_state) != 0)
    {
        return false;
    }
    g_job = job;
    g_progress[0] = '\0';
    atomic_store(&g_job_state, 1);
    return true;
}

bool poll_job(JobResult &out)
{
    if (atomic_load(&g_job_state) != 3)
    {
        return false;
    }
    out = g_result;
    atomic_store(&g_job_state, 0);
    return true;
}

void job_progress(char *out, int capacity)
{
    if (atomic_load(&g_job_state) == 2)
    {
        copy_text(out, capacity, g_progress);
    }
    else
    {
        out[0] = '\0';
    }
}

// ---------------------------------------------------------------------------
// Controller
// ---------------------------------------------------------------------------

struct PadData
{
    unsigned int buttons;
    unsigned char lx, ly, rx, ry;
    unsigned char l2, r2;
    unsigned short padding;
    float orientation[4];
    float acceleration[3];
    float angular_velocity[3];
    unsigned char touch[24];
    unsigned char connected;
    unsigned char connected_padding[3];
    unsigned long long timestamp;
    unsigned char extension[16];
    unsigned char count;
    unsigned char unknown[15];
};
static_assert(sizeof(PadData) == 0x78, "ScePadData must be 120 bytes");
static_assert(offsetof(PadData, connected) == 0x4C, "ScePadData connected offset");

int g_pad = -1;
int g_pad_open_rc = 0;
int g_pad_init_rc = 0;
int g_user_init_rc = 0;
bool g_pad_connected = false;
unsigned g_pad_buttons = 0;
unsigned g_last_buttons = 0;
unsigned g_repeat_dir = 0;
unsigned g_repeat_ticks = 0;
float g_rs_px = 0.0f; // right stick scroll this frame, pixels
unsigned g_open_attempts = 0;
unsigned g_read_failures = 0;
unsigned g_frames = 0;
float g_frame_ms = 0.0f;

bool open_pad(int user)
{
    ++g_open_attempts;
    g_pad_open_rc = scePadOpen(user, 0, 0, nullptr);
    if (g_pad_open_rc < 0)
    {
        return false;
    }
    g_pad = g_pad_open_rc;
    return true;
}

bool ensure_pad()
{
    if (g_pad >= 0)
    {
        return true;
    }
    int user = -1;
    if (sceUserServiceGetInitialUser(&user) == 0 && user >= 0 && open_pad(user))
    {
        return true;
    }
    int foreground = -1;
    if (sceUserServiceGetForegroundUser(&foreground) == 0 && foreground >= 0 && foreground != user &&
        open_pad(foreground))
    {
        return true;
    }
    return user != 1 && foreground != 1 && open_pad(1);
}

unsigned pad_pressed()
{
    if (g_pad < 0)
    {
        if (g_open_attempts != 0 && (g_frames % 60) != 0)
        {
            return 0;
        }
        if (!ensure_pad())
        {
            g_pad_connected = false;
            return 0;
        }
    }
    PadData data{};
    const int rc = scePadReadState(g_pad, &data);
    if (rc != 0 || !data.connected)
    {
        if (rc != 0 && ++g_read_failures % 300 == 0)
        {
            scePadClose(g_pad);
            g_pad = -1;
        }
        g_pad_connected = false;
        g_last_buttons = 0;
        g_repeat_dir = 0;
        g_rs_px = 0.0f;
        return 0;
    }
    g_pad_connected = true;
    unsigned buttons = data.buttons;
    // Left stick doubles as the D-pad.
    if (data.ly < 48) buttons |= kBtnUp;
    if (data.ly > 208) buttons |= kBtnDown;
    if (data.lx < 48) buttons |= kBtnLeft;
    if (data.lx > 208) buttons |= kBtnRight;
    g_pad_buttons = buttons;
    const unsigned direction = buttons & (kBtnUp | kBtnDown | kBtnLeft | kBtnRight);
    unsigned pressed = buttons & ~g_last_buttons;
    if (direction && direction == g_repeat_dir)
    {
        ++g_repeat_ticks;
        if (g_repeat_ticks >= 24 && ((g_repeat_ticks - 24) % 5) == 0)
        {
            pressed |= direction;
        }
    }
    else
    {
        g_repeat_dir = direction;
        g_repeat_ticks = 0;
    }
    g_last_buttons = buttons;
    // Right stick scrolls the list view (editor_scroll), further = faster.
    const int ry = static_cast<int>(data.ry) - 128;
    const int dead = 40;
    const int depth = (ry < 0 ? -ry : ry) - dead;
    g_rs_px = depth > 0 ? (ry < 0 ? -1.0f : 1.0f) * (3.0f + depth * 33.0f / 88.0f) : 0.0f; // 3..36 px a frame
    return pressed;
}

// ---------------------------------------------------------------------------
// Status endpoint (:8086)
// ---------------------------------------------------------------------------

struct SockAddrIn
{
    unsigned char length;
    unsigned char family;
    unsigned short port;
    unsigned int address;
    unsigned char zero[8];
};

int g_status_socket = -1;
const char *g_stage = "start";

void set_nonblocking(int fd)
{
    const int on = 1;
    sceNetSetsockopt(fd, 0xffff, 0x1200, &on, sizeof on);
}

void status_start()
{
    const int fd = sceNetSocket("save-editor-status", 2, 1, 0);
    if (fd < 0)
    {
        return;
    }
    const int reuse = 1;
    sceNetSetsockopt(fd, 0xffff, 0x0004, &reuse, sizeof reuse);
    SockAddrIn address{};
    address.length = sizeof address;
    address.family = 2;
    address.port = static_cast<unsigned short>(((kStatusPort & 0xff) << 8) | ((kStatusPort >> 8) & 0xff));
    if (sceNetBind(fd, &address, sizeof address) != 0 || sceNetListen(fd, 4) != 0)
    {
        sceNetSocketClose(fd);
        return;
    }
    set_nonblocking(fd);
    g_status_socket = fd;
}

void status_poll()
{
    if (g_status_socket < 0)
    {
        return;
    }
    for (;;)
    {
        SockAddrIn peer{};
        unsigned int length = sizeof peer;
        const int client = sceNetAccept(g_status_socket, &peer, &length);
        if (client < 0)
        {
            return;
        }
        set_nonblocking(client);
        char request[256];
        (void)sceNetRecv(client, request, sizeof request - 1, 0);
        const EditorStatus st = editor_status();
        char body[900];
        char *at = body;
        char *limit = body + sizeof body;
        auto kv_bool = [&](const char *key, bool v) {
            at = append_text(at, limit, ",\"");
            at = append_text(at, limit, key);
            at = append_text(at, limit, v ? "\":true" : "\":false");
        };
        auto kv_int = [&](const char *key, int v) {
            at = append_text(at, limit, ",\"");
            at = append_text(at, limit, key);
            at = append_text(at, limit, "\":");
            at = append_int(at, limit, v);
        };
        at = append_text(at, limit, "{\"ok\":true,\"app\":\"save-editor\",\"ui\":\"ps5ui\",\"native\":true,"
                                    "\"title_id\":\"PPSA99801\",\"screen\":\"");
        at = append_text(at, limit, st.screen);
        at = append_text(at, limit, "\",\"stage\":\"");
        at = append_text(at, limit, g_stage);
        at = append_text(at, limit, "\",\"font\":\"");
        at = append_text(at, limit, g_font_source);
        at = append_text(at, limit, "\"");
        kv_int("frames", static_cast<int>(g_frames));
        kv_int("frame_ms", static_cast<int>(g_frame_ms));
        kv_bool("backend", st.backend_online);
        kv_int("games", st.games);
        kv_int("saves", st.saves);
        kv_int("changes", st.changes);
        kv_bool("busy", st.busy);
        kv_bool("pad_connected", g_pad_connected);
        kv_int("pad_handle", g_pad);
        kv_int("pad_open_rc", g_pad_open_rc);
        kv_int("pad_buttons", static_cast<int>(g_pad_buttons));
        kv_int("pad_init_rc", g_pad_init_rc);
        kv_int("user_init_rc", g_user_init_rc);
        kv_int("audio_handle", g_audio_handle);
        kv_int("audio_rc", g_audio_rc);
        kv_int("system_sounds", g_system_sounds);
        kv_int("sound_open_rc", g_sound_open_rc);
        kv_int("sound_source", g_sound_source);
        at = append_text(at, limit, "}\n");
        const int body_length = static_cast<int>(at - body);
        char header[160];
        char *h = append_text(header, header + sizeof header,
                              "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: ");
        h = append_uint(h, header + sizeof header, static_cast<unsigned long long>(body_length));
        h = append_text(h, header + sizeof header, "\r\nConnection: close\r\n\r\n");
        sceNetSend(client, header, static_cast<unsigned long>(h - header), 0);
        sceNetSend(client, body, static_cast<unsigned long>(body_length), 0);
        sceNetSocketClose(client);
    }
}

// Start-up stage marker. With SE_BOOT_TRACE, each stage is held briefly so a
// poller on :8086 can see how far start-up got before a failure.
void stage(const char *name)
{
    g_stage = name;
    boot_log(name);
    boot_log("\n");
#if defined(SE_BOOT_TRACE)
    for (int i = 0; i < 15; ++i)
    {
        status_poll();
        sceKernelUsleep(100000);
    }
#else
    status_poll();
#endif
}

// ---------------------------------------------------------------------------
// Video
// ---------------------------------------------------------------------------

struct VideoBuffer
{
    void *data;
    void *metadata;
    void *reserved0;
    void *reserved1;
};

struct VideoAttribute
{
    unsigned char reserved[80];
};

unsigned g_xtab[kWidth];
unsigned g_ytab[kHeight];

void build_tile_tables()
{
    const unsigned blocks_per_row = (kWidth + 127u) >> 7;
    for (unsigned x = 0; x < kWidth; ++x)
    {
        const unsigned bits = ((x << 2) & 0xcu) ^ ((x << 5) & 0x380u) ^ ((x << 4) & 0x400u) ^ ((x << 6) & 0x800u) ^
                              ((x << 9) & 0xa000u);
        g_xtab[x] = ((x >> 7) << 16) | bits;
    }
    for (unsigned y = 0; y < kHeight; ++y)
    {
        const unsigned bits = ((y << 4) & 0x70u) ^ ((y << 5) & 0xf00u) ^ ((y << 9) & 0x1000u) ^ ((y << 8) & 0x4000u);
        g_ytab[y] = (((y >> 7) * blocks_per_row) << 16) | bits;
    }
}

// Linear 0xAABBGGRR -> the console's tiled RGBA8 layout.
void present_tiled(const ps5ui::Surface &src, unsigned char *dst)
{
    for (unsigned y = 0; y < kHeight; ++y)
    {
        const unsigned yt = g_ytab[y];
        const unsigned yblock = yt & 0xffff0000u;
        const unsigned ybits = yt & 0xffffu;
        const std::uint32_t *row = src.pixels + y * static_cast<unsigned>(src.stride);
        for (unsigned x = 0; x < kWidth; ++x)
        {
            const unsigned xt = g_xtab[x];
            const std::size_t offset = static_cast<std::size_t>(yblock + (xt & 0xffff0000u)) + ((xt & 0xffffu) ^ ybits);
            *reinterpret_cast<std::uint32_t *>(dst + offset) = row[x];
        }
    }
}

void flush_range(void *address, std::size_t length)
{
    auto *at = static_cast<unsigned char *>(address);
    const auto *end = at + length;
    for (; at < end; at += 64)
    {
        __asm__ volatile("clflush (%0)" : : "r"(at) : "memory");
    }
    __asm__ volatile("mfence" ::: "memory");
}

} // namespace

int main()
{
    (void)sceNetInit();
    status_start();
    stage("main");
    g_user_init_rc = sceUserServiceInitialize(nullptr);
    g_pad_init_rc = scePadInit();
    stage("services");

    // the console's language (parameter 1) for the app's own words
    int system_language = 1;
    if (sceSystemServiceParamGetInt(1, &system_language) == 0) se::tr_init(system_language);

    // Video first so the splash can go away quickly.
    (void)sceSystemServiceHideSplashScreen();
    const int video = sceVideoOutOpen(0xff, 0, 0, nullptr);
    if (video < 0)
    {
        hang();
    }
    const std::size_t pool = sceKernelGetDirectMemorySize();
    long long physical = 0;
    void *mapped = nullptr;
    if (pool < kMemoryBytes + kSurfaceMemoryBytes ||
        sceKernelAllocateDirectMemory(0, static_cast<long long>(pool), kMemoryBytes, kMemoryAlignment, 3, &physical) < 0 ||
        sceKernelMapDirectMemory(&mapped, kMemoryBytes, 0x33, 0, physical, kMemoryAlignment) < 0)
    {
        hang();
    }
    unsigned char *fb[2] = {static_cast<unsigned char *>(mapped), static_cast<unsigned char *>(mapped) + kFrameBytes};
    // Drawing surfaces are read every frame (background copy, blending), so
    // they need CPU-cached memory; write-combined reads are very slow.
    long long surface_physical = 0;
    void *surface_mapped = nullptr;
    if (sceKernelAllocateDirectMemory(0, static_cast<long long>(pool), kSurfaceMemoryBytes, kMemoryAlignment, 0,
                                      &surface_physical) < 0 ||
        sceKernelMapDirectMemory(&surface_mapped, kSurfaceMemoryBytes, 0x33, 0, surface_physical,
                                 kMemoryAlignment) < 0)
    {
        hang();
    }
    unsigned char *surface_memory = static_cast<unsigned char *>(surface_mapped);
    // Immediate first frame (deep navy) so a later stall never looks black.
    for (std::size_t i = 0; i < kFlushBytes; i += 4)
    {
        *reinterpret_cast<std::uint32_t *>(fb[0] + i) = 0xff180807u;
    }
    flush_range(fb[0], kFlushBytes);
    VideoBuffer buffers[2] = {{fb[0], nullptr, nullptr, nullptr}, {fb[1], nullptr, nullptr, nullptr}};
    VideoAttribute attribute{};
    (void)sceVideoOutSetFlipRate(video, 0);
    sceVideoOutSetBufferAttribute2(&attribute, kPixelFormat, 0, kWidth, kHeight, 0, 0, 0);
    if (sceVideoOutRegisterBuffers2(video, 0, 0, buffers, 2, &attribute, 0, nullptr) < 0)
    {
        hang();
    }
    build_tile_tables();
    stage("video");

    (void)sceVideoOutSubmitFlip(video, 0, 1, 1);
    ps5ui::Surface background, frame;
    background.pixels = reinterpret_cast<std::uint32_t *>(surface_memory);
    frame.pixels = reinterpret_cast<std::uint32_t *>(surface_memory + kSurfaceBytes);
    background.width = frame.width = static_cast<int>(kWidth);
    background.height = frame.height = static_cast<int>(kHeight);
    background.stride = frame.stride = static_cast<int>(kWidth);
    stage("surfaces");
    ps5ui::render_background(background);
    stage("background");
    // Show the backdrop immediately while fonts load.
    present_tiled(background, fb[0]);
    flush_range(fb[0], kFlushBytes);
    (void)sceVideoOutSubmitFlip(video, 0, 1, 1);

    load_fonts();
    stage("fonts");
    audio_start();
    stage(g_audio_handle >= 0 ? "audio" : "audio-off");
    {
        void *attr = nullptr;
        void *thread = nullptr;
        scePthreadAttrInit(&attr);
        scePthreadAttrSetstacksize(&attr, 512 * 1024);
        scePthreadCreate(&thread, &attr, worker_thread, nullptr, "se-worker");
    }

    stage("worker");
    editor_init(Platform{play_cue, submit_job, poll_job, job_progress});
    stage("running");

    unsigned long long last = sceKernelGetProcessTime();
    int index = 0;
    for (;;)
    {
        ++g_frames;
        const unsigned long long now = sceKernelGetProcessTime();
        float dt = static_cast<float>(now - last) / 1000000.0f;
        last = now;
        g_frame_ms = g_frame_ms * 0.9f + dt * 1000.0f * 0.1f;
        if (dt > 0.1f)
        {
            dt = 0.1f;
        }
        status_poll();
        editor_input(pad_pressed());
        editor_scroll(g_rs_px);
        g_rs_px = 0.0f;
        editor_update(dt);
        index ^= 1;
        editor_draw(frame, background);
        present_tiled(frame, fb[index]);
        flush_range(fb[index], kFlushBytes);
        (void)sceVideoOutSubmitFlip(video, index, 1, 1);
        (void)sceVideoOutWaitVblank(video);
    }
    return 0;
}
