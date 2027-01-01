// SaveMgr HTTP client for the console (127.0.0.1:8082).
// The socket/HTTP code is the original app's, unchanged in behaviour.

#include "backend.hpp"
#include "util.hpp"

#include <cstddef>

extern "C"
{
    int sceKernelUsleep(unsigned int microseconds);
    int sceNetSocket(const char *name, int domain, int type, int protocol);
    int sceNetConnect(int socket, const void *address, unsigned int length);
    int sceNetSend(int socket, const void *buffer, unsigned long length, int flags);
    int sceNetRecv(int socket, void *buffer, unsigned long length, int flags);
    int sceNetSocketClose(int socket);
    int sceNetSetsockopt(int socket, int level, int option, const void *value,
                         unsigned int length);
    int sceNetBind(int socket, const void *address, unsigned int length);
    int sceNetListen(int socket, int backlog);
    unsigned long long sceKernelGetProcessTime();
}

namespace se
{
namespace
{
constexpr int kBackendPort = 8082;
constexpr int kMaxBody = 3 * 1048576; // the garage mod catalogue adds ~31 KB per car model in the save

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

char g_body[kMaxBody + 16];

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

const char *g_http_note = ""; // why the last request failed, for the support log

// Talks to 127.0.0.1:kBackendPort. Returns body length, or -1 on failure.
// The response is NUL terminated. idle_ms bounds the wait for more data.
int http_request_raw(const char *method, const char *path, const char *body, char *response,
                     int capacity, int *status_code, int idle_ms)
{
    g_http_note = "";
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
        // the body goes out on its own after the headers (it can be far longer than this buffer)
        at = append_text(at, request_limit, "Content-Type: application/json\r\nContent-Length: ");
        at = append_uint(at, request_limit, text_length(body));
        at = append_text(at, request_limit, "\r\n\r\n");
    }
    else
    {
        at = append_text(at, request_limit, "\r\n");
    }

    // Flan Saves can refuse a connection for a moment right after a long answer (hundreds of saves in a list):
    // nothing is sent yet, so try again for up to about 3 s
    int socket = open_socket(kBackendPort, false);
    for (int tries = 0; socket < 0 && tries < 12; ++tries)
    {
        sceKernelUsleep(250000);
        socket = open_socket(kBackendPort, false);
    }
    if (socket < 0)
    {
        g_http_note = "can't connect to Flan Saves on port 8082";
        return -1;
    }
    bool sent = send_all(socket, request, static_cast<int>(at - request));
    if (sent && body && body[0])
    {
        sent = send_all(socket, body, static_cast<int>(text_length(body)));
    }
    set_nonblocking(socket);

    static char incoming[kMaxBody + 4096]; // a large save's inspect runs past 1 MB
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
        g_http_note = !sent ? "couldn't send the request" : "no answer before the wait ran out";
        return -1;
    }
    incoming[used] = '\0';
    if (header_end >= 0 && content_length >= 0 && used < header_end + content_length)
    {
        g_http_note = used >= static_cast<int>(sizeof incoming) - 1 ? "answer cut short: bigger than the app's buffer"
                                                                    : "answer cut short: the wait ran out";
    }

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
        g_http_note = "answer without HTTP headers";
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
    if (used - body_at > capacity - 1)
    {
        g_http_note = "answer cut short: bigger than the reply buffer";
    }
    for (int index = 0; index < length; ++index)
    {
        response[index] = incoming[body_at + index];
    }
    response[length] = '\0';
    return length;
}

// The app's own events for the support log (its failures and slow requests), sent to Flan Saves after each job.
// The UI thread and the worker both add to it, so it is used under a small lock.
char g_app_log[16384 + 1];
int g_app_log_len = 0;
unsigned long long g_app_log_dropped = 0;   // bytes of old lines dropped for room, ever
volatile int g_app_log_lock = 0;
void app_log_lock()
{
    while (__atomic_exchange_n(&g_app_log_lock, 1, __ATOMIC_ACQUIRE)) {}
}
void app_log_unlock() { __atomic_store_n(&g_app_log_lock, 0, __ATOMIC_RELEASE); }

int http_request(const char *method, const char *path, const char *body, char *response,
                 int capacity, int *status_code, int idle_ms)
{
    const unsigned long long t0 = sceKernelGetProcessTime();
    int status = 0;
    const int n = http_request_raw(method, path, body, response, capacity, &status, idle_ms);
    if (status_code)
    {
        *status_code = status;
    }
    const unsigned ms = static_cast<unsigned>((sceKernelGetProcessTime() - t0) / 1000);
    const bool failed = n < 0 || status >= 400 || g_http_note[0];
    if ((failed || ms > 8000) && find_text(path, path + text_length(path), "/api/log/app") != path)
    {
        char line[400];
        char *end = line + sizeof line;
        char *at = append_text(line, end, failed ? "request failed: " : "slow request: ");
        at = append_text(at, end, method);
        at = append_text(at, end, " ");
        const char *q = path;
        while (*q && *q != '?' && at < end - 1) *at++ = *q++;
        *at = '\0';
        if (status)
        {
            at = append_text(at, end, ", status ");
            at = append_int(at, end, status);
        }
        if (g_http_note[0])
        {
            at = append_text(at, end, ", ");
            at = append_text(at, end, g_http_note);
        }
        at = append_text(at, end, ", ");
        at = append_uint(at, end, ms);
        append_text(at, end, " ms");
        app_log(line);
    }
    return n;
}

// ---------------------------------------------------------------------------
// Data model
// ---------------------------------------------------------------------------

// A request to Payload Manager on 127.0.0.1:8084 (its X-PLDMGR-Request header): the reply's bytes, -1 on failure
int pldmgr_request(const char *method, const char *path, char *reply, int capacity)
{
    const int socket = sceNetSocket("flan-saves-pldmgr", kAfInet, kSockStream, 0);
    if (socket < 0)
    {
        return -1;
    }
    SockAddrIn address{};
    address.length = sizeof address;
    address.family = kAfInet;
    address.port = network_port(8084);
    address.address = 0x0100007fu;
    if (sceNetConnect(socket, &address, sizeof address) != 0)
    {
        sceNetSocketClose(socket);
        return -1;
    }
    char request[384];
    char *at = append_text(request, request + sizeof request, method);
    at = append_text(at, request + sizeof request, " ");
    at = append_text(at, request + sizeof request, path);
    at = append_text(at, request + sizeof request,
                     " HTTP/1.1\r\nHost: 127.0.0.1\r\nX-PLDMGR-Request: 1\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
    const bool sent = send_all(socket, request, static_cast<int>(at - request));
    int got = 0;
    set_nonblocking(socket);
    for (int i = 0; i < 300 && sent && got < capacity - 1; ++i)
    {
        const int n = sceNetRecv(socket, reply + got, capacity - 1 - got, 0);
        if (n > 0)
        {
            got += n;
            continue;
        }
        if (n == 0)
        {
            break;
        }
        sceKernelUsleep(10000);
    }
    reply[got] = '\0';
    sceNetSocketClose(socket);
    return sent ? got : -1;
}

bool pldmgr_post(const char *path)
{
    char reply[256];
    const int n = pldmgr_request("POST", path, reply, sizeof reply);
    return n > 0 && find_text(reply, reply + n, " 200") != nullptr;
}

} // namespace

void app_log(const char *text)
{
    char line[480];
    char *end = line + sizeof line - 2;
    const unsigned long long ms = sceKernelGetProcessTime() / 1000;
    char *at = append_text(line, end, "+");
    at = append_uint(at, end, ms / 1000);
    at = append_text(at, end, ".");
    const unsigned frac = static_cast<unsigned>(ms % 1000);
    if (frac < 100) at = append_text(at, end, "0");
    if (frac < 10) at = append_text(at, end, "0");
    at = append_uint(at, end, frac);
    at = append_text(at, end, "s ");
    at = append_text(at, end, text);
    *at++ = '\n';
    *at = '\0';
    log_text(line);
    const int n = static_cast<int>(at - line);
    const int cap = static_cast<int>(sizeof g_app_log) - 1;
    app_log_lock();
    if (g_app_log_len + n > cap)
    {
        // the oldest whole lines go
        int drop = g_app_log_len + n - cap;
        while (drop < g_app_log_len && g_app_log[drop - 1] != '\n') ++drop;
        if (drop > g_app_log_len) drop = g_app_log_len;
        for (int i = drop; i < g_app_log_len; ++i) g_app_log[i - drop] = g_app_log[i];
        g_app_log_len -= drop;
        g_app_log_dropped += static_cast<unsigned long long>(drop);
    }
    for (int i = 0; i < n; ++i) g_app_log[g_app_log_len + i] = line[i];
    g_app_log_len += n;
    g_app_log[g_app_log_len] = '\0';
    app_log_unlock();
}

void app_log_flush()
{
    // sent from a copy; lines added while it is sent stay for the next time
    static char sending[sizeof g_app_log];
    app_log_lock();
    const int len = g_app_log_len;
    const unsigned long long dropped_before = g_app_log_dropped;
    for (int i = 0; i <= len; ++i) sending[i] = g_app_log[i];
    app_log_unlock();
    if (!len)
    {
        return;
    }
    static char reply[256];
    int status = 0;
    const int n = http_request_raw("POST", "/api/log/app", sending, reply, sizeof reply, &status, 1500);
    if (n >= 0 && status == 200)
    {
        app_log_lock();
        // the lines sent are the oldest ones, less what was dropped for room meanwhile (those were the sent ones)
        const unsigned long long gone = g_app_log_dropped - dropped_before;
        int sent = gone >= static_cast<unsigned long long>(len) ? 0 : len - static_cast<int>(gone);
        if (sent > g_app_log_len) sent = g_app_log_len;
        for (int i = sent; i < g_app_log_len; ++i) g_app_log[i - sent] = g_app_log[i];
        g_app_log_len -= sent;
        g_app_log[g_app_log_len] = '\0';
        app_log_unlock();
    }
}

namespace
{
int get(const char *path, int idle_ms, int *status)
{
    return http_request("GET", path, nullptr, g_body, kMaxBody, status, idle_ms);
}

int post(const char *path, const char *body, int idle_ms, int *status)
{
    return http_request("POST", path, body, g_body, kMaxBody, status, idle_ms);
}

void error_from(const char *body, int length, int status, char *out, int capacity, const char *fallback)
{
    if (length >= 0 && read_string(body, body + length, "\"error\":", out, capacity))
    {
        return;
    }
    if (length < 0)
    {
        copy_text(out, capacity, "Flan Saves isn't responding");
        return;
    }
    if (status == 404)
    {
        copy_text(out, capacity, "load the latest Flan Saves payload");
        return;
    }
    copy_text(out, capacity, fallback);
}
} // namespace

bool api_start_backend()
{
    // the installed copy Payload Manager knows as flan-saves (from a source, or uploaded by hand), by its slot
    static char reply[4096];
    const int n = pldmgr_request("GET", "/api/v1/status?id=flan-saves", reply, sizeof reply);
    const char *key = n > 0 ? find_text(reply, reply + n, "\"slot\":\"") : nullptr;
    if (key)
    {
        char path[160];
        char *at = append_text(path, path + sizeof path, "/api/v1/launch?slot=");
        for (const char *c = key + 8; c < reply + n && *c && *c != '"' && at < path + sizeof path - 4; ++c)
        {
            if (*c == '/' || *c == '@')
            {
                at = append_text(at, path + sizeof path, *c == '/' ? "%2F" : "%40");
            }
            else
            {
                *at++ = *c;
                *at = '\0';
            }
        }
        if (pldmgr_post(path))
        {
            return true;
        }
    }
    return pldmgr_post("/api/v1/launch?id=flan-saves") || pldmgr_post("/loadpayload:local/flan-saves");
}

void sleep_ms(int ms)
{
    sceKernelUsleep(static_cast<unsigned int>(ms) * 1000u);
}

bool api_status(bool *mounted)
{
    int status = 0;
    const int n = get("/api/status", 3000, &status);
    if (n < 0 || status != 200)
    {
        return false;
    }
    *mounted = read_bool(g_body, g_body + n, "\"mounted\":");
    return true;
}

bool api_list_saves(SaveList &out)
{
    out.count = 0;
    out.online = false;
    int status = 0;
    const int n = get("/api/saves", 6000, &status);
    if (n < 0 || status != 200)
    {
        return false;
    }
    out.online = true;
    const char *limit = g_body + n;
    const char *at = find_array(g_body, limit, "\"saves\"");
    int index = 0;
    while (at && at < limit && out.count < kMaxSaves)
    {
        while (at < limit && (*at == ' ' || *at == '\t' || *at == '\n' || *at == '\r' || *at == ','))
        {
            ++at;
        }
        if (at >= limit || *at != '{')
        {
            break;
        }
        const char *close = find_text(at + 1, limit, "}");
        if (!close)
        {
            break;
        }
        SaveEntry &e = out.items[out.count];
        e = SaveEntry{};
        read_string(at, close + 1, "\"title_id\":", e.title_id, sizeof e.title_id);
        read_string(at, close + 1, "\"save_name\":", e.save_name, sizeof e.save_name);
        read_string(at, close + 1, "\"title_name\":", e.title_name, sizeof e.title_name);
        read_string(at, close + 1, "\"uid\":", e.user_id, sizeof e.user_id);
        e.backup = read_bool(at, close + 1, "\"backup\":");
        e.usb = read_bool(at, close + 1, "\"usb\":");
        read_string(at, close + 1, "\"path\":", e.path, sizeof e.path);
        read_string(at, close + 1, "\"owner\":", e.owner, sizeof e.owner);
        e.list_index = index++;
        if (e.title_id[0] && e.save_name[0])
        {
            ++out.count;
        }
        at = close + 1;
    }
    return true;
}

bool api_users(UserList &out)
{
    out.count = 0;
    int status = 0;
    const int n = get("/api/users", 6000, &status);
    if (n < 0 || status != 200) return false;
    const char *limit = g_body + n;
    const char *at = find_array(g_body, limit, "\"users\"");
    while (at && at < limit && out.count < 16)
    {
        const char *open = find_text(at, limit, "{");
        if (!open) break;
        const char *close = find_text(open, limit, "}");
        if (!close) break;
        UserEntry &u = out.items[out.count];
        u = UserEntry{};
        read_string(open, close + 1, "\"id\":", u.id, sizeof u.id);
        read_string(open, close + 1, "\"name\":", u.name, sizeof u.name);
        read_string(open, close + 1, "\"account_id\":", u.account_id, sizeof u.account_id);
        if (u.id[0]) ++out.count;
        at = close + 1;
    }
    return true;
}

// "&expect=" and the hex of "TITLE/save", so any save name goes through the URL as it is
static char *append_expect(char *u, char *limit, const char *expect)
{
    if (!expect || !expect[0]) return u;
    static const char kHex[] = "0123456789abcdef";
    u = append_text(u, limit, "&expect=");
    for (const unsigned char *c = reinterpret_cast<const unsigned char *>(expect); *c && limit - u > 3; ++c)
    {
        *u++ = kHex[*c >> 4];
        *u++ = kHex[*c & 15];
    }
    *u = 0;
    return u;
}

bool api_export_usb(int list_index, const char *expect, char *path, int path_cap, char *error, int capacity, bool one_file)
{
    char url[400];
    char *u = append_uint(append_text(url, url + sizeof url, "/api/export_usb?idx="), url + sizeof url,
                          static_cast<unsigned long long>(list_index));
    if (one_file) u = append_text(u, url + sizeof url, "&zip=1");
    append_expect(u, url + sizeof url, expect);
    int status = 0;
    const int n = get(url, 180000, &status);
    if (n < 0 || status != 200 || read_string(g_body, g_body + n, "\"error\":", error, capacity))
    {
        if (n < 0 || status != 200) error_from(g_body, n, status, error, capacity, "export failed");
        return false;
    }
    read_string(g_body, g_body + n, "\"path\":", path, path_cap);
    return true;
}

// a JSON string's text with its line breaks (read_string makes them spaces)
static bool read_lines(const char *start, const char *limit, const char *key, char *out, int capacity)
{
    const char *at = find_text(start, limit, key);
    if (!at || capacity <= 0) return false;
    at += text_length(key);
    while (at < limit && *at == ' ') ++at;
    if (at >= limit || *at != '"') return false;
    ++at;
    int k = 0;
    while (at < limit && *at && *at != '"' && k < capacity - 1)
    {
        if (*at == '\\' && at + 1 < limit)
        {
            ++at;
            if (*at == 'n') { out[k++] = '\n'; ++at; continue; }
            if (*at == 't') { out[k++] = ' '; ++at; continue; }
            if (*at == 'u')
            {
                char buf[5];
                const int used = utf8_from_escape(at + 1, limit, buf);
                if (used)
                {
                    for (int i = 0; buf[i] && k < capacity - 1; ++i) out[k++] = buf[i];
                    at += 1 + (used > 0 ? used : -used);
                    continue;
                }
            }
        }
        out[k++] = *at++;
    }
    out[k] = '\0';
    return true;
}

bool api_get_json(const char *path, char *out, int capacity, char *error, int error_cap)
{
    int status = 0;
    const int n = get(path, 300000, &status);
    // an "error" that's empty isn't one
    if (n < 0 || status != 200 || (read_string(g_body, g_body + n, "\"error\":", error, error_cap) && error[0]))
    {
        if (n < 0 || status != 200) error_from(g_body, n, status, error, error_cap, "no answer");
        return false;
    }
    const int k = n < capacity - 1 ? n : capacity - 1;
    for (int i = 0; i < k; ++i) out[i] = g_body[i];
    out[k] = '\0';
    return true;
}

bool api_bring_sources(int list_index, const char *expect, char *out, int capacity, char *error, int error_cap)
{
    char url[400];
    append_expect(append_uint(append_text(url, url + sizeof url, "/api/bring_sources?idx="), url + sizeof url,
                              static_cast<unsigned long long>(list_index)), url + sizeof url, expect);
    int status = 0;
    const int n = get(url, 60000, &status);
    if (n < 0 || status != 200 || read_string(g_body, g_body + n, "\"error\":", error, error_cap))
    {
        if (n < 0 || status != 200) error_from(g_body, n, status, error, error_cap, "couldn't look for files");
        return false;
    }
    char *w = out, *end = out + capacity;
    *w = 0;
    const char *limit = g_body + n;
    const char *at = find_array(g_body, limit, "\"sources\"");
    while (at && at < limit)
    {
        while (at < limit && (*at == ' ' || *at == ',' || *at == '\n')) ++at;
        if (at >= limit || *at != '{') break;
        const char *close = find_text(at + 1, limit, "}");
        if (!close) break;
        char id[2200], label[160];
        if (read_string(at, close + 1, "\"id\":", id, sizeof id) && read_string(at, close + 1, "\"label\":", label, sizeof label) &&
            end - w > text_length(id) + text_length(label) + 3)
        {
            w = append_text(append_text(append_text(append_text(w, end, id), end, "\t"), end, label), end, "\n");
        }
        at = close + 1;
    }
    return true;
}

bool api_bring_in(int list_index, const char *expect, const char *src, bool dry, char *text, int text_cap, char *error,
                  int error_cap)
{
    static char url[3000];
    char *u = append_uint(append_text(url, url + sizeof url, "/api/bring_in?idx="), url + sizeof url,
                          static_cast<unsigned long long>(list_index));
    u = append_text(append_text(u, url + sizeof url, "&src="), url + sizeof url, src);
    if (dry) u = append_text(u, url + sizeof url, "&dry=1");
    append_expect(u, url + sizeof url, expect);
    int status = 0;
    const int n = get(url, 600000, &status);
    if (n < 0 || status != 200 || read_string(g_body, g_body + n, "\"error\":", error, error_cap))
    {
        if (n < 0 || status != 200) error_from(g_body, n, status, error, error_cap, dry ? "couldn't match the files" : "couldn't bring the files in");
        return false;
    }
    text[0] = 0;
    read_lines(g_body, g_body + n, "\"text\":", text, text_cap);
    char warning[300];
    if (read_string(g_body, g_body + n, "\"warning\":", warning, sizeof warning))
        append_text(append_text(text + text_length(text), text + text_cap, "\n"), text + text_cap, warning);
    return true;
}

bool api_transfer(int list_index, const char *expect, const char *uid, const char *aid, const char *tid, char *message,
                  int capacity)
{
    char url[400];
    char *u = append_text(append_uint(append_text(url, url + sizeof url, "/api/mount_copy?idx="), url + sizeof url,
                                      static_cast<unsigned long long>(list_index)), url + sizeof url, "&keep=1");
    append_expect(u, url + sizeof url, expect);
    int status = 0;
    int n = get(url, 60000, &status);
    if (n < 0 || status != 200 || read_string(g_body, g_body + n, "\"error\":", message, capacity))
    {
        if (n < 0 || status != 200) error_from(g_body, n, status, message, capacity, "couldn't open a copy of the save");
        return false;
    }
    for (int attempt = 0; attempt < 2; ++attempt)
    {
        char *at = append_text(url, url + sizeof url, "/api/import_finish?uid=");
        at = append_text(at, url + sizeof url, uid);
        // an account that isn't on this console: the signed copy goes to the USB drive, never over this user's save
        if (aid && aid[0]) at = append_text(append_text(append_text(at, url + sizeof url, "&aid="), url + sizeof url, aid), url + sizeof url, "&usb=1");
        if (tid && tid[0]) at = append_text(append_text(at, url + sizeof url, "&tid="), url + sizeof url, tid);
        if (attempt) append_text(at, url + sizeof url, "&force=1");
        n = get(url, 120000, &status);
        if (n >= 0 && status == 200 && find_text(g_body, g_body + n, "\"sfo_zeroed\":true") && !attempt)
        {
            continue; // the save has no readable param.sfo: install it from the save's own entry
        }
        break;
    }
    if (n < 0 || status != 200 || read_string(g_body, g_body + n, "\"error\":", message, capacity))
    {
        if (n < 0 || status != 200) error_from(g_body, n, status, message, capacity, "couldn't install the copy");
        get("/api/unmount", 20000, &status);
        return false;
    }
    message[0] = 0;
    if (!read_string(g_body, g_body + n, "\"warning\":", message, capacity)) read_string(g_body, g_body + n, "\"note\":", message, capacity);
    return true;
}

// the save api_mount opened ("TITLE/save"), sent with each edit so Save Manager refuses it if another save was opened
static char g_open_expect[128];

// path?expect=<hex of the open save>
static const char *edit_url(const char *path)
{
    static char url[400];
    char *u = append_text(url, url + sizeof url, path);
    if (g_open_expect[0]) append_expect(u, url + sizeof url, g_open_expect);
    for (char *c = url; *c; ++c)
        if (*c == '&') { *c = '?'; break; } // the first parameter
    return url;
}

bool api_mount(int list_index, const char *expect, char *error, int capacity)
{
    copy_text(g_open_expect, sizeof g_open_expect, expect ? expect : "");
    char path[400];
    append_expect(append_uint(append_text(path, path + sizeof path, "/api/mount?idx="), path + sizeof path,
                              static_cast<unsigned long long>(list_index)), path + sizeof path, expect);
    int status = 0;
    const int n = get(path, 25000, &status);
    if (n < 0 || status != 200 || read_string(g_body, g_body + n, "\"error\":", error, capacity))
    {
        if (n < 0 || status != 200)
        {
            error_from(g_body, n, status, error, capacity, "mount failed");
        }
        return false;
    }
    return true;
}

bool api_unmount(char *error, int capacity)
{
    int status = 0;
    const int n = get("/api/unmount", 25000, &status);
    if (n < 0 || status != 200)
    {
        error_from(g_body, n, status, error, capacity, "unmount failed");
        return false;
    }
    if (!read_bool(g_body, g_body + n, "\"ok\":"))
    {
        error_from(g_body, n, status, error, capacity, "unmount failed");
        return false;
    }
    return true;
}

bool api_gta_inspect(GtaState &state, char *error, int capacity)
{
    int status = 0;
    const int n = get("/api/gta6/inspect", 45000, &status);
    if (n < 0 || status != 200)
    {
        error_from(g_body, n, status, error, capacity, "inspect failed");
        return false;
    }
    if (!gta_parse_inspect(g_body, n, state))
    {
        copy_text(error, capacity, state.error[0] ? state.error : "inspect failed");
        return false;
    }
    return true;
}

bool api_gta_stat_present(const char *base, const char *qualifier, const char *owner)
{
    char path[192];
    char *at = path;
    char *limit = path + sizeof path;
    at = append_text(at, limit, "/api/gta6/stat?base=");
    at = append_text(at, limit, base);
    at = append_text(at, limit, "&qualifier=");
    at = append_text(at, limit, qualifier);
    at = append_text(at, limit, "&owner=");
    append_text(at, limit, owner);
    int status = 0;
    const int n = get(path, 9000, &status);
    return n >= 0 && status == 200 && read_bool(g_body, g_body + n, "\"ok\":");
}

bool api_gta_apply(const char *body, char *message, int capacity)
{
    int status = 0;
    const int n = post(edit_url("/api/gta6/apply"), body, 25000, &status);
    if (n < 0 || status != 200 || !read_bool(g_body, g_body + n, "\"ok\":"))
    {
        error_from(g_body, n, status, message, capacity, "the save rejected the edit");
        return false;
    }
    if (!read_string(g_body, g_body + n, "\"snapshot\":", message, capacity))
    {
        message[0] = '\0';
    }
    return true;
}

bool api_game_inspect(GenericState &state, char *error, int capacity)
{
    int status = 0;
    const int n = get("/api/game/inspect", 45000, &status);
    if (n < 0 || status != 200)
    {
        error_from(g_body, n, status, error, capacity, status == 404 ? "editing this game needs the latest Flan Saves payload"
                                                                      : "the save couldn't be read");
        return false;
    }
    if (!generic_parse(g_body, n, state))
    {
        copy_text(error, capacity, state.error);
        return false;
    }
    return true;
}

bool api_game_apply(const char *body, char *message, int capacity)
{
    int status = 0;
    const int n = post(edit_url("/api/game/apply"), body, 90000, &status);
    if (n < 0 || status != 200 || !read_bool(g_body, g_body + n, "\"ok\":"))
    {
        error_from(g_body, n, status, message, capacity, "the save rejected the edit");
        return false;
    }
    if (!read_string(g_body, g_body + n, "\"snapshot\":", message, capacity))
    {
        message[0] = '\0';
    }
    return true;
}

static bool raw_node(const char *route, const char *section, const char *path, int offset, char *out, int capacity, int *len, char *error, int error_cap);
bool api_gta_raw(const char *section, const char *path, int offset, char *out, int capacity, int *len, char *error, int error_cap)
{
    return raw_node("/api/gta6/raw", section, path, offset, out, capacity, len, error, error_cap);
}
bool api_game_raw(const char *section, const char *path, int offset, char *out, int capacity, int *len, char *error, int error_cap)
{
    return raw_node("/api/game/raw", section, path, offset, out, capacity, len, error, error_cap);
}
static bool raw_node(const char *route, const char *section, const char *path, int offset, char *out, int capacity, int *len, char *error, int error_cap)
{
    char url[3400];
    char *at = append_text(url, url + sizeof url, route);
    const bool find = section && same_text(section, "?find");   // the search: path is the text to find
    if (find)
    {
        at = append_text(at, url + sizeof url, "?find=");
        static const char hex[] = "0123456789ABCDEF";
        for (const char *p = path ? path : ""; *p && at < url + sizeof url - 4; ++p)
        {
            const unsigned char c = static_cast<unsigned char>(*p);
            if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.')
                *at++ = static_cast<char>(c);
            else
            {
                *at++ = '%';
                *at++ = hex[c >> 4];
                *at++ = hex[c & 15];
            }
        }
        *at = '\0';
    }
    else if (section && section[0])
    {
        at = append_text(at, url + sizeof url, "?section=");
        at = append_text(at, url + sizeof url, section);
        at = append_text(at, url + sizeof url, "&path=");
        static const char hex[] = "0123456789ABCDEF";
        for (const char *p = path ? path : "[]"; *p && at < url + sizeof url - 4; ++p)
        {
            const unsigned char c = static_cast<unsigned char>(*p);
            if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.')
            {
                *at++ = static_cast<char>(c);
            }
            else
            {
                *at++ = '%';
                *at++ = hex[c >> 4];
                *at++ = hex[c & 15];
            }
        }
        *at = '\0';
        at = append_text(at, url + sizeof url, "&offset=");
        at = append_uint(at, url + sizeof url, static_cast<unsigned long long>(offset < 0 ? 0 : offset));
    }
    int status = 0;
    const int n = get(url, 20000, &status);
    if (n < 0 || status != 200 || !read_bool(g_body, g_body + n, "\"ok\":"))
    {
        error_from(g_body, n, status, error, error_cap, "the save data couldn't be read");
        return false;
    }
    const char *r = find_text(g_body, g_body + n, "\"raw\":");
    if (!r)
    {
        copy_text(error, error_cap, "the save data couldn't be read");
        return false;
    }
    r += 6;
    int k = static_cast<int>(g_body + n - r);
    if (k > capacity - 1) k = capacity - 1;
    for (int i = 0; i < k; ++i) out[i] = r[i];
    out[k] = '\0';
    *len = k;
    return true;
}

// Each console user's own savedata.db, so a second user's saves (a shared console) get their own dates and titles.
bool api_save_meta(SaveList &list)
{
    bool any = false;
    for (int i = 0; i < list.count; ++i)
    {
        const char *uid = list.items[i].user_id;
        bool seen = !uid[0];
        for (int k = 0; k < i && !seen; ++k) seen = same_text(list.items[k].user_id, uid);
        if (seen) continue;
        char url[64];
        append_text(append_text(url, url + sizeof url, "/api/save_meta?uid="), url + sizeof url, uid);
        int status = 0;
        const int n = get(url, 6000, &status);
        if (n < 0 || status != 200 || !read_bool(g_body, g_body + n, "\"ok\":"))
        {
            continue; // older Save Manager without the route: labels still work
        }
        any = true;
        merge_save_meta(list, g_body, n, uid);
        const char *off = find_text(g_body, g_body + n, "\"utc_offset\":");
        if (!off) continue;
        const char *c = off + 13;
        const bool negative = *c == '-';
        c += negative ? 1 : 0;
        long long v = 0;
        while (*c >= '0' && *c <= '9')
        {
            v = v * 10 + (*c++ - '0');
        }
        set_utc_offset(negative ? -v : v);
    }
    return any;
}

bool api_gta_named_stats(GtaState &state)
{
    int status = 0;
    const int n = get("/api/gta6/named_stats", 12000, &status);
    if (n < 0 || status != 200 || !read_bool(g_body, g_body + n, "\"ok\":"))
    {
        state.named_count = 0;
        state.named_ok = false;
        return false;
    }
    return parse_named_stats(g_body, n, state);
}

bool api_gta_stat_value(const char *base, const char *qualifier, const char *owner, long long *value)
{
    char path[192];
    char *at = path;
    char *limit = path + sizeof path;
    at = append_text(at, limit, "/api/gta6/stat?base=");
    at = append_text(at, limit, base);
    at = append_text(at, limit, "&qualifier=");
    at = append_text(at, limit, qualifier);
    at = append_text(at, limit, "&owner=");
    append_text(at, limit, owner);
    int status = 0;
    const int n = get(path, 9000, &status);
    if (n < 0 || status != 200 || !read_bool(g_body, g_body + n, "\"ok\":"))
    {
        return false;
    }
    unsigned long long v = 0;
    if (!read_uint(g_body, g_body + n, "\"value\":", &v))
    {
        return false;
    }
    *value = static_cast<long long>(v);
    return true;
}

bool api_gta_snapshots(SnapshotList &out)
{
    int status = 0;
    const int n = get("/api/gta6/snapshots", 9000, &status);
    if (n < 0 || status != 200)
    {
        out = SnapshotList{};
        return false;
    }
    return parse_snapshots(g_body, n, out);
}

bool api_gta_restore(const char *id, char *message, int capacity)
{
    char body[160];
    char *at = append_text(body, body + sizeof body, "{\"confirm\":true,\"id\":\"");
    at = append_text(at, body + sizeof body, id);
    append_text(at, body + sizeof body, "\"}");
    int status = 0;
    const int n = post(edit_url("/api/gta6/restore"), body, 25000, &status);
    if (n < 0 || status != 200 || !read_bool(g_body, g_body + n, "\"ok\":"))
    {
        error_from(g_body, n, status, message, capacity, "restore failed");
        return false;
    }
    return true;
}

unsigned long long app_ms()
{
    return sceKernelGetProcessTime() / 1000;
}

bool api_save_log(char *place, int place_cap, bool *on_usb, char *error, int error_cap)
{
    app_log_flush();
    int status = 0;
    const int n = get("/api/diag/save", 30000, &status);
    if (n < 0 || status != 200)
    {
        copy_text(error, error_cap, "Flan Saves didn't answer.");
        return false;
    }
    const char *limit = g_body + n;
    if (read_string(g_body, limit, "\"error\":", error, error_cap))
    {
        return false;
    }
    char where[16] = {0};
    read_string(g_body, limit, "\"where\":", where, sizeof where);
    *on_usb = same_text(where, "usb");
    read_string(g_body, limit, *on_usb ? "\"path\":" : "\"url\":", place, place_cap);
    return true;
}

} // namespace se
