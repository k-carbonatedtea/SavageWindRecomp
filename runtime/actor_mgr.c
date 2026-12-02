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
#include "actor_icon.h"
#include "actor_catalog.h"
#include "actor_id.h"
#include "actor_live.h"
#include "actor_event.h"
#include "actor_spawn.h"
#include "services/game_files.h"
#include "rt.h"
#include "wire_json.h"
#include "weather.h"
#include "region_atmosphere.h"

enum { MAX_CLIENTS = 4, MAX_LINE = 4096, MAX_PARAMS = ACTOR_SPAWN_MAX_PARAMS, MAX_NOTICE_FIELDS = 3 };
// Longest permitted envelope, excluding its inner command.
#define MAX_QUEUE_PREFIX (sizeof("QUEUE 2 18446744073709551615 1 15000 ") - 1)
typedef struct {
    LocalSocket socket;
    char input[MAX_QUEUE_PREFIX + MAX_LINE + 1], reply[192];
    size_t used, remaining, sent, binary_length;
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
    if (!actor_id_valid(args[2]))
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

static bool wire_token(const char *s, uint64_t *out) {
    if (!s || !*s) return false;
    uint64_t token = 0;
    for (; *s; s++) {
        unsigned digit = (unsigned)(*s - '0');
        if (digit > 9 || token > (UINT64_MAX - digit) / 10) return false;
        token = token * 10 + digit;
    }
    *out = token;
    return token != 0;
}

static const char *effect_command(char *line, Client *c) {
    char *args[5], *save = NULL;
    int n = 0;
    for (char *s = strtok_r(line, " \t\r", &save); s; s = strtok_r(NULL, " \t\r", &save)) {
        if (n == 5) return "too many effect arguments";
        args[n++] = s;
    }
    bool status = !strcmp(args[0], "EFFECT");
    if (n < 3 || strcmp(args[1], "1")) return "expected effect command version 1";
    bool atmosphere = !strcmp(args[0], "ATMOSPHERE_END");
    uint64_t token;
    if (status) {
        if (n != 4 || (strcmp(args[2], "weather") && strcmp(args[2], "atmosphere")))
            return "expected EFFECT 1 weather|atmosphere token";
        atmosphere = !strcmp(args[2], "atmosphere");
        if (!wire_token(args[3], &token)) return "invalid effect token";
        return actor_live_effect_status(atmosphere, token, &c->large_reply);
    }
    if (n != 3 && n != 4) return "expected WEATHER_END/ATMOSPHERE_END 1 token [@notice=text]";
    if (!wire_token(args[2], &token)) return "invalid effect token";
    char notice[512] = {0};
    if (n == 4) {
        if (strncmp(args[3], "@notice=", 8)) return "expected @notice=text";
        const char *error = parse_text(args[3] + 8, notice, sizeof notice, "notice exceeds 511 bytes");
        if (error) return error;
    }
    return actor_live_effect_end(atmosphere, token, notice, &c->large_reply);
}

static const char *catalog_reply(int version, const char *gen, const char *index, char **out) {
    unsigned generation, offset;
    if (!wire_uint(gen, UINT_MAX, &generation) || !wire_uint(index, INT_MAX, &offset))
        return "invalid catalog generation or offset";
    ActorCatalogEntry rows[ACTOR_CATALOG_PAGE_MAX];
    ActorCatalogPage page;
    const char *error = actor_catalog_page_version(version, generation, (int)offset, ACTOR_CATALOG_PAGE_MAX, rows, &page);
    if (error) return error;
    Json response = {0};
    char prefix[112];
    snprintf(prefix, sizeof prefix, "{\"generation\":%u,\"total\":%d,", page.generation, page.total);
    text(&response, prefix);
    if (version == 2) {
        text(&response, "\"authoritative\":true,\"language\":"); string(&response, page.language);
        text(&response, ",");
    }
    text(&response, "\"items\":[");
    for (int i = 0; i < page.count; i++) {
        text(&response, i ? ",{\"category\":" : "{\"category\":");
        string(&response, actor_catalog_category(rows[i].category));
        text(&response, ",\"actor\":"); string(&response, rows[i].actor);
        text(&response, ",\"name\":"); string(&response, rows[i].name);
        if (version == 2) {
            text(&response, ",\"chinese_name\":"); string(&response, rows[i].chinese_name);
            text(&response, ",\"original_name\":"); string(&response, rows[i].original_name);
            text(&response, ",\"name_source\":");
            string(&response, rows[i].name_source == ACTOR_NAME_MOD ? "mod" : rows[i].name_source == ACTOR_NAME_GAME ? "game" : "id");
            text(&response, ",\"source\":"); string(&response, rows[i].mod ? "mod" : "game");
        }
        text(&response, "}");
    }
    text(&response, "]}\n");
    if (response.bad) { free(response.s); return "catalog response exceeds available space"; }
    *out = response.s;
    return NULL;
}

static const char *inventory_command(char *line, Client *c, const ActorNoticeOptions *options) {
    char *args[8], *save = NULL;
    int n = 0;
    for (char *s = strtok_r(line, " \t\r", &save); s; s = strtok_r(NULL, " \t\r", &save)) {
        if (n == 8) return "too many inventory arguments";
        args[n++] = s;
    }
    if (n < 6 || n > 8 || strcmp(args[1], "1"))
        return "expected INVENTORY 1 add|remove actor|random|slot|equipped target count [@notice=text] [@name=text]";
    ActorLiveCommand cmd = {.inventory=true};
    ActorInventoryCommand *inv = &cmd.inventory_command;
    inv->remove = !strcmp(args[2], "remove");
    if (!inv->remove && strcmp(args[2], "add")) return "expected inventory add or remove";
    if (!strcmp(args[3], "actor")) inv->selector = INVENTORY_ACTOR;
    else if (!strcmp(args[3], "random")) inv->selector = INVENTORY_RANDOM;
    else if (!strcmp(args[3], "slot")) inv->selector = INVENTORY_SLOT;
    else if (!strcmp(args[3], "equipped")) inv->selector = INVENTORY_EQUIPPED;
    else return "unknown inventory selector";
    unsigned count;
    if (!wire_uint(args[5], inv->remove ? 1 : 99, &count) || !count) return "invalid inventory count";
    inv->count = (int)count;
    if (!inv->remove && inv->selector != INVENTORY_ACTOR) return "inventory add needs an actor";
    if (inv->selector == INVENTORY_ACTOR) {
        size_t length = strlen(args[4]);
        if (!actor_id_valid(args[4]))
            return "invalid inventory actor";
        memcpy(inv->actor, args[4], length + 1);
    } else {
        if (inv->selector == INVENTORY_SLOT) {
            char *slot = strchr(args[4], ':');
            unsigned position;
            if (!slot) return "inventory slot needs category:position";
            *slot++ = 0;
            if (!wire_uint(slot, 420, &position) || !position) return "inventory position must be 1..420";
            inv->slot = (int)position;
        }
        inv->category = actor_inventory_category(args[4]);
        if (inv->category < 0) return "unknown inventory category";
        if (inv->selector == INVENTORY_EQUIPPED && inv->category == INVENTORY_EQUIPMENT)
            return "equipped selection needs a weapon, bow or shield category";
    }
    bool have_notice = false, have_name = false;
    for (int i = 6; i < n; i++) {
        char *out;
        size_t capacity;
        const char *too_long;
        if (!strncmp(args[i], "@notice=", 8) && !have_notice) {
            out = cmd.notice, capacity = sizeof cmd.notice, too_long = "notice exceeds 511 bytes";
            have_notice = true;
        } else if (!strncmp(args[i], "@name=", 6) && !have_name) {
            out = inv->display_name, capacity = sizeof inv->display_name, too_long = "display name exceeds 127 bytes";
            have_name = true;
        } else return "expected unique @notice=text or @name=text";
        const char *error = parse_text(strchr(args[i], '=') + 1, out, capacity, too_long);
        if (error) return error;
    }
    if (options) {
        cmd.notice_options = *options;
        return actor_spawn_submit_action(&cmd);
    }
    return actor_live_submit(&cmd, &c->ticket);
}

static const char *live_command(char *line, Client *c, const ActorNoticeOptions *options) {
    char *args[6], *save = NULL;
    int n = 0;
    for (char *s = strtok_r(line, " \t\r", &save); s; s = strtok_r(NULL, " \t\r", &save)) {
        if (n == 6) return "too many command arguments";
        args[n++] = s;
    }
    bool timed = n > 1 && (!strcmp(args[0], "WEATHER") || !strcmp(args[0], "ATMOSPHERE")) && !strcmp(args[1], "2");
    bool external = n > 1 && (!strcmp(args[0], "WEATHER") || !strcmp(args[0], "ATMOSPHERE")) && !strcmp(args[1], "3");
    bool catalog_v2 = n > 1 && !strcmp(args[0], "CATALOG") && !strcmp(args[1], "2");
    if (n < 3 || (!timed && !external && !catalog_v2 && strcmp(args[1], "1"))) return "expected command version 1";
    if (!strcmp(args[0], "CATALOG"))
        return n == 4 ? catalog_reply(catalog_v2 ? 2 : 1, args[2], args[3], &c->large_reply) : "expected CATALOG 1|2 generation offset";
    ActorLiveCommand cmd = {0};
    cmd.event = !strcmp(args[0], "EVENT");
    cmd.weather = !strcmp(args[0], "WEATHER");
    cmd.atmosphere = !strcmp(args[0], "ATMOSPHERE");
    if (cmd.event) {
        if (n != 4 && n != 5) return "expected EVENT 1 flow entry [@notice=text]";
        const char *error = actor_event_validate(args[2], args[3]);
        if (error) return error;
        if (!actor_event_available()) return "native EventFlow requests are unavailable for this game library";
        strcpy(cmd.event_flow, args[2]);
        strcpy(cmd.event_entry, args[3]);
    } else if (cmd.weather || cmd.atmosphere) {
        if (external) {
            if (n != 4 && n != 5) return "expected WEATHER/ATMOSPHERE 3 key token [@notice=text]";
            if (!wire_token(args[3], &cmd.effect_token)) return "invalid effect token";
        } else if (timed) {
            if (n < 4) return "expected WEATHER/ATMOSPHERE 2 key seconds [@notice=text] [@finish=text]";
            if (!wire_uint(args[3], 86400, &cmd.effect_seconds) || !cmd.effect_seconds)
                return "effect duration must be 1..86400 seconds";
        } else if (n != 3 && n != 4) return cmd.weather ?
                "expected WEATHER 1 key [@notice=text]" : "expected ATMOSPHERE 1 key [@notice=text]";
        if (cmd.weather) {
            cmd.weather_setting = weather_find(args[2]);
            if (cmd.weather_setting < 0) return "unknown weather key";
        } else {
            cmd.atmosphere_setting = region_atmosphere_find(args[2]);
            if (cmd.atmosphere_setting < 0) return "unknown regional atmosphere key";
        }
    } else {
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
        } else if (n != 3) return "expected SCAN 1 radius";
    }
    int notice_at = cmd.event || cmd.strike || timed || external ? 4 : 3;
    bool have_notice = false, have_finish = false;
    for (int i = notice_at; i < n; i++) {
        char *out;
        if (!strncmp(args[i], "@notice=", 8) && !have_notice) {
            out = cmd.notice;
            have_notice = true;
        } else if (timed && !strncmp(args[i], "@finish=", 8) && !have_finish) {
            out = cmd.finish_notice;
            have_finish = true;
        } else return timed ? "expected unique @notice=text or @finish=text" : "expected @notice=text";
        const char *error = parse_text(args[i] + 8, out, sizeof cmd.notice, "notice exceeds 511 bytes");
        if (error) return error;
    }
    const char *error = actor_live_effect_register(&cmd);
    if (error) return error;
    if (options) {
        cmd.notice_options = *options;
        c->close_after = false;
        error = actor_spawn_submit_action(&cmd);
    } else error = actor_live_submit(&cmd, &c->ticket);
    if (error) actor_live_effect_cancel(cmd.atmosphere, cmd.effect_token);
    return error;
}

// The socket buffer may not have a newline or a NUL yet. Advance only past a
// complete unsigned decimal field and its space, including for a full-width ID.
static bool queue_number(char **next, char *end, size_t digits, uint64_t *out) {
    char *s = *next;
    char *space = memchr(s, ' ', (size_t)(end - s));
    if (!space || space == s || (size_t)(space - s) > digits) return false;
    uint64_t n = 0;
    for (; s < space; s++) {
        unsigned d = (unsigned)(*s - '0');
        if (d > 9 || n > (UINT64_MAX - d) / 10) return false;
        n = n * 10 + d;
    }
    *out = n;
    *next = space + 1;
    return true;
}

static const char *queue_header(char **command, char *end, ActorNoticeOptions *options) {
    char *p = *command;
    if (end - p < 6 || memcmp(p, "QUEUE ", 6)) return NULL;
    if (end - p < 8 || p[7] != ' ' || (p[6] != '1' && p[6] != '2')) return "expected QUEUE version 1 or 2";
    if (p[6] == '2') {
        p += 8;
        uint64_t sound, duration;
        if (!queue_number(&p, end, 20, &options->group) || !options->group) return "invalid notification group";
        if (!queue_number(&p, end, 1, &sound) || sound > 1) return "notification sound must be 0 or 1";
        if (!queue_number(&p, end, 5, &duration) || (duration && (duration < 500 || duration > 15000)))
            return "notification duration must be 0 or 500..15000 ms";
        options->silent = sound == 0;
        options->duration_ms = (int)duration;
    } else p += 8;
    *command = p;
    return NULL;
}

static const char *dispatch(Client *c, char *line, const ActorNoticeOptions *options) {
    if (!options && (!strncmp(line, "EFFECT ", 7) || !strncmp(line, "WEATHER_END ", 12) || !strncmp(line, "ATMOSPHERE_END ", 15))) {
        const char *error = effect_command(line, c);
        if (!error) c->close_after = false;
        return error;
    }
    if (!strncmp(line, "INVENTORY ", 10)) {
        const char *error = inventory_command(line, c, options);
        if (!error) c->close_after = false;
        return error;
    }
    if (!options && (!strcmp(line, "STATUS 1") || !strcmp(line, "STATUS 2"))) {
        const char *status = "ACTORMGR 1\n";
        if (line[7] == '2') status = fs_game_files_open() ? "ACTORMGR 2 1\n" : "ACTORMGR 2 0\n";
        c->large_reply = strdup(status);
        return c->large_reply ? NULL : "out of memory";
    }
    if (!options && !strncmp(line, "ICON 1 ", 7))
        return actor_icon_reply(line + 7, &c->large_reply, &c->binary_length);
    bool action = !strncmp(line, "STRIKE ", 7) || !strncmp(line, "WEATHER ", 8) || !strncmp(line, "ATMOSPHERE ", 11) || !strncmp(line, "EVENT ", 6);
    if (action || (!options && (!strncmp(line, "SCAN ", 5) || !strncmp(line, "CATALOG ", 8)))) {
        const char *error = live_command(line, c, options);
        if (!error) c->close_after = false;
        return error;
    }
    if (options && strncmp(line, "SPAWN ", 6)) return "expected queued SPAWN, STRIKE, WEATHER, ATMOSPHERE, INVENTORY or EVENT";
    ActorSpawn req = {0};
    const char *error = parse_spawn(line, &req);
    if (error) return error;
    c->close_after = false;
    if (!options) return actor_spawn_submit(&req);
    req.notice.options = *options;
    return actor_spawn_submit_card(&req);
}

// Prepare only one reply at a time. A slow reader's requests stay in its bounded receive buffer.
static void prepare_reply(Client *c) {
    if (c->remaining) return;
    free(c->large_reply);
    c->large_reply = NULL;
    c->binary_length = 0;
    const char *error = NULL;
    if (c->ticket) {
        if (!actor_live_poll(c->ticket, &c->large_reply, &error)) return;
        c->ticket = 0;
    } else {
        char *newline = memchr(c->input, '\n', c->used);
        size_t len = newline ? (size_t)(newline - c->input) : c->used;
        if (!newline && len <= MAX_LINE) return;
        char *command = c->input;
        ActorNoticeOptions options = {0};
        error = queue_header(&command, c->input + len, &options);
        if ((size_t)(c->input + len - command) > MAX_LINE) error = "line exceeds 4096 bytes";
        if (!newline && !error) return;
        // Malformed lines close the connection before a following command can run.
        // Once parsed, a queue admission error leaves the connection available.
        c->close_after = true;
        if (!error) {
            *newline = 0;
            if (memchr(c->input, 0, len)) error = "unexpected NUL";
            else error = dispatch(c, command, command == c->input ? NULL : &options);
            c->used -= len + 1;
            memmove(c->input, newline + 1, c->used);
        }
        if (c->ticket) return;
    }
    if (error) snprintf(c->reply, sizeof c->reply, "ERROR %.*s\n", (int)sizeof c->reply - 8, error);
    else if (!c->large_reply) strcpy(c->reply, "QUEUED\n");
    c->remaining = c->binary_length ? c->binary_length : strlen(c->large_reply ? c->large_reply : c->reply);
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
