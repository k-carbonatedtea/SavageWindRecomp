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

#define CHECK(cond) do { if (!(cond)) { fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #cond); exit(1); } } while (0)
static atomic_int submitted;
static ActorLiveCommand last_live;
static int weather_requests;
static int atmosphere_requests;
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
const char *actor_live_submit(const ActorLiveCommand *cmd, uint64_t *ticket) {
    last_live = *cmd;
    *ticket = 42;
    return NULL;
}
bool actor_live_poll(uint64_t ticket, char **reply, const char **error) {
    CHECK(ticket == 42);
    (void)error;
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
const char *actor_catalog_category(int category) { CHECK(category == ACTORCAT_SWORD); return "sword"; }
const char *actor_catalog_page(unsigned generation, int offset, int limit, ActorCatalogEntry *rows, ActorCatalogPage *page) {
    CHECK(!generation && !offset && limit == ACTOR_CATALOG_PAGE_MAX);
    *page = (ActorCatalogPage){.generation=5, .total=1, .count=1, .next=-1};
    rows[0] = (ActorCatalogEntry){.actor="Test", .name="a\"b", .category=ACTORCAT_SWORD};
    return NULL;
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
    if (!strcmp(r->name, "Synthetic_Wide")) {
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
    const char live_commands[] = "CATALOG 1 0 0\nSCAN 1 12.5\nSTRIKE 1 12.5 99 @notice=%7Bcount%7D\n";
    send_bytes(live, live_commands, strlen(live_commands));
    expect_line(live, "{\"generation\":5,\"total\":1,\"items\":[{\"category\":\"sword\",\"actor\":\"Test\",\"name\":\"a\\\"b\"}]}\n");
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
    static const char wide_request[] = "SPAWN 2 Synthetic_Wide relative 0 0 0 0 0 0 1 1 1 1 "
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
        {"WEATHER 2 clear\n", "ERROR expected command version 1\n"},
        {"WEATHER 1\n", "ERROR expected command version 1\n"},
        {"WEATHER 1 CLEAR\n", "ERROR unknown weather key\n"},
        {"WEATHER 1 3\n", "ERROR unknown weather key\n"},
        {"WEATHER 1 clear @name=test\n", "ERROR expected @notice=text\n"},
        {"WEATHER 1 clear @notice=a extra\n", "ERROR expected WEATHER 1 key [@notice=text]\n"},
        {"WEATHER 1 clear @notice=%00\n", "ERROR string cannot contain NUL\n"},
        {"WEATHER 1 clear @notice=%ED%A0%80\n", "ERROR invalid UTF-8 string\n"},
        {"ATMOSPHERE 2 region\n", "ERROR expected command version 1\n"},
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
