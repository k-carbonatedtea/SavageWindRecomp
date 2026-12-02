// Native world actors, queued by local integrations and created on Link's game thread.
#include <math.h>
#include <pthread.h>
#include <stdatomic.h>
#include <string.h>

#include "actor_spawn.h"
#include "actor_live.h"
#include "actor_notice.h"
#include "framepace.h"
#include "game_sites.h"
#include "hle.h"
#include "platform.h"

// World actors use a separate queue: a large count cannot delay pouch/reward requests.
// The listener only sees this host snapshot; all guest pointers are read on the game thread.
#define ACTOR_SPAWN_CAP 32
#define ACTOR_SPAWN_PER_TICK 4
// Native packs keep pointers to names and keys after actor_create returns. Intern
// each distinct text once per boot instead of letting queued jobs point into sp.
#define ACTOR_SPAWN_TEXT_CAP 1024
static char (*g_spawn_text)[128];
static int g_spawn_text_count;
// The native transform reader sees @S. The instance parameter reader retains
// the same vector under the second key, only for this exact guest pointer.
static const char equipment_scale_keys[] = "@S\0ActorMgr.EquipmentScale";
static _Atomic uint64_t g_equipment_scale_keys;
static ActorSpawn g_spawn_req[ACTOR_SPAWN_CAP];
static int g_spawn_head, g_spawn_count, g_spawn_actors, g_spawn_succeeded;
static uint64_t g_spawn_link, g_spawn_creator, g_spawn_seen_ns;
static pthread_mutex_t g_spawn_lock = PTHREAD_MUTEX_INITIALIZER;

static void actor_spawn_clear(void) {
    g_spawn_head = g_spawn_count = g_spawn_actors = g_spawn_succeeded = 0;
    g_spawn_link = g_spawn_creator = g_spawn_seen_ns = 0;
    actor_notice_clear();
}

RT_ON_RESET(actor_spawn_reset) {
    pthread_mutex_lock(&g_spawn_lock);
    actor_spawn_clear();
    g_spawn_text = NULL;
    g_spawn_text_count = 0;
    atomic_store(&g_equipment_scale_keys, 0);
    pthread_mutex_unlock(&g_spawn_lock);
}

static bool guest_ptr_ok(uint64_t addr, size_t size) {
    return addr >= GUEST_LO && addr < GUEST_HI && size <= GUEST_HI - addr;
}

static uint64_t actor_mgr_scale_key(void) {
    uint64_t keys = atomic_load(&g_equipment_scale_keys);
    if (!keys) {  // Only the actor spawn thread allocates; creation workers read the published pair.
        char *p = hle_alloc(sizeof equipment_scale_keys);
        memcpy(p, equipment_scale_keys, sizeof equipment_scale_keys);
        keys = (uintptr_t)p;
        atomic_store(&g_equipment_scale_keys, keys);
    }
    return keys;
}

uint64_t rt_actor_mgr_instance_key(uint64_t key) {
    uint64_t keys = atomic_load(&g_equipment_scale_keys);
    return keys && key == keys ? keys + sizeof "@S" : key;
}

// Called after the game computes the held weapon's scale, including the weapon
// and race-specific equipment multipliers. A dropped weapon uses its native path.
void rt_actor_mgr_equipment_scale(Cpu *cpu, uint64_t weapon) {
    uint64_t keys = atomic_load(&g_equipment_scale_keys);
    if (!keys || !guest_ptr_ok(weapon, 0x424)) return;
    uint64_t vt = LD64(weapon);
    if (!guest_ptr_ok(vt, 0x4a8)) return;
    uint64_t get_holder = LD64(vt + 0x4a0);
    if (!guest_ptr_ok(get_holder, 4)) return;
    Cpu scratch = *cpu;
    uint64_t fpcr = rt_get_fpcr(), fpsr = rt_get_fpsr();
    scratch.x[0] = weapon;
    guest_call(&scratch, get_holder);
    rt_set_fpcr(fpcr);
    rt_set_fpsr(fpsr);
    uint64_t holder = scratch.x[0];
    if (!guest_ptr_ok(holder, 0x560)) return;
    uint64_t state = LD64(holder + 0x558);
    if (!guest_ptr_ok(state, 0x178)) return;
    for (uint64_t entry = LD64(state + 0x170); guest_ptr_ok(entry, 0x24); entry = LD64(entry)) {
        if (LD64(entry + 0x10) != keys + sizeof "@S" || LD16(entry + 0x20) != 3) continue;
        uint64_t value = LD64(entry + 0x18);
        if (!guest_ptr_ok(value, 12)) return;
        float current[3], factor[3];
        memcpy(current, (void *)(uintptr_t)(weapon + 0x418), sizeof current);
        memcpy(factor, (void *)(uintptr_t)value, sizeof factor);
        for (int i = 0; i < 3; i++) current[i] *= factor[i];
        memcpy((void *)(uintptr_t)(weapon + 0x418), current, sizeof current);
        return;
    }
}

bool actor_spawn_available(void) {
    return g_site.actor_create && g_site.actor_creator && g_site.actor_create_heap && g_site.inst_params_vt &&
           g_site.inst_params_init && g_site.inst_params_add && g_site.inst_params_add_string && g_site.player_info;
}

// PlayerInfo's +0x60 is Link's actor (also used by the native player_actor accessor),
// +0x88 its published position. The title has PlayerInfo but no live Link.
static bool actor_spawn_world(float pos[3], uint64_t *player, uint64_t *creator) {
    if (!actor_spawn_available() || !guest_ptr_ok(g_site.player_info, 8) ||
        !guest_ptr_ok(g_site.actor_creator, 8) || !guest_ptr_ok(g_site.actor_create_heap, 8)) return false;
    uint64_t pinfo = LD64(g_site.player_info), holder = LD64(g_site.actor_create_heap);
    *creator = LD64(g_site.actor_creator);
    if (!guest_ptr_ok(pinfo, 0x94) || !guest_ptr_ok(holder, 0x30) ||
        !guest_ptr_ok(*creator, 8) || !guest_ptr_ok(LD64(holder + 0x28), 8)) return false;
    *player = LD64(pinfo + 0x60);
    if (!guest_ptr_ok(*player, 8)) return false;
    memcpy(pos, (const void *)(uintptr_t)(pinfo + 0x88), 12);
    for (int i = 0; i < 3; i++) if (!isfinite(pos[i])) return false;
    return !framepace_title_ui() && !framepace_loading_ui();
}

static bool unit_scale(const float scale[3]) {
    return !scale || (scale[0] == 1 && scale[1] == 1 && scale[2] == 1);
}

static bool actor_word(const char *s) {
    if (!*s) return false;
    for (const unsigned char *p = (const unsigned char *)s; *p; p++)
        if (!((*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z') ||
              (*p >= '0' && *p <= '9') || *p == '_')) return false;
    return true;
}

// Native tags: int=0, float=2, bool=3, vector=4, string=5. The pack's 0xc0
// bytes include an eight-byte key pointer and a one-byte tag per parameter.
static size_t param_size(const ActorSpawnParam *p) {
    switch (p->type) {
    case ACTOR_PARAM_STRING: return strlen(p->value.string) + 1;
    case ACTOR_PARAM_INT: case ACTOR_PARAM_FLOAT: return 4;
    case ACTOR_PARAM_BOOL: return 1;
    case ACTOR_PARAM_VEC3: return 12;
    default: return 0;
    }
}

static bool compact_rotation(const float rotation[3], size_t used) {
    return used > 0xc0 && rotation[0] == 0 && rotation[1] == 0 && rotation[2] == 0;
}

const char *actor_spawn_submit(const ActorSpawn *req) {
    if (!req || !req->name[0] || !memchr(req->name, 0, sizeof req->name)) return "Actor name must contain 1..63 characters";
    if (!actor_word(req->name)) return "Actor name must use letters, digits or underscores";
    if (req->count < 1 || req->count > ACTOR_SPAWN_CAP) return "Actor count must be between 1 and 32";
    for (int i = 0; i < 3; i++) {
        if (!isfinite(req->position[i]) || !isfinite(req->rotation[i]) || !isfinite(req->scale[i]))
            return "Actor transforms must contain finite numbers";
        if (req->scale[i] <= 0) return "Actor scale must be positive";
    }
    if (req->front && !req->relative) return "Front placement must be relative";
    if (!memchr(req->notice.text, 0, sizeof req->notice.text) ||
        !memchr(req->notice.display_name, 0, sizeof req->notice.display_name))
        return "Actor notice text or name is too long";
    if (req->param_count < 0 || req->param_count > ACTOR_SPAWN_MAX_PARAMS)
        return "Actor parameter count must be between 0 and 16";
    size_t used = 2 * (9 + 12) + (unit_scale(req->scale) ? 0 : 9 + 12);
    for (int i = 0; i < req->param_count; i++) {
        const ActorSpawnParam *p = &req->params[i];
        if (!memchr(p->key, 0, sizeof p->key) || !actor_word(p->key))
            return "Actor parameter keys must use 1..47 letters, digits or underscores";
        for (int k = 0; k < i; k++)
            if (!strcmp(p->key, req->params[k].key)) return "Actor parameter keys must be unique";
        if (p->type < ACTOR_PARAM_STRING || p->type > ACTOR_PARAM_VEC3) return "Invalid actor parameter type";
        if (p->type == ACTOR_PARAM_STRING && !memchr(p->value.string, 0, sizeof p->value.string))
            return "Actor string parameters must contain at most 95 bytes";
        if (p->type == ACTOR_PARAM_FLOAT && !isfinite(p->value.number)) return "Actor parameters must contain finite numbers";
        if (p->type == ACTOR_PARAM_VEC3)
            for (int k = 0; k < 3; k++)
                if (!isfinite(p->value.vector[k])) return "Actor parameters must contain finite numbers";
        used += 9 + param_size(p);
    }
    if (compact_rotation(req->rotation, used)) used -= 9 + 12;
    if (used > 0xc0) return "Actor parameters exceed the game's 192-byte instance pack";
    pthread_mutex_lock(&g_spawn_lock);
    const char *error = NULL;
    uint64_t now = plat_now_ns();
    // This is only an admission check. An accepted request waits through pauses;
    // elapsed time never drops it. A different Link/creator cancels it on the game thread.
    if (!g_spawn_seen_ns || now - g_spawn_seen_ns > 1000000000ull)
        error = "No live world is ready for actor creation";
    else if (g_spawn_actors + req->count > ACTOR_SPAWN_CAP)
        error = "Actor creation queue is full (32 actors)";
    else {
        int tail = (g_spawn_head + g_spawn_count) % ACTOR_SPAWN_CAP;
        g_spawn_req[tail] = *req;
        g_spawn_count++;
        g_spawn_actors += req->count;
    }
    pthread_mutex_unlock(&g_spawn_lock);
    return error;
}

static uint64_t spawn_text(const char *text) {
    for (int i = 0; i < g_spawn_text_count; i++)
        if (!strcmp(g_spawn_text[i], text)) return (uint64_t)(uintptr_t)g_spawn_text[i];
    if (g_spawn_text_count == ACTOR_SPAWN_TEXT_CAP) return 0;
    if (!g_spawn_text) g_spawn_text = hle_alloc(ACTOR_SPAWN_TEXT_CAP * sizeof *g_spawn_text);
    char *slot = g_spawn_text[g_spawn_text_count++];
    strcpy(slot, text);
    return (uint64_t)(uintptr_t)slot;
}

static uint64_t spawn_safe_string(uint64_t *at, uint64_t vt, uint64_t text) {
    uint64_t ss = *at;
    ST64(ss, vt);
    ST64(ss + 8, text);
    *at += 16;
    return ss;
}

// The same native request used by amiibo rewards. Pack values are copied by the
// creator before it returns, while names and keys use boot-long guest storage.
// In 1.9.0 actor_create returns false when its ActorInfo/profile lookup fails,
// before submitting any creation task. Unknown names therefore use that refusal
// path, including mod actors, rather than a pouch-item whitelist.
static bool actor_spawn_build(Cpu *original, const char *actor, const float pos[3], const float rot[3],
                              const float scale[3], const char *drop, const ActorSpawnParam *params,
                              int param_count, uint64_t sstr_vt) {
    if (!actor || strnlen(actor, 128) == 128 || (drop && strnlen(drop, 96) == 96)) return false;
    if (param_count < 0 || param_count > ACTOR_SPAWN_MAX_PARAMS || (param_count && !params)) return false;
    bool scaled = !unit_scale(scale);
    size_t used = 2 * (9 + 12) + (scaled ? 9 + 12 : 0) + (drop ? 10 + strlen(drop) : 0);
    for (int i = 0; i < param_count; i++) used += 9 + param_size(&params[i]);
    // The actor starts with an identity transform. On large world requests the
    // transform reader can retain that rotation instead of spending 21 bytes
    // on an explicit zero @R. Keep the native reward request layout unchanged.
    bool rotated = !params || !compact_rotation(rot, used);
    if (!rotated) used -= 9 + 12;
    if (used > 0xc0) return false;
    if (!sstr_vt || (original->sp & 15) || original->sp < 0x800 ||
        !guest_ptr_ok(original->sp - 0x800, 0x800)) return false;
    uint64_t creator = LD64(g_site.actor_creator), holder = LD64(g_site.actor_create_heap);
    if (!guest_ptr_ok(creator, 8) || !guest_ptr_ok(holder, 0x30) || !guest_ptr_ok(LD64(holder + 0x28), 8)) return false;
    const char *keys[ACTOR_SPAWN_MAX_PARAMS + 4] = {"@P"};
    int nkeys = 1;
    if (rotated) keys[nkeys++] = "@R";
    int scale_key = nkeys;
    if (scaled) keys[nkeys++] = "@S";
    if (drop) keys[nkeys++] = "DropActor";
    for (int i = 0; i < param_count; i++) keys[nkeys++] = params[i].key;
    int text_start = g_spawn_text_count;
    uint64_t name = spawn_text(actor), key_text[ACTOR_SPAWN_MAX_PARAMS + 4];
    if (!name) {
        LOG("[actor-spawn] refused: per-boot actor name/parameter key storage is full (%d texts)\n", ACTOR_SPAWN_TEXT_CAP);
        return false;
    }
    for (int i = 0; i < nkeys; i++) {
        // The world queue supplies its parameter array even when empty. The
        // existing native reward path keeps its own ordinary transform key.
        key_text[i] = scaled && i == scale_key && params ? actor_mgr_scale_key() : spawn_text(keys[i]);
        if (!key_text[i]) {
            g_spawn_text_count = text_start;
            LOG("[actor-spawn] refused: per-boot actor name/parameter key storage is full (%d texts)\n", ACTOR_SPAWN_TEXT_CAP);
            return false;
        }
    }
    uint64_t buf = (original->sp - 0x800) & ~15ull;
    uint8_t *m = (uint8_t *)(uintptr_t)buf;
    memset(m, 0, 0x700);
    uint64_t pack = buf, at = buf + 0x100, strs[ACTOR_SPAWN_MAX_PARAMS + 4];
    for (int i = 0; i < nkeys; i++) strs[i] = spawn_safe_string(&at, sstr_vt, key_text[i]);
    uint64_t vpos = at, vrot = at + 16, vscale = at + 32;
    at += 48;
    memcpy((void *)(uintptr_t)vpos, pos, 12);
    memcpy((void *)(uintptr_t)vrot, rot, 12);
    if (scaled) memcpy((void *)(uintptr_t)vscale, scale, 12);

    Cpu call = *original, *c = &call;
    uint64_t fpcr = rt_get_fpcr(), fpsr = rt_get_fpsr();
    *(uint64_t *)(uintptr_t)pack = g_site.inst_params_vt + 0x10;  // (its vtable: the class's address, 0x10 in)
    c->sp = buf;
    c->x[0] = pack + 0x10;
    guest_call(c, g_site.inst_params_init);
    c->sp = buf, c->x[0] = pack + 0x10, c->x[1] = vpos, c->x[2] = strs[0], c->x[3] = 12, c->x[4] = 4;
    guest_call(c, g_site.inst_params_add);
    int key = 1;
    if (rotated) {
        c->sp = buf, c->x[0] = pack + 0x10, c->x[1] = vrot, c->x[2] = strs[key++], c->x[3] = 12, c->x[4] = 4;
        guest_call(c, g_site.inst_params_add);
    }
    if (scaled) {
        c->sp = buf, c->x[0] = pack + 0x10, c->x[1] = vscale, c->x[2] = strs[key++], c->x[3] = 12, c->x[4] = 4;
        guest_call(c, g_site.inst_params_add);
    }
    if (drop) {
        uint64_t text = at;
        size_t n = strlen(drop) + 1;
        memcpy((void *)(uintptr_t)text, drop, n);
        at = (at + n + 15) & ~15ull;
        uint64_t value = spawn_safe_string(&at, sstr_vt, text);
        c->sp = buf, c->x[0] = pack + 0x10, c->x[1] = value, c->x[2] = strs[key++];
        guest_call(c, g_site.inst_params_add_string);
    }
    for (int i = 0; i < param_count; i++) {
        const ActorSpawnParam *p = &params[i];
        size_t size = param_size(p);
        uint64_t value = at;
        memcpy((void *)(uintptr_t)value, &p->value, size);
        at = (at + size + 15) & ~15ull;
        c->sp = buf, c->x[0] = pack + 0x10, c->x[2] = strs[key++];
        if (p->type == ACTOR_PARAM_STRING) {
            c->x[1] = spawn_safe_string(&at, sstr_vt, value);
            guest_call(c, g_site.inst_params_add_string);
        } else {
            static const int types[] = {5, 0, 2, 3, 4};
            c->x[1] = value, c->x[3] = size, c->x[4] = types[p->type];
            guest_call(c, g_site.inst_params_add);
        }
    }
    c->sp = buf;
    c->x[0] = creator, c->x[1] = name, c->x[2] = *(volatile uint64_t *)(uintptr_t)(holder + 0x28);
    c->x[3] = 0, c->x[4] = pack, c->x[5] = 0, c->x[6] = 1;
    guest_call(c, g_site.actor_create);
    bool made = c->x[0] & 1;
    // In 1.9.0 every false path returns before the job is posted. Its failed
    // name/key additions therefore have no outstanding pointers to retain.
    if (!made) g_spawn_text_count = text_start;
    rt_set_fpcr(fpcr);
    rt_set_fpsr(fpsr);
    return made;
}

bool actor_spawn_native(Cpu *original, const char *actor, const float pos[3], const float rot[3],
                        const float scale[3], const char *drop, uint64_t sstr_vt) {
    return actor_spawn_build(original, actor, pos, rot, scale, drop, NULL, 0, sstr_vt);
}

// The manager update runs outside Link's actor job, where the native resolver
// can retain other live actors before applying damage.
void actor_mgr_world_tick(Cpu *cpu) {
    float link[3];
    uint64_t player = 0, creator = 0;
    bool playable = !framepace_paused() && !framepace_in_event() && actor_spawn_world(link, &player, &creator);
    actor_live_tick(cpu, 0, playable ? player : 0);
}

void actor_spawn_tick(Cpu *c, uint64_t sstr_vt) {
    float link[3];
    uint64_t player = 0, creator = 0;
    bool world = actor_spawn_world(link, &player, &creator);
    pthread_mutex_lock(&g_spawn_lock);
    if (!world || (g_spawn_link && (g_spawn_link != player || g_spawn_creator != creator))) {
        if (g_spawn_actors) LOG("[actor-spawn] discarded %d queued actors: world changed\n", g_spawn_actors);
        actor_spawn_clear();
    }
    if (world) {
        g_spawn_link = player;
        g_spawn_creator = creator;
        g_spawn_seen_ns = plat_now_ns();
    }
    pthread_mutex_unlock(&g_spawn_lock);
    if (!world || framepace_paused() || framepace_in_event()) return;
    actor_notice_tick(c);
    for (int i = 0; i < ACTOR_SPAWN_PER_TICK; i++) {
        pthread_mutex_lock(&g_spawn_lock);
        bool have = g_spawn_count > 0;
        ActorSpawn req = {0};
        if (have) {
            req = g_spawn_req[g_spawn_head];
            if (!--g_spawn_req[g_spawn_head].count) {
                g_spawn_head = (g_spawn_head + 1) % ACTOR_SPAWN_CAP;
                g_spawn_count--;
            }
            g_spawn_actors--;
        }
        pthread_mutex_unlock(&g_spawn_lock);
        if (!have) break;
        double yaw = 0;
        bool camera = true;
        if (req.front) {
            extern bool control_camera_angles(double *yaw, double *pitch);
            double pitch;
            if (!control_camera_angles(&yaw, &pitch) || !isfinite(yaw)) {
                LOG("[actor-spawn] %s refused: camera direction unavailable for front placement\n", req.name);
                camera = false;
            }
            yaw *= 3.14159265358979 / 180;
        }
        float pos[3], rot[3];
        bool finite = true;
        for (int k = 0; k < 3; k++) {
            pos[k] = req.position[k] + (req.relative ? link[k] : 0);
            rot[k] = (float)(req.rotation[k] * (3.14159265358979 / 180.0));
            if (!isfinite(pos[k])) finite = false;
        }
        if (req.front) {
            pos[0] = (float)(link[0] - cos(yaw) * req.position[0] + sin(yaw) * req.position[2]);
            pos[2] = (float)(link[2] + sin(yaw) * req.position[0] + cos(yaw) * req.position[2]);
            finite = isfinite(pos[0]) && isfinite(pos[1]) && isfinite(pos[2]);
        }
        bool made = camera && finite && actor_spawn_build(c, req.name, pos, rot, req.scale, NULL, req.params, req.param_count, sstr_vt);
        if (camera) LOG("[actor-spawn] %s at %.2f %.2f %.2f: %s\n", req.name, pos[0], pos[1], pos[2], made ? "queued by game" : "refused by game");
        // Only the FIFO head can span frames. Finish its one summary before
        // consuming the next packet, counting native acceptance rather than admission.
        g_spawn_succeeded += made;
        if (req.count == 1) {
            int spawned = g_spawn_succeeded;
            g_spawn_succeeded = 0;
            if (spawned) actor_notice_spawned_with(c, req.name, spawned, &req.notice);
        }
    }
}
