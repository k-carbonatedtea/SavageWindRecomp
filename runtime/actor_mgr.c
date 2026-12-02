// Each newline-delimited SPAWN request gets one reply. The socket thread submits owned data
// to the game-thread queue, and joins before the runtime tears down a boot.
#ifdef __linux__
#define _GNU_SOURCE
#endif
#include "local_socket.h"
#include <errno.h>
#include <limits.h>
#include <locale.h>
#include <math.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#ifdef __APPLE__
#include <xlocale.h>
#endif

#include "actor_mgr.h"
#include "actor_catalog.h"
#include "actor_live.h"
#include "actor_spawn.h"
#include "rt.h"
#include "wire_json.h"
#include "weather.h"
#include "region_atmosphere.h"

enum { MAX_CLIENTS = 4, MAX_LINE = 4096, MAX_PARAMS = ACTOR_SPAWN_MAX_PARAMS, MAX_NOTICE_FIELDS = 3 };
typedef struct {
    LocalSocket socket;
    char input[MAX_LINE + 1], reply[192];
    size_t used, remaining, sent;
    uint64_t ticket;
    char *large_reply;
    bool close_after;
} Client;

#ifdef _WIN32
static _locale_t wire_locale;
#define wire_float(text, end) _strtof_l(text, end, wire_locale)
#else
static locale_t wire_locale;
#define wire_float(text, end) strtof_l(text, end, wire_locale)
#endif

static LocalSocket listener = BAD_SOCKET;
static pthread_t thread;
static atomic_bool running;

static bool parse_number(const char *text, float *number) {
    char *end;
    *number = wire_float(text, &end);
    return end != text && !*end && isfinite(*number) &&
           strspn(text, "+-0123456789.eE") == strlen(text);
}

static int hex_digit(unsigned char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
}

static bool valid_utf8(const unsigned char *text) {
    while (*text) {
        unsigned char lead = *text++;
        if (lead < 0x80) continue;
        int remaining;
        uint32_t point;
        if (lead >= 0xc2 && lead <= 0xdf) { remaining = 1; point = lead & 0x1f; }
        else if (lead >= 0xe0 && lead <= 0xef) { remaining = 2; point = lead & 0x0f; }
        else if (lead >= 0xf0 && lead <= 0xf4) { remaining = 3; point = lead & 0x07; }
        else return false;
        int width = remaining;
        while (remaining--) {
            unsigned char next = *text++;
            if ((next & 0xc0) != 0x80) return false;
            point = (point << 6) | (next & 0x3f);
        }
        if ((width == 2 && point < 0x800) || (width == 3 && point < 0x10000) ||
            (point >= 0xd800 && point <= 0xdfff) || point > 0x10ffff) return false;
    }
    return true;
}

static const char *parse_text(const char *data, char *out, size_t capacity, const char *too_long) {
    size_t used = 0;
    while (*data) {
        unsigned char c = (unsigned char)*data++;
        if (c == '%') {
            if (!data[0] || !data[1]) return "invalid string escape";
            int high = hex_digit((unsigned char)data[0]), low = hex_digit((unsigned char)data[1]);
            if (high < 0 || low < 0) return "invalid string escape";
            c = (unsigned char)((high << 4) | low);
            data += 2;
        }
        if (!c) return "string cannot contain NUL";
        if (used + 1 >= capacity) return too_long;
        out[used++] = (char)c;
    }
    out[used] = 0;
    return valid_utf8((const unsigned char *)out) ? NULL : "invalid UTF-8 string";
}

static const char *parse_param(char *text, ActorSpawn *req) {
    char *value = strchr(text, '=');
    if (!value) return "expected key=type:value";
    *value++ = 0;
    size_t length = strlen(text);
    if (!length || length >= sizeof req->params[0].key ||
        strspn(text, "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz_") != length)
        return "invalid parameter key";
    for (int i = 0; i < req->param_count; i++)
        if (!strcmp(req->params[i].key, text)) return "duplicate parameter key";
    char *data = strchr(value, ':');
    if (!data) return "expected key=type:value";
    *data++ = 0;
    ActorSpawnParam *param = &req->params[req->param_count];
    memcpy(param->key, text, length + 1);
    if (!strcmp(value, "string")) {
        param->type = ACTOR_PARAM_STRING;
        const char *error = parse_text(data, param->value.string, sizeof param->value.string, "string exceeds 95 bytes");
        if (error) return error;
    } else if (!strcmp(value, "i32")) {
        char *end;
        errno = 0;
        long number = strtol(data, &end, 10);
        if (end == data || *end || errno == ERANGE || number < INT32_MIN || number > INT32_MAX)
            return "invalid i32 parameter";
        param->type = ACTOR_PARAM_INT;
        param->value.integer = (int32_t)number;
    } else if (!strcmp(value, "float")) {
        param->type = ACTOR_PARAM_FLOAT;
        if (!parse_number(data, &param->value.number)) return "invalid float parameter";
    } else if (!strcmp(value, "bool")) {
        param->type = ACTOR_PARAM_BOOL;
        if (strcmp(data, "true") && strcmp(data, "false")) return "invalid bool parameter";
        param->value.boolean = !strcmp(data, "true");
    } else if (!strcmp(value, "vec3")) {
        param->type = ACTOR_PARAM_VEC3;
        for (int i = 0; i < 3; i++) {
            char *comma = strchr(data, ',');
            if ((i < 2 && !comma) || (i == 2 && comma)) return "invalid vec3 parameter";
            if (comma) *comma = 0;
            if (!parse_number(data, &param->value.vector[i])) return "invalid vec3 parameter";
            if (comma) data = comma + 1;
        }
    } else return "unknown parameter type";
    req->param_count++;
    return NULL;
}

static const char *parse_notice(char *text, ActorSpawn *req, unsigned *seen) {
    char *value = strchr(text, '=');
    if (!value) return "expected notice metadata=value";
    *value++ = 0;
    unsigned field;
    if (!strcmp(text, "@notice")) field = 1;
    else if (!strcmp(text, "@name")) field = 2;
    else if (!strcmp(text, "@mute")) field = 4;
    else return "unknown notice metadata";
    if (*seen & field) return "duplicate notice metadata";
    *seen |= field;
    if (field == 1) return parse_text(value, req->notice.text, sizeof req->notice.text, "notice exceeds 511 bytes");
    if (field == 2) return parse_text(value, req->notice.display_name, sizeof req->notice.display_name, "display name exceeds 127 bytes");
    if (strcmp(value, "true") && strcmp(value, "false")) return "notice mute must be true or false";
    req->notice.muted = !strcmp(value, "true");
    return NULL;
}

static const char *parse_spawn(char *line, ActorSpawn *req) {
    char *args[14 + MAX_PARAMS + MAX_NOTICE_FIELDS], *save = NULL;
    size_t argc = 0;
    for (char *s = strtok_r(line, " \t\r", &save); s; s = strtok_r(NULL, " \t\r", &save)) {
        if (argc == 14 + MAX_PARAMS + MAX_NOTICE_FIELDS) return "too many fields";
        args[argc++] = s;
    }
    if (argc < 14 || strcmp(args[0], "SPAWN")) return "expected SPAWN version name mode x y z rx ry rz sx sy sz count";
    bool notice = !strcmp(args[1], "3");
    bool extended = notice || !strcmp(args[1], "2");
    if (!extended && strcmp(args[1], "1")) return "unsupported protocol version";
    if (!extended && argc != 14) return "SPAWN 1 does not accept parameters";
    if (!notice && argc > 14 + MAX_PARAMS) return "too many fields";
    size_t name_len = strlen(args[2]);
    if (name_len >= sizeof req->name || strspn(args[2], "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz_") != name_len)
        return "invalid actor name";
    memcpy(req->name, args[2], name_len + 1);
    req->front = extended && !strcmp(args[3], "front");
    req->relative = req->front || !strcmp(args[3], "relative");
    if (!req->relative && strcmp(args[3], "world")) return "expected relative, world or SPAWN 2 front";

    float *vectors[] = {req->position, req->rotation, req->scale};
    for (int i = 0; i < 9; i++) {
        const char *s = args[4 + i];
        float value;
        if (!parse_number(s, &value)) return "invalid transform";
        if (i >= 6 && value <= 0) return "scale must be positive";
        vectors[i / 3][i % 3] = value;
    }
    const char *s = args[13];
    char *end;
    long count = strtol(s, &end, 10);
    if (*end || end == s || count < 1 || count > 32) return "count must be 1..32";
    req->count = (int)count;
    unsigned metadata_seen = 0;
    for (size_t i = 14; i < argc; i++) {
        bool metadata = notice && args[i][0] == '@';
        if (!metadata && req->param_count == MAX_PARAMS) return "too many actor parameters";
        const char *error = metadata ? parse_notice(args[i], req, &metadata_seen) : parse_param(args[i], req);
        if (error) return error;
    }
    return NULL;
}

static bool wire_uint(const char *s, unsigned limit, unsigned *out) {
    if (!s || !*s || strspn(s, "0123456789") != strlen(s)) return false;
    errno = 0;
    unsigned long n = strtoul(s, NULL, 10);
    if (errno || n > limit) return false;
    *out = (unsigned)n;
    return true;
}

static const char *catalog_reply(const char *gen, const char *index, char **out) {
    unsigned generation, offset;
    if (!wire_uint(gen, UINT_MAX, &generation) || !wire_uint(index, INT_MAX, &offset))
        return "invalid catalog generation or offset";
    ActorCatalogEntry rows[ACTOR_CATALOG_PAGE_MAX];
    ActorCatalogPage page;
    const char *error = actor_catalog_page(generation, (int)offset, ACTOR_CATALOG_PAGE_MAX, rows, &page);
    if (error) return error;
    Json response = {0};
    char prefix[112];
    snprintf(prefix, sizeof prefix, "{\"generation\":%u,\"total\":%d,\"items\":[", page.generation, page.total);
    text(&response, prefix);
    for (int i = 0; i < page.count; i++) {
        text(&response, i ? ",{\"category\":" : "{\"category\":");
        string(&response, actor_catalog_category(rows[i].category));
        text(&response, ",\"actor\":"); string(&response, rows[i].actor);
        text(&response, ",\"name\":"); string(&response, rows[i].name);
        text(&response, "}");
    }
    text(&response, "]}\n");
    if (response.bad) { free(response.s); return "catalog response exceeds available space"; }
    *out = response.s;
    return NULL;
}

static const char *live_command(char *line, Client *c) {
    char *args[5], *save = NULL;
    int n = 0;
    for (char *s = strtok_r(line, " \t\r", &save); s; s = strtok_r(NULL, " \t\r", &save)) {
        if (n == 5) return "too many command arguments";
        args[n++] = s;
    }
    if (n < 3 || strcmp(args[1], "1")) return "expected command version 1";
    if (!strcmp(args[0], "CATALOG"))
        return n == 4 ? catalog_reply(args[2], args[3], &c->large_reply) : "expected CATALOG 1 generation offset";
    ActorLiveCommand cmd = {0};
    cmd.weather = !strcmp(args[0], "WEATHER");
    cmd.atmosphere = !strcmp(args[0], "ATMOSPHERE");
    if (cmd.weather || cmd.atmosphere) {
        if (n != 3 && n != 4) return cmd.weather ?
            "expected WEATHER 1 key [@notice=text]" : "expected ATMOSPHERE 1 key [@notice=text]";
        if (cmd.weather) {
            cmd.weather_setting = weather_find(args[2]);
            if (cmd.weather_setting < 0) return "unknown weather key";
        } else {
            cmd.atmosphere_setting = region_atmosphere_find(args[2]);
            if (cmd.atmosphere_setting < 0) return "unknown regional atmosphere key";
        }
        if (n == 4) {
            if (strncmp(args[3], "@notice=", 8)) return "expected @notice=text";
            const char *error = parse_text(args[3] + 8, cmd.notice, sizeof cmd.notice, "notice exceeds 511 bytes");
            if (error) return error;
        }
        return actor_live_submit(&cmd, &c->ticket);
    }
    if (!parse_number(args[2], &cmd.radius) || cmd.radius <= 0) return "radius must be positive and finite";
    cmd.strike = !strcmp(args[0], "STRIKE");
    if (cmd.strike) {
        if (n < 4) return "expected STRIKE 1 radius damage|defeat [@notice=text]";
        cmd.defeat = !strcmp(args[3], "defeat");
        if (!cmd.defeat) {
            unsigned damage;
            if (!wire_uint(args[3], INT_MAX, &damage) || !damage) return "damage must be a positive integer";
            cmd.damage = (int)damage;
        }
        if (n == 5) {
            if (strncmp(args[4], "@notice=", 8)) return "expected @notice=text";
            const char *error = parse_text(args[4] + 8, cmd.notice, sizeof cmd.notice, "notice exceeds 511 bytes");
            if (error) return error;
        }
    } else if (n != 3) return "expected SCAN 1 radius";
    return actor_live_submit(&cmd, &c->ticket);
}

// Prepare only one reply at a time. A slow reader's requests stay in its bounded receive buffer.
static void prepare_reply(Client *c) {
    if (c->remaining) return;
    free(c->large_reply);
    c->large_reply = NULL;
    const char *error = NULL;
    if (c->ticket) {
        if (!actor_live_poll(c->ticket, &c->large_reply, &error)) return;
        c->ticket = 0;
    } else {
        char *newline = memchr(c->input, '\n', c->used);
        if (!newline && c->used < sizeof c->input) return;
        ActorSpawn req = {0};
        bool parsed_spawn = false;
        if (!newline) error = "line exceeds 4096 bytes";
        else {
            size_t len = (size_t)(newline - c->input);
            *newline = 0;
            if (memchr(c->input, 0, len)) error = "unexpected NUL";
            else if (!strncmp(c->input, "SCAN ", 5) || !strncmp(c->input, "STRIKE ", 7) ||
                     !strncmp(c->input, "WEATHER ", 8) || !strncmp(c->input, "ATMOSPHERE ", 11) ||
                     !strncmp(c->input, "CATALOG ", 8))
                error = live_command(c->input, c);
            else {
                error = parse_spawn(c->input, &req);
                parsed_spawn = !error;
            }
            c->used -= len + 1;
            memmove(c->input, newline + 1, c->used);
        }
        // Also rejects an HTTP request at its first line, before reaching any commands in its body.
        c->close_after = error != NULL;
        if (parsed_spawn) error = actor_spawn_submit(&req);
        if (c->ticket) return;
    }
    if (error) snprintf(c->reply, sizeof c->reply, "ERROR %.*s\n", (int)sizeof c->reply - 8, error);
    else if (!c->large_reply) strcpy(c->reply, "QUEUED\n");
    c->remaining = strlen(c->large_reply ? c->large_reply : c->reply);
    c->sent = 0;
}

static void disconnect(Client *c) {
    if (c->ticket) actor_live_cancel(c->ticket);
    free(c->large_reply);
    close_socket(c->socket);
    *c = (Client){.socket = BAD_SOCKET};
}

static void accept_client(Client clients[MAX_CLIENTS]) {
    LocalSocket s = accept(listener, NULL, NULL);
    if (s == BAD_SOCKET) return;
#ifdef SO_NOSIGPIPE
    int on = 1;
    if (setsockopt(s, SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof on)) { close_socket(s); return; }
#endif
    if (nonblocking(s)) {
        for (int i = 0; i < MAX_CLIENTS; i++)
            if (clients[i].socket == BAD_SOCKET) { clients[i].socket = s; return; }
    }
    close_socket(s);
}

static void *serve(void *unused) {
    (void)unused;
    Client clients[MAX_CLIENTS] = {0};
    for (int i = 0; i < MAX_CLIENTS; i++) clients[i].socket = BAD_SOCKET;
    while (atomic_load(&running)) {
        fd_set reads, writes;
        FD_ZERO(&reads); FD_ZERO(&writes);
        FD_SET(listener, &reads);
        LocalSocket high = listener;
        for (int i = 0; i < MAX_CLIENTS; i++) {
            Client *c = &clients[i];
            if (c->socket == BAD_SOCKET) continue;
            prepare_reply(c);
            if (c->remaining) FD_SET(c->socket, &writes);
            else if (c->used < sizeof c->input) FD_SET(c->socket, &reads);
            if (c->socket > high) high = c->socket;
        }
        struct timeval timeout = {0, 50000};  // a stop also wakes an idle server within 50 ms
        if (select((int)(high + 1), &reads, &writes, NULL, &timeout) <= 0) continue;
        for (int i = 0; i < MAX_CLIENTS; i++) {
            Client *c = &clients[i];
            if (c->socket == BAD_SOCKET) continue;
            if (FD_ISSET(c->socket, &writes)) {
                int flags = 0;
#ifdef MSG_NOSIGNAL
                flags = MSG_NOSIGNAL;
#endif
                const char *reply = c->large_reply ? c->large_reply : c->reply;
                int n = (int)send(c->socket, reply + c->sent, (int)c->remaining, flags);
                if (n < 0 && socket_again()) continue;
                if (n <= 0) { disconnect(c); continue; }
                c->sent += (size_t)n;
                c->remaining -= (size_t)n;
                if (!c->remaining && c->close_after) disconnect(c);
            } else if (FD_ISSET(c->socket, &reads)) {
                int n = (int)recv(c->socket, c->input + c->used, (int)(sizeof c->input - c->used), 0);
                if (n < 0 && socket_again()) continue;
                if (n <= 0) disconnect(c);
                else c->used += (size_t)n;
            }
        }
        if (FD_ISSET(listener, &reads)) accept_client(clients);
    }
    for (int i = 0; i < MAX_CLIENTS; i++)
        if (clients[i].socket != BAD_SOCKET) disconnect(&clients[i]);
    return NULL;
}

static void close_listener(void) {
#ifdef _WIN32
    if (wire_locale) _free_locale(wire_locale);
#else
    if (wire_locale) freelocale(wire_locale);
#endif
    wire_locale = NULL;
    local_listener_close(listener);
    listener = BAD_SOCKET;
}

bool actor_mgr_start(unsigned port) {
    if (!port || port > 65535 || listener != BAD_SOCKET) return false;
    listener = local_listener_open(port, MAX_CLIENTS);
    if (listener == BAD_SOCKET) { LOG("[ActorMgr] cannot listen on 127.0.0.1:%u\n", port); return false; }
#ifdef _WIN32
    wire_locale = _create_locale(LC_NUMERIC, "C");
#else
    wire_locale = newlocale(LC_NUMERIC_MASK, "C", NULL);
#endif
    atomic_store(&running, true);
    if (!wire_locale || pthread_create(&thread, NULL, serve, NULL)) {
        atomic_store(&running, false);
        close_listener();
        LOG("[ActorMgr] cannot start socket thread\n");
        return false;
    }
    LOG("[ActorMgr] listening on 127.0.0.1:%u\n", port);
    return true;
}

void actor_mgr_stop(void) {
    if (listener == BAD_SOCKET) return;
    atomic_store(&running, false);
    pthread_join(thread, NULL);
    close_listener();
}
