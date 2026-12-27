// ActorMgr over real loopback TCP with a synthetic game-thread queue.
#include "../runtime/local_socket.h"
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <process.h>
#else
#include <sys/wait.h>
#include <unistd.h>
#endif

#include "../runtime/actor_mgr.h"
#include "../runtime/actor_spawn.h"
#include "../runtime/actor_catalog.h"
#include "../runtime/actor_live.h"
#include "../runtime/weather.h"
#include "../runtime/region_atmosphere.h"

uint64_t rt_log_bytes;  // (rt.h's LOG: runtime/dispatch.c)
void rt_log_capped(void) {}

#define CHECK(cond) do { if (!(cond)) { fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #cond); exit(1); } } while (0)
static atomic_int submitted;
static atomic_bool catalog_ready;
bool fs_game_files_open(void) { return atomic_load(&catalog_ready); }
int actor_inventory_category(const char *key) {
    static const char *const keys[] = {"weapon", "bow", "shield", "sword", "lsword", "spear", "equipment"};
    for (int i = 0; i < INVENTORY_CATEGORY_COUNT; i++) if (!strcmp(key, keys[i])) return i;
    return -1;
}
static ActorLiveCommand last_live;
static atomic_int event_requests;
bool actor_event_available(void) { return true; }
const char *actor_event_validate(const char *flow, const char *entry) {
    return !strcmp(flow, "Synthetic_Event") && !strcmp(entry, "Synthetic_Entry") ? NULL : "invalid event flow or entry";
}
static int weather_requests;
static int atmosphere_requests;
static atomic_int timed_requests;
static atomic_int external_requests;
static atomic_int effect_registrations, effect_queries, effect_ends;
const char *actor_live_effect_register(const ActorLiveCommand *cmd) {
    if (cmd->effect_token) {
        CHECK(cmd->effect_token == UINT64_MAX || cmd->effect_token == 123);
        CHECK(!cmd->effect_seconds && !cmd->finish_notice[0]);
        atomic_fetch_add(&effect_registrations, 1);
    }
    return NULL;
}
void actor_live_effect_cancel(bool atmosphere, uint64_t token) { (void)atmosphere; (void)token; }
const char *actor_live_effect_status(bool atmosphere, uint64_t token, char **reply) {
    CHECK(token == UINT64_MAX && atmosphere);
    atomic_fetch_add(&effect_queries, 1);
    *reply = strdup("{\"state\":\"active\",\"started\":true,\"elapsed_ms\":1234}\n");
    return NULL;
}
const char *actor_live_effect_end(bool atmosphere, uint64_t token, const char *notice, char **reply) {
    CHECK(token == UINT64_MAX && atmosphere);
    CHECK(!strcmp(notice, "finish %n"));
    atomic_fetch_add(&effect_ends, 1);
    *reply = strdup("{\"expired\":true}\n");
    return NULL;
}
static atomic_int inventory_requests;
static atomic_int queued_cards;
static const char *const atmosphere_keys[] = {"region", "sand_dust", "dense_fog", "heat_haze"};
int region_atmosphere_find(const char *key) {
    for (int i = 0; i < 4; i++) if (!strcmp(key, atmosphere_keys[i])) return i;
    return -1;
}
static const char *const weather_keys[] = {"game", "no_rain", "no_storms", "clear", "cloudy", "rain",
    "heavy_rain", "snow", "heavy_snow", "thunderstorm", "thunder_rain", "sun_shower"};
int weather_find(const char *key) {
    for (int i = 0; i < 12; i++) if (!strcmp(key, weather_keys[i])) return i;
    return -1;
}
const char *actor_spawn_submit_action(const ActorLiveCommand *cmd) {
    if (cmd->effect_token) {
        int index = atomic_fetch_add(&external_requests, 1);
        CHECK(index == 0 ? cmd->weather : cmd->atmosphere);
        CHECK(cmd->effect_token == (index == 0 ? UINT64_MAX : 123));
        CHECK(!cmd->effect_seconds && !cmd->finish_notice[0]);
        CHECK(!strcmp(cmd->notice, "external start"));
        CHECK(cmd->notice_options.group == 42 && cmd->notice_options.silent);
        return NULL;
    }
    if (cmd->inventory) {
        int index = atomic_fetch_add(&inventory_requests, 1);
        CHECK(cmd->notice_options.group == 44 && cmd->notice_options.silent);
        CHECK(cmd->inventory_command.count == (index ? 1 : 3));
        CHECK(cmd->inventory_command.remove == (index != 0));
        CHECK(cmd->inventory_command.selector == index);
        if (!index) {
            CHECK(!strcmp(cmd->inventory_command.actor, "Weapon_Sword_Fixture"));
            CHECK(!strcmp(cmd->inventory_command.display_name, "ASCII Chinese label"));
            CHECK(!strcmp(cmd->notice, "{name}/{actor}"));
        }
        else CHECK(cmd->inventory_command.category == INVENTORY_WEAPON);
        if (index == 2) CHECK(cmd->inventory_command.slot == 2);
        return NULL;
    }
    if (cmd->event) {
        CHECK(!strcmp(cmd->event_flow, "Synthetic_Event") && !strcmp(cmd->event_entry, "Synthetic_Entry"));
        CHECK(cmd->notice_options.group == 43 && cmd->notice_options.silent && cmd->notice_options.duration_ms == 1500);
        CHECK(!strcmp(cmd->notice, "event %n"));
        atomic_fetch_add(&event_requests, 1);
        return NULL;
    }
    if (cmd->effect_seconds) {
        int index = atomic_fetch_add(&timed_requests, 1);
        CHECK(cmd->effect_seconds == (index ? 60 : 30));
        CHECK(index ? cmd->atmosphere : cmd->weather);
        CHECK(!strcmp(cmd->notice, "start") && !strcmp(cmd->finish_notice, "finish %n"));
        CHECK(cmd->notice_options.group == 42 && cmd->notice_options.silent);
        return NULL;
    }
    int index = atomic_fetch_add(&queued_cards, 1);
    if (index > 7) {
        CHECK(cmd->notice_options.group == 42 && cmd->notice_options.silent);
        if (index == 8) CHECK(cmd->strike && cmd->notice_options.duration_ms == 0);
        else if (index == 9) CHECK(cmd->weather && cmd->notice_options.duration_ms == 500);
        else CHECK(index == 10 && cmd->atmosphere && cmd->notice_options.duration_ms == 15000);
        return NULL;
    }
    CHECK(!cmd->notice_options.group && !cmd->notice_options.silent && !cmd->notice_options.duration_ms);
    if (index == 0)
        CHECK(cmd->strike && !cmd->defeat && cmd->radius == 12.5f && cmd->damage == 99 && !strcmp(cmd->notice, "{hit}"));
    else if (index == 2)
        CHECK(cmd->weather && cmd->weather_setting == weather_find("rain") && !strcmp(cmd->notice, "one two"));
    else if (index == 3) {
        CHECK(cmd->weather && cmd->weather_setting == weather_find("clear"));
        return "queue is full";
    } else if (index == 4)
        CHECK(cmd->atmosphere && cmd->atmosphere_setting == region_atmosphere_find("dense_fog") && !cmd->notice[0]);
    else {
        CHECK(index == 5 && cmd->strike && cmd->defeat && cmd->radius == 20 && !cmd->notice[0]);
    }
    return NULL;
}
const char *actor_spawn_submit_card(const ActorSpawn *req) {
    int index = atomic_fetch_add(&queued_cards, 1);
    CHECK(!strcmp(req->name, "DeckChest") && req->count == 32);
    if (index == 7) CHECK(req->notice.options.group == UINT64_MAX && !req->notice.options.silent && req->notice.options.duration_ms == 15000);
    else {
        CHECK(index == 1 || index == 6);
        CHECK(!req->notice.options.group && !req->notice.options.silent && !req->notice.options.duration_ms);
    }
    CHECK(req->front && req->relative && req->param_count == 1);
    CHECK(!strcmp(req->params[0].key, "DropActor") && !strcmp(req->params[0].value.string, "Apple"));
    return NULL;
}
const char *actor_live_submit(const ActorLiveCommand *cmd, uint64_t *ticket) {
    CHECK(!cmd->notice_options.group && !cmd->notice_options.silent && !cmd->notice_options.duration_ms);
    last_live = *cmd;
    *ticket = 42;
    return NULL;
}
bool actor_live_poll(uint64_t ticket, char **reply, const char **error) {
    CHECK(ticket == 42);
    (void)error;
    if (last_live.effect_token) {
        CHECK(last_live.weather && last_live.effect_token == 123 && !last_live.effect_seconds);
        *reply = strdup("{\"weather\":\"rain\",\"status\":\"applied\"}\n");
        return true;
    }
    if (last_live.atmosphere) {
        CHECK(last_live.atmosphere_setting == atmosphere_requests % 4);
        CHECK(!strcmp(last_live.notice, atmosphere_requests < 4 ? "weather %n" : ""));
        atmosphere_requests++;
        *reply = strdup("{\"atmosphere\":\"test\",\"status\":\"applied\"}\n");
        return true;
    }
    if (last_live.weather) {
        CHECK(last_live.weather_setting == weather_requests % 12);
        CHECK(!strcmp(last_live.notice, weather_requests < 12 ? "weather %n" : ""));
        weather_requests++;
        *reply = strdup("{\"weather\":\"test\",\"status\":\"applied\"}\n");
        return true;
    }
    CHECK(last_live.radius == 12.5f);
    if (last_live.strike)
        CHECK(last_live.damage == 99 && !last_live.defeat && !strcmp(last_live.notice, "{count}"));
    *reply = strdup(last_live.strike ? "{\"matched\":1,\"hit\":1,\"killed\":1}\n" : "[]\n");
    return true;
}
void actor_live_cancel(uint64_t ticket) { CHECK(ticket == 42); }
const char *actor_icon_reply(const char *id, char **out, size_t *length) {
    CHECK(!strcmp(id, "Test"));
    const char image[] = "ICON 1 rgba 1 1 4\n\0\x80\x00\xff";
    *length = sizeof image - 1;
    *out = malloc(*length);
    memcpy(*out, image, *length);
    return NULL;
}
const char *actor_catalog_category(int category) { CHECK(category == ACTORCAT_SWORD); return "sword"; }
const char *actor_catalog_page(unsigned generation, int offset, int limit, ActorCatalogEntry *rows, ActorCatalogPage *page) {
    CHECK(!generation && !offset && limit == ACTOR_CATALOG_PAGE_MAX);
    *page = (ActorCatalogPage){.generation=5, .total=1, .count=1, .next=-1};
    rows[0] = (ActorCatalogEntry){.actor="Test", .name="a\"b", .category=ACTORCAT_SWORD};
    return NULL;
}
const char *actor_catalog_page_version(int version, unsigned generation, int offset, int limit,
                                      ActorCatalogEntry *rows, ActorCatalogPage *page) {
    CHECK(version == 1 || version == 2);
    const char *error = actor_catalog_page(generation, offset, limit, rows, page);
    strcpy(page->language, "CNzh");
    strcpy(rows[0].original_name, "Original");
    strcpy(rows[0].chinese_name, "Chinese");
    rows[0].name_source = ACTOR_NAME_MOD;
    rows[0].mod = true;
    return error;
}
static const char request[] = "SPAWN 1 Synthetic_1 relative 0.25 -2 3 45 90 -180 1 0.5 2 32\r\n";
static const char refused[] = "SPAWN 1 Synthetic_1 world 0 0 0 0 0 0 1 1 1 1\n";
static const char typed[] = "SPAWN 2 Synthetic_Typed front 0.25 -2 3 45 90 -180 1 0.5 2 32 "
    "EquipItem1=string:Weapon_Sword_004 DropActor=string:Item_Fruit_A "
    "Integer=i32:-2147483648 Number=float:1.25 Flag=bool:true Vector=vec3:1,-2,3.5 "
    "Label=string:%E9%A3%8E%20A%25%3A%3D Empty=string:\n";

const char *actor_spawn_submit(const ActorSpawn *r) {
    atomic_fetch_add(&submitted, 1);
    bool extended = !strcmp(r->name, "Synthetic_Typed") || !strcmp(r->name, "Synthetic_Sender");
    if (!strcmp(r->name, "Synthetic_Notice")) {
        CHECK(!strcmp(r->notice.text, "{name} {actor} {count} %n") && !r->notice.muted);
        CHECK(!strcmp(r->notice.display_name, "\xe4\xb8\xad\xe6\x96\x87"));
        CHECK(r->param_count == ACTOR_SPAWN_MAX_PARAMS && r->count == 1 && r->front && r->relative);
        for (int i = 0; i < r->param_count; i++)
            CHECK(r->params[i].type == ACTOR_PARAM_BOOL && r->params[i].value.boolean);
        return NULL;
    }
    if (!strcmp(r->name, "Synthetic-Wide")) {
        CHECK(r->param_count == 11 && r->count == 1);
        CHECK(!strcmp(r->params[0].value.string, "FireArrow"));
        CHECK(!strcmp(r->params[1].value.string, "Weapon_Bow_035"));
        CHECK(!strcmp(r->params[2].value.string, "BokoblinPipe"));
        CHECK(r->params[3].type == ACTOR_PARAM_BOOL && r->params[3].value.boolean);
        CHECK(r->params[4].type == ACTOR_PARAM_BOOL && !r->params[4].value.boolean);
        for (int i = 5; i < 8; i++) CHECK(r->params[i].type == ACTOR_PARAM_INT && r->params[i].value.integer == i);
        for (int i = 8; i < 11; i++) CHECK(r->params[i].type == ACTOR_PARAM_FLOAT && r->params[i].value.number == i + 0.5f);
        return NULL;
    }
    if (!strcmp(r->name, "Synthetic_Muted")) {
        CHECK(r->notice.muted && !r->notice.text[0] && !r->notice.display_name[0]);
        CHECK(r->param_count == 0 && r->count == 1);
        return NULL;
    }
    CHECK(extended || !strcmp(r->name, "Synthetic_1") || !strcmp(r->name, "Synthetic_Limits"));
    if (!r->relative) return "world unavailable";
    if (!strcmp(r->name, "Synthetic_Limits")) {
        CHECK(r->param_count == 1 && strlen(r->params[0].key) == 47);
        CHECK(r->params[0].type == ACTOR_PARAM_STRING && strlen(r->params[0].value.string) == 95);
        return NULL;
    }
    CHECK(r->position[0] == 0.25f && r->position[1] == -2 && r->position[2] == 3);
    CHECK(r->rotation[0] == 45 && r->rotation[1] == 90 && r->rotation[2] == -180);
    CHECK(r->scale[0] == 1 && r->scale[1] == 0.5f && r->scale[2] == 2);
    CHECK(r->count == 32);
    CHECK(r->front == extended);
    CHECK(r->param_count == (extended ? 8 : 0));
    if (extended) {
        if (!strcmp(r->name, "Synthetic_Sender")) {
            CHECK(!strcmp(r->notice.text, "{name}={count}%%") && !r->notice.muted);
            CHECK(!strcmp(r->notice.display_name, "External_Name"));
        } else CHECK(!r->notice.text[0] && !r->notice.display_name[0] && !r->notice.muted);
        CHECK(!strcmp(r->params[0].key, "EquipItem1") && r->params[0].type == ACTOR_PARAM_STRING);
        CHECK(!strcmp(r->params[0].value.string, "Weapon_Sword_004"));
        CHECK(!strcmp(r->params[1].key, "DropActor") && r->params[1].type == ACTOR_PARAM_STRING);
        CHECK(!strcmp(r->params[1].value.string, "Item_Fruit_A"));
        CHECK(r->params[2].type == ACTOR_PARAM_INT && r->params[2].value.integer == INT32_MIN);
        CHECK(r->params[3].type == ACTOR_PARAM_FLOAT && r->params[3].value.number == 1.25f);
        CHECK(r->params[4].type == ACTOR_PARAM_BOOL && r->params[4].value.boolean);
        CHECK(r->params[5].type == ACTOR_PARAM_VEC3 && r->params[5].value.vector[0] == 1);
        CHECK(r->params[5].value.vector[1] == -2 && r->params[5].value.vector[2] == 3.5f);
        CHECK(r->params[6].type == ACTOR_PARAM_STRING);
        const char *label = !strcmp(r->name, "Synthetic_Sender") ? "two words%" : "\xe9\xa3\x8e A%:=";
        CHECK(!strcmp(r->params[6].value.string, label));
        CHECK(r->params[7].type == ACTOR_PARAM_STRING && !r->params[7].value.string[0]);
    }
    return NULL;
}

static LocalSocket connect_client(unsigned port) {
    LocalSocket s = socket(AF_INET, SOCK_STREAM, 0);
    CHECK(s != BAD_SOCKET);
    struct sockaddr_in addr = {0};
    addr.sin_family = AF_INET;
    addr.sin_port = htons((uint16_t)port);
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    CHECK(connect(s, (struct sockaddr *)&addr, sizeof addr) == 0);
#ifdef _WIN32
    DWORD timeout = 2000;
#else
    struct timeval timeout = {2, 0};
#endif
    CHECK(!setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char *)&timeout, sizeof timeout));
    return s;
}

static void send_bytes(LocalSocket s, const char *data, size_t size) {
    while (size) {
        int n = (int)send(s, data, (int)size, 0);
        CHECK(n > 0);
        data += n;
        size -= (size_t)n;
    }
}

static void expect_line(LocalSocket s, const char *expected) {
    char line[256];
    for (size_t i = 0; i + 1 < sizeof line; i++) {
        CHECK(recv(s, line + i, 1, 0) == 1);
        if (line[i] == '\n') {
            line[i + 1] = 0;
            if (strcmp(line, expected)) fprintf(stderr, "expected: %sreceived: %s", expected, line);
            CHECK(!strcmp(line, expected));
            return;
        }
    }
    CHECK(0);
}

static void check_sender(const char *path, unsigned port) {
    char port_text[16];
    snprintf(port_text, sizeof port_text, "%u", port);
#ifdef _WIN32
    // The Windows CRT joins _spawnv's arguments into a command line without quoting them.
    const char *label = "\"Label=string:two words%\"";
#else
    const char *label = "Label=string:two words%";
#endif
    const char *args[] = {path, port_text, "Synthetic_Sender", "--front", "0.25", "-2", "3",
        "--rotation", "45", "90", "-180", "--scale", "1", "0.5", "2", "--count", "32",
        "--param", "EquipItem1=string:Weapon_Sword_004", "--param", "DropActor=string:Item_Fruit_A",
        "--param", "Integer=i32:-2147483648", "--param", "Number=float:1.25", "--param", "Flag=bool:true",
        "--param", "Vector=vec3:1,-2,3.5", "--param", label, "--param", "Empty=string:",
        "--notice", "{name}={count}%%", "--display-name", "External_Name", NULL};
#ifdef _WIN32
    CHECK(_spawnv(_P_WAIT, path, args) == 0);
#else
    pid_t pid = fork();
    CHECK(pid >= 0);
    if (!pid) { execv(path, (char *const *)args); _exit(127); }
    int status;
    CHECK(waitpid(pid, &status, 0) == pid && WIFEXITED(status) && !WEXITSTATUS(status));
#endif
}

int main(int argc, char **argv) {
    LocalSocket occupied = local_listener_open(0, 1);
    CHECK(occupied != BAD_SOCKET);
    struct sockaddr_in addr = {0};
    socklen_t len = sizeof addr;
    CHECK(!getsockname(occupied, (struct sockaddr *)&addr, &len));
    unsigned port = ntohs(addr.sin_port);
    CHECK(!actor_mgr_start(0) && !actor_mgr_start(65536));
    CHECK(!actor_mgr_start(port));
    local_listener_close(occupied);
    CHECK(actor_mgr_start(port));

    LocalSocket live = connect_client(port);
    send_bytes(live, "STATUS 1\n", 9);
    expect_line(live, "ACTORMGR 1\n");
    close_socket(live);
    live = connect_client(port);
    send_bytes(live, "STATUS 2\n", 9);
    expect_line(live, "ACTORMGR 2 0\n");
    close_socket(live);
    atomic_store(&catalog_ready, true);
    live = connect_client(port);
    send_bytes(live, "STATUS 2\n", 9);
    expect_line(live, "ACTORMGR 2 1\n");
    close_socket(live);
    live = connect_client(port);
    send_bytes(live, "ICON 1 Test\n", 12);
    expect_line(live, "ICON 1 rgba 1 1 4\n");
    unsigned char pixel[4];
    for (int i = 0; i < 4; i++) CHECK(recv(live, (char *)pixel + i, 1, 0) == 1);
    CHECK(!memcmp(pixel, "\0\x80\0\xff", 4));
    close_socket(live);
    live = connect_client(port);
    const char live_commands[] = "CATALOG 1 0 0\nCATALOG 2 0 0\nSCAN 1 12.5\nSTRIKE 1 12.5 99 @notice=%7Bcount%7D\n";
    send_bytes(live, live_commands, strlen(live_commands));
    expect_line(live, "{\"generation\":5,\"total\":1,\"items\":[{\"category\":\"sword\",\"actor\":\"Test\",\"name\":\"a\\\"b\"}]}\n");
    expect_line(live, "{\"generation\":5,\"total\":1,\"authoritative\":true,\"language\":\"CNzh\",\"items\":[{\"category\":\"sword\",\"actor\":\"Test\",\"name\":\"a\\\"b\",\"chinese_name\":\"Chinese\",\"original_name\":\"Original\",\"name_source\":\"mod\",\"source\":\"mod\"}]}\n");
    expect_line(live, "[]\n");
    expect_line(live, "{\"matched\":1,\"hit\":1,\"killed\":1}\n");
    close_socket(live);

    live = connect_client(port);
    for (int i = 0; i < 24; i++) {
        char command[128];
        snprintf(command, sizeof command, "WEATHER 1 %s%s\n", weather_keys[i % 12], i < 12 ? " @notice=weather%20%25n" : "");
        send_bytes(live, command, strlen(command));
        expect_line(live, "{\"weather\":\"test\",\"status\":\"applied\"}\n");
    }
    CHECK(weather_requests == 24);
    close_socket(live);
    live = connect_client(port);
    for (int i = 0; i < 8; i++) {
        char command[128];
        snprintf(command, sizeof command, "ATMOSPHERE 1 %s%s\n", atmosphere_keys[i % 4], i < 4 ? " @notice=weather%20%25n" : "");
        send_bytes(live, command, strlen(command));
        expect_line(live, "{\"atmosphere\":\"test\",\"status\":\"applied\"}\n");
    }
    CHECK(atmosphere_requests == 8);
    close_socket(live);

    LocalSocket events = connect_client(port);
    const char named_event[] = "QUEUE 2 43 0 1500 EVENT 1 Synthetic_Event Synthetic_Entry @notice=event%20%25n\n";
    send_bytes(events, named_event, sizeof named_event - 1);
    expect_line(events, "QUEUED\n");
    CHECK(atomic_load(&event_requests) == 1);
    close_socket(events);

    LocalSocket inventory = connect_client(port);
    const char inventory_cards[] = "QUEUE 2 44 0 1500 INVENTORY 1 add actor Weapon_Sword_Fixture 3 @name=ASCII%20Chinese%20label @notice=%7Bname%7D/%7Bactor%7D\n"
        "QUEUE 2 44 0 1500 INVENTORY 1 remove random weapon 1\n"
        "QUEUE 2 44 0 1500 INVENTORY 1 remove slot weapon:2 1\n"
        "QUEUE 2 44 0 1500 INVENTORY 1 remove equipped weapon 1 @notice=removed%20%7Bname%7D\n";
    send_bytes(inventory, inventory_cards, sizeof inventory_cards - 1);
    for (int i = 0; i < 4; i++) expect_line(inventory, "QUEUED\n");
    CHECK(atomic_load(&inventory_requests) == 4);
    close_socket(inventory);

    LocalSocket cards = connect_client(port);
    static const char chest_card[] = "QUEUE 1 SPAWN 2 DeckChest front 0 0.2 3 0 0 0 1 1 1 32 DropActor=string:Apple";
    char deck[512];
    snprintf(deck, sizeof deck, "QUEUE 1 STRIKE 1 12.5 99 @notice=%%7Bhit%%7D\n%s\n"
             "QUEUE 1 WEATHER 1 rain @notice=one%%20two\nQUEUE 1 WEATHER 1 clear\n"
             "QUEUE 1 ATMOSPHERE 1 dense_fog\nQUEUE 1 STRIKE 1 20 defeat\n", chest_card);
    send_bytes(cards, deck, strlen(deck));
    for (int i = 0; i < 6; i++) expect_line(cards, i == 3 ? "ERROR queue is full\n" : "QUEUED\n");
    // A 4096-byte legacy command still fits when wrapped as a deck card.
    char max_card[sizeof("QUEUE 1 ") - 1 + 4096 + 1];
    memset(max_card, ' ', sizeof max_card);
    memcpy(max_card, chest_card, sizeof chest_card - 1);
    max_card[sizeof max_card - 1] = '\n';
    send_bytes(cards, max_card, sizeof max_card);
    expect_line(cards, "QUEUED\n");
    max_card[sizeof max_card - 1] = ' ';
    send_bytes(cards, max_card, sizeof max_card);
    expect_line(cards, "ERROR line exceeds 4096 bytes\n");
    close_socket(cards);
    CHECK(atomic_load(&queued_cards) == 7);

    cards = connect_client(port);
    static const char longest_header[] = "QUEUE 2 18446744073709551615 1 15000 ";
    send_bytes(cards, longest_header, sizeof longest_header - 1);
    max_card[sizeof max_card - 1] = '\n';
    send_bytes(cards, max_card + 8, sizeof max_card - 8);
    expect_line(cards, "QUEUED\n");
    const char grouped[] = "QUEUE 2 42 0 0 STRIKE 1 20 defeat\n"
                           "QUEUE 2 42 0 500 WEATHER 1 rain\n"
                           "QUEUE 2 42 0 15000 ATMOSPHERE 1 dense_fog\n";
    send_bytes(cards, grouped, sizeof grouped - 1);
    for (int i = 0; i < 3; i++) expect_line(cards, "QUEUED\n");
    const char timed[] = "QUEUE 2 42 0 0 WEATHER 2 rain 30 @notice=start @finish=finish%20%25n\n"
                         "QUEUE 2 42 0 0 ATMOSPHERE 2 dense_fog 60 @finish=finish%20%25n @notice=start\n";
    send_bytes(cards, timed, sizeof timed - 1);
    for (int i = 0; i < 2; i++) expect_line(cards, "QUEUED\n");
    CHECK(atomic_load(&timed_requests) == 2);
    const char external[] = "QUEUE 2 42 0 0 WEATHER 3 rain 18446744073709551615 @notice=external%20start\n"
        "QUEUE 2 42 0 0 ATMOSPHERE 3 dense_fog 123 @notice=external%20start\n"
        "WEATHER 3 rain 123\n"
        "EFFECT 1 atmosphere 18446744073709551615\n"
        "ATMOSPHERE_END 1 18446744073709551615 @notice=finish%20%25n\n";
    send_bytes(cards, external, sizeof external - 1);
    expect_line(cards, "QUEUED\n");
    expect_line(cards, "QUEUED\n");
    expect_line(cards, "{\"weather\":\"rain\",\"status\":\"applied\"}\n");
    expect_line(cards, "{\"state\":\"active\",\"started\":true,\"elapsed_ms\":1234}\n");
    expect_line(cards, "{\"expired\":true}\n");
    CHECK(atomic_load(&external_requests) == 2 && atomic_load(&effect_registrations) == 3);
    CHECK(atomic_load(&effect_queries) == 1 && atomic_load(&effect_ends) == 1);
    send_bytes(cards, "QUEUE 2 1 1 0 ", sizeof("QUEUE 2 1 1 0 ") - 1);
    max_card[sizeof max_card - 1] = ' ';
    send_bytes(cards, max_card + 8, sizeof max_card - 8);
    expect_line(cards, "ERROR line exceeds 4096 bytes\n");
    close_socket(cards);
    CHECK(atomic_load(&queued_cards) == 11);

    LocalSocket partial = connect_client(port);
    send_bytes(partial, request, 16);
    LocalSocket pipeline = connect_client(port);
    char two[sizeof request + sizeof refused];
    snprintf(two, sizeof two, "%s%s", refused, request);
    send_bytes(pipeline, two, strlen(two));
    expect_line(pipeline, "ERROR world unavailable\n");
    expect_line(pipeline, "QUEUED\n");
    CHECK(atomic_load(&submitted) == 2);
    send_bytes(partial, request + 16, strlen(request) - 16);
    expect_line(partial, "QUEUED\n");
    close_socket(partial); close_socket(pipeline);

    LocalSocket extended = connect_client(port);
    send_bytes(extended, typed, strlen(typed));
    expect_line(extended, "QUEUED\n");
    close_socket(extended);
    static const char notice_request[] = "SPAWN 3 Synthetic_Notice front 0 0 0 0 0 0 1 1 1 1 "
        "A=bool:true B=bool:true C=bool:true D=bool:true E=bool:true F=bool:true G=bool:true H=bool:true "
        "I=bool:true J=bool:true K=bool:true L=bool:true M=bool:true N=bool:true O=bool:true P=bool:true "
        "@notice=%7Bname%7D%20%7Bactor%7D%20%7Bcount%7D%20%25n @name=%E4%B8%AD%E6%96%87 @mute=false\n";
    static const char wide_request[] = "SPAWN 2 Synthetic-Wide relative 0 0 0 0 0 0 1 1 1 1 "
        "Arrow=string:FireArrow Bow=string:Weapon_Bow_035 Pipe=string:BokoblinPipe A=bool:true B=bool:false "
        "C=i32:5 D=i32:6 E=i32:7 F=float:8.5 G=float:9.5 H=float:10.5\n";
    static const char mute_request[] = "SPAWN 3 Synthetic_Muted relative 0 0 0 0 0 0 1 1 1 1 @mute=true\n";
    extended = connect_client(port);
    send_bytes(extended, wide_request, strlen(wide_request));
    expect_line(extended, "QUEUED\n");
    send_bytes(extended, notice_request, strlen(notice_request));
    expect_line(extended, "QUEUED\n");
    send_bytes(extended, mute_request, strlen(mute_request));
    expect_line(extended, "QUEUED\n");
    close_socket(extended);
    char limit_request[256], key[48], value[96];
    memset(key, 'K', sizeof key - 1); key[sizeof key - 1] = 0;
    memset(value, 's', sizeof value - 1); value[sizeof value - 1] = 0;
    snprintf(limit_request, sizeof limit_request, "SPAWN 2 Synthetic_Limits relative 0 0 0 0 0 0 1 1 1 1 %s=string:%s\n", key, value);
    extended = connect_client(port);
    send_bytes(extended, limit_request, strlen(limit_request));
    expect_line(extended, "QUEUED\n");
    close_socket(extended);
    char exact_line[4097];
    memset(exact_line, ' ', sizeof exact_line);
    memcpy(exact_line, limit_request, strlen(limit_request) - 1);
    exact_line[sizeof exact_line - 1] = '\n';
    extended = connect_client(port);
    send_bytes(extended, exact_line, sizeof exact_line);
    expect_line(extended, "QUEUED\n");
    close_socket(extended);
    if (argc > 1) check_sender(argv[1], port);
    int accepted = argc > 1 ? 10 : 9;
    CHECK(atomic_load(&submitted) == accepted);

    static const struct { const char *bad, *error; } cases[] = {
        {"WEATHER 3 rain\n", "ERROR expected WEATHER/ATMOSPHERE 3 key token [@notice=text]\n"},
        {"WEATHER 3 rain 0\n", "ERROR invalid effect token\n"},
        {"ATMOSPHERE 3 dense_fog 18446744073709551616\n", "ERROR invalid effect token\n"},
        {"WEATHER 3 rain -1\n", "ERROR invalid effect token\n"},
        {"WEATHER 3 rain 1 @finish=finished\n", "ERROR expected @notice=text\n"},
        {"EFFECT 1 cloud 123\n", "ERROR expected EFFECT 1 weather|atmosphere token\n"},
        {"EFFECT 1 weather 0\n", "ERROR invalid effect token\n"},
        {"WEATHER_END 1 0\n", "ERROR invalid effect token\n"},
        {"WEATHER_END 1 123 @notice=%00\n", "ERROR string cannot contain NUL\n"},
        {"QUEUE 1 WEATHER_END 1 123\n", "ERROR expected queued SPAWN, STRIKE, WEATHER, ATMOSPHERE, INVENTORY or EVENT\n"},
        {"QUEUE 1 INVENTORY 1 add actor Test 1 @name=one @name=two\n", "ERROR expected unique @notice=text or @name=text\n"},
        {"QUEUE 1 INVENTORY 1 add actor Test 1 @name=%00\n", "ERROR string cannot contain NUL\n"},
        {"QUEUE 1 INVENTORY 1 add actor Test 1 @notice=one @notice=two\n", "ERROR expected unique @notice=text or @name=text\n"},
        {"QUEUE 1 EVENT 1 Synthetic_Event\n", "ERROR expected EVENT 1 flow entry [@notice=text]\n"},
        {"QUEUE 1 EVENT 1 ../bad Synthetic_Entry\n", "ERROR invalid event flow or entry\n"},
        {"QUEUE 1 EVENT 1 Synthetic_Event Synthetic_Entry @notice=%00\n", "ERROR string cannot contain NUL\n"},
        {"QUEUE 3 STRIKE 1 1 defeat\n", "ERROR expected QUEUE version 1 or 2\n"},
        {"QUEUE 2 STRIKE 1 1 defeat\n", "ERROR invalid notification group\n"},
        {"QUEUE 2 0 0 0 WEATHER 1 rain\n", "ERROR invalid notification group\n"},
        {"QUEUE 2 18446744073709551616 1 0 WEATHER 1 rain\n", "ERROR invalid notification group\n"},
        {"QUEUE 2 12 2 0 WEATHER 1 rain\n", "ERROR notification sound must be 0 or 1\n"},
        {"QUEUE 2 12 0 499 WEATHER 1 rain\n", "ERROR notification duration must be 0 or 500..15000 ms\n"},
        {"QUEUE 2 12 0 15001 WEATHER 1 rain\n", "ERROR notification duration must be 0 or 500..15000 ms\n"},
        {"QUEUE 2 12 0 -1 WEATHER 1 rain\n", "ERROR notification duration must be 0 or 500..15000 ms\n"},
        {"QUEUE 2 12 0 1500 SCAN 1 5\n", "ERROR expected queued SPAWN, STRIKE, WEATHER, ATMOSPHERE, INVENTORY or EVENT\n"},
        {"QUEUE 1 SCAN 1 5\n", "ERROR expected queued SPAWN, STRIKE, WEATHER, ATMOSPHERE, INVENTORY or EVENT\n"},
        {"QUEUE 1 CATALOG 1 0 0\n", "ERROR expected queued SPAWN, STRIKE, WEATHER, ATMOSPHERE, INVENTORY or EVENT\n"},
        {"QUEUE 1 WEATHER 1 mist\n", "ERROR unknown weather key\n"},
        {"QUEUE 1 ATMOSPHERE 1 dense_fog @notice=%00\n", "ERROR string cannot contain NUL\n"},
        {"QUEUE 1 STRIKE 1 4 0\n", "ERROR damage must be a positive integer\n"},
        {"QUEUE 1 SPAWN 1 A world 0 0 0 0 0 0 1 1 1 33\n", "ERROR count must be 1..32\n"},
        {"WEATHER 2 clear\n", "ERROR expected WEATHER/ATMOSPHERE 2 key seconds [@notice=text] [@finish=text]\n"},
        {"WEATHER 2 clear 0\n", "ERROR effect duration must be 1..86400 seconds\n"},
        {"WEATHER 2 clear 86401\n", "ERROR effect duration must be 1..86400 seconds\n"},
        {"WEATHER 2 clear -1\n", "ERROR effect duration must be 1..86400 seconds\n"},
        {"WEATHER 2 clear 1.5\n", "ERROR effect duration must be 1..86400 seconds\n"},
        {"WEATHER 2 clear 30 @finish=%00\n", "ERROR string cannot contain NUL\n"},
        {"WEATHER 2 clear 30 @notice=a @notice=b\n", "ERROR expected unique @notice=text or @finish=text\n"},
        {"WEATHER 1\n", "ERROR expected command version 1\n"},
        {"WEATHER 1 CLEAR\n", "ERROR unknown weather key\n"},
        {"WEATHER 1 3\n", "ERROR unknown weather key\n"},
        {"WEATHER 1 clear @name=test\n", "ERROR expected @notice=text\n"},
        {"WEATHER 1 clear @notice=a extra\n", "ERROR expected WEATHER 1 key [@notice=text]\n"},
        {"WEATHER 1 clear @notice=%00\n", "ERROR string cannot contain NUL\n"},
        {"WEATHER 1 clear @notice=%ED%A0%80\n", "ERROR invalid UTF-8 string\n"},
        {"ATMOSPHERE 2 region\n", "ERROR expected WEATHER/ATMOSPHERE 2 key seconds [@notice=text] [@finish=text]\n"},
        {"ATMOSPHERE 1 rain\n", "ERROR unknown regional atmosphere key\n"},
        {"ATMOSPHERE 1 DENSE_FOG\n", "ERROR unknown regional atmosphere key\n"},
        {"ATMOSPHERE 1 heat_haze @name=test\n", "ERROR expected @notice=text\n"},
        {"ATMOSPHERE 1 heat_haze @notice=a extra\n", "ERROR expected ATMOSPHERE 1 key [@notice=text]\n"},
        {"SPAWN 4 Test relative 0 0 0 0 0 0 1 1 1 1\n", "ERROR unsupported protocol version\n"},
        {"SPAWN 3 Test relative 0 0 0 0 0 0 1 1 1 1 @notice=%00\n", "ERROR string cannot contain NUL\n"},
        {"SPAWN 3 Test relative 0 0 0 0 0 0 1 1 1 1 @notice=%ED%A0%80\n", "ERROR invalid UTF-8 string\n"},
        {"SPAWN 3 Test relative 0 0 0 0 0 0 1 1 1 1 @name=%\n", "ERROR invalid string escape\n"},
        {"SPAWN 3 Test relative 0 0 0 0 0 0 1 1 1 1 @mute=1\n", "ERROR notice mute must be true or false\n"},
        {"SPAWN 3 Test relative 0 0 0 0 0 0 1 1 1 1 @mute=true @mute=false\n", "ERROR duplicate notice metadata\n"},
        {"SPAWN 3 Test relative 0 0 0 0 0 0 1 1 1 1 @other=a\n", "ERROR unknown notice metadata\n"},
        {"SPAWN 1 BAD/NAME relative 0 0 0 0 0 0 1 1 1 1\n", "ERROR invalid actor name\n"},
        {"SPAWN 1 Test world NaN 0 0 0 0 0 1 1 1 1\n", "ERROR invalid transform\n"},
        {"SPAWN 1 Test world 0 0 0 0 0 0 1 0 1 1\n", "ERROR scale must be positive\n"},
        {"SPAWN 1 Test world 0 0 0 0 0 0 1 1 1 33\n", "ERROR count must be 1..32\n"},
        {"SPAWN 1 Test front 0 0 0 0 0 0 1 1 1 1\n", "ERROR expected relative, world or SPAWN 2 front\n"},
        {"SPAWN 1 Test relative 0 0 0 0 0 0 1 1 1 1 K=i32:1\n", "ERROR SPAWN 1 does not accept parameters\n"},
        {"SPAWN 2 Test relative 0 0 0 0 0 0 1 1 1 1 NoType\n", "ERROR expected key=type:value\n"},
        {"SPAWN 2 Test relative 0 0 0 0 0 0 1 1 1 1 K-=string:a\n", "ERROR invalid parameter key\n"},
        {"SPAWN 2 Test relative 0 0 0 0 0 0 1 1 1 1 K=i32:1 K=i32:2\n", "ERROR duplicate parameter key\n"},
        {"SPAWN 2 Test relative 0 0 0 0 0 0 1 1 1 1 K=i32:2147483648\n", "ERROR invalid i32 parameter\n"},
        {"SPAWN 2 Test relative 0 0 0 0 0 0 1 1 1 1 K=i32:-2147483649\n", "ERROR invalid i32 parameter\n"},
        {"SPAWN 2 Test relative 0 0 0 0 0 0 1 1 1 1 K=float:NaN\n", "ERROR invalid float parameter\n"},
        {"SPAWN 2 Test relative 0 0 0 0 0 0 1 1 1 1 K=bool:1\n", "ERROR invalid bool parameter\n"},
        {"SPAWN 2 Test relative 0 0 0 0 0 0 1 1 1 1 K=vec3:1,2\n", "ERROR invalid vec3 parameter\n"},
        {"SPAWN 2 Test relative 0 0 0 0 0 0 1 1 1 1 K=vec3:1,2,3,4\n", "ERROR invalid vec3 parameter\n"},
        {"SPAWN 2 Test relative 0 0 0 0 0 0 1 1 1 1 K=vec3:1,NaN,3\n", "ERROR invalid vec3 parameter\n"},
        {"SPAWN 2 Test relative 0 0 0 0 0 0 1 1 1 1 K=unknown:a\n", "ERROR unknown parameter type\n"},
        {"SPAWN 2 Test relative 0 0 0 0 0 0 1 1 1 1 K=string:%\n", "ERROR invalid string escape\n"},
        {"SPAWN 2 Test relative 0 0 0 0 0 0 1 1 1 1 K=string:%GG\n", "ERROR invalid string escape\n"},
        {"SPAWN 2 Test relative 0 0 0 0 0 0 1 1 1 1 K=string:%00\n", "ERROR string cannot contain NUL\n"},
        {"SPAWN 2 Test relative 0 0 0 0 0 0 1 1 1 1 K=string:%C0%AF\n", "ERROR invalid UTF-8 string\n"},
        {"SPAWN 2 Test relative 0 0 0 0 0 0 1 1 1 1 K=string:%ED%A0%80\n", "ERROR invalid UTF-8 string\n"},
        {"SPAWN 2 Test relative 0 0 0 0 0 0 1 1 1 1 A=bool:true B=bool:true C=bool:true D=bool:true E=bool:true F=bool:true G=bool:true H=bool:true I=bool:true J=bool:true K=bool:true L=bool:true M=bool:true N=bool:true O=bool:true P=bool:true Q=bool:true\n", "ERROR too many fields\n"},
        {"SPAWN 3 Test relative 0 0 0 0 0 0 1 1 1 1 A=bool:true B=bool:true C=bool:true D=bool:true E=bool:true F=bool:true G=bool:true H=bool:true I=bool:true J=bool:true K=bool:true L=bool:true M=bool:true N=bool:true O=bool:true P=bool:true Q=bool:true\n", "ERROR too many actor parameters\n"},
        {"POST / HTTP/1.1\r\n\r\n", "ERROR expected SPAWN version name mode x y z rx ry rz sx sy sz count\n"}
    };
    for (size_t i = 0; i < sizeof cases / sizeof *cases; i++) {
        LocalSocket s = connect_client(port);
        char batch[512];
        snprintf(batch, sizeof batch, "%s%s", cases[i].bad, request);
        send_bytes(s, batch, strlen(batch));
        expect_line(s, cases[i].error);
        close_socket(s);
    }
    LocalSocket s = connect_client(port);
    char long_line[4097];
    memset(long_line, 'A', sizeof long_line);
    send_bytes(s, long_line, sizeof long_line);
    expect_line(s, "ERROR line exceeds 4096 bytes\n");
    close_socket(s);
    s = connect_client(port);
    send_bytes(s, "SPAWN\0\n", 7);
    expect_line(s, "ERROR unexpected NUL\n");
    close_socket(s);
    CHECK(atomic_load(&submitted) == accepted);
    CHECK(weather_requests == 24);
    CHECK(atmosphere_requests == 8);

    s = connect_client(port);
    send_bytes(s, request, 5);  // incomplete requests from the old boot must be discarded
    actor_mgr_stop();
    close_socket(s);
    actor_mgr_stop();
    CHECK(actor_mgr_start(port));
    s = connect_client(port);
    send_bytes(s, request, strlen(request));
    expect_line(s, "QUEUED\n");
    close_socket(s);
    actor_mgr_stop();
    CHECK(atomic_load(&submitted) == accepted + 1);
    puts("ActorMgr socket tests passed");
    return 0;
}
