// Save Editor: native PS5 title.
//
// Native FSELF home-row title for local save management and GTA VI editing.
// It draws its own interface with VideoOut, reads the DualSense directly, and
// talks to the local SaveMgr payload on 127.0.0.1:8082. Built with the native
// app toolchain pattern from Prospero Vault (MIT).

#include "render.hpp"

#include <cstddef>
#include <cstdint>

// ---------------------------------------------------------------------------
// Platform entry points
// ---------------------------------------------------------------------------

extern "C"
{
    int sceKernelUsleep(unsigned int microseconds);
    int sceKernelDebugOutText(int channel, const char *text);
    int sceNetInit();
    int sceNetSocket(const char *name, int domain, int type, int protocol);
    int sceNetConnect(int socket, const void *address, unsigned int length);
    int sceNetSend(int socket, const void *buffer, unsigned long length, int flags);
    int sceNetRecv(int socket, void *buffer, unsigned long length, int flags);
    int sceNetSocketClose(int socket);
    int sceNetSetsockopt(int socket, int level, int option, const void *value,
                         unsigned int length);
    int sceNetBind(int socket, const void *address, unsigned int length);
    int sceNetListen(int socket, int backlog);
    int sceNetAccept(int socket, void *address, unsigned int *length);
    int sceUserServiceInitialize(void *param);
    int sceUserServiceGetInitialUser(int *user);
    int sceUserServiceGetForegroundUser(int *user);
    int scePadInit();
    int scePadOpen(int user_id, int type, int index, void *param);
    int scePadReadState(int handle, void *data);
    int scePadClose(int handle);
}

namespace
{
// ---------------------------------------------------------------------------
// Constants and simple types
// ---------------------------------------------------------------------------

constexpr int kBackendPort = 8082;
constexpr int kStatusPort = 8086;
constexpr const char *kGta6TitleId = "PPSA01547";
constexpr int kMaxSaves = 64;
constexpr int kMaxGames = 16;
constexpr int kMaxFiles = 128;
constexpr int kMaxBody = 64000;
constexpr int kGameRows = 7;
constexpr int kSaveRows = 9;
constexpr int kFileRows = 12;
constexpr int kCheatRows = 13;
constexpr int kMoneyRows = 7;
constexpr int kSnapRows = 10;
constexpr int kMaxSnapshots = 64;
constexpr int kGtaMenuRows = 6;
constexpr int kWorldRows = 10;

struct SockAddrIn
{
    unsigned char length;
    unsigned char family;
    unsigned short port;
    unsigned int address;
    unsigned char zero[8];
};

constexpr int kAfInet = 2;
constexpr int kSockStream = 1;
constexpr int kSolSocket = 0xffff;
constexpr int kSoReuse = 0x0004;
constexpr int kSoNonBlocking = 0x1200;

// ScePadData as written by libScePad's scePadReadState: 120 bytes (0x78).
// The touch block is 24 bytes (fingers + reserved + two 8-byte touch points),
// then connected at 0x4C and timestamp at 0x50. An earlier copy of this struct
// used touch[32], which moved connected onto the timestamp and made the app
// treat a connected pad as disconnected. Keep these offsets fixed.
struct PadData
{
    unsigned int buttons;                 // 0x00
    struct
    {
        unsigned char x;
        unsigned char y;
    } left_stick;                         // 0x04
    struct
    {
        unsigned char x;
        unsigned char y;
    } right_stick;                        // 0x06
    struct
    {
        unsigned char l2;
        unsigned char r2;
    } analog;                             // 0x08
    unsigned short padding;               // 0x0A
    float orientation[4];                 // 0x0C
    float acceleration[3];                // 0x1C
    float angular_velocity[3];            // 0x28
    unsigned char touch[24];              // 0x34
    unsigned char connected;              // 0x4C
    unsigned char connected_padding[3];   // 0x4D
    unsigned long long timestamp;         // 0x50
    unsigned char extension[16];          // 0x58
    unsigned char count;                  // 0x68
    unsigned char unknown[15];            // 0x69
};
static_assert(sizeof(PadData) == 0x78, "ScePadData must be 120 bytes");
static_assert(offsetof(PadData, buttons) == 0x00, "ScePadData buttons offset");
static_assert(offsetof(PadData, connected) == 0x4C, "ScePadData connected offset");
static_assert(offsetof(PadData, timestamp) == 0x50, "ScePadData timestamp offset");

constexpr unsigned kPadUp = 0x0010;
constexpr unsigned kPadDown = 0x0040;
constexpr unsigned kPadCross = 0x4000;
constexpr unsigned kPadCircle = 0x2000;
constexpr unsigned kPadSquare = 0x8000;
constexpr unsigned kPadTriangle = 0x1000;
constexpr unsigned kPadL1 = 0x0400;
constexpr unsigned kPadR1 = 0x0800;
constexpr unsigned kPadOptions = 0x0008;

// ---------------------------------------------------------------------------
// Freestanding text helpers
// ---------------------------------------------------------------------------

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

void log_text(const char *text)
{
    sceKernelDebugOutText(0, text);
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
        }
        out[index++] = *at++;
    }
    out[index] = '\0';
    return true;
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

unsigned short network_port(int port)
{
    return static_cast<unsigned short>(((port & 0xff) << 8) | ((port >> 8) & 0xff));
}

int open_socket(int port, bool listener)
{
    const int descriptor = sceNetSocket("save-editor", kAfInet, kSockStream, 0);
    if (descriptor < 0)
    {
        return -1;
    }
    const int reuse = 1;
    sceNetSetsockopt(descriptor, kSolSocket, kSoReuse, &reuse, sizeof reuse);

    SockAddrIn address{};
    address.length = sizeof address;
    address.family = kAfInet;
    address.port = network_port(port);
    address.address = listener ? 0u : 0x0100007fu; // 127.0.0.1

    if (listener)
    {
        if (sceNetBind(descriptor, &address, sizeof address) != 0 ||
            sceNetListen(descriptor, 4) != 0)
        {
            sceNetSocketClose(descriptor);
            return -1;
        }
    }
    else if (sceNetConnect(descriptor, &address, sizeof address) != 0)
    {
        sceNetSocketClose(descriptor);
        return -1;
    }
    return descriptor;
}

bool send_all(int descriptor, const char *data, int length)
{
    int sent = 0;
    while (sent < length)
    {
        const int written = sceNetSend(descriptor, data + sent,
                                       static_cast<unsigned long>(length - sent), 0);
        if (written <= 0)
        {
            return false;
        }
        sent += written;
    }
    return true;
}

void set_nonblocking(int descriptor)
{
    const int enabled = 1;
    sceNetSetsockopt(descriptor, kSolSocket, kSoNonBlocking, &enabled, sizeof enabled);
}

// Talks to 127.0.0.1:kBackendPort. Returns body length, or -1 on failure.
// The response is NUL terminated. idle_ms bounds the wait for more data.
int http_request(const char *method, const char *path, const char *body, char *response,
                 int capacity, int *status_code, int idle_ms)
{
    if (status_code)
    {
        *status_code = 0;
    }
    if (capacity <= 0)
    {
        return -1;
    }
    response[0] = '\0';

    char request[4096];
    char *request_limit = request + sizeof request;
    char *at = request;
    at = append_text(at, request_limit, method);
    at = append_text(at, request_limit, " ");
    at = append_text(at, request_limit, path);
    at = append_text(at, request_limit, " HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close\r\n");
    if (body)
    {
        at = append_text(at, request_limit, "Content-Type: application/json\r\nContent-Length: ");
        at = append_uint(at, request_limit, text_length(body));
        at = append_text(at, request_limit, "\r\n\r\n");
        at = append_text(at, request_limit, body);
    }
    else
    {
        at = append_text(at, request_limit, "\r\n");
    }

    const int socket = open_socket(kBackendPort, false);
    if (socket < 0)
    {
        return -1;
    }
    const bool sent = send_all(socket, request, static_cast<int>(at - request));
    set_nonblocking(socket);

    static char incoming[66560];
    int used = 0;
    int header_end = -1;
    int content_length = -1;
    unsigned idle = 0;
    while (sent && used < static_cast<int>(sizeof incoming) - 1 && idle < static_cast<unsigned>(idle_ms))
    {
        if (header_end >= 0 && content_length >= 0 && used >= header_end + content_length)
        {
            break;
        }
        const int got = sceNetRecv(socket, incoming + used,
                                   static_cast<unsigned long>(sizeof incoming - 1 - used), 0);
        if (got > 0)
        {
            used += got;
            idle = 0;
            if (header_end < 0)
            {
                const char *end = find_text(incoming, incoming + used, "\r\n\r\n");
                if (end)
                {
                    header_end = static_cast<int>(end - incoming) + 4;
                    const char *length_key = find_text(incoming, end, "Content-Length:");
                    if (length_key)
                    {
                        unsigned long long value = 0;
                        const char *digit = length_key + 15;
                        while (digit < end && (*digit == ' ' || *digit == '\t'))
                        {
                            ++digit;
                        }
                        while (digit < end && *digit >= '0' && *digit <= '9')
                        {
                            value = value * 10 + static_cast<unsigned>(*digit - '0');
                            ++digit;
                        }
                        if (digit > length_key + 15)
                        {
                            content_length = static_cast<int>(value);
                        }
                    }
                }
            }
        }
        else if (got == 0)
        {
            break;
        }
        else
        {
            sceKernelUsleep(2000);
            idle += 2;
        }
    }
    sceNetSocketClose(socket);
    if (!sent || used <= 0)
    {
        return -1;
    }
    incoming[used] = '\0';

    int code = 0;
    const char *space = find_text(incoming, incoming + (used < 24 ? used : 24), " ");
    if (space)
    {
        const char *digit = space + 1;
        while (digit < incoming + used && *digit >= '0' && *digit <= '9')
        {
            code = code * 10 + (*digit - '0');
            ++digit;
        }
    }
    if (status_code)
    {
        *status_code = code;
    }

    const char *header_marker = find_text(incoming, incoming + used, "\r\n\r\n");
    if (!header_marker)
    {
        return -1;
    }
    const int body_at = static_cast<int>(header_marker - incoming) + 4;
    int length = used - body_at;
    if (length < 0)
    {
        length = 0;
    }
    if (length > capacity - 1)
    {
        length = capacity - 1;
    }
    for (int index = 0; index < length; ++index)
    {
        response[index] = incoming[body_at + index];
    }
    response[length] = '\0';
    return length;
}

// ---------------------------------------------------------------------------
// Data model
// ---------------------------------------------------------------------------

struct Cheat
{
    const char *name;
    unsigned int unlock_id;
    unsigned int tracker_id;
};

#include "cheats_data.inc"

struct SaveItem
{
    char title_id[16];
    char save_name[96];
    char dir[128];
    char title_name[96];
    char type[8];
    bool backup;
    bool usb;
    int list_index;
};

struct GameGroup
{
    char title_id[16];
    char title_name[96];
    int indices[kMaxSaves];
    int count;
};

struct FileItem
{
    char name[160];
    bool dir;
    unsigned long long size;
};

struct MoneyItem
{
    unsigned int inv;
    unsigned long long idx;
    char kind[16];
    unsigned long long value;
    unsigned long long max;
};
constexpr int kMaxMoneyItems = 10;

struct SnapshotItem
{
    char id[64];
    char file[32];
    char label[64];
    unsigned long long bytes;
    unsigned long long created;
};

enum class ConfirmKind
{
    Apply,
    Restore
};

enum class Screen
{
    Games,
    Saves,
    Actions,
    Files,
    GtaMenu,
    GtaCheats,
    GtaMoney,
    GtaAmmo,
    GtaStats,
    GtaWorld,
    GtaBackups,
    Confirm,
    Help
};

struct State
{
    SaveItem saves[kMaxSaves];
    int save_count;
    GameGroup games[kMaxGames];
    int game_count;
    FileItem files[kMaxFiles];
    int file_count;

    bool backend_online;
    bool mounted;
    bool gta_backend_ok;
    bool has_money;
    unsigned long long current_money;
    char mount_point[64];
    char save_path[160];
    char gta_error[160];
    char g6_file[32];
    MoneyItem money_items[kMaxMoneyItems];
    int money_item_count;
    SnapshotItem snapshots[kMaxSnapshots];
    int snapshot_count;
    int snap_selected;
    int snap_scroll;
    bool snapshots_ok;
    char snap_save_name[96];
    char snap_error[160];

    int game_selected;
    int game_scroll;
    int save_selected;
    int save_scroll;
    int action_selected;
    int file_selected;
    int file_scroll;
    int gta_selected;

    int cheat_selected;
    int cheat_scroll;
    bool cheat_pending[kCheatCount];
    bool cheat_unlocked[kCheatCount];
    bool story_pending;

    int money_selected;
    int money_scroll;
    int ammo_selected;
    int stat_selected;

    bool world_ok;
    char world_problem[96];
    int world_clock_hour;
    int world_clock_minute;
    int world_clock_second;
    int world_clock_day;
    int world_clock_month;
    int world_clock_year;
    char world_health[24];
    char world_health_max[24];
    char world_armour[24];
    char world_armour_max[24];
    int world_selected;
    int world_custom_hour;
    int world_custom_minute;

    Screen screen;
    Screen confirm_return;
    Screen help_return;
    ConfirmKind confirm_kind;
    char confirm_title[96];
    char confirm_summary[220];
    char confirm_body[3400];
    bool result_ok;
    char status[240];
    char result[160];
    unsigned frames;
};

State g{};
char g_http_buffer[kMaxBody + 16];

// Controller state and diagnostics (also exposed on the 8086 status endpoint).
int g_pad = -1;
int g_pad_user = -1;
int g_pad_user_rc = 0;
int g_pad_open_rc = 0;
int g_pad_read_rc = 0;
int g_pad_init_rc = 0;
int g_user_init_rc = 0;
bool g_pad_connected = false;
unsigned g_pad_raw_buttons = 0;
unsigned g_pad_last_pressed = 0;
unsigned g_pad_open_attempts = 0;
unsigned g_pad_read_calls = 0;
unsigned g_pad_read_failures = 0;
unsigned g_pad_consecutive_failures = 0;

// ---------------------------------------------------------------------------
// Selection, status and backend data
// ---------------------------------------------------------------------------

bool ends_with(const char *text, const char *suffix)
{
    const unsigned text_len = text_length(text);
    const unsigned suffix_len = text_length(suffix);
    if (suffix_len > text_len)
    {
        return false;
    }
    return same_text(text + text_len - suffix_len, suffix);
}

GameGroup *selected_game()
{
    if (g.game_count <= 0 || g.game_selected < 0 || g.game_selected >= g.game_count)
    {
        return nullptr;
    }
    return &g.games[g.game_selected];
}

SaveItem *selected_save()
{
    GameGroup *game = selected_game();
    if (!game || g.save_selected < 0 || g.save_selected >= game->count)
    {
        return nullptr;
    }
    const int index = game->indices[g.save_selected];
    if (index < 0 || index >= g.save_count)
    {
        return nullptr;
    }
    return &g.saves[index];
}

void game_display_name(const GameGroup *game, char *out, int capacity)
{
    if (!game)
    {
        copy_text(out, capacity, "");
        return;
    }
    copy_text(out, capacity, game->title_name[0] ? game->title_name : game->title_id);
}

void save_display_name(const SaveItem *item, char *out, int capacity)
{
    if (!item)
    {
        copy_text(out, capacity, "");
        return;
    }
    const char *name = item->save_name;
    if (name[0] == 's' && name[1] == 'd' && name[2] == 'i' && name[3] == 'm' && name[4] == 'g' &&
        name[5] == '_')
    {
        name += 6;
    }
    copy_text(out, capacity, name);
}

bool is_save_mounted(const SaveItem *item)
{
    return g.mounted && item && item->save_name[0] && ends_with(g.save_path, item->save_name);
}

bool selected_is_mounted()
{
    return is_save_mounted(selected_save());
}

void set_status(const char *text)
{
    copy_text(g.status, sizeof g.status, text);
}

void set_result(bool ok, const char *text)
{
    g.result_ok = ok;
    copy_text(g.result, sizeof g.result, text);
}

void clamp_scroll(int selected, int *scroll, int rows)
{
    if (!scroll || rows <= 0)
    {
        return;
    }
    if (selected < *scroll)
    {
        *scroll = selected;
    }
    if (selected >= *scroll + rows)
    {
        *scroll = selected - rows + 1;
    }
    if (*scroll < 0)
    {
        *scroll = 0;
    }
}

void move_selection(int delta, int count, int *selected)
{
    if (count <= 0)
    {
        *selected = 0;
        return;
    }
    int value = *selected + delta;
    while (value < 0)
    {
        value += count;
    }
    while (value >= count)
    {
        value -= count;
    }
    *selected = value;
}

void build_groups()
{
    g.game_count = 0;
    for (int index = 0; index < g.save_count; ++index)
    {
        SaveItem &save = g.saves[index];
        int group = -1;
        for (int candidate = 0; candidate < g.game_count; ++candidate)
        {
            if (same_text(g.games[candidate].title_id, save.title_id) &&
                same_text(g.games[candidate].title_name, save.title_name))
            {
                group = candidate;
                break;
            }
        }
        if (group < 0)
        {
            if (g.game_count >= kMaxGames)
            {
                continue;
            }
            group = g.game_count++;
            GameGroup &created = g.games[group];
            copy_text(created.title_id, sizeof created.title_id, save.title_id);
            copy_text(created.title_name, sizeof created.title_name, save.title_name);
            created.count = 0;
        }
        GameGroup &target = g.games[group];
        if (target.count < kMaxSaves)
        {
            target.indices[target.count++] = index;
        }
    }
}

void parse_saves(const char *body, int length)
{
    char old_title_id[16] = {0};
    char old_title_name[96] = {0};
    int old_list_index = -1;
    GameGroup *old_game = selected_game();
    if (old_game)
    {
        copy_text(old_title_id, sizeof old_title_id, old_game->title_id);
        copy_text(old_title_name, sizeof old_title_name, old_game->title_name);
    }
    SaveItem *old_save = selected_save();
    if (old_save)
    {
        old_list_index = old_save->list_index;
    }

    g.save_count = 0;
    const char *limit = body + length;
    const char *at = find_array(body, limit, "\"saves\"");
    while (at && at < limit && g.save_count < kMaxSaves)
    {
        while (at < limit && (*at == ' ' || *at == '\t' || *at == '\n' || *at == '\r' || *at == ','))
        {
            ++at;
        }
        if (at >= limit || *at != '{')
        {
            break;
        }
        const char *open = at;
        const char *close = find_text(open + 1, limit, "}");
        if (!close)
        {
            break;
        }
        SaveItem &item = g.saves[g.save_count];
        item.title_id[0] = '\0';
        item.save_name[0] = '\0';
        item.dir[0] = '\0';
        item.title_name[0] = '\0';
        item.type[0] = '\0';
        read_string(open, close + 1, "\"title_id\":", item.title_id, sizeof item.title_id);
        read_string(open, close + 1, "\"save_name\":", item.save_name, sizeof item.save_name);
        read_string(open, close + 1, "\"dir\":", item.dir, sizeof item.dir);
        read_string(open, close + 1, "\"title_name\":", item.title_name, sizeof item.title_name);
        read_string(open, close + 1, "\"type\":", item.type, sizeof item.type);
        item.backup = read_bool(open, close + 1, "\"backup\":");
        item.usb = read_bool(open, close + 1, "\"usb\":");
        item.list_index = g.save_count;
        if (item.title_id[0] && item.save_name[0])
        {
            ++g.save_count;
        }
        at = close + 1;
    }

    build_groups();
    g.game_selected = 0;
    g.game_scroll = 0;
    if (old_title_id[0])
    {
        for (int index = 0; index < g.game_count; ++index)
        {
            if (same_text(g.games[index].title_id, old_title_id) &&
                same_text(g.games[index].title_name, old_title_name))
            {
                g.game_selected = index;
                break;
            }
        }
    }
    g.save_selected = 0;
    g.save_scroll = 0;
    GameGroup *group = selected_game();
    if (group && old_list_index >= 0)
    {
        for (int index = 0; index < group->count; ++index)
        {
            if (g.saves[group->indices[index]].list_index == old_list_index)
            {
                g.save_selected = index;
                break;
            }
        }
        if (g.save_selected >= group->count)
        {
            g.save_selected = group->count > 0 ? group->count - 1 : 0;
        }
    }
    clamp_scroll(g.game_selected, &g.game_scroll, kGameRows);
    clamp_scroll(g.save_selected, &g.save_scroll, kSaveRows);
}

bool refresh_status(int idle_ms = 3500)
{
    int status = -1;
    const int length = http_request("GET", "/api/status", nullptr, g_http_buffer, kMaxBody, &status, idle_ms);
    if (length < 0 || status != 200)
    {
        g.backend_online = false;
        g.mounted = false;
        g.mount_point[0] = '\0';
        g.save_path[0] = '\0';
        g.gta_backend_ok = false;
        g.gta_error[0] = '\0';
        return false;
    }
    const char *limit = g_http_buffer + length;
    g.backend_online = true;
    g.mounted = read_bool(g_http_buffer, limit, "\"mounted\":");
    if (!read_string(g_http_buffer, limit, "\"mount_point\":", g.mount_point, sizeof g.mount_point))
    {
        g.mount_point[0] = '\0';
    }
    if (!read_string(g_http_buffer, limit, "\"save_path\":", g.save_path, sizeof g.save_path))
    {
        g.save_path[0] = '\0';
    }
    return true;
}

bool refresh_saves()
{
    int status = -1;
    const int length = http_request("GET", "/api/saves", nullptr, g_http_buffer, kMaxBody, &status, 5000);
    if (length < 0 || status != 200)
    {
        g.backend_online = false;
        g.save_count = 0;
        g.game_count = 0;
        g.game_selected = 0;
        g.save_selected = 0;
        return false;
    }
    g.backend_online = true;
    parse_saves(g_http_buffer, length);
    return true;
}

bool fetch_files()
{
    g.file_count = 0;
    g.file_selected = 0;
    g.file_scroll = 0;
    int status = -1;
    const int length = http_request("GET", "/api/files", nullptr, g_http_buffer, kMaxBody, &status, 5000);
    if (length < 0 || status != 200)
    {
        g.backend_online = false;
        return false;
    }
    const char *limit = g_http_buffer + length;
    const char *at = find_array(g_http_buffer, limit, "\"files\"");
    while (at && at < limit && g.file_count < kMaxFiles)
    {
        while (at < limit && (*at == ' ' || *at == '\t' || *at == '\n' || *at == '\r' || *at == ','))
        {
            ++at;
        }
        if (at >= limit || *at != '{')
        {
            break;
        }
        const char *open = at;
        const char *close = find_text(open + 1, limit, "}");
        if (!close)
        {
            break;
        }
        FileItem &item = g.files[g.file_count];
        item.name[0] = '\0';
        item.dir = read_bool(open, close + 1, "\"dir\":");
        unsigned long long size = 0;
        item.size = read_uint(open, close + 1, "\"size\":", &size) ? size : 0;
        if (read_string(open, close + 1, "\"name\":", item.name, sizeof item.name))
        {
            ++g.file_count;
        }
        at = close + 1;
    }
    return true;
}

int cheat_index_for_id(unsigned int id)
{
    for (int index = 0; index < kCheatCount; ++index)
    {
        if (kCheats[index].unlock_id == id)
        {
            return index;
        }
    }
    return -1;
}

// Reads a quoted hexadecimal id such as "unlock":"7f287fc1".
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

bool fetch_inspect()
{
    g.gta_backend_ok = false;
    g.has_money = false;
    g.current_money = 0;
    g.g6_file[0] = '\0';
    g.money_item_count = 0;
    g.gta_error[0] = '\0';
    g.world_ok = false;
    g.world_problem[0] = '\0';
    g.world_clock_hour = 0;
    g.world_clock_minute = 0;
    g.world_clock_second = 0;
    g.world_clock_day = 0;
    g.world_clock_month = 0;
    g.world_clock_year = 0;
    g.world_health[0] = '\0';
    g.world_health_max[0] = '\0';
    g.world_armour[0] = '\0';
    g.world_armour_max[0] = '\0';
    for (int index = 0; index < kCheatCount; ++index)
    {
        g.cheat_unlocked[index] = false;
    }
    int status = -1;
    const int length = http_request("GET", "/api/gta6/inspect", nullptr, g_http_buffer, kMaxBody,
                                    &status, 9000);
    if (length < 0)
    {
        copy_text(g.gta_error, sizeof g.gta_error, "BACKEND OFFLINE");
        return false;
    }
    if (status == 404)
    {
        copy_text(g.gta_error, sizeof g.gta_error, "GTA VI ENDPOINTS NOT INSTALLED (404)");
        return false;
    }
    const char *limit = g_http_buffer + length;
    if (status != 200)
    {
        if (!read_string(g_http_buffer, limit, "\"error\":", g.gta_error, sizeof g.gta_error))
        {
            copy_text(g.gta_error, sizeof g.gta_error, "GTA VI INSPECT FAILED");
        }
        return false;
    }
    if (read_string(g_http_buffer, limit, "\"error\":", g.gta_error, sizeof g.gta_error))
    {
        return false;
    }
    g.gta_backend_ok = true;
    if (!read_string(g_http_buffer, limit, "\"selected\":", g.g6_file, sizeof g.g6_file))
    {
        g.g6_file[0] = '\0';
    }

    // Accept both a bare "money":<number> and the backend's object form
    // "money":{"items":[{"inv":0,"idx":N,"kind":"cash","value":N,"max":N},...]}.
    unsigned long long money = 0;
    if (read_uint(g_http_buffer, limit, "\"money\":", &money))
    {
        g.has_money = true;
        g.current_money = money;
    }
    else
    {
        const char *money_at = find_text(g_http_buffer, limit, "\"money\":");
        if (money_at)
        {
            const char *items = find_array(money_at, limit, "\"items\"");
            unsigned long long cash_total = 0;
            unsigned long long first_value = 0;
            bool have_first = false;
            bool have_cash = false;
            const char *cursor = items;
            while (cursor && cursor < limit && g.money_item_count < kMaxMoneyItems)
            {
                while (cursor < limit &&
                       (*cursor == ' ' || *cursor == '\t' || *cursor == '\n' || *cursor == '\r' ||
                        *cursor == ','))
                {
                    ++cursor;
                }
                if (cursor >= limit || *cursor != '{')
                {
                    break;
                }
                const char *open = cursor;
                const char *close = find_text(open + 1, limit, "}");
                if (!close)
                {
                    break;
                }
                MoneyItem item{};
                unsigned long long inv = 0, idx = 0, value = 0, max = 0;
                read_uint(open, close + 1, "\"inv\":", &inv);
                read_uint(open, close + 1, "\"idx\":", &idx);
                read_uint(open, close + 1, "\"value\":", &value);
                read_uint(open, close + 1, "\"max\":", &max);
                if (read_string(open, close + 1, "\"kind\":", item.kind, sizeof item.kind))
                {
                    item.inv = static_cast<unsigned int>(inv);
                    item.idx = idx;
                    item.value = value;
                    item.max = max;
                    g.money_items[g.money_item_count++] = item;
                    if (!have_first)
                    {
                        first_value = value;
                        have_first = true;
                    }
                    if (same_text(item.kind, "cash"))
                    {
                        cash_total += value;
                        have_cash = true;
                    }
                }
                cursor = close + 1;
            }
            if (have_cash)
            {
                g.has_money = true;
                g.current_money = cash_total;
            }
            else if (have_first)
            {
                g.has_money = true;
                g.current_money = first_value;
            }
        }
    }

    // Accept both "cheats":[{...}] and the backend's
    // "cheats":{"list":[{"unlock":"7f287fc1","unlocked":true},...]}.
    const char *at = find_array(g_http_buffer, limit, "\"cheats\"");
    if (!at)
    {
        const char *cheats_object = find_text(g_http_buffer, limit, "\"cheats\":");
        if (cheats_object)
        {
            at = find_array(cheats_object, limit, "\"list\"");
        }
    }
    while (at && at < limit)
    {
        while (at < limit && (*at == ' ' || *at == '\t' || *at == '\n' || *at == '\r' || *at == ','))
        {
            ++at;
        }
        if (at >= limit || *at != '{')
        {
            break;
        }
        const char *open = at;
        const char *close = find_text(open + 1, limit, "}");
        if (!close)
        {
            break;
        }
        unsigned long long id = 0;
        bool have_id = read_uint(open, close + 1, "\"id\":", &id);
        if (!have_id)
        {
            unsigned int hex_id = 0;
            if (read_hex_ident(open, close + 1, "\"unlock\":", &hex_id))
            {
                id = hex_id;
                have_id = true;
            }
        }
        if (have_id)
        {
            const int index = cheat_index_for_id(static_cast<unsigned int>(id));
            if (index >= 0)
            {
                g.cheat_unlocked[index] = read_bool(open, close + 1, "\"unlocked\":");
            }
        }
        at = close + 1;
    }

    // World summary: absent on older backends, {"problem":"..."} when
    // unreadable, or clock/health/armour values.
    const char *world_at = find_text(g_http_buffer, limit, "\"world\":");
    if (!world_at)
    {
        copy_text(g.world_problem, sizeof g.world_problem, "NOT REPORTED BY THIS BACKEND");
    }
    else
    {
        world_at += text_length("\"world\":");
        while (world_at < limit &&
               (*world_at == ' ' || *world_at == '\t' || *world_at == '\n' || *world_at == '\r'))
        {
            ++world_at;
        }
        const char *window_limit = limit;
        if (window_limit - world_at > 700)
        {
            window_limit = world_at + 700;
        }
        const char *clock_at = find_text(world_at, window_limit, "\"clock\":");
        int hour = 0, minute = 0, second = 0, day = 0, month = 0, year = 0;
        char health[24] = {0}, health_max[24] = {0}, armour[24] = {0}, armour_max[24] = {0};
        const bool world_fields =
            world_at < limit && *world_at == '{' && clock_at &&
            read_int_value(clock_at, window_limit, "\"hour\":", &hour) &&
            read_int_value(clock_at, window_limit, "\"minute\":", &minute) &&
            read_int_value(clock_at, window_limit, "\"second\":", &second) &&
            read_int_value(clock_at, window_limit, "\"day\":", &day) &&
            read_int_value(clock_at, window_limit, "\"month\":", &month) &&
            read_int_value(clock_at, window_limit, "\"year\":", &year) &&
            read_number_text(world_at, window_limit, "\"health\":", health, sizeof health) &&
            read_number_text(world_at, window_limit, "\"healthMax\":", health_max, sizeof health_max) &&
            read_number_text(world_at, window_limit, "\"armour\":", armour, sizeof armour) &&
            read_number_text(world_at, window_limit, "\"armourMax\":", armour_max, sizeof armour_max);
        if (world_fields)
        {
            g.world_ok = true;
            g.world_clock_hour = hour;
            g.world_clock_minute = minute;
            g.world_clock_second = second;
            g.world_clock_day = day;
            g.world_clock_month = month;
            g.world_clock_year = year;
            normalize_number(health, g.world_health, sizeof g.world_health);
            normalize_number(health_max, g.world_health_max, sizeof g.world_health_max);
            normalize_number(armour, g.world_armour, sizeof g.world_armour);
            normalize_number(armour_max, g.world_armour_max, sizeof g.world_armour_max);
        }
        else
        {
            char problem[96] = {0};
            if (read_string(world_at, window_limit, "\"problem\":", problem, sizeof problem))
            {
                copy_text(g.world_problem, sizeof g.world_problem, problem);
            }
            else
            {
                copy_text(g.world_problem, sizeof g.world_problem, "NO USABLE WORLD DATA");
            }
        }
    }
    return true;
}

// ---------------------------------------------------------------------------
// Editor option tables
// ---------------------------------------------------------------------------

bool money_item_editable(const MoneyItem &item)
{
    return item.max > 0 && item.kind[0] && !same_text(item.kind, "other");
}

int money_editable_count()
{
    int count = 0;
    for (int index = 0; index < g.money_item_count; ++index)
    {
        if (money_item_editable(g.money_items[index]))
        {
            ++count;
        }
    }
    return count;
}

int money_row_count()
{
    const int editable = money_editable_count();
    return editable > 0 ? editable + 1 : 0;
}

const MoneyItem *money_item_for_editable_row(int row)
{
    int seen = 0;
    for (int index = 0; index < g.money_item_count; ++index)
    {
        if (!money_item_editable(g.money_items[index]))
        {
            continue;
        }
        if (seen == row)
        {
            return &g.money_items[index];
        }
        ++seen;
    }
    return nullptr;
}

void money_item_label(const MoneyItem *item, char *out, int capacity)
{
    if (!item || capacity <= 0)
    {
        if (capacity > 0)
        {
            out[0] = '\0';
        }
        return;
    }
    if (same_text(item->kind, "cash"))
    {
        int ordinal = 1;
        for (int index = 0; index < g.money_item_count; ++index)
        {
            if (&g.money_items[index] == item)
            {
                break;
            }
            if (money_item_editable(g.money_items[index]) && same_text(g.money_items[index].kind, "cash"))
            {
                ++ordinal;
            }
        }
        char combined[32];
        char *cursor = append_text(combined, combined + sizeof combined, "CASH ");
        append_uint(cursor, combined + sizeof combined, static_cast<unsigned long long>(ordinal));
        copy_text(out, capacity, combined);
        return;
    }
    if (same_text(item->kind, "bank"))
    {
        copy_text(out, capacity, "BANK");
    }
    else if (same_text(item->kind, "savings"))
    {
        copy_text(out, capacity, "SAVINGS");
    }
    else if (same_text(item->kind, "stash"))
    {
        copy_text(out, capacity, "STASH");
    }
    else
    {
        copy_text(out, capacity, "MONEY");
    }
}

const char *const kAmmoLabels[] = {"MAX ALL AMMO", "FILL ALL CONSUMABLES"};
const char *const kAmmoDescriptions[] = {
    "Fill every carried weapon's ammo to its full load.",
    "Fill all consumables such as medkits and armor.",
};
constexpr int kAmmoCount = 2;

struct StatPreset
{
    const char *label;
    const char *base;
    const char *qualifier;
    unsigned int value;
    const char *description;
};

const StatPreset kStatPresets[] = {
    {"HEALTH OVERPOWERS MAX", "overpowers_health", "health", 999, "Set HEALTH OVERPOWERS for Lucia and Jason to 999. Tested by Save Garage on PS5."},
    {"STAMINA OVERPOWERS MAX", "overpowers_stamina", "stamina", 999, "Set STAMINA OVERPOWERS for Lucia and Jason to 999. Tested by Save Garage on PS5."},
    {"HEALTH BUFFS MAX", "buffs_health", "health", 9999, "Set HEALTH BUFFS for Lucia and Jason to 9999. Tested by Save Garage on PS5."},
    {"STAMINA BUFFS MAX", "buffs_stamina", "stamina", 9999, "Set STAMINA BUFFS for Lucia and Jason to 9999. Tested by Save Garage on PS5."},
};
constexpr int kStatCount = 4;
constexpr int kStatRows = kStatCount + 1;

const char *stat_row_label(int row)
{
    if (row <= 0)
    {
        return "MAX ALL STATS";
    }
    return kStatPresets[row - 1].label;
}

const char *stat_row_description(int row)
{
    if (row <= 0)
    {
        return "Raise every featured stat to its Save Garage limit. Never lowers a value.";
    }
    return kStatPresets[row - 1].description;
}

void format_money(char *out, int capacity, unsigned long long value);

// ---------------------------------------------------------------------------
// Screen entry helpers and actions
// ---------------------------------------------------------------------------

void open_help()
{
    if (g.screen == Screen::Help || g.screen == Screen::Confirm)
    {
        return;
    }
    g.help_return = g.screen;
    g.screen = Screen::Help;
    refresh_status();
}

void leave_help()
{
    g.screen = g.help_return == Screen::Help ? Screen::Games : g.help_return;
}

void open_confirm(Screen return_to, const char *title, const char *summary, const char *body)
{
    g.confirm_return = return_to;
    g.confirm_kind = ConfirmKind::Apply;
    copy_text(g.confirm_title, sizeof g.confirm_title, title);
    copy_text(g.confirm_summary, sizeof g.confirm_summary, summary);
    copy_text(g.confirm_body, sizeof g.confirm_body, body);
    g.result[0] = '\0';
    g.screen = Screen::Confirm;
}

void open_restore_confirm(Screen return_to, const char *title, const char *summary,
                          const char *body)
{
    open_confirm(return_to, title, summary, body);
    g.confirm_kind = ConfirmKind::Restore;
}

void cancel_confirm()
{
    g.screen = g.confirm_return;
    set_status(g.confirm_kind == ConfirmKind::Restore
                   ? "Restore cancelled. Nothing was changed."
                   : "Edit cancelled. Nothing was changed.");
}

void enter_files()
{
    if (!g.mounted)
    {
        set_result(false, "MOUNT THIS SAVE FIRST.");
        set_status("Use ACTIONS > MOUNT SAVE, then browse files.");
        return;
    }
    if (!selected_is_mounted())
    {
        set_result(false, "ANOTHER SAVE IS MOUNTED. UNMOUNT IT FIRST.");
        set_status("Unmount the current save, then mount this one.");
        return;
    }
    if (!fetch_files())
    {
        set_result(false, "COULD NOT LIST FILES. BACKEND OFFLINE?");
        return;
    }
    g.file_selected = 0;
    g.file_scroll = 0;
    g.screen = Screen::Files;
    g.result[0] = '\0';
    char message[64];
    char *at = message;
    char *limit = message + sizeof message;
    at = append_text(at, limit, "Loaded ");
    at = append_uint(at, limit, static_cast<unsigned>(g.file_count));
    append_text(at, limit, " file entries.");
    set_status(message);
}

void enter_gta_menu()
{
    SaveItem *save = selected_save();
    if (!save)
    {
        set_result(false, "NO SAVE SELECTED.");
        return;
    }
    if (!same_text(save->title_id, kGta6TitleId))
    {
        set_result(false, "GTA VI EDITOR ONLY SUPPORTS PPSA01547 SAVES.");
        set_status("Pick a Grand Theft Auto VI save.");
        return;
    }
    if (!selected_is_mounted())
    {
        set_result(false, "MOUNT THIS GTA VI SAVE FIRST.");
        set_status("Use ACTIONS > MOUNT SAVE.");
        return;
    }
    g.screen = Screen::GtaMenu;
    g.gta_selected = 0;
    g.result[0] = '\0';
    fetch_inspect();
    if (g.gta_backend_ok)
    {
        set_status("GTA VI backend ready. Choose a tool.");
    }
    else
    {
        set_status("GTA VI backend not ready. Mount and load the GTA VI backend build.");
    }
}

void action_refresh()
{
    if (refresh_status())
    {
        set_result(true, "STATUS REFRESHED.");
        set_status("SaveMgr status refreshed.");
    }
    else
    {
        set_result(false, "BACKEND OFFLINE. START SAVEMGR IN PLDMGR.");
        set_status("SaveMgr is not answering on 127.0.0.1:8082.");
    }
}

void action_toggle_mount()
{
    if (g.mounted)
    {
        int status = -1;
        const int length = http_request("GET", "/api/unmount", nullptr, g_http_buffer, kMaxBody,
                                        &status, 25000);
        bool ok = false;
        char message[180];
        copy_text(message, sizeof message, "UNMOUNT FAILED.");
        if (length < 0 || status != 200)
        {
            copy_text(message, sizeof message, "BACKEND OFFLINE OR UNMOUNT FAILED.");
        }
        else
        {
            const char *limit = g_http_buffer + length;
            ok = read_bool(g_http_buffer, limit, "\"ok\":");
            if (ok)
            {
                copy_text(message, sizeof message, "UNMOUNTED. SAVE RE-ENCRYPTED.");
            }
            else if (!read_string(g_http_buffer, limit, "\"error\":", message, sizeof message))
            {
                copy_text(message, sizeof message, "UNMOUNT FAILED.");
            }
        }
        refresh_status();
        set_result(ok, message);
        set_status(ok ? "Unmounted. It is safe to start the game." : "Unmount did not complete. Retry before playing.");
        return;
    }

    SaveItem *save = selected_save();
    if (!save)
    {
        set_result(false, "NO SAVE SELECTED.");
        return;
    }
    char path[56];
    char *path_at = path;
    char *path_limit = path + sizeof path;
    path_at = append_text(path_at, path_limit, "/api/mount?idx=");
    append_uint(path_at, path_limit, static_cast<unsigned>(save->list_index));

    int status = -1;
    const int length = http_request("GET", path, nullptr, g_http_buffer, kMaxBody, &status, 25000);
    bool ok = false;
    char message[200];
    message[0] = '\0';
    if (length < 0 || status != 200)
    {
        copy_text(message, sizeof message, "BACKEND OFFLINE OR MOUNT FAILED.");
    }
    else
    {
        const char *limit = g_http_buffer + length;
        char error[160];
        if (read_string(g_http_buffer, limit, "\"error\":", error, sizeof error))
        {
            char *at = message;
            char *message_limit = message + sizeof message;
            at = append_text(at, message_limit, "MOUNT FAILED: ");
            append_text(at, message_limit, error);
        }
        else
        {
            ok = true;
            char display[96];
            save_display_name(save, display, sizeof display);
            char *at = message;
            char *message_limit = message + sizeof message;
            at = append_text(at, message_limit, "MOUNTED ");
            at = append_text(at, message_limit, display);
            append_text(at, message_limit, ". UNMOUNT TO RE-ENCRYPT.");
        }
    }
    refresh_status();
    set_result(ok, message);
    set_status(ok ? "Mounted. Browse files or open the editor." : "Mount failed. Nothing was changed.");
}

bool request_native_backup(char *message, int message_capacity)
{
    if (!message || message_capacity <= 0)
    {
        return false;
    }
    message[0] = '\0';
    char body[256];
    char *body_at = body;
    char *body_limit = body + sizeof body;
    if (g.g6_file[0])
    {
        body_at = append_text(body_at, body_limit, "{\"file\":\"");
        body_at = append_text(body_at, body_limit, g.g6_file);
        body_at = append_text(body_at, body_limit, "\",\"label\":\"native-app\"}");
    }
    else
    {
        body_at = append_text(body_at, body_limit, "{\"label\":\"native-app\"}");
    }

    int status = -1;
    const int length = http_request("POST", "/api/gta6/snapshot", body, g_http_buffer, kMaxBody,
                                    &status, 25000);
    bool ok = false;
    if (length < 0)
    {
        copy_text(message, message_capacity, "BACKEND OFFLINE.");
    }
    else if (status == 404)
    {
        copy_text(message, message_capacity,
                  "BACKUP ENDPOINT NOT INSTALLED. NEEDS THE GTA VI BACKEND.");
    }
    else if (status != 200)
    {
        copy_text(message, message_capacity, "BACKUP FAILED.");
    }
    else
    {
        const char *limit = g_http_buffer + length;
        ok = read_bool(g_http_buffer, limit, "\"ok\":");
        if (ok)
        {
            char name[96] = {0};
            char id[64] = {0};
            if (!read_string(g_http_buffer, limit, "\"file\":", name, sizeof name) &&
                !read_string(g_http_buffer, limit, "\"message\":", name, sizeof name))
            {
                copy_text(name, sizeof name, "");
            }
            if (!read_string(g_http_buffer, limit, "\"id\":", id, sizeof id))
            {
                id[0] = '\0';
            }
            char *at = message;
            char *message_limit = message + message_capacity;
            at = append_text(at, message_limit, "BACKUP CREATED");
            if (name[0])
            {
                at = append_text(at, message_limit, ": ");
                at = append_text(at, message_limit, name);
            }
            if (id[0])
            {
                at = append_text(at, message_limit, " (");
                at = append_text(at, message_limit, id);
                at = append_text(at, message_limit, ")");
            }
            else if (!name[0])
            {
                append_text(at, message_limit, ".");
            }
        }
        else if (!read_string(g_http_buffer, limit, "\"error\":", message, message_capacity))
        {
            copy_text(message, message_capacity, "BACKUP FAILED.");
        }
    }
    return ok;
}

void action_backup()
{
    SaveItem *save = selected_save();
    if (!save)
    {
        set_result(false, "NO SAVE SELECTED.");
        return;
    }
    if (!same_text(save->title_id, kGta6TitleId))
    {
        set_result(false, "RAW BACKUP IS ONLY FOR GTA VI SAVES HERE.");
        set_status("Select a GTA VI save. Other saves are backed up with SaveMgr raw download.");
        return;
    }
    if (!selected_is_mounted())
    {
        set_result(false, "MOUNT THIS GTA VI SAVE FIRST.");
        set_status("Use ACTIONS > MOUNT SAVE, then BACKUP RAW.");
        return;
    }
    char message[200];
    const bool ok = request_native_backup(message, sizeof message);
    set_result(ok, message);
    set_status(ok ? "Raw backup saved by the backend." : "Backup was not created.");
}

bool fetch_snapshots()
{
    g.snapshot_count = 0;
    g.snapshots_ok = false;
    g.snap_error[0] = '\0';
    g.snap_save_name[0] = '\0';

    int status = -1;
    const int length = http_request("GET", "/api/gta6/snapshots", nullptr, g_http_buffer, kMaxBody,
                                    &status, 9000);
    if (length < 0)
    {
        copy_text(g.snap_error, sizeof g.snap_error, "BACKEND OFFLINE.");
        return false;
    }
    if (status == 404)
    {
        copy_text(g.snap_error, sizeof g.snap_error,
                  "SNAPSHOT ENDPOINTS NOT INSTALLED. NEEDS THE GTA VI BACKEND.");
        return false;
    }
    const char *limit = g_http_buffer + length;
    if (status != 200)
    {
        if (!read_string(g_http_buffer, limit, "\"error\":", g.snap_error, sizeof g.snap_error))
        {
            copy_text(g.snap_error, sizeof g.snap_error, "SNAPSHOT LIST FAILED.");
        }
        return false;
    }
    if (read_string(g_http_buffer, limit, "\"error\":", g.snap_error, sizeof g.snap_error))
    {
        return false;
    }
    if (!read_bool(g_http_buffer, limit, "\"ok\":"))
    {
        copy_text(g.snap_error, sizeof g.snap_error, "SNAPSHOT LIST FAILED.");
        return false;
    }
    read_string(g_http_buffer, limit, "\"save_name\":", g.snap_save_name, sizeof g.snap_save_name);
    g.snapshots_ok = true;

    const char *at = find_array(g_http_buffer, limit, "\"snapshots\"");
    while (at && at < limit && g.snapshot_count < kMaxSnapshots)
    {
        while (at < limit &&
               (*at == ' ' || *at == '\t' || *at == '\n' || *at == '\r' || *at == ','))
        {
            ++at;
        }
        if (at >= limit || *at != '{')
        {
            break;
        }
        const char *open = at;
        const char *close = find_text(open + 1, limit, "}");
        if (!close)
        {
            break;
        }
        SnapshotItem item{};
        unsigned long long bytes = 0;
        unsigned long long created = 0;
        read_string(open, close + 1, "\"label\":", item.label, sizeof item.label);
        read_string(open, close + 1, "\"file\":", item.file, sizeof item.file);
        read_uint(open, close + 1, "\"bytes\":", &bytes);
        read_uint(open, close + 1, "\"created\":", &created);
        item.bytes = bytes;
        item.created = created;
        if (read_string(open, close + 1, "\"id\":", item.id, sizeof item.id) && item.id[0])
        {
            g.snapshots[g.snapshot_count++] = item;
        }
        at = close + 1;
    }
    if (g.snap_selected > g.snapshot_count)
    {
        g.snap_selected = 0;
        g.snap_scroll = 0;
    }
    return true;
}

void enter_backups()
{
    g.result[0] = '\0';
    g.snap_selected = 0;
    g.snap_scroll = 0;
    g.screen = Screen::GtaBackups;
    if (g.mounted && selected_is_mounted() && !g.g6_file[0])
    {
        fetch_inspect();
    }
    if (fetch_snapshots())
    {
        if (g.snapshot_count > 0)
        {
            set_status("Choose a backup to restore, or create a new backup.");
        }
        else
        {
            set_status("No backups yet. Create one before editing.");
        }
    }
    else
    {
        set_status("Backup list unavailable. Mount a GTA VI save and press Square.");
    }
}

void create_backup_from_screen()
{
    SaveItem *save = selected_save();
    if (!g.mounted || !selected_is_mounted() || !save ||
        !same_text(save->title_id, kGta6TitleId))
    {
        set_result(false, "MOUNT THIS GTA VI SAVE FIRST.");
        set_status("Backups need a mounted GTA VI save. Use ACTIONS > MOUNT SAVE.");
        fetch_snapshots();
        return;
    }
    if (!g.g6_file[0])
    {
        fetch_inspect();
    }
    char message[200];
    const bool ok = request_native_backup(message, sizeof message);
    set_result(ok, message);
    set_status(ok ? "Backup created. Restore it any time from the list." : "Backup was not created.");
    const bool listed = fetch_snapshots();
    if (ok && !listed)
    {
        set_status("Backup created, but the backup list could not be refreshed.");
    }
}

void run_action(int action)
{
    switch (action)
    {
    case 0:
        action_toggle_mount();
        break;
    case 1:
        enter_files();
        break;
    case 2:
        enter_gta_menu();
        break;
    case 3:
        action_backup();
        break;
    case 4:
        action_refresh();
        break;
    default:
        open_help();
        break;
    }
}

void open_gta_sub(int index)
{
    g.result[0] = '\0';
    if (index == 0)
    {
        g.cheat_selected = 0;
        g.cheat_scroll = 0;
        g.screen = Screen::GtaCheats;
        fetch_inspect();
        set_status("Toggle cheats, then press Square to apply.");
    }
    else if (index == 1)
    {
        g.money_selected = 0;
        g.money_scroll = 0;
        g.screen = Screen::GtaMoney;
        set_status("Choose an account to set to its cap and press X.");
    }
    else if (index == 2)
    {
        g.ammo_selected = 0;
        g.screen = Screen::GtaAmmo;
        set_status("Choose an ammo or consumable action and press X.");
    }
    else if (index == 3)
    {
        g.stat_selected = 0;
        g.screen = Screen::GtaStats;
        set_status("Choose a stat change and press X.");
    }
    else if (index == 4)
    {
        g.world_selected = 0;
        fetch_inspect();
        if (g.world_ok)
        {
            g.world_custom_hour = g.world_clock_hour;
            if (g.world_custom_hour < 0 || g.world_custom_hour > 23)
            {
                g.world_custom_hour = 21;
            }
            g.world_custom_minute = (g.world_clock_minute / 5) * 5;
            if (g.world_custom_minute < 0 || g.world_custom_minute > 55)
            {
                g.world_custom_minute = 30;
            }
        }
        else
        {
            g.world_custom_hour = 21;
            g.world_custom_minute = 30;
        }
        g.screen = Screen::GtaWorld;
        if (g.gta_backend_ok && g.world_ok)
        {
            set_status("Choose a world change and press X.");
        }
        else if (g.gta_backend_ok)
        {
            set_status("World data unavailable. Press Square to refresh.");
        }
        else
        {
            set_status("GTA VI backend unavailable.");
        }
    }
    else
    {
        enter_backups();
    }
}

// ---------------------------------------------------------------------------
// Confirmation builders and apply
// ---------------------------------------------------------------------------

void confirm_cheats()
{
    int pending = 0;
    for (int index = 0; index < kCheatCount; ++index)
    {
        if (g.cheat_pending[index])
        {
            ++pending;
        }
    }
    if (pending == 0 && !g.story_pending)
    {
        set_result(false, "SELECT AT LEAST ONE CHEAT OR THE STORY FLAG.");
        set_status("Nothing pending to apply.");
        return;
    }
    if (!g.g6_file[0])
    {
        set_result(false, "OPEN THE GTA VI EDITOR AGAIN.");
        set_status("The backend did not report a selected save file.");
        return;
    }
    char body[3400];
    char *at = body;
    char *limit = body + sizeof body;
    at = append_text(at, limit, "{\"confirm\":true,\"file\":\"");
    at = append_text(at, limit, g.g6_file);
    at = append_text(at, limit, "\",\"edits\":{\"cheats\":{");
    if (pending == kCheatCount)
    {
        at = append_text(at, limit, "\"all\":true,");
    }
    else
    {
        at = append_text(at, limit, "\"ids\":[");
        bool first = true;
        for (int index = 0; index < kCheatCount; ++index)
        {
            if (!g.cheat_pending[index])
            {
                continue;
            }
            if (!first)
            {
                at = append_text(at, limit, ",");
            }
            at = append_text(at, limit, "\"");
            at = append_hex8(at, limit, kCheats[index].unlock_id);
            at = append_text(at, limit, "\"");
            first = false;
        }
        at = append_text(at, limit, "],");
    }
    at = append_text(at, limit, "\"story_flag\":");
    at = append_text(at, limit, g.story_pending ? "true" : "false");
    append_text(at, limit, "}}}");

    char summary[220];
    char *summary_at = summary;
    char *summary_limit = summary + sizeof summary;
    if (pending > 0)
    {
        summary_at = append_uint(summary_at, summary_limit, static_cast<unsigned long long>(pending));
        summary_at = append_text(summary_at, summary_limit, " story cheats unlock");
        if (g.story_pending)
        {
            summary_at = append_text(summary_at, summary_limit, " + allow-before-ending flag");
        }
    }
    else
    {
        summary_at = append_text(summary_at, summary_limit, "Set allow-cheats-before-ending flag only");
    }
    open_confirm(Screen::GtaCheats, "UNLOCK STORY CHEATS", summary, body);
}

void confirm_money()
{
    if (!g.g6_file[0])
    {
        set_result(false, "OPEN THE GTA VI EDITOR AGAIN.");
        set_status("The backend did not report a selected save file.");
        return;
    }
    const int editable = money_editable_count();
    const int rows = money_row_count();
    if (editable <= 0 || rows <= 0)
    {
        set_result(false, "NO EDITABLE MONEY ACCOUNTS FOUND.");
        set_status("inspect returned no cash, bank or savings rows with capacity.");
        return;
    }
    if (g.money_selected < 0 || g.money_selected >= rows)
    {
        g.money_selected = 0;
    }
    char body[1200];
    char *at = body;
    char *limit = body + sizeof body;
    at = append_text(at, limit, "{\"confirm\":true,\"file\":\"");
    at = append_text(at, limit, g.g6_file);
    at = append_text(at, limit, "\",\"edits\":{\"money\":[");

    char summary[220];
    char *summary_at = summary;
    char *summary_limit = summary + sizeof summary;
    bool first = true;
    if (g.money_selected == editable)
    {
        for (int index = 0; index < g.money_item_count; ++index)
        {
            const MoneyItem &item = g.money_items[index];
            if (!money_item_editable(item))
            {
                continue;
            }
            if (!first)
            {
                at = append_text(at, limit, ",");
            }
            at = append_text(at, limit, "{\"inv\":");
            at = append_uint(at, limit, static_cast<unsigned long long>(item.inv));
            at = append_text(at, limit, ",\"idx\":");
            at = append_uint(at, limit, item.idx);
            at = append_text(at, limit, ",\"kind\":\"");
            at = append_text(at, limit, item.kind);
            at = append_text(at, limit, "\",\"value\":");
            at = append_uint(at, limit, item.value);
            at = append_text(at, limit, ",\"newValue\":");
            at = append_uint(at, limit, item.max);
            at = append_text(at, limit, "}");
            first = false;
        }
        summary_at = append_text(summary_at, summary_limit, "SET ");
        summary_at = append_uint(summary_at, summary_limit, static_cast<unsigned long long>(editable));
        summary_at = append_text(summary_at, summary_limit, " ACCOUNTS TO THEIR CAP");
    }
    else
    {
        const MoneyItem *item = money_item_for_editable_row(g.money_selected);
        if (!item)
        {
            set_result(false, "SELECTED ACCOUNT IS GONE. REFRESH.");
            return;
        }
        char label[24];
        money_item_label(item, label, sizeof label);
        at = append_text(at, limit, "{\"inv\":");
        at = append_uint(at, limit, static_cast<unsigned long long>(item->inv));
        at = append_text(at, limit, ",\"idx\":");
        at = append_uint(at, limit, item->idx);
        at = append_text(at, limit, ",\"kind\":\"");
        at = append_text(at, limit, item->kind);
        at = append_text(at, limit, "\",\"value\":");
        at = append_uint(at, limit, item->value);
        at = append_text(at, limit, ",\"newValue\":");
        at = append_uint(at, limit, item->max);
        at = append_text(at, limit, "}");
        summary_at = append_text(summary_at, summary_limit, label);
        summary_at = append_text(summary_at, summary_limit, ": $");
        summary_at = append_comma_uint(summary_at, summary_limit, item->value);
        summary_at = append_text(summary_at, summary_limit, " -> $");
        summary_at = append_comma_uint(summary_at, summary_limit, item->max);
    }
    append_text(at, limit, "]}}");
    open_confirm(Screen::GtaMoney, "CHANGE MONEY", summary, body);
}

void confirm_ammo()
{
    if (!g.g6_file[0])
    {
        set_result(false, "OPEN THE GTA VI EDITOR AGAIN.");
        set_status("The backend did not report a selected save file.");
        return;
    }
    if (g.ammo_selected < 0 || g.ammo_selected >= kAmmoCount)
    {
        g.ammo_selected = 0;
    }
    char body[256];
    char *at = body;
    char *limit = body + sizeof body;
    at = append_text(at, limit, "{\"confirm\":true,\"file\":\"");
    at = append_text(at, limit, g.g6_file);
    at = append_text(at, limit, "\",\"edits\":{");
    if (g.ammo_selected == 0)
    {
        at = append_text(at, limit, "\"ammo\":{\"refill\":true}");
    }
    else
    {
        at = append_text(at, limit, "\"consumables\":{\"all\":true}");
    }
    append_text(at, limit, "}}");
    open_confirm(Screen::GtaAmmo, "AMMO AND CONSUMABLES", kAmmoLabels[g.ammo_selected], body);
}

bool gta6_stat_present(const char *base, const char *qualifier, const char *owner)
{
    char path[192];
    char *at = path;
    char *limit = path + sizeof path;
    at = append_text(at, limit, "/api/gta6/stat?base=");
    at = append_text(at, limit, base);
    at = append_text(at, limit, "&qualifier=");
    at = append_text(at, limit, qualifier);
    at = append_text(at, limit, "&owner=");
    at = append_text(at, limit, owner);
    int status = -1;
    const int length = http_request("GET", path, nullptr, g_http_buffer, kMaxBody, &status, 9000);
    if (length < 0 || status != 200)
    {
        return false;
    }
    return read_bool(g_http_buffer, g_http_buffer + length, "\"ok\":");
}

void confirm_max_stats()
{
    if (!g.g6_file[0])
    {
        set_result(false, "OPEN THE GTA VI EDITOR AGAIN.");
        set_status("The backend did not report a selected save file.");
        return;
    }
    char body[400];
    char *at = body;
    char *limit = body + sizeof body;
    at = append_text(at, limit, "{\"confirm\":true,\"file\":\"");
    at = append_text(at, limit, g.g6_file);
    append_text(at, limit, "\",\"edits\":{\"max_stats\":true}}");
    open_confirm(Screen::GtaStats, "MAX ALL STATS",
                 "RAISE EVERY FEATURED STAT TO ITS SAVE GARAGE LIMIT (NEVER LOWERS)", body);
}

void confirm_stats()
{
    if (g.stat_selected == 0)
    {
        confirm_max_stats();
        return;
    }
    if (!g.g6_file[0])
    {
        set_result(false, "OPEN THE GTA VI EDITOR AGAIN.");
        set_status("The backend did not report a selected save file.");
        return;
    }
    if (g.stat_selected < 1 || g.stat_selected > kStatCount)
    {
        g.stat_selected = 1;
    }
    const StatPreset &preset = kStatPresets[g.stat_selected - 1];
    const bool has_lucia = gta6_stat_present(preset.base, preset.qualifier, "lucia");
    const bool has_jason = gta6_stat_present(preset.base, preset.qualifier, "jason");
    if (!has_lucia && !has_jason)
    {
        set_result(false, "STAT NOT FOUND IN THIS SAVE.");
        set_status("This save has no matching stat row for Lucia or Jason.");
        return;
    }
    char body[600];
    char *at = body;
    char *limit = body + sizeof body;
    at = append_text(at, limit, "{\"confirm\":true,\"file\":\"");
    at = append_text(at, limit, g.g6_file);
    at = append_text(at, limit, "\",\"edits\":{\"stats\":[");
    bool first = true;
    if (has_lucia)
    {
        at = append_text(at, limit, "{\"base\":\"");
        at = append_text(at, limit, preset.base);
        at = append_text(at, limit, "\",\"qualifier\":\"");
        at = append_text(at, limit, preset.qualifier);
        at = append_text(at, limit, "\",\"owner\":\"lucia\",\"value\":");
        at = append_uint(at, limit, static_cast<unsigned long long>(preset.value));
        at = append_text(at, limit, "}");
        first = false;
    }
    if (has_jason)
    {
        if (!first)
        {
            at = append_text(at, limit, ",");
        }
        at = append_text(at, limit, "{\"base\":\"");
        at = append_text(at, limit, preset.base);
        at = append_text(at, limit, "\",\"qualifier\":\"");
        at = append_text(at, limit, preset.qualifier);
        at = append_text(at, limit, "\",\"owner\":\"jason\",\"value\":");
        at = append_uint(at, limit, static_cast<unsigned long long>(preset.value));
        at = append_text(at, limit, "}");
        first = false;
    }
    append_text(at, limit, "]}}");
    char summary[200];
    char *summary_at = summary;
    char *summary_limit = summary + sizeof summary;
    summary_at = append_text(summary_at, summary_limit, preset.label);
    summary_at = append_text(summary_at, summary_limit, " -> ");
    summary_at = append_uint(summary_at, summary_limit, static_cast<unsigned long long>(preset.value));
    summary_at = append_text(summary_at, summary_limit, " (");
    if (has_lucia)
    {
        summary_at = append_text(summary_at, summary_limit, "LUCIA");
    }
    if (has_lucia && has_jason)
    {
        summary_at = append_text(summary_at, summary_limit, " + ");
    }
    if (has_jason)
    {
        summary_at = append_text(summary_at, summary_limit, "JASON");
    }
    append_text(summary_at, summary_limit, ")");
    open_confirm(Screen::GtaStats, "CHANGE STAT", summary, body);
}

struct WorldPreset
{
    const char *label;
    const char *description;
    int hour;
    int minute;
};

const WorldPreset kWorldPresets[] = {
    {"MORNING 08:00", "SET THE TIME OF DAY TO 08:00. DATE UNCHANGED.", 8, 0},
    {"NOON 12:00", "SET THE TIME OF DAY TO 12:00. DATE UNCHANGED.", 12, 0},
    {"EVENING 18:00", "SET THE TIME OF DAY TO 18:00. DATE UNCHANGED.", 18, 0},
    {"NIGHT 21:00", "SET THE TIME OF DAY TO 21:00. DATE UNCHANGED.", 21, 0},
    {"MIDNIGHT 00:00", "SET THE TIME OF DAY TO 00:00. DATE UNCHANGED.", 0, 0},
};
constexpr int kWorldPresetCount = 5;

void format_hhmm(char *out, int capacity, int hour, int minute)
{
    if (!out || capacity <= 0)
    {
        return;
    }
    char *at = out;
    char *limit = out + capacity;
    if (hour < 0)
    {
        hour = 0;
    }
    if (hour > 23)
    {
        hour = 23;
    }
    if (minute < 0)
    {
        minute = 0;
    }
    if (minute > 59)
    {
        minute = 59;
    }
    if (hour < 10)
    {
        at = append_text(at, limit, "0");
    }
    at = append_uint(at, limit, static_cast<unsigned long long>(hour));
    at = append_text(at, limit, ":");
    if (minute < 10)
    {
        at = append_text(at, limit, "0");
    }
    append_uint(at, limit, static_cast<unsigned long long>(minute));
}

void world_row_label(int row, char *out, int capacity)
{
    if (!out || capacity <= 0)
    {
        return;
    }
    if (row == 0)
    {
        copy_text(out, capacity, "SET HEALTH TO MAX");
    }
    else if (row == 1)
    {
        copy_text(out, capacity, "FILL ARMOUR");
    }
    else if (row >= 2 && row < 2 + kWorldPresetCount)
    {
        copy_text(out, capacity, kWorldPresets[row - 2].label);
    }
    else if (row == 7)
    {
        char *at = out;
        char *limit = out + capacity;
        at = append_text(at, limit, "CUSTOM HOUR: ");
        if (g.world_custom_hour < 10)
        {
            at = append_text(at, limit, "0");
        }
        at = append_uint(at, limit, static_cast<unsigned long long>(g.world_custom_hour));
        append_text(at, limit, ":00");
    }
    else if (row == 8)
    {
        char hm[16];
        format_hhmm(hm, sizeof hm, g.world_custom_hour, g.world_custom_minute);
        char *at = out;
        char *limit = out + capacity;
        at = append_text(at, limit, "CUSTOM MINUTE: ");
        append_text(at, limit, hm);
    }
    else
    {
        copy_text(out, capacity, "SET CUSTOM TIME");
    }
}

void world_row_description(int row, char *out, int capacity)
{
    if (!out || capacity <= 0)
    {
        return;
    }
    if (row == 0)
    {
        copy_text(out, capacity, "SET HEALTH TO 250 (MAX).");
    }
    else if (row == 1)
    {
        copy_text(out, capacity, "FILL EVERY OUTFIT ARMOUR PART TO FULL.");
    }
    else if (row >= 2 && row < 2 + kWorldPresetCount)
    {
        copy_text(out, capacity, kWorldPresets[row - 2].description);
    }
    else if (row == 7)
    {
        copy_text(out, capacity, "X CYCLES THE CUSTOM HOUR 0-23.");
    }
    else if (row == 8)
    {
        copy_text(out, capacity, "X CYCLES THE CUSTOM MINUTE IN 5-MINUTE STEPS.");
    }
    else
    {
        char hm[16];
        format_hhmm(hm, sizeof hm, g.world_custom_hour, g.world_custom_minute);
        char *at = out;
        char *limit = out + capacity;
        at = append_text(at, limit, "APPLY THE CUSTOM TIME ");
        at = append_text(at, limit, hm);
        append_text(at, limit, ". DATE UNCHANGED.");
    }
}

bool world_edit_ready()
{
    if (!g.g6_file[0])
    {
        set_result(false, "OPEN THE GTA VI EDITOR AGAIN.");
        set_status("The backend did not report a selected save file.");
        return false;
    }
    if (!g.world_ok)
    {
        set_result(false, "WORLD DATA NOT AVAILABLE FROM THE BACKEND.");
        set_status("Press Square to refresh. World edits need the gta6.2 backend and readable world data.");
        return false;
    }
    return true;
}

void world_open_confirm(const char *title, const char *summary, const char *world_body)
{
    char body[600];
    char *at = body;
    char *limit = body + sizeof body;
    at = append_text(at, limit, "{\"confirm\":true,\"file\":\"");
    at = append_text(at, limit, g.g6_file);
    at = append_text(at, limit, "\",\"edits\":{\"world\":");
    at = append_text(at, limit, world_body);
    append_text(at, limit, "}}");
    open_confirm(Screen::GtaWorld, title, summary, body);
}

void confirm_world_health()
{
    if (!world_edit_ready())
    {
        return;
    }
    world_open_confirm("SET HEALTH", "SET HEALTH TO 250 (MAX)", "{\"health\":250}");
}

void confirm_world_armour()
{
    if (!world_edit_ready())
    {
        return;
    }
    world_open_confirm("FILL ARMOUR", "FILL EVERY OUTFIT ARMOUR PART TO FULL", "{\"armour\":\"full\"}");
}

void confirm_world_time(int hour, int minute)
{
    if (!world_edit_ready())
    {
        return;
    }
    if (hour < 0 || hour > 23 || minute < 0 || minute > 59)
    {
        set_result(false, "TIME OUT OF RANGE. PRESS SQUARE TO REFRESH.");
        return;
    }
    char world_body[96];
    char *wb = world_body;
    char *wbl = world_body + sizeof world_body;
    wb = append_text(wb, wbl, "{\"time\":{\"hour\":");
    wb = append_uint(wb, wbl, static_cast<unsigned long long>(hour));
    wb = append_text(wb, wbl, ",\"minute\":");
    wb = append_uint(wb, wbl, static_cast<unsigned long long>(minute));
    append_text(wb, wbl, "}}");
    char hm[16];
    format_hhmm(hm, sizeof hm, hour, minute);
    char summary[120];
    char *sa = summary;
    char *sml = summary + sizeof summary;
    sa = append_text(sa, sml, "SET TIME OF DAY TO ");
    sa = append_text(sa, sml, hm);
    append_text(sa, sml, " (DATE UNCHANGED)");
    world_open_confirm("SET TIME OF DAY", summary, world_body);
}

void handle_world_row(int row)
{
    if (row == 0)
    {
        confirm_world_health();
    }
    else if (row == 1)
    {
        confirm_world_armour();
    }
    else if (row >= 2 && row < 2 + kWorldPresetCount)
    {
        confirm_world_time(kWorldPresets[row - 2].hour, kWorldPresets[row - 2].minute);
    }
    else if (row == 7)
    {
        g.world_custom_hour = (g.world_custom_hour + 1) % 24;
        char hm[16];
        format_hhmm(hm, sizeof hm, g.world_custom_hour, g.world_custom_minute);
        char message[64];
        char *at = message;
        char *limit = message + sizeof message;
        at = append_text(at, limit, "CUSTOM TIME ");
        at = append_text(at, limit, hm);
        append_text(at, limit, ". PRESS X ON SET CUSTOM TIME TO APPLY.");
        set_result(true, message);
        set_status(message);
    }
    else if (row == 8)
    {
        g.world_custom_minute = (g.world_custom_minute + 5) % 60;
        char hm[16];
        format_hhmm(hm, sizeof hm, g.world_custom_hour, g.world_custom_minute);
        char message[64];
        char *at = message;
        char *limit = message + sizeof message;
        at = append_text(at, limit, "CUSTOM TIME ");
        at = append_text(at, limit, hm);
        append_text(at, limit, ". PRESS X ON SET CUSTOM TIME TO APPLY.");
        set_result(true, message);
        set_status(message);
    }
    else
    {
        confirm_world_time(g.world_custom_hour, g.world_custom_minute);
    }
}

void confirm_restore()
{
    if (g.snap_selected <= 0)
    {
        return;
    }
    const int index = g.snap_selected - 1;
    if (index < 0 || index >= g.snapshot_count)
    {
        set_result(false, "SELECTED BACKUP IS GONE. PRESS SQUARE TO REFRESH.");
        return;
    }
    const SnapshotItem &snap = g.snapshots[index];
    if (!snap.id[0])
    {
        set_result(false, "SELECTED BACKUP HAS NO ID.");
        return;
    }
    if (!g.g6_file[0] && g.mounted && selected_is_mounted())
    {
        fetch_inspect();
    }
    const char *file = snap.file[0] ? snap.file : g.g6_file;
    char body[400];
    char *at = body;
    char *limit = body + sizeof body;
    at = append_text(at, limit, "{\"confirm\":true,\"id\":\"");
    at = append_text(at, limit, snap.id);
    at = append_text(at, limit, "\"");
    if (file[0])
    {
        at = append_text(at, limit, ",\"file\":\"");
        at = append_text(at, limit, file);
        at = append_text(at, limit, "\"");
    }
    append_text(at, limit, "}");

    char summary[220];
    char *summary_at = summary;
    char *summary_limit = summary + sizeof summary;
    summary_at = append_text(summary_at, summary_limit, "RESTORE ");
    summary_at = append_text(summary_at, summary_limit, snap.label[0] ? snap.label : "BACKUP");
    summary_at = append_text(summary_at, summary_limit, "  (");
    summary_at = append_text(summary_at, summary_limit, snap.id);
    summary_at = append_text(summary_at, summary_limit, ")  FILE ");
    summary_at = append_text(summary_at, summary_limit, file[0] ? file : "AUTO");
    open_restore_confirm(Screen::GtaBackups, "RESTORE BACKUP", summary, body);
}

void apply_restore_confirm()
{
    const Screen return_to = g.confirm_return;
    int status = -1;
    const int length = http_request("POST", "/api/gta6/restore", g.confirm_body, g_http_buffer, kMaxBody,
                                    &status, 25000);
    bool ok = false;
    char message[200];
    message[0] = '\0';
    if (length < 0)
    {
        copy_text(message, sizeof message, "BACKEND OFFLINE. RESTORE NOT DONE.");
    }
    else if (status == 404)
    {
        copy_text(message, sizeof message,
                  "RESTORE ENDPOINT NOT INSTALLED (404). RESTORE NOT DONE.");
    }
    else if (status != 200)
    {
        copy_text(message, sizeof message, "RESTORE FAILED. NOTHING WAS WRITTEN.");
    }
    else
    {
        const char *limit = g_http_buffer + length;
        ok = read_bool(g_http_buffer, limit, "\"ok\":") &&
             read_bool(g_http_buffer, limit, "\"restored\":");
        if (ok)
        {
            char restored_file[48] = {0};
            char previous[64] = {0};
            if (!read_string(g_http_buffer, limit, "\"file\":", restored_file, sizeof restored_file))
            {
                restored_file[0] = '\0';
            }
            if (!read_string(g_http_buffer, limit, "\"previous_snapshot\":", previous, sizeof previous))
            {
                previous[0] = '\0';
            }
            char *at = message;
            char *msg_limit = message + sizeof message;
            at = append_text(at, msg_limit, "RESTORE OK");
            if (restored_file[0])
            {
                at = append_text(at, msg_limit, ": ");
                at = append_text(at, msg_limit, restored_file);
            }
            if (previous[0])
            {
                at = append_text(at, msg_limit, ". PREVIOUS STATE SAVED AS ");
                at = append_text(at, msg_limit, previous);
            }
            else
            {
                at = append_text(at, msg_limit, ".");
            }
        }
        else if (!read_string(g_http_buffer, limit, "\"error\":", message, sizeof message))
        {
            copy_text(message, sizeof message, "RESTORE FAILED. NOTHING WAS WRITTEN.");
        }
    }
    g.screen = return_to;
    if (ok)
    {
        set_result(true, message);
        set_status("Backup restored. Unmount to re-encrypt the save.");
        if (g.mounted && selected_is_mounted())
        {
            fetch_inspect();
        }
        fetch_snapshots();
    }
    else
    {
        set_result(false, message);
        set_status("Restore not completed. The save was not replaced.");
    }
}

void apply_confirm()
{
    if (g.confirm_kind == ConfirmKind::Restore)
    {
        apply_restore_confirm();
        return;
    }
    const Screen return_to = g.confirm_return;
    int status = -1;
    const int length = http_request("POST", "/api/gta6/apply", g.confirm_body, g_http_buffer, kMaxBody,
                                    &status, 25000);
    bool ok = false;
    char message[200];
    message[0] = '\0';
    if (length < 0)
    {
        copy_text(message, sizeof message, "BACKEND OFFLINE. EDIT NOT APPLIED.");
    }
    else if (status == 404)
    {
        copy_text(message, sizeof message, "GTA VI BACKEND NOT INSTALLED (404). EDIT NOT APPLIED.");
    }
    else if (status != 200)
    {
        copy_text(message, sizeof message, "EDIT FAILED. NOTHING WAS WRITTEN.");
    }
    else
    {
        const char *limit = g_http_buffer + length;
        ok = read_bool(g_http_buffer, limit, "\"ok\":");
        if (ok)
        {
            const bool no_change = read_bool(g_http_buffer, limit, "\"no_change\":");
            char snapshot[64] = {0};
            if (!read_string(g_http_buffer, limit, "\"snapshot\":", snapshot, sizeof snapshot))
            {
                snapshot[0] = '\0';
            }
            if (no_change)
            {
                copy_text(message, sizeof message, "NO CHANGE NEEDED. SAVE ALREADY HAS THESE VALUES.");
            }
            else if (snapshot[0])
            {
                char *msg_at = message;
                char *msg_limit = message + sizeof message;
                msg_at = append_text(msg_at, msg_limit, "EDIT APPLIED. BACKUP: ");
                append_text(msg_at, msg_limit, snapshot);
            }
            else if (!read_string(g_http_buffer, limit, "\"message\":", message, sizeof message))
            {
                copy_text(message, sizeof message, "EDIT APPLIED.");
            }
        }
        else if (!read_string(g_http_buffer, limit, "\"error\":", message, sizeof message))
        {
            copy_text(message, sizeof message, "EDIT FAILED. NOTHING WAS WRITTEN.");
        }
    }
    g.screen = return_to;
    if (ok)
    {
        set_result(true, message);
        set_status("Edit applied. Unmount to re-encrypt the save.");
        if (return_to == Screen::GtaCheats)
        {
            for (int index = 0; index < kCheatCount; ++index)
            {
                g.cheat_pending[index] = false;
            }
            g.story_pending = false;
        }
        if (g.mounted && g.gta_backend_ok)
        {
            fetch_inspect();
        }
    }
    else
    {
        set_result(false, message);
        set_status("Edit not applied.");
    }
}

// ---------------------------------------------------------------------------
// Status endpoint on port 8086 (verification and debugging)
// ---------------------------------------------------------------------------

int g_status_socket = -1;

const char *screen_name()
{
    switch (g.screen)
    {
    case Screen::Games:
        return "games";
    case Screen::Saves:
        return "saves";
    case Screen::Actions:
        return "actions";
    case Screen::Files:
        return "files";
    case Screen::GtaMenu:
        return "gta6";
    case Screen::GtaCheats:
        return "gta6-cheats";
    case Screen::GtaMoney:
        return "gta6-money";
    case Screen::GtaAmmo:
        return "gta6-ammo";
    case Screen::GtaStats:
        return "gta6-stats";
    case Screen::GtaWorld:
        return "gta6-world";
    case Screen::GtaBackups:
        return "gta6-backups";
    case Screen::Confirm:
        return "confirm";
    default:
        return "help";
    }
}

void status_start()
{
    g_status_socket = open_socket(kStatusPort, true);
    if (g_status_socket >= 0)
    {
        set_nonblocking(g_status_socket);
        log_text("save-editor: status listener on 8086\n");
    }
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
        // Never block the input/render loop on a client that connects without
        // sending a request: read once from a non-blocking socket and answer.
        set_nonblocking(client);
        char request[256];
        (void)sceNetRecv(client, request, sizeof request - 1, 0);

        char response[1024];
        char *limit = response + sizeof response;
        char *at = response;
        at = append_text(at, limit,
                         "{\"ok\":true,\"app\":\"save-editor\",\"native\":true,\"title_id\":\"PPSA99801\",\"frames\":");
        at = append_uint(at, limit, g.frames);
        at = append_text(at, limit, ",\"backend\":");
        at = append_text(at, limit, g.backend_online ? "true" : "false");
        at = append_text(at, limit, ",\"mounted\":");
        at = append_text(at, limit, g.mounted ? "true" : "false");
        at = append_text(at, limit, ",\"saves\":");
        at = append_uint(at, limit, static_cast<unsigned long long>(g.save_count));
        at = append_text(at, limit, ",\"games\":");
        at = append_uint(at, limit, static_cast<unsigned long long>(g.game_count));
        at = append_text(at, limit, ",\"files\":");
        at = append_uint(at, limit, static_cast<unsigned long long>(g.file_count));
        at = append_text(at, limit, ",\"gta6_backend\":");
        at = append_text(at, limit, g.gta_backend_ok ? "true" : "false");
        at = append_text(at, limit, ",\"world_ok\":");
        at = append_text(at, limit, g.world_ok ? "true" : "false");
        at = append_text(at, limit, ",\"snapshots\":");
        at = append_uint(at, limit, static_cast<unsigned long long>(g.snapshot_count));
        at = append_text(at, limit, ",\"snapshots_ok\":");
        at = append_text(at, limit, g.snapshots_ok ? "true" : "false");
        at = append_text(at, limit, ",\"screen\":\"");
        at = append_text(at, limit, screen_name());
        at = append_text(at, limit, "\",\"pad_handle\":");
        at = append_int(at, limit, g_pad);
        at = append_text(at, limit, ",\"pad_user\":");
        at = append_int(at, limit, g_pad_user);
        at = append_text(at, limit, ",\"pad_user_rc\":");
        at = append_int(at, limit, g_pad_user_rc);
        at = append_text(at, limit, ",\"pad_open_rc\":");
        at = append_int(at, limit, g_pad_open_rc);
        at = append_text(at, limit, ",\"pad_read_rc\":");
        at = append_int(at, limit, g_pad_read_rc);
        at = append_text(at, limit, ",\"pad_connected\":");
        at = append_text(at, limit, g_pad_connected ? "true" : "false");
        at = append_text(at, limit, ",\"pad_buttons\":");
        at = append_uint(at, limit, static_cast<unsigned long long>(g_pad_raw_buttons));
        at = append_text(at, limit, ",\"pad_pressed\":");
        at = append_uint(at, limit, static_cast<unsigned long long>(g_pad_last_pressed));
        at = append_text(at, limit, ",\"pad_attempts\":");
        at = append_uint(at, limit, static_cast<unsigned long long>(g_pad_open_attempts));
        at = append_text(at, limit, ",\"pad_reads\":");
        at = append_uint(at, limit, static_cast<unsigned long long>(g_pad_read_calls));
        at = append_text(at, limit, ",\"pad_read_failures\":");
        at = append_uint(at, limit, static_cast<unsigned long long>(g_pad_read_failures));
        at = append_text(at, limit, ",\"pad_init_rc\":");
        at = append_int(at, limit, g_pad_init_rc);
        at = append_text(at, limit, ",\"user_init_rc\":");
        at = append_int(at, limit, g_user_init_rc);
        at = append_text(at, limit, "\"}\n");
        const int body_length = static_cast<int>(at - response);

        char header[192];
        char *h = header;
        char *header_limit = header + sizeof header;
        h = append_text(h, header_limit,
                        "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: ");
        h = append_uint(h, header_limit, static_cast<unsigned long long>(body_length));
        h = append_text(h, header_limit, "\r\nConnection: close\r\n\r\n");
        send_all(client, header, static_cast<int>(h - header));
        send_all(client, response, body_length);
        sceNetSocketClose(client);
    }
}

// ---------------------------------------------------------------------------
// Controller input
// ---------------------------------------------------------------------------

unsigned g_last_buttons = 0;
unsigned g_repeat_dir = 0;
unsigned g_repeat_ticks = 0;

void handle_pressed(unsigned pressed)
{
    if (pressed & (kPadTriangle | kPadOptions))
    {
        if (g.screen == Screen::Help)
        {
            leave_help();
            set_status("Select with the D-pad and press X.");
        }
        else if (g.screen != Screen::Confirm)
        {
            open_help();
        }
        return;
    }

    if (g.screen == Screen::Help)
    {
        if (pressed & kPadCircle)
        {
            leave_help();
            set_status("Select with the D-pad and press X.");
        }
        if (pressed & kPadSquare)
        {
            refresh_status();
            const bool ok = refresh_saves();
            set_result(ok, ok ? "STATUS AND SAVE LIST REFRESHED." : "BACKEND OFFLINE. START SAVEMGR IN PLDMGR.");
            set_status(ok ? "Refreshed." : "Backend offline.");
        }
        return;
    }

    if (g.screen == Screen::Confirm)
    {
        if (pressed & kPadCross)
        {
            apply_confirm();
        }
        else if (pressed & kPadCircle)
        {
            cancel_confirm();
        }
        return;
    }

    switch (g.screen)
    {
    case Screen::Games:
        if (pressed & kPadUp)
        {
            move_selection(-1, g.game_count, &g.game_selected);
        }
        if (pressed & kPadDown)
        {
            move_selection(1, g.game_count, &g.game_selected);
        }
        if (pressed & kPadL1)
        {
            move_selection(-5, g.game_count, &g.game_selected);
        }
        if (pressed & kPadR1)
        {
            move_selection(5, g.game_count, &g.game_selected);
        }
        clamp_scroll(g.game_selected, &g.game_scroll, kGameRows);
        if (pressed & kPadCross)
        {
            if (g.game_count > 0)
            {
                g.screen = Screen::Saves;
                g.save_selected = 0;
                g.save_scroll = 0;
                refresh_status();
                set_status("Select a save and press X.");
            }
            else
            {
                set_status("No games to open. Press Square to refresh.");
            }
        }
        if (pressed & kPadSquare)
        {
            refresh_status();
            const bool ok = refresh_saves();
            set_result(ok, ok ? "SAVE LIST REFRESHED." : "BACKEND OFFLINE. START SAVEMGR IN PLDMGR.");
            set_status(ok ? "Save list refreshed." : "Backend offline.");
        }
        if (pressed & kPadCircle)
        {
            open_help();
        }
        break;

    case Screen::Saves:
    {
        GameGroup *group = selected_game();
        const int count = group ? group->count : 0;
        if (pressed & kPadUp)
        {
            move_selection(-1, count, &g.save_selected);
        }
        if (pressed & kPadDown)
        {
            move_selection(1, count, &g.save_selected);
        }
        if (pressed & kPadL1)
        {
            move_selection(-5, count, &g.save_selected);
        }
        if (pressed & kPadR1)
        {
            move_selection(5, count, &g.save_selected);
        }
        clamp_scroll(g.save_selected, &g.save_scroll, kSaveRows);
        if (pressed & kPadCross)
        {
            if (count > 0)
            {
                g.screen = Screen::Actions;
                g.action_selected = 0;
                refresh_status();
                set_status("Choose an action and press X.");
            }
            else
            {
                set_status("This game has no saves.");
            }
        }
        if (pressed & kPadSquare)
        {
            refresh_status();
            const bool ok = refresh_saves();
            set_result(ok, ok ? "SAVE LIST REFRESHED." : "BACKEND OFFLINE. START SAVEMGR IN PLDMGR.");
            set_status(ok ? "Save list refreshed." : "Backend offline.");
        }
        if (pressed & kPadCircle)
        {
            g.screen = Screen::Games;
            refresh_status();
            set_status("Select a game and press X.");
        }
        break;
    }

    case Screen::Actions:
        if (pressed & kPadUp)
        {
            move_selection(-1, 6, &g.action_selected);
        }
        if (pressed & kPadDown)
        {
            move_selection(1, 6, &g.action_selected);
        }
        if (pressed & kPadCross)
        {
            run_action(g.action_selected);
        }
        if (pressed & kPadSquare)
        {
            action_refresh();
        }
        if (pressed & kPadCircle)
        {
            g.screen = Screen::Saves;
            set_status("Select a save and press X.");
        }
        break;

    case Screen::Files:
        if (g.file_count > 0)
        {
            if (pressed & kPadUp)
            {
                move_selection(-1, g.file_count, &g.file_selected);
            }
            if (pressed & kPadDown)
            {
                move_selection(1, g.file_count, &g.file_selected);
            }
            if (pressed & kPadL1)
            {
                move_selection(-8, g.file_count, &g.file_selected);
            }
            if (pressed & kPadR1)
            {
                move_selection(8, g.file_count, &g.file_selected);
            }
            clamp_scroll(g.file_selected, &g.file_scroll, kFileRows);
            if (pressed & kPadCross)
            {
                const FileItem &file = g.files[g.file_selected];
                char message[240];
                char *at = message;
                char *limit = message + sizeof message;
                char size[32];
                format_size(size, sizeof size, file.size);
                at = append_text(at, limit, file.dir ? "DIRECTORY " : "FILE ");
                at = append_text(at, limit, file.name);
                at = append_text(at, limit, "  /  ");
                at = append_text(at, limit, file.dir ? "-" : size);
                set_status(message);
            }
        }
        if (pressed & kPadSquare)
        {
            if (fetch_files())
            {
                set_result(true, "FILE LIST REFRESHED.");
                set_status("File list refreshed.");
            }
            else
            {
                set_result(false, "COULD NOT LIST FILES. BACKEND OFFLINE?");
            }
        }
        if (pressed & kPadCircle)
        {
            g.screen = Screen::Actions;
            set_status("Choose an action and press X.");
        }
        break;

    case Screen::GtaMenu:
        if (pressed & kPadUp)
        {
            move_selection(-1, kGtaMenuRows, &g.gta_selected);
        }
        if (pressed & kPadDown)
        {
            move_selection(1, kGtaMenuRows, &g.gta_selected);
        }
        if (pressed & kPadCross)
        {
            open_gta_sub(g.gta_selected);
        }
        if (pressed & kPadSquare)
        {
            refresh_status();
            fetch_inspect();
            set_result(g.gta_backend_ok, g.gta_backend_ok ? "GTA VI BACKEND READY." : g.gta_error);
            set_status(g.gta_backend_ok ? "GTA VI backend refreshed." : "GTA VI backend unavailable.");
        }
        if (pressed & kPadCircle)
        {
            g.screen = Screen::Actions;
            set_status("Choose an action and press X.");
        }
        break;

    case Screen::GtaBackups:
    {
        const int rows = 1 + g.snapshot_count;
        if (pressed & kPadUp)
        {
            move_selection(-1, rows, &g.snap_selected);
        }
        if (pressed & kPadDown)
        {
            move_selection(1, rows, &g.snap_selected);
        }
        if (pressed & kPadL1)
        {
            move_selection(-kSnapRows, rows, &g.snap_selected);
        }
        if (pressed & kPadR1)
        {
            move_selection(kSnapRows, rows, &g.snap_selected);
        }
        clamp_scroll(g.snap_selected, &g.snap_scroll, kSnapRows);
        if (pressed & kPadCross)
        {
            if (g.snap_selected == 0)
            {
                create_backup_from_screen();
            }
            else
            {
                confirm_restore();
            }
        }
        if (pressed & kPadSquare)
        {
            refresh_status();
            if (g.mounted && selected_is_mounted() && !g.g6_file[0])
            {
                fetch_inspect();
            }
            const bool ok = fetch_snapshots();
            set_result(ok, ok ? "BACKUP LIST REFRESHED." : g.snap_error);
            set_status(ok ? "Backup list refreshed." : "Backup list unavailable.");
        }
        if (pressed & kPadCircle)
        {
            g.screen = Screen::GtaMenu;
            g.gta_selected = 5;
            set_status("Choose a GTA VI tool and press X.");
        }
        break;
    }

    case Screen::GtaCheats:
    {
        const int rows = 2 + kCheatCount;
        if (pressed & kPadUp)
        {
            move_selection(-1, rows, &g.cheat_selected);
        }
        if (pressed & kPadDown)
        {
            move_selection(1, rows, &g.cheat_selected);
        }
        if (pressed & kPadL1)
        {
            move_selection(-10, rows, &g.cheat_selected);
        }
        if (pressed & kPadR1)
        {
            move_selection(10, rows, &g.cheat_selected);
        }
        clamp_scroll(g.cheat_selected, &g.cheat_scroll, kCheatRows);
        if (pressed & kPadCross)
        {
            if (g.cheat_selected == 0)
            {
                bool all_pending = true;
                for (int index = 0; index < kCheatCount; ++index)
                {
                    if (!g.cheat_pending[index])
                    {
                        all_pending = false;
                        break;
                    }
                }
                for (int index = 0; index < kCheatCount; ++index)
                {
                    g.cheat_pending[index] = !all_pending;
                }
            }
            else if (g.cheat_selected == 1)
            {
                g.story_pending = !g.story_pending;
            }
            else
            {
                const int index = g.cheat_selected - 2;
                if (index >= 0 && index < kCheatCount)
                {
                    g.cheat_pending[index] = !g.cheat_pending[index];
                }
            }
        }
        if (pressed & kPadSquare)
        {
            confirm_cheats();
        }
        if (pressed & kPadCircle)
        {
            g.screen = Screen::GtaMenu;
            g.gta_selected = 0;
            set_status("Choose a GTA VI tool and press X.");
        }
        break;
    }

    case Screen::GtaMoney:
    {
        const int rows = money_row_count();
        if (rows > 0)
        {
            if (pressed & kPadUp)
            {
                move_selection(-1, rows, &g.money_selected);
            }
            if (pressed & kPadDown)
            {
                move_selection(1, rows, &g.money_selected);
            }
            if (pressed & kPadL1)
            {
                move_selection(-kMoneyRows, rows, &g.money_selected);
            }
            if (pressed & kPadR1)
            {
                move_selection(kMoneyRows, rows, &g.money_selected);
            }
            clamp_scroll(g.money_selected, &g.money_scroll, kMoneyRows);
        }
        if (pressed & kPadCross)
        {
            confirm_money();
        }
        if (pressed & kPadCircle)
        {
            g.screen = Screen::GtaMenu;
            g.gta_selected = 1;
            set_status("Choose a GTA VI tool and press X.");
        }
        break;
    }

    case Screen::GtaAmmo:
        if (pressed & kPadUp)
        {
            move_selection(-1, kAmmoCount, &g.ammo_selected);
        }
        if (pressed & kPadDown)
        {
            move_selection(1, kAmmoCount, &g.ammo_selected);
        }
        if (pressed & kPadCross)
        {
            confirm_ammo();
        }
        if (pressed & kPadCircle)
        {
            g.screen = Screen::GtaMenu;
            g.gta_selected = 2;
            set_status("Choose a GTA VI tool and press X.");
        }
        break;

    case Screen::GtaStats:
        if (pressed & kPadUp)
        {
            move_selection(-1, kStatRows, &g.stat_selected);
        }
        if (pressed & kPadDown)
        {
            move_selection(1, kStatRows, &g.stat_selected);
        }
        if (pressed & kPadCross)
        {
            confirm_stats();
        }
        if (pressed & kPadCircle)
        {
            g.screen = Screen::GtaMenu;
            g.gta_selected = 3;
            set_status("Choose a GTA VI tool and press X.");
        }
        break;

    case Screen::GtaWorld:
        if (pressed & kPadUp)
        {
            move_selection(-1, kWorldRows, &g.world_selected);
        }
        if (pressed & kPadDown)
        {
            move_selection(1, kWorldRows, &g.world_selected);
        }
        if (pressed & kPadL1)
        {
            move_selection(-5, kWorldRows, &g.world_selected);
        }
        if (pressed & kPadR1)
        {
            move_selection(5, kWorldRows, &g.world_selected);
        }
        if (pressed & kPadCross)
        {
            handle_world_row(g.world_selected);
        }
        if (pressed & kPadSquare)
        {
            refresh_status();
            const bool ok = fetch_inspect();
            if (ok && g.world_ok)
            {
                set_result(true, "WORLD DATA REFRESHED.");
            }
            else if (ok)
            {
                set_result(false, "WORLD DATA NOT AVAILABLE FROM THE BACKEND.");
            }
            else
            {
                set_result(false, g.gta_error);
            }
            set_status(ok ? "GTA VI backend refreshed." : "GTA VI backend unavailable.");
        }
        if (pressed & kPadCircle)
        {
            g.screen = Screen::GtaMenu;
            g.gta_selected = 4;
            set_status("Choose a GTA VI tool and press X.");
        }
        break;

    default:
        break;
    }
}

bool open_pad_for_user(int user)
{
    ++g_pad_open_attempts;
    g_pad_user = user;
    g_pad_open_rc = scePadOpen(user, 0, 0, nullptr);
    if (g_pad_open_rc < 0)
    {
        return false;
    }
    g_pad = g_pad_open_rc;
    g_pad_consecutive_failures = 0;
    log_text("save-editor: pad opened\n");
    return true;
}

bool ensure_pad_open()
{
    if (g_pad >= 0)
    {
        return true;
    }

    int user = -1;
    g_pad_user_rc = sceUserServiceGetInitialUser(&user);
    if (g_pad_user_rc != 0 || user < 0)
    {
        user = -1;
    }
    if (user >= 0 && open_pad_for_user(user))
    {
        return true;
    }

    // Fall back to the foreground user, then to local user 1 on a console
    // where the user service lookup failed before it was ready.
    int foreground = -1;
    if (sceUserServiceGetForegroundUser(&foreground) == 0 && foreground >= 0 &&
        foreground != user && open_pad_for_user(foreground))
    {
        return true;
    }
    if (user != 1 && foreground != 1 && open_pad_for_user(1))
    {
        return true;
    }
    return false;
}

void pad_tick()
{
    if (g_pad < 0)
    {
        // Try at once, then about once per second instead of every frame.
        if (g_pad_open_attempts != 0 && (g.frames % 60) != 0)
        {
            return;
        }
        if (!ensure_pad_open())
        {
            g_pad_connected = false;
            g_pad_raw_buttons = 0;
            g_last_buttons = 0;
            g_repeat_dir = 0;
            g_repeat_ticks = 0;
            return;
        }
    }

    PadData data{};
    const int read_rc = scePadReadState(g_pad, &data);
    g_pad_read_rc = read_rc;
    ++g_pad_read_calls;
    if (read_rc != 0 || !data.connected)
    {
        if (read_rc != 0)
        {
            ++g_pad_read_failures;
            ++g_pad_consecutive_failures;
            // After about 5 seconds of read errors, close the handle and
            // let the normal retry path open the pad again.
            if (g_pad_consecutive_failures >= 300)
            {
                (void)scePadClose(g_pad);
                g_pad = -1;
                g_pad_consecutive_failures = 0;
            }
        }
        else
        {
            g_pad_consecutive_failures = 0;
        }
        g_pad_connected = false;
        g_pad_raw_buttons = 0;
        g_last_buttons = 0;
        g_repeat_dir = 0;
        g_repeat_ticks = 0;
        return;
    }

    g_pad_consecutive_failures = 0;
    g_pad_connected = true;
    const unsigned buttons = data.buttons;
    g_pad_raw_buttons = buttons;
    const unsigned direction = buttons & (kPadUp | kPadDown);
    unsigned pressed = buttons & ~g_last_buttons;
    if (direction && direction == g_repeat_dir && g_repeat_ticks >= 26 &&
        ((g_repeat_ticks - 26) % 6) == 0)
    {
        pressed |= direction;
    }
    if (direction)
    {
        if (direction != g_repeat_dir)
        {
            g_repeat_dir = direction;
            g_repeat_ticks = 0;
        }
        else
        {
            ++g_repeat_ticks;
        }
    }
    else
    {
        g_repeat_dir = 0;
        g_repeat_ticks = 0;
    }
    g_last_buttons = buttons;
    if (pressed)
    {
        g_pad_last_pressed = pressed;
        handle_pressed(pressed);
    }
}

void tick()
{
    ++g.frames;
    status_poll();
    pad_tick();

    if (g.frames % 1200 == 0 && g.screen != Screen::Confirm && g.screen != Screen::Help)
    {
        // Short timeout so a slow or hung backend cannot freeze the UI for long.
        refresh_status(700);
    }
}

// ---------------------------------------------------------------------------
// Drawing helpers and common chrome
// ---------------------------------------------------------------------------

const std::uint32_t kBackground = vault::rgb(10, 14, 24);
const std::uint32_t kPanel = vault::rgb(21, 28, 43);
const std::uint32_t kPanelRaised = vault::rgb(32, 41, 60);
const std::uint32_t kLine = vault::rgb(52, 64, 88);
const std::uint32_t kAccent = vault::rgb(232, 180, 90);
const std::uint32_t kTeal = vault::rgb(92, 200, 190);
const std::uint32_t kText = vault::rgb(233, 237, 245);
const std::uint32_t kDim = vault::rgb(132, 145, 168);
const std::uint32_t kGreen = vault::rgb(112, 200, 142);
const std::uint32_t kRed = vault::rgb(224, 104, 104);
const std::uint32_t kBlack = vault::rgb(8, 10, 16);

int text_width(const char *text, int scale)
{
    return static_cast<int>(text_length(text)) * 6 * scale;
}

void draw_right(const vault::Canvas &canvas, int right, int y, const char *text, int scale,
                std::uint32_t color)
{
    canvas.text(right - text_width(text, scale), y, text, scale, color);
}

void draw_centered(const vault::Canvas &canvas, int center, int y, const char *text, int scale,
                   std::uint32_t color)
{
    canvas.text(center - text_width(text, scale) / 2, y, text, scale, color);
}

void draw_truncated(const vault::Canvas &canvas, int x, int y, const char *text, int scale,
                    std::uint32_t color, int max_characters)
{
    char buffer[128];
    int limit = max_characters;
    if (limit > 120)
    {
        limit = 120;
    }
    if (limit < 2)
    {
        limit = 2;
    }
    const int length = static_cast<int>(text_length(text));
    if (length <= limit)
    {
        canvas.text(x, y, text, scale, color);
        return;
    }
    for (int index = 0; index < limit - 2; ++index)
    {
        buffer[index] = text[index];
    }
    buffer[limit - 2] = '.';
    buffer[limit - 1] = '.';
    buffer[limit] = '\0';
    canvas.text(x, y, buffer, scale, color);
}

void draw_right_truncated(const vault::Canvas &canvas, int right, int y, const char *text,
                          int scale, std::uint32_t color, int max_characters)
{
    char buffer[128];
    int limit = max_characters;
    if (limit > 120)
    {
        limit = 120;
    }
    if (limit < 2)
    {
        limit = 2;
    }
    const int length = static_cast<int>(text_length(text));
    if (length > limit)
    {
        for (int index = 0; index < limit - 2; ++index)
        {
            buffer[index] = text[index];
        }
        buffer[limit - 2] = '.';
        buffer[limit - 1] = '.';
        buffer[limit] = '\0';
    }
    else
    {
        copy_text(buffer, sizeof buffer, text);
    }
    draw_right(canvas, right, y, buffer, scale, color);
}

void draw_wrapped(const vault::Canvas &canvas, int x, int y, const char *text, int scale,
                  int max_characters, int max_lines, std::uint32_t color)
{
    char line[80];
    int line_length = 0;
    int lines = 0;
    if (max_characters > 74)
    {
        max_characters = 74;
    }
    const char *at = text;
    while (*at && lines < max_lines)
    {
        while (*at == ' ')
        {
            ++at;
        }
        if (!*at)
        {
            break;
        }
        const char *word = at;
        int word_length = 0;
        while (at[word_length] && at[word_length] != ' ')
        {
            ++word_length;
        }
        if (line_length > 0 && line_length + 1 + word_length > max_characters)
        {
            line[line_length] = '\0';
            canvas.text(x, y + lines * (8 * scale), line, scale, color);
            ++lines;
            line_length = 0;
        }
        if (word_length > max_characters)
        {
            word_length = max_characters;
        }
        if (line_length > 0)
        {
            line[line_length++] = ' ';
        }
        for (int index = 0; index < word_length && line_length < max_characters; ++index)
        {
            line[line_length++] = word[index];
        }
        at = word + word_length;
        while (*at == ' ')
        {
            ++at;
        }
    }
    if (line_length > 0 && lines < max_lines)
    {
        line[line_length] = '\0';
        canvas.text(x, y + lines * (8 * scale), line, scale, color);
    }
}

void mounted_basename(char *out, int capacity)
{
    copy_text(out, capacity, g.save_path);
    for (int index = static_cast<int>(text_length(out)) - 1; index >= 0; --index)
    {
        if (out[index] == '/')
        {
            char tail[160];
            copy_text(tail, sizeof tail, out + index + 1);
            copy_text(out, capacity, tail);
            return;
        }
    }
}

void draw_header(const vault::Canvas &canvas)
{
    canvas.rect(0, 0, 1920, 132, kPanel);
    canvas.rect(0, 0, 1920, 6, kAccent);
    canvas.text(56, 26, "SAVE EDITOR", 6, kText);
    canvas.text(60, 96, "NATIVE PS5 APP  /  LOCAL SAVEMGR 127.0.0.1:8082  /  TITLE PPSA99801", 2, kDim);

    if (g.backend_online)
    {
        draw_right(canvas, 1864, 36, "BACKEND ONLINE", 2, kGreen);
    }
    else
    {
        draw_right(canvas, 1864, 36, "BACKEND OFFLINE", 2, kRed);
    }
    if (g.mounted)
    {
        char mounted[160];
        char line[200];
        mounted_basename(mounted, sizeof mounted);
        char *at = line;
        char *limit = line + sizeof line;
        at = append_text(at, limit, "MOUNTED: ");
        append_text(at, limit, mounted);
        draw_right_truncated(canvas, 1864, 72, line, 2, kAccent, 36);
    }
    else
    {
        draw_right(canvas, 1864, 72, "NOT MOUNTED", 2, kDim);
    }
    draw_right(canvas, 1864, 104, "STATUS PORT 8086", 1, kTeal);
}

void draw_footer(const vault::Canvas &canvas)
{
    canvas.rect(0, 1000, 1920, 80, kPanel);
    canvas.rect(0, 1000, 1920, 2, kLine);
    canvas.text(48, 1026, "PPSA99801", 2, kDim);
    draw_centered(canvas, 960, 1028,
                  "UP/DOWN MOVE   X SELECT   O BACK   SQ REFRESH   L1/R1 PAGE   TRI HELP",
                  2, kDim);
    draw_right(canvas, 1872, 1028, "NATIVE / 8086", 2, kTeal);
}

void draw_left_panel(const vault::Canvas &canvas)
{
    canvas.rect(48, 156, 1160, 812, kPanel);
    canvas.rect(48, 156, 1160, 2, kLine);
}

void draw_right_panel(const vault::Canvas &canvas)
{
    canvas.rect(1236, 156, 636, 812, kPanel);
    canvas.rect(1236, 156, 636, 2, kLine);
}

void draw_status_result(const vault::Canvas &canvas)
{
    draw_wrapped(canvas, 1264, 856, g.status, 1, 72, 2, kTeal);
    if (g.result[0])
    {
        draw_wrapped(canvas, 1264, 900, g.result, 1, 72, 2, g.result_ok ? kGreen : kRed);
    }
}

// ---------------------------------------------------------------------------
// Screen: games
// ---------------------------------------------------------------------------

void draw_games(const vault::Canvas &canvas)
{
    draw_left_panel(canvas);
    draw_right_panel(canvas);
    canvas.text(76, 182, "GAMES", 3, kAccent);
    draw_right(canvas, 1180, 190, "SELECT A GAME", 2, kDim);

    if (g.game_count == 0)
    {
        if (!g.backend_online)
        {
            draw_centered(canvas, 638, 452, "BACKEND OFFLINE", 4, kRed);
            draw_centered(canvas, 638, 516, "START GARLIC SAVEMGR IN PLDMGR", 2, kDim);
            draw_centered(canvas, 638, 544, "THEN PRESS SQUARE TO RETRY", 2, kDim);
        }
        else
        {
            draw_centered(canvas, 638, 470, "NO SAVES FOUND", 4, kDim);
            draw_centered(canvas, 638, 534, "PRESS SQUARE TO REFRESH", 2, kDim);
        }
    }
    else
    {
        for (int row = 0; row < kGameRows; ++row)
        {
            const int index = g.game_scroll + row;
            if (index >= g.game_count)
            {
                break;
            }
            const bool selected = index == g.game_selected;
            const int y = 238 + row * 86;
            if (selected)
            {
                canvas.rect(64, y - 8, 1128, 70, kPanelRaised);
                canvas.rect(64, y - 8, 6, 70, kAccent);
            }
            char number[8];
            char *number_limit = number + sizeof number;
            append_uint(number, number_limit, static_cast<unsigned long long>(index + 1));
            canvas.text(88, y + 16, number, 2, selected ? kAccent : kDim);

            char name[128];
            game_display_name(&g.games[index], name, sizeof name);
            draw_truncated(canvas, 140, y + 2, name, 2, kText, 38);

            char meta[96];
            char *at = meta;
            char *limit = meta + sizeof meta;
            at = append_uint(at, limit, static_cast<unsigned long long>(g.games[index].count));
            at = append_text(at, limit, " SAVES  /  ");
            append_text(at, limit, g.games[index].title_id);
            canvas.text(140, y + 32, meta, 1, kDim);

            if (selected)
            {
                draw_right(canvas, 1188, y + 20, "SELECTED", 2, kTeal);
            }
        }
        char count_line[32];
        char *at = count_line;
        char *limit = count_line + sizeof count_line;
        at = append_uint(at, limit, static_cast<unsigned long long>(g.game_count));
        append_text(at, limit, " GAMES");
        draw_right(canvas, 1196, 906, count_line, 1, kDim);
    }

    canvas.text(1264, 182, "SELECTED GAME", 3, kAccent);
    GameGroup *game = selected_game();
    if (game)
    {
        char name[128];
        game_display_name(game, name, sizeof name);
        canvas.text(1264, 232, "", 1, kText);
        draw_wrapped(canvas, 1264, 230, name, 3, 24, 3, kText);

        const int label_x = 1264;
        const int value_x = 1450;
        int y = 342;
        canvas.text(label_x, y, "TITLE ID", 2, kDim);
        canvas.text(value_x, y, game->title_id, 2, kText);
        y += 42;
        canvas.text(label_x, y, "SAVES", 2, kDim);
        char count[16];
        append_uint(count, count + sizeof count, static_cast<unsigned long long>(game->count));
        canvas.text(value_x, y, count, 2, kText);
        y += 42;
        canvas.text(label_x, y, "STATE", 2, kDim);
        canvas.text(value_x, y, g.backend_online ? "READY" : "OFFLINE", 2,
                    g.backend_online ? kGreen : kRed);

        canvas.rect(1264, 486, 580, 2, kLine);
        draw_wrapped(canvas, 1264, 508, "PRESS X TO OPEN THIS GAME'S SAVES.", 2, 40, 3, kTeal);
        draw_wrapped(canvas, 1264, 600,
                     "MOUNT A SAVE TO BROWSE ITS FILES OR OPEN THE GTA VI EDITOR. UNMOUNT TO RE-ENCRYPT.",
                     2, 40, 4, kDim);
    }
    else
    {
        canvas.text(1264, 240, "NO SELECTED GAME", 2, kDim);
    }
    draw_status_result(canvas);
}

// ---------------------------------------------------------------------------
// Screen: saves for the selected game
// ---------------------------------------------------------------------------

void draw_saves(const vault::Canvas &canvas)
{
    draw_left_panel(canvas);
    draw_right_panel(canvas);
    canvas.text(76, 182, "SAVES", 3, kAccent);
    GameGroup *game = selected_game();
    if (game)
    {
        char game_name[128];
        game_display_name(game, game_name, sizeof game_name);
        draw_right_truncated(canvas, 1180, 188, game_name, 2, kTeal, 36);
    }
    const int count = game ? game->count : 0;
    if (count == 0)
    {
        draw_centered(canvas, 638, 480, "NO SAVES IN THIS GAME", 3, kDim);
        draw_centered(canvas, 638, 540, "PRESS CIRCLE TO GO BACK", 2, kDim);
    }
    else
    {
        for (int row = 0; row < kSaveRows; ++row)
        {
            const int index = g.save_scroll + row;
            if (index >= count)
            {
                break;
            }
            const SaveItem &save = g.saves[game->indices[index]];
            const bool selected = index == g.save_selected;
            const bool mounted = is_save_mounted(&save);
            const int y = 240 + row * 72;
            if (selected)
            {
                canvas.rect(64, y - 8, 1128, 62, kPanelRaised);
                canvas.rect(64, y - 8, 6, 62, kAccent);
            }
            char number[8];
            append_uint(number, number + sizeof number, static_cast<unsigned long long>(index + 1));
            canvas.text(88, y + 12, number, 2, selected ? kAccent : kDim);

            char display[96];
            save_display_name(&save, display, sizeof display);
            draw_truncated(canvas, 140, y + 2, display, 2, kText, 42);

            char meta[96];
            char *at = meta;
            char *limit = meta + sizeof meta;
            at = append_text(at, limit, save.type[0] ? save.type : "ps5");
            at = append_text(at, limit, " SAVE");
            if (save.backup)
            {
                at = append_text(at, limit, "  /  BACKUP");
            }
            if (save.usb)
            {
                at = append_text(at, limit, "  /  USB");
            }
            if (mounted)
            {
                at = append_text(at, limit, "  /  MOUNTED");
            }
            canvas.text(140, y + 32, meta, 1, mounted ? kGreen : kDim);

            if (selected)
            {
                draw_right(canvas, 1188, y + 16, "SELECTED", 2, kTeal);
            }
        }
        char count_line[32];
        char *at = count_line;
        char *limit = count_line + sizeof count_line;
        at = append_uint(at, limit, static_cast<unsigned long long>(count));
        append_text(at, limit, " SAVES");
        draw_right(canvas, 1196, 906, count_line, 1, kDim);
    }

    canvas.text(1264, 182, "SELECTED SAVE", 3, kAccent);
    SaveItem *save = selected_save();
    if (save)
    {
        char display[96];
        save_display_name(save, display, sizeof display);
        draw_wrapped(canvas, 1264, 230, display, 3, 24, 3, kText);

        const int label_x = 1264;
        const int value_x = 1460;
        int y = 340;
        char game_name[128];
        if (game)
        {
            game_display_name(game, game_name, sizeof game_name);
        }
        else
        {
            game_name[0] = '\0';
        }
        canvas.text(label_x, y, "GAME", 2, kDim);
        draw_truncated(canvas, value_x, y, game_name, 2, kText, 30);
        y += 40;
        canvas.text(label_x, y, "TITLE ID", 2, kDim);
        canvas.text(value_x, y, save->title_id, 2, kText);
        y += 40;
        canvas.text(label_x, y, "SAVE NAME", 2, kDim);
        draw_truncated(canvas, value_x, y, display, 2, kText, 30);
        y += 40;
        canvas.text(label_x, y, "TYPE", 2, kDim);
        canvas.text(value_x, y, save->type[0] ? save->type : "ps5", 2, kText);
        y += 40;
        canvas.text(label_x, y, "BACKUP", 2, kDim);
        canvas.text(value_x, y, save->backup ? "YES" : "NO", 2, save->backup ? kGreen : kDim);
        y += 40;
        canvas.text(label_x, y, "STATE", 2, kDim);
        const bool mounted = selected_is_mounted();
        canvas.text(value_x, y, mounted ? "MOUNTED" : (g.mounted ? "OTHER MOUNTED" : "NOT MOUNTED"), 2,
                    mounted ? kGreen : (g.mounted ? kRed : kDim));

        draw_wrapped(canvas, 1264, 620, "PRESS X FOR ACTIONS", 2, 40, 2, kTeal);
    }
    draw_status_result(canvas);
}

// ---------------------------------------------------------------------------
// Screen: actions for the selected save
// ---------------------------------------------------------------------------

const char *action_label(int action)
{
    switch (action)
    {
    case 0:
        return g.mounted ? "UNMOUNT SAVE" : "MOUNT SAVE";
    case 1:
        return "BROWSE FILES";
    case 2:
        return "GTA VI EDITOR";
    case 3:
        return "BACKUP RAW";
    case 4:
        return "REFRESH STATUS";
    default:
        return "STATUS / HELP";
    }
}

const char *action_description(int action)
{
    switch (action)
    {
    case 0:
        return g.mounted ? "Unmount the mounted save and re-encrypt it."
                         : "Mount this save so its files can be read or edited.";
    case 1:
        return "List the files in the mounted save. Mount this save first.";
    case 2:
        return "Edit GTA VI story cheats, money, ammo, consumables, stats and world.";
    case 3:
        return "Ask the backend to save a raw backup of this save before edits.";
    case 4:
        return "Reload SaveMgr status and check the mounted save.";
    default:
        return "Show app, backend and safety information.";
    }
}

void draw_actions(const vault::Canvas &canvas)
{
    draw_left_panel(canvas);
    draw_right_panel(canvas);
    canvas.text(76, 182, "ACTIONS", 3, kAccent);
    SaveItem *save = selected_save();
    if (save)
    {
        char display[96];
        save_display_name(save, display, sizeof display);
        draw_truncated(canvas, 76, 216, display, 2, kTeal, 64);
    }

    for (int row = 0; row < 6; ++row)
    {
        const bool selected = row == g.action_selected;
        const int y = 264 + row * 84;
        if (selected)
        {
            canvas.rect(64, y - 8, 1128, 68, kPanelRaised);
            canvas.rect(64, y - 8, 6, 68, kAccent);
        }
        char number[8];
        append_uint(number, number + sizeof number, static_cast<unsigned long long>(row + 1));
        canvas.text(88, y + 10, number, 2, selected ? kAccent : kDim);
        draw_truncated(canvas, 148, y + 4, action_label(row), 3, kText, 30);
        if (selected)
        {
            draw_right(canvas, 1180, y + 12, "SELECTED", 2, kTeal);
        }
    }
    draw_right(canvas, 1196, 906, "X TO RUN", 1, kDim);

    canvas.text(1264, 182, "SELECTED ACTION", 3, kAccent);
    draw_wrapped(canvas, 1264, 230, action_label(g.action_selected), 3, 22, 3, kText);
    draw_wrapped(canvas, 1264, 330, action_description(g.action_selected), 2, 40, 4, kDim);
    canvas.rect(1264, 432, 580, 2, kLine);

    if (save)
    {
        char display[96];
        save_display_name(save, display, sizeof display);
        char game_name[128];
        GameGroup *game = selected_game();
        if (game)
        {
            game_display_name(game, game_name, sizeof game_name);
        }
        else
        {
            game_name[0] = '\0';
        }
        const int label_x = 1264;
        const int value_x = 1424;
        int y = 458;
        canvas.text(label_x, y, "SAVE", 2, kDim);
        draw_truncated(canvas, value_x, y, display, 2, kText, 33);
        y += 40;
        canvas.text(label_x, y, "GAME", 2, kDim);
        draw_truncated(canvas, value_x, y, game_name, 2, kText, 33);
        y += 40;
        canvas.text(label_x, y, "TITLE ID", 2, kDim);
        canvas.text(value_x, y, save->title_id, 2, kText);
        y += 40;
        canvas.text(label_x, y, "STATE", 2, kDim);
        const bool mounted = selected_is_mounted();
        canvas.text(value_x, y, mounted ? "MOUNTED" : (g.mounted ? "OTHER MOUNTED" : "NOT MOUNTED"), 2,
                    mounted ? kGreen : (g.mounted ? kRed : kDim));
    }
    draw_status_result(canvas);
}

// ---------------------------------------------------------------------------
// Screen: files in the mounted save
// ---------------------------------------------------------------------------

void draw_files(const vault::Canvas &canvas)
{
    draw_left_panel(canvas);
    draw_right_panel(canvas);
    canvas.text(76, 182, "FILES", 3, kAccent);
    draw_right(canvas, 1180, 190, "CIRCLE BACK", 2, kDim);

    if (g.file_count == 0)
    {
        draw_centered(canvas, 638, 480, "NO FILES LISTED", 3, kDim);
        draw_centered(canvas, 638, 540, "MOUNT A SAVE, THEN PRESS SQUARE", 2, kDim);
    }
    else
    {
        for (int row = 0; row < kFileRows; ++row)
        {
            const int index = g.file_scroll + row;
            if (index >= g.file_count)
            {
                break;
            }
            const FileItem &file = g.files[index];
            const bool selected = index == g.file_selected;
            const int y = 236 + row * 54;
            if (selected)
            {
                canvas.rect(64, y - 6, 1128, 44, kPanelRaised);
                canvas.rect(64, y - 6, 6, 44, kAccent);
            }
            canvas.text(84, y + 4, file.dir ? "[D]" : "[F]", 2, file.dir ? kTeal : kDim);
            draw_truncated(canvas, 156, y + 2, file.name, 2, file.dir ? kTeal : kText, 58);
            if (file.dir)
            {
                draw_right(canvas, 1184, y + 10, "FOLDER", 1, kTeal);
            }
            else
            {
                char size[32];
                format_size(size, sizeof size, file.size);
                draw_right(canvas, 1184, y + 10, size, 1, kDim);
            }
        }
        char count_line[32];
        char *at = count_line;
        char *limit = count_line + sizeof count_line;
        at = append_uint(at, limit, static_cast<unsigned long long>(g.file_count));
        append_text(at, limit, " ENTRIES");
        draw_right(canvas, 1196, 906, count_line, 1, kDim);
    }

    canvas.text(1264, 182, "MOUNTED SAVE", 3, kAccent);
    SaveItem *save = selected_save();
    if (save)
    {
        char display[96];
        save_display_name(save, display, sizeof display);
        draw_wrapped(canvas, 1264, 230, display, 3, 24, 2, kText);

        const int label_x = 1264;
        const int value_x = 1450;
        int y = 300;
        canvas.text(label_x, y, "TITLE ID", 2, kDim);
        canvas.text(value_x, y, save->title_id, 2, kText);
        y += 38;
        canvas.text(label_x, y, "MOUNT", 2, kDim);
        draw_truncated(canvas, value_x, y, g.mount_point, 2, kText, 30);
        y += 38;
        canvas.text(label_x, y, "ENTRIES", 2, kDim);
        char count[16];
        append_uint(count, count + sizeof count, static_cast<unsigned long long>(g.file_count));
        canvas.text(value_x, y, count, 2, kText);

        canvas.rect(1264, 410, 580, 2, kLine);
        if (g.file_count > 0)
        {
            const FileItem &file = g.files[g.file_selected];
            canvas.text(1264, 432, "SELECTED FILE", 2, kAccent);
            draw_wrapped(canvas, 1264, 462, file.name, 2, 42, 4, kText);
            if (file.dir)
            {
                canvas.text(1264, 554, "DIRECTORY", 2, kTeal);
            }
            else
            {
                char size[32];
                format_size(size, sizeof size, file.size);
                char line[64];
                char *at = line;
                char *limit = line + sizeof line;
                at = append_text(at, limit, "SIZE ");
                append_text(at, limit, size);
                canvas.text(1264, 554, line, 2, kText);
            }
            draw_wrapped(canvas, 1264, 610, "X SHOWS FILE INFO. SQUARE REFRESHES.", 2, 40, 2, kDim);
        }
    }
    draw_status_result(canvas);
}

// ---------------------------------------------------------------------------
// Screen: GTA VI editor menu
// ---------------------------------------------------------------------------

int unlocked_cheat_count()
{
    int count = 0;
    for (int index = 0; index < kCheatCount; ++index)
    {
        if (g.cheat_unlocked[index])
        {
            ++count;
        }
    }
    return count;
}

int pending_cheat_count()
{
    int count = 0;
    for (int index = 0; index < kCheatCount; ++index)
    {
        if (g.cheat_pending[index])
        {
            ++count;
        }
    }
    return count;
}

void draw_gta_menu(const vault::Canvas &canvas)
{
    draw_left_panel(canvas);
    draw_right_panel(canvas);
    canvas.text(76, 182, "GTA VI EDITOR", 3, kAccent);
    canvas.text(76, 216, "GRAND THEFT AUTO VI  /  PPSA01547", 1, kDim);

    const char *labels[kGtaMenuRows] = {"STORY CHEATS", "MONEY", "AMMO AND CONSUMABLES", "STATS",
                                         "WORLD", "BACKUPS & RESTORE"};
    const char *descriptions[kGtaMenuRows] = {
        "62 BUILT-IN STORY CHEATS",
        "SET CASH, BANK OR SAVINGS TO ITS CAP",
        "MAX AMMO AND FILL CONSUMABLES",
        "MAX ALL STATS AND SKILL STAT PRESETS",
        "TIME OF DAY, HEALTH AND ARMOUR",
        "SNAPSHOT, LIST AND RESTORE STORY SAVES",
    };
    if (g.gta_selected < 0)
    {
        g.gta_selected = 0;
    }
    if (g.gta_selected >= kGtaMenuRows)
    {
        g.gta_selected = kGtaMenuRows - 1;
    }
    for (int row = 0; row < kGtaMenuRows; ++row)
    {
        const bool selected = row == g.gta_selected;
        const int y = 270 + row * 100;
        if (selected)
        {
            canvas.rect(64, y - 8, 1128, 84, kPanelRaised);
            canvas.rect(64, y - 8, 6, 84, kAccent);
        }
        char number[8];
        append_uint(number, number + sizeof number, static_cast<unsigned long long>(row + 1));
        canvas.text(88, y + 8, number, 2, selected ? kAccent : kDim);
        canvas.text(148, y + 2, labels[row], 3, kText);
        canvas.text(148, y + 46, descriptions[row], 1, kDim);
        if (selected)
        {
            draw_right(canvas, 1180, y + 12, "SELECTED", 2, kTeal);
        }
    }
    draw_right(canvas, 1196, 906, "X TO OPEN", 1, kDim);

    canvas.text(1264, 182, "GTA VI TOOLS", 3, kAccent);
    SaveItem *save = selected_save();
    if (save)
    {
        char display[96];
        save_display_name(save, display, sizeof display);
        draw_wrapped(canvas, 1264, 230, display, 3, 24, 2, kText);
    }
    int y = 300;
    const int label_x = 1264;
    const int value_x = 1450;
    canvas.text(label_x, y, "BACKEND", 2, kDim);
    canvas.text(value_x, y, g.gta_backend_ok ? "READY" : "UNAVAILABLE", 2,
                g.gta_backend_ok ? kGreen : kRed);
    y += 40;
    if (!g.gta_backend_ok && g.gta_error[0])
    {
        draw_wrapped(canvas, label_x, y - 8, g.gta_error, 1, 72, 2, kRed);
        y += 30;
    }
    canvas.text(label_x, y, "CASH TOTAL", 2, kDim);
    if (g.has_money)
    {
        char money[48];
        char *at = money;
        char *limit = money + sizeof money;
        at = append_text(at, limit, "$");
        append_comma_uint(at, limit, g.current_money);
        canvas.text(value_x, y, money, 2, kText);
    }
    else
    {
        canvas.text(value_x, y, "UNKNOWN", 2, kDim);
    }
    y += 40;
    canvas.text(label_x, y, "UNLOCKED", 2, kDim);
    char unlocked[32];
    char *at = unlocked;
    char *limit = unlocked + sizeof unlocked;
    at = append_uint(at, limit, static_cast<unsigned long long>(unlocked_cheat_count()));
    at = append_text(at, limit, " / ");
    at = append_uint(at, limit, static_cast<unsigned long long>(kCheatCount));
    canvas.text(value_x, y, unlocked, 2, kText);

    canvas.rect(1264, 456, 580, 2, kLine);
    draw_wrapped(canvas, 1264, 482,
                 "EDITS CHANGE THE MOUNTED SAVE ONLY. UNMOUNT TO RE-ENCRYPT. CHEATS DISABLE TROPHIES AND SAVING FOR THAT SESSION. BACK UP FIRST.",
                 2, 40, 6, kDim);
    draw_status_result(canvas);
}

// ---------------------------------------------------------------------------
// Screen: GTA VI story cheats
// ---------------------------------------------------------------------------

void draw_gta_cheats(const vault::Canvas &canvas)
{
    draw_left_panel(canvas);
    draw_right_panel(canvas);
    canvas.text(76, 182, "STORY CHEATS", 3, kAccent);
    draw_right(canvas, 1180, 190, "X TOGGLE   SQ APPLY", 2, kDim);

    bool all_pending = true;
    for (int index = 0; index < kCheatCount; ++index)
    {
        if (!g.cheat_pending[index])
        {
            all_pending = false;
            break;
        }
    }

    const int rows = 2 + kCheatCount;
    for (int row = 0; row < kCheatRows; ++row)
    {
        const int index = g.cheat_scroll + row;
        if (index >= rows)
        {
            break;
        }
        const bool selected = index == g.cheat_selected;
        const int y = 236 + row * 48;
        if (selected)
        {
            canvas.rect(64, y - 4, 1128, 42, kPanelRaised);
            canvas.rect(64, y - 4, 6, 42, kAccent);
        }

        char marker[8];
        const char *label = "";
        const char *tag = "";
        std::uint32_t marker_color = kDim;
        std::uint32_t label_color = kText;
        if (index == 0)
        {
            label = "ALL 62 STORY CHEATS";
            copy_text(marker, sizeof marker, all_pending ? "[X]" : "[ ]");
            marker_color = all_pending ? kAccent : kDim;
        }
        else if (index == 1)
        {
            label = "STORY FLAG - ALLOW CHEATS BEFORE ENDING";
            copy_text(marker, sizeof marker, g.story_pending ? "[X]" : "[ ]");
            marker_color = g.story_pending ? kAccent : kDim;
        }
        else
        {
            const int cheat_index = index - 2;
            label = kCheats[cheat_index].name;
            if (g.cheat_unlocked[cheat_index])
            {
                copy_text(marker, sizeof marker, "[X]");
                marker_color = kGreen;
                tag = "UNLOCKED";
            }
            else if (g.cheat_pending[cheat_index])
            {
                copy_text(marker, sizeof marker, "[+]");
                marker_color = kAccent;
                tag = "PENDING";
            }
            else
            {
                copy_text(marker, sizeof marker, "[ ]");
                marker_color = kDim;
            }
        }
        canvas.text(84, y + 7, marker, 2, marker_color);
        draw_truncated(canvas, 156, y + 4, label, 2, label_color, 56);
        if (tag[0])
        {
            draw_right(canvas, 1180, y + 12, tag, 1, marker_color);
        }
    }

    char footer[64];
    char *at = footer;
    char *limit = footer + sizeof footer;
    at = append_text(at, limit, "UNLOCKED ");
    at = append_uint(at, limit, static_cast<unsigned long long>(unlocked_cheat_count()));
    at = append_text(at, limit, " / ");
    at = append_uint(at, limit, static_cast<unsigned long long>(kCheatCount));
    at = append_text(at, limit, "   PENDING ");
    at = append_uint(at, limit, static_cast<unsigned long long>(pending_cheat_count()));
    draw_right(canvas, 1196, 906, footer, 1, kDim);

    canvas.text(1264, 182, "STORY CHEATS", 3, kAccent);
    const int label_x = 1264;
    const int value_x = 1470;
    int y = 236;
    canvas.text(label_x, y, "UNLOCKED", 2, kDim);
    char value[32];
    char *value_at = value;
    char *value_limit = value + sizeof value;
    value_at = append_uint(value_at, value_limit, static_cast<unsigned long long>(unlocked_cheat_count()));
    value_at = append_text(value_at, value_limit, " / ");
    value_at = append_uint(value_at, value_limit, static_cast<unsigned long long>(kCheatCount));
    canvas.text(value_x, y, value, 2, kGreen);
    y += 38;
    canvas.text(label_x, y, "PENDING", 2, kDim);
    append_uint(value, value + sizeof value, static_cast<unsigned long long>(pending_cheat_count()));
    canvas.text(value_x, y, value, 2, kAccent);
    y += 38;
    canvas.text(label_x, y, "STORY FLAG", 2, kDim);
    canvas.text(value_x, y, g.story_pending ? "YES" : "NO", 2, g.story_pending ? kAccent : kDim);

    canvas.rect(1264, 366, 580, 2, kLine);
    canvas.text(1264, 390, "SELECTED ITEM", 2, kAccent);
    const char *selected_label = "";
    if (g.cheat_selected == 0)
    {
        selected_label = "ALL 62 STORY CHEATS";
    }
    else if (g.cheat_selected == 1)
    {
        selected_label = "STORY FLAG - ALLOW CHEATS BEFORE ENDING";
    }
    else
    {
        const int cheat_index = g.cheat_selected - 2;
        if (cheat_index >= 0 && cheat_index < kCheatCount)
        {
            selected_label = kCheats[cheat_index].name;
        }
    }
    draw_wrapped(canvas, 1264, 422, selected_label, 2, 42, 3, kText);
    draw_wrapped(canvas, 1264, 510,
                 "X TOGGLES THE ITEM. SQUARE APPLIES ALL PENDING CHEATS TO THE MOUNTED SAVE. UNMOUNT TO RE-ENCRYPT.",
                 2, 40, 4, kDim);
    draw_status_result(canvas);
}

void format_money(char *out, int capacity, unsigned long long value)
{
    char *at = out;
    char *limit = out + capacity;
    at = append_text(at, limit, "$");
    append_comma_uint(at, limit, value);
}

// ---------------------------------------------------------------------------
// Screen: GTA VI money
// ---------------------------------------------------------------------------

void draw_gta_money(const vault::Canvas &canvas)
{
    draw_left_panel(canvas);
    draw_right_panel(canvas);
    canvas.text(76, 182, "MONEY", 3, kAccent);
    draw_right(canvas, 1180, 190, "X TO SET TO CAP", 2, kDim);

    const int editable = money_editable_count();
    const int rows = money_row_count();
    if (g.money_selected >= rows)
    {
        g.money_selected = rows > 0 ? rows - 1 : 0;
    }
    clamp_scroll(g.money_selected, &g.money_scroll, kMoneyRows);
    for (int row = 0; row < kMoneyRows; ++row)
    {
        const int index = g.money_scroll + row;
        if (index >= rows)
        {
            break;
        }
        const bool selected = index == g.money_selected;
        const int y = 250 + row * 84;
        if (selected)
        {
            canvas.rect(64, y - 8, 1128, 68, kPanelRaised);
            canvas.rect(64, y - 8, 6, 68, kAccent);
        }
        char number[8];
        append_uint(number, number + sizeof number, static_cast<unsigned long long>(index + 1));
        canvas.text(88, y + 10, number, 2, selected ? kAccent : kDim);
        if (index == editable)
        {
            canvas.text(148, y + 4, "SET ALL ACCOUNTS TO MAX", 3, kText);
            if (selected)
            {
                draw_right(canvas, 1180, y + 12, "SELECTED", 2, kTeal);
            }
        }
        else
        {
            const MoneyItem *item = money_item_for_editable_row(index);
            if (!item)
            {
                continue;
            }
            char label[24];
            money_item_label(item, label, sizeof label);
            canvas.text(148, y + 4, label, 3, kText);
            char amount[80];
            char *amount_at = amount;
            char *amount_limit = amount + sizeof amount;
            format_money(amount_at, static_cast<int>(amount_limit - amount_at), item->value);
            amount_at += text_length(amount_at);
            amount_at = append_text(amount_at, amount_limit, " / ");
            char cap[48];
            format_money(cap, sizeof cap, item->max);
            append_text(amount_at, amount_limit, cap);
            draw_right(canvas, 1180, y + 16, amount, 2, selected ? kAccent : kDim);
        }
    }
    if (rows == 0)
    {
        canvas.text(76, 270, "NO EDITABLE MONEY ACCOUNTS WERE REPORTED.", 2, kDim);
    }
    draw_right(canvas, 1196, 906, "CHANGES THE MOUNTED SAVE", 1, kDim);

    canvas.text(1264, 182, "MONEY", 3, kAccent);
    const int label_x = 1264;
    int y = 230;
    if (editable == 0)
    {
        draw_wrapped(canvas, label_x, y, "No cash, bank or savings rows with capacity were found in this save.", 2, 40, 3, kDim);
    }
    for (int index = 0; index < g.money_item_count; ++index)
    {
        const MoneyItem &item = g.money_items[index];
        if (!money_item_editable(item))
        {
            continue;
        }
        char label[24];
        money_item_label(&item, label, sizeof label);
        canvas.text(label_x, y, label, 2, kDim);
        char amount[80];
        char *amount_at = amount;
        char *amount_limit = amount + sizeof amount;
        format_money(amount_at, static_cast<int>(amount_limit - amount_at), item.value);
        amount_at += text_length(amount_at);
        amount_at = append_text(amount_at, amount_limit, " / ");
        char cap[48];
        format_money(cap, sizeof cap, item.max);
        append_text(amount_at, amount_limit, cap);
        draw_right(canvas, 1844, y, amount, 2, kText);
        y += 34;
        if (y > 480)
        {
            break;
        }
    }
    y = 520;
    canvas.rect(1264, y - 12, 580, 2, kLine);
    canvas.text(1264, y + 10, "SELECTED CHANGE", 2, kAccent);
    if (rows > 0 && g.money_selected == editable)
    {
        draw_wrapped(canvas, 1264, y + 44, "SET ALL ACCOUNTS TO THEIR CAP", 3, 22, 2, kText);
        draw_wrapped(canvas, 1264, y + 110,
                     "Each account is set to the maximum its existing boxes can hold. The backend clamps to that cap.",
                     2, 40, 3, kDim);
    }
    else
    {
        const MoneyItem *item = money_item_for_editable_row(g.money_selected);
        if (item)
        {
            char label[24];
            money_item_label(item, label, sizeof label);
            char line[96];
            char *at = line;
            char *limit = line + sizeof line;
            at = append_text(at, limit, label);
            at = append_text(at, limit, " -> ");
            char cap[48];
            format_money(cap, sizeof cap, item->max);
            append_text(at, limit, cap);
            draw_wrapped(canvas, 1264, y + 44, line, 3, 22, 2, kText);
            draw_wrapped(canvas, 1264, y + 110,
                         "Sets this account to its in-game cap. The cap is fixed by the save's existing boxes.",
                         2, 40, 3, kDim);
        }
    }
    draw_wrapped(canvas, 1264, 760,
                 "THIS CHANGES THE MOUNTED SAVE. UNMOUNT TO RE-ENCRYPT. BACK UP FIRST.",
                 2, 40, 3, kDim);
    draw_status_result(canvas);
}

// ---------------------------------------------------------------------------
// Screen: GTA VI ammo and consumables
// ---------------------------------------------------------------------------

void draw_gta_ammo(const vault::Canvas &canvas)
{
    draw_left_panel(canvas);
    draw_right_panel(canvas);
    canvas.text(76, 182, "AMMO AND CONSUMABLES", 3, kAccent);
    draw_right(canvas, 1180, 190, "X TO SET", 2, kDim);

    for (int row = 0; row < kAmmoCount; ++row)
    {
        const bool selected = row == g.ammo_selected;
        const int y = 286 + row * 124;
        if (selected)
        {
            canvas.rect(64, y - 10, 1128, 92, kPanelRaised);
            canvas.rect(64, y - 10, 6, 92, kAccent);
        }
        char number[8];
        append_uint(number, number + sizeof number, static_cast<unsigned long long>(row + 1));
        canvas.text(88, y + 14, number, 2, selected ? kAccent : kDim);
        canvas.text(148, y + 2, kAmmoLabels[row], 3, kText);
        canvas.text(148, y + 50, kAmmoDescriptions[row], 1, kDim);
        if (selected)
        {
            draw_right(canvas, 1180, y + 14, "SELECTED", 2, kTeal);
        }
    }
    draw_right(canvas, 1196, 906, "CHANGES THE MOUNTED SAVE", 1, kDim);

    canvas.text(1264, 182, "AMMO AND CONSUMABLES", 3, kAccent);
    draw_wrapped(canvas, 1264, 240, kAmmoLabels[g.ammo_selected], 3, 22, 2, kText);
    draw_wrapped(canvas, 1264, 340, kAmmoDescriptions[g.ammo_selected], 2, 40, 3, kDim);
    canvas.rect(1264, 432, 580, 2, kLine);
    draw_wrapped(canvas, 1264, 458,
                 "THIS CHANGES THE MOUNTED SAVE. UNMOUNT TO RE-ENCRYPT. BACK UP FIRST.",
                 2, 40, 4, kDim);
    draw_status_result(canvas);
}

// ---------------------------------------------------------------------------
// Screen: GTA VI stats
// ---------------------------------------------------------------------------

void draw_gta_stats(const vault::Canvas &canvas)
{
    draw_left_panel(canvas);
    draw_right_panel(canvas);
    canvas.text(76, 182, "STATS", 3, kAccent);
    draw_right(canvas, 1180, 190, "X TO SET", 2, kDim);

    if (g.stat_selected < 0 || g.stat_selected >= kStatRows)
    {
        g.stat_selected = 0;
    }
    for (int row = 0; row < kStatRows; ++row)
    {
        const bool selected = row == g.stat_selected;
        const int y = 250 + row * 76;
        if (selected)
        {
            canvas.rect(64, y - 8, 1128, 60, kPanelRaised);
            canvas.rect(64, y - 8, 6, 60, kAccent);
        }
        char number[8];
        append_uint(number, number + sizeof number, static_cast<unsigned long long>(row + 1));
        canvas.text(88, y + 6, number, 2, selected ? kAccent : kDim);
        canvas.text(148, y + 2, stat_row_label(row), 3, kText);
        if (selected)
        {
            draw_right(canvas, 1180, y + 8, "SELECTED", 2, kTeal);
        }
    }
    draw_right(canvas, 1196, 906, "CHANGES THE MOUNTED SAVE", 1, kDim);

    canvas.text(1264, 182, "STATS", 3, kAccent);
    draw_wrapped(canvas, 1264, 232, stat_row_label(g.stat_selected), 3, 22, 2, kText);
    draw_wrapped(canvas, 1264, 330, stat_row_description(g.stat_selected), 2, 40, 3, kDim);
    canvas.rect(1264, 422, 580, 2, kLine);
    draw_wrapped(canvas, 1264, 448,
                 "THIS CHANGES THE MOUNTED SAVE. UNMOUNT TO RE-ENCRYPT. BACK UP FIRST.",
                 2, 40, 4, kDim);
    draw_status_result(canvas);
}

// ---------------------------------------------------------------------------
// Screen: GTA VI world (time, health, armour)
// ---------------------------------------------------------------------------

void draw_gta_world(const vault::Canvas &canvas)
{
    draw_left_panel(canvas);
    draw_right_panel(canvas);
    canvas.text(76, 182, "WORLD", 3, kAccent);
    draw_right(canvas, 1180, 190, "X TO SET   SQ REFRESH", 2, kDim);

    if (g.world_ok)
    {
        char hm[16];
        format_hhmm(hm, sizeof hm, g.world_clock_hour, g.world_clock_minute);
        char line[160];
        char *at = line;
        char *limit = line + sizeof line;
        at = append_text(at, limit, "TIME ");
        at = append_text(at, limit, hm);
        at = append_text(at, limit, "   DATE ");
        const int year = g.world_clock_year < 0 ? 0 : g.world_clock_year;
        const int month = g.world_clock_month < 0 ? 0 : g.world_clock_month;
        const int day = g.world_clock_day < 0 ? 0 : g.world_clock_day;
        at = append_uint(at, limit, static_cast<unsigned long long>(year));
        at = append_text(at, limit, "-");
        if (month < 10)
        {
            at = append_text(at, limit, "0");
        }
        at = append_uint(at, limit, static_cast<unsigned long long>(month));
        at = append_text(at, limit, "-");
        if (day < 10)
        {
            at = append_text(at, limit, "0");
        }
        at = append_uint(at, limit, static_cast<unsigned long long>(day));
        draw_truncated(canvas, 76, 216, line, 1, kDim, 92);

        char vitals[160];
        char *va = vitals;
        char *vl = vitals + sizeof vitals;
        va = append_text(va, vl, "HEALTH ");
        va = append_text(va, vl, g.world_health[0] ? g.world_health : "?");
        va = append_text(va, vl, " / ");
        va = append_text(va, vl, g.world_health_max[0] ? g.world_health_max : "?");
        va = append_text(va, vl, "   ARMOUR ");
        va = append_text(va, vl, g.world_armour[0] ? g.world_armour : "?");
        va = append_text(va, vl, " / ");
        va = append_text(va, vl, g.world_armour_max[0] ? g.world_armour_max : "?");
        draw_truncated(canvas, 76, 240, vitals, 1, kTeal, 92);
    }
    else
    {
        char line[160];
        char *at = line;
        char *limit = line + sizeof line;
        at = append_text(at, limit, "WORLD DATA UNAVAILABLE: ");
        append_text(at, limit, g.world_problem[0] ? g.world_problem : "NO DATA");
        draw_truncated(canvas, 76, 220, line, 1, kRed, 92);
    }

    if (g.world_selected < 0 || g.world_selected >= kWorldRows)
    {
        g.world_selected = 0;
    }
    for (int row = 0; row < kWorldRows; ++row)
    {
        const bool selected = row == g.world_selected;
        const int y = 276 + row * 58;
        if (selected)
        {
            canvas.rect(64, y - 6, 1128, 50, kPanelRaised);
            canvas.rect(64, y - 6, 6, 50, kAccent);
        }
        char number[8];
        append_uint(number, number + sizeof number, static_cast<unsigned long long>(row + 1));
        canvas.text(88, y + 4, number, 2, selected ? kAccent : kDim);
        char label[64];
        char description[128];
        world_row_label(row, label, sizeof label);
        world_row_description(row, description, sizeof description);
        canvas.text(148, y, label, 2, kText);
        canvas.text(148, y + 24, description, 1, kDim);
        if (selected)
        {
            draw_right(canvas, 1180, y + 6, "SELECTED", 2, kTeal);
        }
    }
    draw_right(canvas, 1196, 906, "CHANGES THE MOUNTED SAVE", 1, kDim);

    canvas.text(1264, 182, "WORLD", 3, kAccent);
    char label[64];
    char description[128];
    world_row_label(g.world_selected, label, sizeof label);
    world_row_description(g.world_selected, description, sizeof description);
    draw_wrapped(canvas, 1264, 232, label, 3, 22, 2, kText);
    draw_wrapped(canvas, 1264, 300, description, 2, 40, 3, kDim);

    canvas.rect(1264, 398, 580, 2, kLine);
    canvas.text(1264, 422, "CURRENT VALUES", 2, kAccent);
    int y = 466;
    if (g.world_ok)
    {
        const int label_x = 1264;
        const int value_x = 1460;
        char hm[16];
        format_hhmm(hm, sizeof hm, g.world_clock_hour, g.world_clock_minute);
        canvas.text(label_x, y, "TIME", 2, kDim);
        canvas.text(value_x, y, hm, 2, kText);
        y += 34;
        char health[64];
        char *ha = health;
        char *hl = health + sizeof health;
        ha = append_text(ha, hl, g.world_health[0] ? g.world_health : "?");
        ha = append_text(ha, hl, " / ");
        ha = append_text(ha, hl, g.world_health_max[0] ? g.world_health_max : "?");
        canvas.text(label_x, y, "HEALTH", 2, kDim);
        canvas.text(value_x, y, health, 2, kText);
        y += 34;
        char armour[64];
        char *aa = armour;
        char *al = armour + sizeof armour;
        aa = append_text(aa, al, g.world_armour[0] ? g.world_armour : "?");
        aa = append_text(aa, al, " / ");
        aa = append_text(aa, al, g.world_armour_max[0] ? g.world_armour_max : "?");
        canvas.text(label_x, y, "ARMOUR", 2, kDim);
        canvas.text(value_x, y, armour, 2, kText);
        y += 34;
        canvas.text(label_x, y, "CUSTOM", 2, kDim);
        format_hhmm(hm, sizeof hm, g.world_custom_hour, g.world_custom_minute);
        canvas.text(value_x, y, hm, 2, kTeal);
    }
    else
    {
        draw_wrapped(canvas, 1264, y, g.world_problem[0] ? g.world_problem : "NO WORLD DATA", 1, 72, 3, kDim);
        draw_wrapped(canvas, 1264, y + 80,
                     "WORLD EDITS NEED A READABLE WORLD SECTION AND THE GTA VI 2.0.8-gta6.2 BACKEND. PRESS SQUARE TO REFRESH.",
                     1, 72, 4, kDim);
    }

    canvas.rect(1264, 690, 580, 2, kLine);
    draw_wrapped(canvas, 1264, 710,
                 "THIS CHANGES THE MOUNTED SAVE. UNMOUNT TO RE-ENCRYPT. BACK UP FIRST.",
                 2, 40, 3, kDim);
    draw_status_result(canvas);
}

// ---------------------------------------------------------------------------
// Screen: GTA VI backups and restore
// ---------------------------------------------------------------------------

void draw_gta_backups(const vault::Canvas &canvas)
{
    draw_left_panel(canvas);
    draw_right_panel(canvas);
    canvas.text(76, 182, "BACKUPS & RESTORE", 3, kAccent);
    draw_right(canvas, 1180, 190, "X SELECT   SQ REFRESH", 2, kDim);
    if (g.snap_save_name[0])
    {
        draw_truncated(canvas, 76, 216, g.snap_save_name, 1, kDim, 92);
    }
    else
    {
        canvas.text(76, 216, "GTA VI STORY SAVES  /  PPSA01547", 1, kDim);
    }

    const int rows = 1 + g.snapshot_count;
    if (g.snap_selected >= rows)
    {
        g.snap_selected = rows - 1;
    }
    if (g.snap_selected < 0)
    {
        g.snap_selected = 0;
    }
    clamp_scroll(g.snap_selected, &g.snap_scroll, kSnapRows);
    for (int row = 0; row < kSnapRows; ++row)
    {
        const int index = g.snap_scroll + row;
        if (index >= rows)
        {
            break;
        }
        const bool selected = index == g.snap_selected;
        const int y = 252 + row * 62;
        if (selected)
        {
            canvas.rect(64, y - 6, 1128, 52, kPanelRaised);
            canvas.rect(64, y - 6, 6, 52, kAccent);
        }
        if (index == 0)
        {
            canvas.text(84, y + 8, "[+]", 2, selected ? kAccent : kTeal);
            canvas.text(148, y + 2, "CREATE NEW BACKUP", 2, kText);
            canvas.text(148, y + 28, "SNAPSHOT THE SELECTED STORY SAVE FILE NOW", 1, kDim);
        }
        else
        {
            const SnapshotItem &snap = g.snapshots[index - 1];
            char number[8];
            append_uint(number, number + sizeof number, static_cast<unsigned long long>(index));
            canvas.text(84, y + 8, number, 2, selected ? kAccent : kDim);
            draw_truncated(canvas, 148, y + 2, snap.label[0] ? snap.label : "(NO LABEL)", 2, kText, 44);

            char meta[240];
            char *at = meta;
            char *limit = meta + sizeof meta;
            at = append_text(at, limit, "#");
            at = append_text(at, limit, snap.id);
            at = append_text(at, limit, "  /  ");
            at = append_text(at, limit, snap.file[0] ? snap.file : "?");
            at = append_text(at, limit, "  /  ");
            char size[32];
            format_size(size, sizeof size, snap.bytes);
            at = append_text(at, limit, size);
            at = append_text(at, limit, "  /  ");
            char when[40];
            format_epoch(when, sizeof when, snap.created);
            append_text(at, limit, when);
            draw_truncated(canvas, 148, y + 28, meta, 1, kDim, 122);
        }
        if (selected)
        {
            draw_right(canvas, 1180, y + 12, "SELECTED", 2, kTeal);
        }
    }

    if (!g.snapshots_ok)
    {
        canvas.rect(76, 340, 1100, 2, kLine);
        canvas.text(76, 366, "SNAPSHOT LIST UNAVAILABLE", 3, kRed);
        draw_wrapped(canvas, 76, 424,
                     g.snap_error[0] ? g.snap_error : "NO GTA VI SAVE IS MOUNTED.",
                     2, 56, 3, kDim);
        draw_wrapped(canvas, 76, 530,
                     "MOUNT A GTA VI SAVE FIRST: ACTIONS > MOUNT SAVE. THEN PRESS SQUARE TO RETRY.",
                     2, 56, 3, kDim);
    }
    else if (g.snapshot_count == 0)
    {
        canvas.rect(76, 340, 1100, 2, kLine);
        canvas.text(76, 366, "NO BACKUPS YET", 3, kDim);
        draw_wrapped(canvas, 76, 424,
                     "Press X on CREATE NEW BACKUP to snapshot the selected story save file. Every edit also creates an automatic backup first.",
                     2, 56, 3, kDim);
    }
    else
    {
        char count_line[32];
        char *at = count_line;
        char *limit = count_line + sizeof count_line;
        at = append_uint(at, limit, static_cast<unsigned long long>(g.snapshot_count));
        append_text(at, limit, g.snapshot_count == 1 ? " BACKUP" : " BACKUPS");
        draw_right(canvas, 1196, 906, count_line, 1, kDim);
    }

    canvas.text(1264, 182, "SELECTED BACKUP", 3, kAccent);
    if (g.snap_selected == 0)
    {
        draw_wrapped(canvas, 1264, 232, "CREATE NEW BACKUP", 3, 24, 2, kText);
        draw_wrapped(canvas, 1264, 304,
                     "Saves a snapshot of the selected GTA VI story save file on the PS5. Use it before an edit or before restoring an older backup.",
                     2, 40, 4, kDim);
        canvas.rect(1264, 470, 580, 2, kLine);
        draw_wrapped(canvas, 1264, 494,
                     "PRESS X TO CREATE A BACKUP NOW. THE LIST REFRESHES AFTER IT IS SAVED.",
                     2, 40, 3, kTeal);
    }
    else
    {
        const int index = g.snap_selected - 1;
        if (index >= 0 && index < g.snapshot_count)
        {
            const SnapshotItem &snap = g.snapshots[index];
            draw_wrapped(canvas, 1264, 228, snap.label[0] ? snap.label : "(NO LABEL)", 2, 42, 2,
                         kText);
            const int label_x = 1264;
            const int value_x = 1400;
            int y = 300;
            canvas.text(label_x, y, "ID", 2, kDim);
            draw_truncated(canvas, value_x, y, snap.id, 2, kText, 31);
            y += 36;
            canvas.text(label_x, y, "FILE", 2, kDim);
            canvas.text(value_x, y, snap.file[0] ? snap.file : "-", 2, kText);
            y += 36;
            canvas.text(label_x, y, "SAVED", 2, kDim);
            char when[40];
            format_epoch(when, sizeof when, snap.created);
            draw_truncated(canvas, value_x, y, when, 2, kText, 31);
            y += 36;
            canvas.text(label_x, y, "SIZE", 2, kDim);
            char size[32];
            format_size(size, sizeof size, snap.bytes);
            canvas.text(value_x, y, size, 2, kText);

            canvas.rect(1264, 460, 580, 2, kLine);
            draw_wrapped(canvas, 1264, 484,
                         "RESTORE OVERWRITES THE CURRENT SAVE FILE WITH THIS BACKUP. THE BACKEND SNAPSHOTS THE CURRENT FILE FIRST.",
                         2, 40, 4, kAccent);
            draw_wrapped(canvas, 1264, 596,
                         "PRESS X TO RESTORE THIS BACKUP. YOU MUST CONFIRM. UNMOUNT AFTERWARD TO RE-ENCRYPT.",
                         2, 40, 3, kDim);
        }
    }
    draw_status_result(canvas);
}

// ---------------------------------------------------------------------------
// Screen: confirmation
// ---------------------------------------------------------------------------

void draw_confirm(const vault::Canvas &canvas)
{
    const bool restore = g.confirm_kind == ConfirmKind::Restore;
    canvas.rect(300, 186, 1320, 700, kPanel);
    canvas.rect(300, 186, 1320, 2, kAccent);
    canvas.text(340, 214, restore ? "CONFIRM RESTORE" : "CONFIRM EDIT", 4, kAccent);
    draw_wrapped(canvas, 340, 286, g.confirm_title, 3, 36, 2, kText);
    draw_wrapped(canvas, 340, 380, g.confirm_summary, 2, 54, 3, kTeal);
    canvas.rect(340, 500, 1240, 2, kLine);
    if (restore)
    {
        draw_wrapped(canvas, 340, 524,
                     "RESTORE OVERWRITES THE CURRENT SAVE FILE WITH THIS BACKUP. THE BACKEND SNAPSHOTS THE CURRENT FILE FIRST. UNMOUNT AFTERWARD TO RE-ENCRYPT IT.",
                     2, 52, 4, kDim);
    }
    else
    {
        draw_wrapped(canvas, 340, 524,
                     "THIS CHANGES THE MOUNTED SAVE. UNMOUNT AFTERWARD TO RE-ENCRYPT IT. CHEATS DISABLE TROPHIES AND SAVING FOR THIS SESSION.",
                     2, 52, 4, kDim);
    }
    canvas.rect(340, 730, 270, 64, kAccent);
    draw_centered(canvas, 475, 750, restore ? "X  RESTORE" : "X  APPLY", 3, kBlack);
    canvas.rect(640, 730, 270, 64, kPanelRaised);
    draw_centered(canvas, 775, 750, "O  CANCEL", 3, kText);
    if (g.result[0])
    {
        draw_wrapped(canvas, 960, 814, g.result, 1, 72, 1, g.result_ok ? kGreen : kRed);
    }
}

// ---------------------------------------------------------------------------
// Screen: status and help
// ---------------------------------------------------------------------------

void draw_help(const vault::Canvas &canvas)
{
    canvas.rect(48, 156, 1824, 812, kPanel);
    canvas.rect(48, 156, 1824, 2, kLine);
    canvas.text(80, 180, "STATUS AND HELP", 3, kAccent);

    const int label_x = 80;
    const int value_x = 300;
    int y = 240;
    canvas.text(label_x, y, "APP", 2, kDim);
    canvas.text(value_x, y, "SAVE EDITOR / PPSA99801", 2, kText);
    y += 38;
    canvas.text(label_x, y, "TARGET", 2, kDim);
    canvas.text(value_x, y, "PS5 14.42 / NATIVE FSELF", 2, kText);
    y += 38;
    canvas.text(label_x, y, "BACKEND", 2, kDim);
    canvas.text(value_x, y, g.backend_online ? "127.0.0.1:8082 ONLINE" : "127.0.0.1:8082 OFFLINE", 2,
                g.backend_online ? kGreen : kRed);
    y += 38;
    canvas.text(label_x, y, "MOUNTED", 2, kDim);
    canvas.text(value_x, y, g.mounted ? "YES" : "NO", 2, g.mounted ? kAccent : kDim);
    y += 38;
    canvas.text(label_x, y, "MOUNT", 2, kDim);
    draw_truncated(canvas, value_x, y, g.mount_point[0] ? g.mount_point : "-", 2, kText, 48);
    y += 42;
    canvas.text(label_x, y, "SAVE PATH", 1, kDim);
    draw_wrapped(canvas, value_x, y, g.save_path[0] ? g.save_path : "-", 1, 92, 2, kText);
    y += 40;
    canvas.text(label_x, y, "COUNTS", 2, kDim);
    char counts[96];
    char *at = counts;
    char *limit = counts + sizeof counts;
    at = append_text(at, limit, "GAMES ");
    at = append_uint(at, limit, static_cast<unsigned long long>(g.game_count));
    at = append_text(at, limit, " / SAVES ");
    at = append_uint(at, limit, static_cast<unsigned long long>(g.save_count));
    at = append_text(at, limit, " / FILES ");
    at = append_uint(at, limit, static_cast<unsigned long long>(g.file_count));
    canvas.text(value_x, y, counts, 2, kText);
    y += 38;
    canvas.text(label_x, y, "GTA6 API", 2, kDim);
    canvas.text(value_x, y, g.gta_backend_ok ? "READY" : "UNAVAILABLE", 2,
                g.gta_backend_ok ? kGreen : kRed);
    y += 38;
    canvas.text(label_x, y, "STATUS", 2, kDim);
    canvas.text(value_x, y, "HTTP://127.0.0.1:8086/", 2, kTeal);
    y += 38;
    canvas.text(label_x, y, "GTA TITLE", 2, kDim);
    canvas.text(value_x, y, "PPSA01547 ONLY", 2, kText);
    y += 38;
    canvas.text(label_x, y, "CONTROLLER", 2, kDim);
    char pad_line[96];
    char *pad_at = pad_line;
    char *pad_limit = pad_line + sizeof pad_line;
    if (g_pad < 0)
    {
        pad_at = append_text(pad_at, pad_limit, "NOT OPEN  ERR ");
        append_int(pad_at, pad_limit, g_pad_open_rc);
    }
    else if (!g_pad_connected)
    {
        pad_at = append_text(pad_at, pad_limit, "OPEN, NO INPUT  RC ");
        append_int(pad_at, pad_limit, g_pad_read_rc);
    }
    else
    {
        pad_at = append_text(pad_at, pad_limit, "CONNECTED  BTN 0x");
        append_hex8(pad_at, pad_limit, g_pad_raw_buttons);
    }
    canvas.text(value_x, y, pad_line, 2, g_pad >= 0 && g_pad_connected ? kGreen : kRed);

    canvas.rect(940, 180, 2, 760, kLine);
    canvas.text(980, 180, "CONTROLS", 3, kAccent);
    const char *controls[] = {
        "DPAD UP/DOWN  MOVE SELECTION",
        "L1 / R1  PAGE",
        "X  SELECT / CONFIRM / TOGGLE",
        "O  BACK",
        "SQUARE  REFRESH",
        "TRIANGLE / OPTIONS  THIS HELP",
    };
    int right_y = 228;
    for (int index = 0; index < 6; ++index)
    {
        canvas.text(980, right_y, controls[index], 2, kText);
        right_y += 34;
    }
    canvas.text(980, 472, "SAFETY", 3, kAccent);
    const char *safety[] = {
        "BACK UP EVERY SAVE BEFORE EDITING.",
        "CLOSE THE GAME BEFORE MOUNTING.",
        "UNMOUNT BEFORE STARTING THE GAME.",
        "CHEATS DISABLE TROPHIES AND SAVING.",
        "START SAVEMGR IN PLDMGR FIRST.",
        "EDITS NEED THE GTA VI BACKEND.",
    };
    right_y = 520;
    for (int index = 0; index < 6; ++index)
    {
        canvas.text(980, right_y, safety[index], 2, kDim);
        right_y += 32;
    }
    draw_wrapped(canvas, 980, 740,
                 "SAVES ARE DECRYPTED WHILE MOUNTED AND RE-ENCRYPTED ON UNMOUNT. NO MAC IS NEEDED.",
                 2, 46, 4, kDim);
}

// ---------------------------------------------------------------------------
// Top-level draw and entry point
// ---------------------------------------------------------------------------

void draw(const vault::Canvas &canvas)
{
    canvas.clear(kBackground);
    draw_header(canvas);
    switch (g.screen)
    {
    case Screen::Games:
        draw_games(canvas);
        break;
    case Screen::Saves:
        draw_saves(canvas);
        break;
    case Screen::Actions:
        draw_actions(canvas);
        break;
    case Screen::Files:
        draw_files(canvas);
        break;
    case Screen::GtaMenu:
        draw_gta_menu(canvas);
        break;
    case Screen::GtaCheats:
        draw_gta_cheats(canvas);
        break;
    case Screen::GtaMoney:
        draw_gta_money(canvas);
        break;
    case Screen::GtaAmmo:
        draw_gta_ammo(canvas);
        break;
    case Screen::GtaStats:
        draw_gta_stats(canvas);
        break;
    case Screen::GtaWorld:
        draw_gta_world(canvas);
        break;
    case Screen::GtaBackups:
        draw_gta_backups(canvas);
        break;
    case Screen::Confirm:
        draw_confirm(canvas);
        break;
    default:
        draw_help(canvas);
        break;
    }
    draw_footer(canvas);

    if (g.frames == 1)
    {
        log_text("save-editor: first frame drawn\n");
    }
}
} // namespace

int main()
{
    log_text("save-editor: boot\n");
    (void)sceNetInit();
    g_user_init_rc = sceUserServiceInitialize(nullptr);
    g_pad_init_rc = scePadInit();

    refresh_status();
    refresh_saves();
    if (g.backend_online)
    {
        set_status("Select a game and press X.");
    }
    else
    {
        set_status("Backend offline. Start SaveMgr in PLDMGR, then press Square.");
    }
    status_start();

    vault::run(draw, tick);
    return 0;
}
