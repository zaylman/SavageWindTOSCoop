// Part of runtime/coop.c (included there, same translation unit):
// Trial of the Sword multiplayer mode (COOP_EV_TRIAL 60, COOP_EV_SCORE 61).
// Features:
//  - Quick-launch Beginning / Middle / Final Trials for all connected players (no late-game save needed).
//  - Synced floor transitions: when any player clears a room and steps into the exit portal, all players advance
//    together cleanly to the next floor (and spectating/downed players respawn alive on the new floor).
//  - Extra-enemy room-clear gate: when Extra Enemies (x2-x4) is enabled in AocField, stepping into the exit portal
//    (Demo204_*) is aborted with a HUD notice until all extra enemies in the current room are defeated.
//  - Downed revive window -> bleed-out/lava/void spectate -> next-floor respawn; Team Wipe only when all players die
//    (automatically restarts the squad at Floor 1 of the current Trial).
//  - Per-player loot in AocField (handled in gate.inc & sharedinv.inc).
//  - Live LAN Scoreboard (kills, revives, deaths, damage, PvP hits) + Trial HUD header & status banners.
#include "coop_trial.h"

#define TRIAL_FLOORS_MAX 64
#define TRIAL_ROOM_MATCH_M 140.0f
#define TRIAL_ENEMY_ROOM_M 115.0f
#define TRIAL_WIPE_GRACE_NS 1500000000ull
#define TRIAL_WIPE_DELAY_NS 3000000000ull
#define TRIAL_SCORE_MIN_NS 400000000ull
#define TRIAL_STATE_REFRESH_NS 1000000000ull
#define TRIAL_OPT_REFRESH_NS 2000000000ull
#define TRIAL_BANNER_NS 4000000000ull
#define TRIAL_FAIR_HEARTS 52  // 13 hearts (Master Sword baseline)

typedef struct {
    char sec[8];
    char pos_name[24];
    float x, y, z;
} TrialFloor;

static TrialFloor trial_floors[TRIAL_FLOORS_MAX];
static int trial_floors_n = -1;

typedef struct {
    uint32_t kills, deaths, revives, damage, pvp_hits;
    uint32_t run_id;
    uint64_t seen_ns;
    int state;       // COOP_TRIAL_PLAYER_*
    int floor_num;
    uint64_t state_ns;
} TrialPeer;

static struct {
    bool in_aoc;
    uint32_t run_id;
    int course;              // 0 unknown, 1 Beginning, 2 Middle, 3 Final
    int floor_num;           // 1..23
    int cur_floor_idx;       // index in trial_floors[], or -1
    char cur_pos[24];
    char cur_sec[8];
    int local_state;         // COOP_TRIAL_PLAYER_*
    int enemies_left;
    int extra_left;
    int alive_count;
    int total_count;

    // Host-synced options for guests (-1 = use local setting until heard)
    int host_mode;           // -1, 0, 1
    int host_fair_stats;     // -1, 0, 1
    int host_pvp_lethal;     // -1, 0, 1
    uint64_t opt_sent_ns;

    // Menu/CLI requests (written from any thread, consumed on game thread)
    volatile int req_start_course;   // 1..3
    volatile int req_sync_floor;
    volatile int req_reset_scores;

    // Pending local execution on game thread
    bool pend_enter;
    int pend_course;
    bool pend_fair;
    bool pend_warp;
    char pend_sec[8];
    char pend_pos[24];
    int pend_floor;
    bool pend_revive_on_warp;
    uint64_t pend_warp_after_ns;
    uint64_t ignore_room_until_ns;   // suppress re-broadcasting our own arrival after a synced warp
    uint64_t last_portal_block_ns;

    // Wipe detection (host) & delayed restart (all)
    uint64_t all_dead_since_ns;
    uint64_t wipe_restart_at_ns;
    int wipe_course;

    // Per-player scoreboard & state
    TrialPeer peers[COOP_MAX_PLAYERS];
    bool score_dirty;
    uint64_t score_sent_ns;
    uint64_t state_sent_ns;
    int state_sent_val;

    // HUD banner & thread-safe snapshot
    char banner[96];
    uint64_t banner_until_ns;
    bool banner_warn;
    char status[64];
    int hud_seq;             // seqlock: odd while written
    CoopTrialHud hud;
} tr = {
    .cur_floor_idx = -1,
    .host_mode = -1,
    .host_fair_stats = -1,
    .host_pvp_lethal = -1,
    .state_sent_val = -1,
};

static bool trial_env_on(void) {
    static int on = -1;
    return sw_on_c(TRIAL, &on);
}

static bool trial_mode_active(void) {
    if (!trial_env_on() || !coop_net_on()) return false;
    if (coop_net_is_host()) return g_settings.coop_trial_mode;
    return tr.host_mode >= 0 ? tr.host_mode != 0 : g_settings.coop_trial_mode;
}

static bool trial_fair_stats_active(void) {
    if (coop_net_is_host()) return g_settings.coop_trial_fair_stats;
    return tr.host_fair_stats >= 0 ? tr.host_fair_stats != 0 : g_settings.coop_trial_fair_stats;
}

static bool trial_pvp_lethal_on(void) {
    if (!trial_env_on() || !coop_net_on()) return false;
    if (coop_net_is_host()) return g_settings.coop_pvp_lethal;
    return tr.host_pvp_lethal >= 0 ? tr.host_pvp_lethal != 0 : g_settings.coop_pvp_lethal;
}

bool coop_trial_pvp_lethal_active(void) { return trial_pvp_lethal_on(); }
bool coop_trial_in_aocfield(void) { return __atomic_load_n(&tr.in_aoc, __ATOMIC_ACQUIRE); }

static bool trial_in_aocfield_now(void) {
    char area[96];
    local_area(area, sizeof area);
    return !strcmp(area, "AocField");
}

static void trial_set_banner(const char *msg, bool warn, uint64_t dur_ns) {
    snprintf(tr.banner, sizeof tr.banner, "%s", msg ? msg : "");
    tr.banner_warn = warn;
    tr.banner_until_ns = msg && msg[0] ? plat_now_ns() + (dur_ns ? dur_ns : TRIAL_BANNER_NS) : 0;
}

static const char *trial_course_name(int course) {
    if (course == 1) return "Beginning Trials";
    if (course == 2) return "Middle Trials";
    if (course == 3) return "Final Trials";
    return "Trial of the Sword";
}

static void trial_course_start_pos(int course, const char **sec_out, const char **pos_out) {
    if (course == 2) { *sec_out = "A-1"; *pos_out = "Air_2"; return; }
    if (course == 3) { *sec_out = "B-2"; *pos_out = "Night_1"; return; }
    *sec_out = "A-1";
    *pos_out = "Entrance_1";
}

static void trial_floors_load(void) {
    if (trial_floors_n >= 0) return;
    trial_floors_n = 0;
    const char *dir = getenv("SAVAGEWIND_ROMFS_OVERLAY");
    char path[600], line[160];
    snprintf(path, sizeof path, "%s/coop_trial_floors.txt", dir ? dir : "");
    FILE *f = dir && *dir ? fopen(path, "r") : NULL;
    while (f && trial_floors_n < TRIAL_FLOORS_MAX && fgets(line, sizeof line, f)) {
        char sec[16], pos[48];
        float x, y, z;
        if (sscanf(line, "%15s %47s %f %f %f", sec, pos, &x, &y, &z) != 5) continue;
        if (strlen(sec) != 3 || sec[0] < 'A' || sec[0] > 'J' || sec[1] != '-' || sec[2] < '1' || sec[2] > '8') continue;
        if (!pos[0] || strlen(pos) >= sizeof trial_floors[0].pos_name) continue;
        if (!isfinite(x) || !isfinite(y) || !isfinite(z)) continue;
        TrialFloor *tf = &trial_floors[trial_floors_n++];
        snprintf(tf->sec, sizeof tf->sec, "%s", sec);
        snprintf(tf->pos_name, sizeof tf->pos_name, "%s", pos);
        tf->x = x, tf->y = y, tf->z = z;
    }
    if (f) fclose(f);
    LOG("[coop] trial: loaded %d AocField StartPos entries%s\n", trial_floors_n,
        f ? "" : " (no coop_trial_floors.txt: run setup_coop.sh to enable full floor sync)");
}

static int trial_floor_find_pos(const char *pos_name) {
    trial_floors_load();
    if (!pos_name || !pos_name[0]) return -1;
    for (int i = 0; i < trial_floors_n; i++)
        if (!strcmp(trial_floors[i].pos_name, pos_name)) return i;
    return -1;
}

static int trial_floor_at(const float p[3]) {
    trial_floors_load();
    int best = -1;
    float best_d2 = TRIAL_ROOM_MATCH_M * TRIAL_ROOM_MATCH_M;
    for (int i = 0; i < trial_floors_n; i++) {
        float dx = p[0] - trial_floors[i].x, dz = p[2] - trial_floors[i].z;
        float d2 = dx * dx + dz * dz;
        if (d2 < best_d2) best_d2 = d2, best = i;
    }
    return best;
}

static int trial_my_pid(void) {
    int me = coop_net_my_id();
    return (me >= 0 && me < COOP_MAX_PLAYERS) ? me : 0;
}

// ---- Scoreboard hooks (called from enemies_frame.inc, downed.inc, pvp.inc)
static void trial_note_damage(int dmg) {
    if (!trial_env_on() || !coop_net_on() || dmg <= 0) return;
    int me = trial_my_pid();
    tr.peers[me].damage += (uint32_t)dmg;
    tr.score_dirty = true;
}
static void trial_note_kill(void) {
    if (!trial_env_on() || !coop_net_on()) return;
    int me = trial_my_pid();
    tr.peers[me].kills++;
    tr.score_dirty = true;
}
static void trial_note_death(void) {
    if (!trial_env_on() || !coop_net_on()) return;
    int me = trial_my_pid();
    tr.peers[me].deaths++;
    tr.score_dirty = true;
}
static void trial_note_revive(void) {
    if (!trial_env_on() || !coop_net_on()) return;
    int me = trial_my_pid();
    tr.peers[me].revives++;
    tr.score_dirty = true;
}
static void trial_note_pvp_hit(void) {
    if (!trial_env_on() || !coop_net_on()) return;
    int me = trial_my_pid();
    tr.peers[me].pvp_hits++;
    tr.score_dirty = true;
}

static void trial_scores_reset_local(uint32_t run_id) {
    for (int p = 0; p < COOP_MAX_PLAYERS; p++) {
        tr.peers[p].kills = tr.peers[p].deaths = tr.peers[p].revives = 0;
        tr.peers[p].damage = tr.peers[p].pvp_hits = 0;
        tr.peers[p].run_id = run_id;
    }
    tr.score_dirty = true;
    tr.score_sent_ns = 0;
}

static void trial_send_state(int state) {
    if (!coop_net_on()) return;
    CoopTrialEv ev = {0};
    ev.what = COOP_TRIAL_STATE;
    ev.course = (uint8_t)(tr.course >= 0 && tr.course <= 3 ? tr.course : 0);
    ev.floor = (uint8_t)(tr.floor_num >= 0 && tr.floor_num <= 60 ? tr.floor_num : 0);
    ev.state = (uint8_t)(state >= 0 && state <= 2 ? state : 0);
    ev.run_id = tr.run_id;
    if (coop_trial_ev_ok(&ev)) {
        coop_net_send_event(COOP_EV_TRIAL, &ev, (int)sizeof ev);
        tr.state_sent_ns = plat_now_ns();
        tr.state_sent_val = state;
    }
}

static void trial_on_downed_change(int state) {
    if (state < 0 || state > 2) state = COOP_TRIAL_PLAYER_ALIVE;
    int me = trial_my_pid();
    tr.local_state = state;
    tr.peers[me].state = state;
    tr.peers[me].state_ns = plat_now_ns();
    if (coop_net_on() && trial_in_aocfield_now()) trial_send_state(state);
}

// Are any teammates currently alive in AocField?
static bool trial_any_teammate_alive(void) {
    int me = trial_my_pid();
    uint32_t live = coop_net_players(4.0);
    char area[96];
    uint32_t aoc_crc = (uint32_t)crc32(0, (const Bytef *)"AocField", 8);
    (void)area;
    for (int p = 0; p < COOP_MAX_PLAYERS; p++) {
        if (p == me || !(live >> p & 1)) continue;
        CoopState rs;
        double age = 99;
        coop_net_view(p);
        bool have = coop_net_get_remote(&rs, &age) && age < 3.0;
        coop_net_view(-1);
        if (!have || rs.area != aoc_crc) continue;
        if (dn.other[p].on) continue;
        if (tr.peers[p].state == COOP_TRIAL_PLAYER_SPECTATE || tr.peers[p].state == COOP_TRIAL_PLAYER_DOWNED) continue;
        return true;
    }
    return false;
}

// Find a safe grounded position near any alive teammate in AocField (for relocating a spectating lava/abyss victim).
static bool trial_find_alive_pos(float out[3], float *yaw_out) {
    int me = trial_my_pid();
    uint32_t live = coop_net_players(4.0);
    uint32_t aoc_crc = (uint32_t)crc32(0, (const Bytef *)"AocField", 8);
    for (int p = 0; p < COOP_MAX_PLAYERS; p++) {
        if (p == me || !(live >> p & 1)) continue;
        if (dn.other[p].on || tr.peers[p].state != COOP_TRIAL_PLAYER_ALIVE) continue;
        CoopState rs;
        double age = 99;
        coop_net_view(p);
        bool have = coop_net_get_remote(&rs, &age) && age < 3.0;
        coop_net_view(-1);
        if (!have || rs.area != aoc_crc || !(rs.flags & COOP_FLAG_IN_WORLD)) continue;
        out[0] = rs.pos[0], out[1] = rs.pos[1], out[2] = rs.pos[2];
        if (yaw_out) *yaw_out = rs.yaw;
        return true;
    }
    return false;
}

// Strip non-key items from Link's pouch cleanly so every Trial run starts empty-handed like official Trial of the Sword.
static bool trial_item_should_strip(const char *name) {
    if (!name || !name[0]) return false;
    if (!strncmp(name, "Obj_", 4)) return false;          // Key items (Sheikah Slate, Spirit Orbs, Koroks, Champion orbs)
    if (!strcmp(name, "PlayerStole2")) return false;      // Paraglider
    if (!strcmp(name, "KeySmall")) return false;
    return true;  // Weapons, Bows, Shields, Arrows, Armor, Materials, Food, Fairies
}

static void trial_strip_pouch(Cpu *c) {
    uint64_t mgr = LD64(A_POUCH_MGR);
    if (!in_guest(mgr)) return;
    // 1. Remove cooked dishes
    CoopDish dishes[COOP_DISH_MAX];
    int dn_cnt = sinv_dish_read(dishes);
    int removed_dishes = 0;
    for (int i = 0; i < dn_cnt; i++) {
        if (dish_remove(c, mgr, &dishes[i])) removed_dishes++;
    }
    // 2. Remove weapons, bows, shields, arrows, armor, materials, food
    struct PouchCount cur[POUCH_MAX];
    int n = pouch_read(cur);
    int removed_items = 0;
    for (int i = 0; i < n; i++) {
        if (!trial_item_should_strip(cur[i].name) || cur[i].count <= 0) continue;
        if (armor_slot(cur[i].name) >= 0 && armor_entry(armor_slot(cur[i].name), cur[i].name, true) &&
            armor_lose_worn(c, cur[i].name, plat_now_ns())) {  // (the plain removal below skips worn pieces)
            removed_items++;
            continue;
        }
        int32_t took = sinv_pouch_remove(c, cur[i].name, cur[i].count);
        if (took > 0) removed_items += (int)took;
    }
    // Reset diff baselines so stripping never fires spurious overworld share events
    sinv.prev_n = -1;
    pouch_prev_n = -1;
    LOG("[coop] trial: pouch stripped (%d items, %d dishes removed)\n", removed_items, removed_dishes);
}

// A run that starts again (team wipe, or the host picks a Trial again) needs its rooms as new. The game itself gets that
// by loading the save from before the Trial; here the flags of what was killed, taken and opened stayed on, and the
// shared damage totals killed the enemies again as they appeared. The names are the overlay's coop_trial_flags.txt.
// late: we join a run under way, so the others' damage in its room still counts (their dead enemies stay dead for us).
static void trial_rooms_as_new(Cpu *c, bool late) {
    const char *dir = getenv("SAVAGEWIND_ROMFS_OVERLAY");
    char path[600], line[96], flag[112];
    snprintf(path, sizeof path, "%s/coop_trial_flags.txt", dir ? dir : "");
    FILE *f = dir && *dir ? fopen(path, "r") : NULL;
    uint64_t tp = gone_tp_now();
    int cleared = 0;
    while (f && tp && fgets(line, sizeof line, f)) {
        line[strcspn(line, "\r\n")] = 0;
        if (!line[0]) continue;
        snprintf(flag, sizeof flag, "AocField_%s", line);
        uint64_t fl = gone_flag(tp, crc_of(flag));
        if (fl && (LD8(fl + 0xb) & 1) && gdt_set_bool(c, flag, false)) cleared++;
    }
    if (f) fclose(f);
    if (!late) coop_net_damage_forget();
    for (int i = 0; !late && i < enemy_count; i++) {
        struct Enemy *e = &enemies[i];
        e->own_base = e->own, e->remote_base = 0, e->applied_remote = 0, e->hitfx_remote = 0;
    }
    LOG("[coop] trial: rooms as new (%d flags cleared%s)\n", cleared,
        f ? "" : "; no coop_trial_flags.txt: run setup_coop.sh, or rooms stay cleared on a second run");
}

static void trial_prepare_player(Cpu *c, int course, bool fair_stats, bool late) {
    trial_rooms_as_new(c, late);
    // Ensure Trial course & floor GDT vars
    gdt_set_s32(c, "100enemy_CurrentCourse", course - 1);  // (the game counts the courses 0..2)
    gdt_set_s32(c, "100enemy_Now_Floor_Number", 1);
    gdt_set_bool(c, "100enemy_Finish", false);
    if (fair_stats) {
        static const char *const essentials[] = {
            "IsGet_Item_Conductor", "IsGet_Obj_DRStone_Get",
            "IsGet_RemoteBomb", "IsGet_RemoteBomb2", "IsGet_Magnetglove",
            "IsGet_StopTimer", "IsGet_IceMaker",
        };
        for (size_t i = 0; i < sizeof essentials / sizeof essentials[0]; i++)
            gdt_set_bool(c, essentials[i], true);
        int32_t max_h = 0;
        if (gdt_get_s32("MaxHartValue", &max_h) && max_h < TRIAL_FAIR_HEARTS) {
            sinv_apply_hearts(c, TRIAL_FAIR_HEARTS);  // (also the live maximum, else A_SET_LIFE stops at the old one)
            max_h = TRIAL_FAIR_HEARTS;
        }
        uint64_t pinfo = player_info_ptr();
        if (pinfo) {
            int heal = max_h >= 12 ? max_h : TRIAL_FAIR_HEARTS;
            dn_call(c, A_SET_LIFE, pinfo, (uint64_t)heal, 0);
            float smax = LDF32(pinfo + HUD_PI_STAMINA_MAX);
            if (isfinite(smax) && smax < 2000.0f) sinv_apply_stamina(c, 2000);  // (flags too: the warp reads them back)
        }
    } else {
        uint64_t pinfo = player_info_ptr();
        int32_t max_h = 0;
        if (pinfo && gdt_get_s32("MaxHartValue", &max_h) && max_h >= 12)
            dn_call(c, A_SET_LIFE, pinfo, (uint64_t)max_h, 0);
    }
    trial_strip_pouch(c);
}

// A downed or spectating Link has to leave the game's PlayerDead state before a warp: with only his life restored the
// game went on to its Game Over (Demo006_0) and the warp was lost. Gets him up as a teammate's revive does; true once
// he is up (the caller keeps its warp pending and asks again next frame until then).
static bool trial_ready_to_warp(Cpu *c) {
    if (dn.phase == DN_ALIVE) return true;
    if (dn.phase == DN_DOWN || dn.phase == DN_SPECTATE) {
        uint64_t pa = dn_pa(), mgr = dn_mgr();
        if (pa && mgr) dn_stand_up(c, pa, mgr);
    }
    return false;
}

static bool trial_exec_warp(Cpu *c, const char *sec, const char *pos_name, int course, int floor_num) {
    if (!sec || !sec[0] || !pos_name || !pos_name[0]) return false;
    if (course >= 1 && course <= 3) gdt_set_s32(c, "100enemy_CurrentCourse", course - 1);
    if (floor_num >= 1 && floor_num <= 60) gdt_set_s32(c, "100enemy_Now_Floor_Number", floor_num);
    // Before the paraglider the game throws anyone off the Great Plateau out (Demo048_0), the Trial's rooms included
    gdt_set_bool(c, "IsGet_PlayerStole2", true);
    char map[48];
    snprintf(map, sizeof map, "AocField/%s", sec);
    bool ok = tp_warp(c, map, pos_name);
    if (ok) {
        tr.cur_floor_idx = trial_floor_find_pos(pos_name);
        snprintf(tr.cur_sec, sizeof tr.cur_sec, "%s", sec);
        snprintf(tr.cur_pos, sizeof tr.cur_pos, "%s", pos_name);
        if (course >= 1 && course <= 3) tr.course = course;
        if (floor_num >= 1 && floor_num <= 60) tr.floor_num = floor_num;
        tr.ignore_room_until_ns = plat_now_ns() + 8000000000ull;
        LOG("[coop] trial: warped to %s / %s (course %d floor %d)\n", map, pos_name, tr.course, tr.floor_num);
    }
    return ok;
}

// ---- Public UI/CLI request entry points (called from menu thread / CLI)
bool coop_trial_request_start(int course) {
    if (!trial_env_on() || !coop_net_on() || !coop_net_is_host() || course < 1 || course > 3) return false;
    __atomic_store_n(&tr.req_start_course, course, __ATOMIC_RELEASE);
    return true;
}
bool coop_trial_request_sync_floor(void) {
    if (!trial_env_on() || !coop_net_on() || !coop_net_is_host()) return false;
    __atomic_store_n(&tr.req_sync_floor, 1, __ATOMIC_RELEASE);
    return true;
}
bool coop_trial_request_reset_scores(void) {
    if (!trial_env_on() || !coop_net_on() || !coop_net_is_host()) return false;
    __atomic_store_n(&tr.req_reset_scores, 1, __ATOMIC_RELEASE);
    return true;
}
const char *coop_trial_status_text(void) {
    if (!coop_net_on()) return "Start or join a co-op session first.";
    if (!__atomic_load_n(&tr.in_aoc, __ATOMIC_ACQUIRE))
        return coop_net_is_host() ? "Ready — pick a Trial below to launch everyone." : "Waiting for host to start a Trial.";
    snprintf(tr.status, sizeof tr.status, "%s — Floor %d (%d/%d alive)",
             trial_course_name(tr.course), tr.floor_num > 0 ? tr.floor_num : 1, tr.alive_count, tr.total_count);
    return tr.status;
}

// ---- Network event handlers (called from gate.inc world_event_from)
static void trial_ev(Cpu *c, const uint8_t *data, int len, int origin) {
    (void)c;
    if (!trial_env_on() || len != (int)sizeof(CoopTrialEv) || origin < 0 || origin >= COOP_MAX_PLAYERS) return;
    CoopTrialEv e;
    memcpy(&e, data, sizeof e);
    if (!coop_trial_ev_ok(&e)) { LOG("[coop] trial: bad event dropped\n"); return; }
    uint64_t now = plat_now_ns();
    if (e.what == COOP_TRIAL_OPT) {
        if (coop_net_is_host() || origin != 0) return;
        tr.host_mode = (e.state & COOP_TRIAL_OPT_MODE) ? 1 : 0;
        tr.host_fair_stats = (e.state & COOP_TRIAL_OPT_FAIR_STATS) ? 1 : 0;
        tr.host_pvp_lethal = (e.state & COOP_TRIAL_OPT_PVP_LETHAL) ? 1 : 0;
        return;
    }
    if (e.what == COOP_TRIAL_STATE) {
        tr.peers[origin].state = e.state;
        tr.peers[origin].floor_num = e.floor;
        tr.peers[origin].state_ns = now;
        return;
    }
    if (e.what == COOP_TRIAL_RESET_SCORE) {
        if (origin != 0) return;
        tr.run_id = e.run_id;
        trial_scores_reset_local(e.run_id);
        trial_set_banner("Scoreboard reset", false, 2500000000ull);
        return;
    }
    if (e.what == COOP_TRIAL_START) {
        if (origin != 0) return;
        tr.run_id = e.run_id;
        tr.pend_enter = true;
        tr.pend_course = e.course;
        tr.pend_fair = (e.state & COOP_TRIAL_OPT_FAIR_STATS) != 0;
        tr.wipe_restart_at_ns = 0;
        tr.all_dead_since_ns = 0;
        trial_scores_reset_local(e.run_id);
        char msg[96];
        snprintf(msg, sizeof msg, "Starting %s...", trial_course_name(e.course));
        trial_set_banner(msg, false, 4000000000ull);
        LOG("[coop] trial: host started course %d (run %u)\n", e.course, e.run_id);
        return;
    }
    if (e.what == COOP_TRIAL_FLOOR) {
        if (!trial_mode_active()) return;
        // Ignore if we are already on that exact floor room
        int target_idx = trial_floor_find_pos(e.pos_name);
        float me_pos[3];
        bool already_there = false;
        if (trial_in_aocfield_now() && player_pos(me_pos)) {
            if (target_idx >= 0) {
                float dx = me_pos[0] - trial_floors[target_idx].x, dz = me_pos[2] - trial_floors[target_idx].z;
                if (dx * dx + dz * dz < TRIAL_ROOM_MATCH_M * TRIAL_ROOM_MATCH_M) already_there = true;
            } else if (!strcmp(tr.cur_pos, e.pos_name)) {
                already_there = true;
            }
        }
        if (already_there && dn.phase == DN_ALIVE) {
            if (e.floor > tr.floor_num) tr.floor_num = e.floor;
            return;
        }
        tr.pend_warp = true;
        snprintf(tr.pend_sec, sizeof tr.pend_sec, "%s", e.sec);
        snprintf(tr.pend_pos, sizeof tr.pend_pos, "%s", e.pos_name);
        tr.pend_course = e.course ? e.course : tr.course;
        tr.pend_floor = e.floor ? e.floor : tr.floor_num + 1;
        tr.pend_revive_on_warp = (dn.phase == DN_DOWN || dn.phase == DN_SPECTATE || dn.phase == DN_DEAD);
        tr.pend_warp_after_ns = now + 1200000000ull;  // brief grace so natural warp doesn't double-fire
        char msg[96];
        if (!strcmp(e.pos_name, "Goal"))
            snprintf(msg, sizeof msg, "Trial Cleared! Warping to the Pedestal...");
        else if (tr.pend_revive_on_warp)
            snprintf(msg, sizeof msg, "Respawning on Floor %d!", tr.pend_floor);
        else
            snprintf(msg, sizeof msg, "Advancing to Floor %d...", tr.pend_floor);
        trial_set_banner(msg, false, 3500000000ull);
        LOG("[coop] trial: synced floor warp from player %d -> AocField/%s %s (floor %d)\n",
            origin, e.sec, e.pos_name, tr.pend_floor);
        return;
    }
    if (e.what == COOP_TRIAL_WIPE) {
        if (origin != 0) return;
        tr.run_id = e.run_id;
        tr.wipe_course = e.course ? e.course : (tr.course ? tr.course : 1);
        tr.wipe_restart_at_ns = now + TRIAL_WIPE_DELAY_NS;
        trial_set_banner("TEAM WIPE! Restarting Trial at Floor 1...", true, TRIAL_WIPE_DELAY_NS + 1500000000ull);
        LOG("[coop] trial: TEAM WIPE received (course %d run %u)\n", tr.wipe_course, e.run_id);
        return;
    }
    if (e.what == COOP_TRIAL_FINISH) {
        char msg[96];
        snprintf(msg, sizeof msg, "%s CLEARED! Victory!", trial_course_name(e.course ? e.course : tr.course));
        trial_set_banner(msg, false, 7000000000ull);
        return;
    }
}

static void trial_score_ev(const uint8_t *data, int len, int origin) {
    if (!trial_env_on() || len != (int)sizeof(CoopScoreEv) || origin < 0 || origin >= COOP_MAX_PLAYERS) return;
    CoopScoreEv e;
    memcpy(&e, data, sizeof e);
    if (!coop_score_ev_ok(&e)) return;
    int p = (int)e.pid;
    if (p == trial_my_pid()) return;
    tr.peers[p].kills = e.kills;
    tr.peers[p].deaths = e.deaths;
    tr.peers[p].revives = e.revives;
    tr.peers[p].damage = e.damage;
    tr.peers[p].pvp_hits = e.pvp_hits;
    tr.peers[p].run_id = e.run_id;
    tr.peers[p].seen_ns = plat_now_ns();
}

// Count alive enemies in the current Trial room (both placed and spawned extra copies).
static void trial_count_room_enemies(int *total_out, int *extra_out) {
    int tot = 0, ext = 0;
    float cx = 0, cz = 0;
    bool have_c = false;
    if (tr.cur_floor_idx >= 0 && tr.cur_floor_idx < trial_floors_n) {
        cx = trial_floors[tr.cur_floor_idx].x;
        cz = trial_floors[tr.cur_floor_idx].z;
        have_c = true;
    } else {
        float me[3];
        if (player_pos(me)) cx = me[0], cz = me[2], have_c = true;
    }
    if (!have_c) { *total_out = 0; *extra_out = 0; return; }
    float r2 = TRIAL_ENEMY_ROOM_M * TRIAL_ENEMY_ROOM_M;
    for (int i = 0; i < enemy_count; i++) {
        const struct Enemy *e = &enemies[i];
        if (!e->actor || e->animal || !enemy_alive(e)) continue;
        if (strncmp(e->name, "Enemy_", 6)) continue;
        if (stal_body_name(e->name)) continue;
        const float *m = (const float *)(uintptr_t)(e->actor + ACTOR_MTX);
        float dx = m[3] - cx, dz = m[11] - cz;
        if (dx * dx + dz * dz > r2) continue;
        tot++;
        if (e->spawned) ext++;
    }
    *total_out = tot;
    *extra_out = ext;
}

// Publish thread-safe HUD snapshot for runtime/ui/menu.mm.
static void trial_hud_publish(uint64_t now) {
    CoopTrialHud h = {0};
    int mode = g_settings.coop_trial_scoreboard;  // 0 off, 1 auto, 2 always
    h.in_trial = tr.in_aoc;
    h.course = tr.course;
    h.floor_num = tr.floor_num;
    h.alive_count = tr.alive_count;
    h.total_count = tr.total_count;
    h.enemies_left = tr.enemies_left;
    h.extra_left = tr.extra_left;
    h.local_state = tr.local_state;
    snprintf(h.floor_name, sizeof h.floor_name, "%s", tr.cur_pos);

    if (tr.banner[0] && tr.banner_until_ns > now) {
        snprintf(h.banner, sizeof h.banner, "%s", tr.banner);
        uint64_t rem = tr.banner_until_ns - now;
        h.banner_alpha = rem < 500000000ull ? (float)rem / 500000000.0f : 1.0f;
        h.banner_warn = tr.banner_warn;
    } else if (tr.in_aoc && tr.local_state == COOP_TRIAL_PLAYER_SPECTATE) {
        snprintf(h.banner, sizeof h.banner, "ELIMINATED — Respawning on next floor (%d/%d alive)",
                 tr.alive_count, tr.total_count);
        h.banner_alpha = 1.0f;
        h.banner_warn = true;
    }

    bool want_panel = coop_net_on() && trial_env_on() &&
                      ((mode == 2) || (mode == 1 && tr.in_aoc));
    h.show_panel = want_panel;

    if (want_panel || h.banner[0]) {
        int me = trial_my_pid();
        uint32_t live = coop_net_players(5.0) | (1u << me);
        for (int p = 0; p < COOP_MAX_PLAYERS && h.count < COOP_MAX_PLAYERS; p++) {
            if (!(live >> p & 1)) continue;
            CoopTrialScoreRow *r = &h.rows[h.count++];
            r->pid = p;
            r->local = (p == me);
            r->kills = tr.peers[p].kills;
            r->deaths = tr.peers[p].deaths;
            r->revives = tr.peers[p].revives;
            r->damage = tr.peers[p].damage;
            r->pvp_hits = tr.peers[p].pvp_hits;
            if (p == me) {
                r->state = tr.local_state;
                r->down_secs = dn.phase == DN_DOWN ? (int)ceilf(downed_self_secs()) : 0;
                r->tint = g_settings.coop_tint;
                const char *nm = g_settings.coop_name[0] ? g_settings.coop_name : "You";
                snprintf(r->name, sizeof r->name, "%s", nm);
            } else {
                int st = tr.peers[p].state;
                if (dn.other[p].on) st = COOP_TRIAL_PLAYER_DOWNED;
                r->state = st;
                r->down_secs = downed_tag_secs(p);
                r->tint = coop_net_player_tint(p);
                if (!coop_net_player_name(p, r->name, sizeof r->name) || !r->name[0])
                    snprintf(r->name, sizeof r->name, "Player %d", p + 1);
            }
        }
        // Sort rows by kills desc, then revives desc, then damage desc, then pid asc
        for (int i = 0; i < h.count; i++) {
            for (int j = i + 1; j < h.count; j++) {
                CoopTrialScoreRow *a = &h.rows[i], *b = &h.rows[j];
                bool swap = (b->kills > a->kills) ||
                            (b->kills == a->kills && b->revives > a->revives) ||
                            (b->kills == a->kills && b->revives == a->revives && b->damage > a->damage);
                if (swap) { CoopTrialScoreRow tmp = *a; *a = *b; *b = tmp; }
            }
        }
    }

    int s = __atomic_load_n(&tr.hud_seq, __ATOMIC_RELAXED);
    __atomic_store_n(&tr.hud_seq, s + 1, __ATOMIC_RELEASE);
    tr.hud = h;
    __atomic_store_n(&tr.hud_seq, s + 2, __ATOMIC_RELEASE);
}

bool coop_trial_hud(CoopTrialHud *out) {
    if (!out) return false;
    for (int tries = 0; tries < 4; tries++) {
        int s1 = __atomic_load_n(&tr.hud_seq, __ATOMIC_ACQUIRE);
        if (s1 & 1) continue;
        CoopTrialHud tmp = tr.hud;
        int s2 = __atomic_load_n(&tr.hud_seq, __ATOMIC_ACQUIRE);
        if (s1 == s2) {
            *out = tmp;
            return tmp.show_panel || tmp.banner[0] != 0;
        }
    }
    memset(out, 0, sizeof *out);
    return false;
}

// Per-frame Trial of the Sword manager (game thread, called from rt_coop_game_frame).
static void trial_frame(Cpu *c) {
    uint64_t now = plat_now_ns();
    if (!trial_env_on() || !coop_net_on()) {
        __atomic_store_n(&tr.in_aoc, false, __ATOMIC_RELEASE);
        trial_hud_publish(now);
        return;
    }

    bool in_aoc = trial_in_aocfield_now();
    __atomic_store_n(&tr.in_aoc, in_aoc, __ATOMIC_RELEASE);

    // 1. Host broadcasts Trial options periodically so guests stay in sync
    if (coop_net_is_host() && now - tr.opt_sent_ns >= TRIAL_OPT_REFRESH_NS) {
        tr.opt_sent_ns = now;
        CoopTrialEv opt = {0};
        opt.what = COOP_TRIAL_OPT;
        opt.state = (uint8_t)((g_settings.coop_trial_mode ? COOP_TRIAL_OPT_MODE : 0) |
                              (g_settings.coop_trial_fair_stats ? COOP_TRIAL_OPT_FAIR_STATS : 0) |
                              (g_settings.coop_pvp_lethal ? COOP_TRIAL_OPT_PVP_LETHAL : 0));
        opt.run_id = tr.run_id;
        coop_net_send_event(COOP_EV_TRIAL, &opt, (int)sizeof opt);
    }

    // 2. Consume host menu/CLI requests
    int req_course = __atomic_exchange_n(&tr.req_start_course, 0, __ATOMIC_ACQ_REL);
    if (req_course >= 1 && req_course <= 3 && coop_net_is_host()) {
        tr.run_id++;
        CoopTrialEv ev = {0};
        ev.what = COOP_TRIAL_START;
        ev.course = (uint8_t)req_course;
        ev.floor = 1;
        ev.state = (uint8_t)(g_settings.coop_trial_fair_stats ? COOP_TRIAL_OPT_FAIR_STATS : 0);
        ev.run_id = tr.run_id;
        coop_net_send_event(COOP_EV_TRIAL, &ev, (int)sizeof ev);
        tr.pend_enter = true;
        tr.pend_course = req_course;
        tr.pend_fair = g_settings.coop_trial_fair_stats;
        tr.wipe_restart_at_ns = 0;
        tr.all_dead_since_ns = 0;
        trial_scores_reset_local(tr.run_id);
        char msg[96];
        snprintf(msg, sizeof msg, "Starting %s...", trial_course_name(req_course));
        trial_set_banner(msg, false, 4000000000ull);
        LOG("[coop] trial: host launching course %d (run %u)\n", req_course, tr.run_id);
    }

    if (__atomic_exchange_n(&tr.req_reset_scores, 0, __ATOMIC_ACQ_REL) && coop_net_is_host()) {
        tr.run_id++;
        CoopTrialEv ev = {0};
        ev.what = COOP_TRIAL_RESET_SCORE;
        ev.run_id = tr.run_id;
        coop_net_send_event(COOP_EV_TRIAL, &ev, (int)sizeof ev);
        trial_scores_reset_local(tr.run_id);
        trial_set_banner("Scoreboard reset", false, 2500000000ull);
    }

    if (__atomic_exchange_n(&tr.req_sync_floor, 0, __ATOMIC_ACQ_REL) && coop_net_is_host() && in_aoc) {
        float me[3];
        if (player_pos(me)) {
            int idx = trial_floor_at(me);
            const char *sec = idx >= 0 ? trial_floors[idx].sec : tr.cur_sec;
            const char *pos = idx >= 0 ? trial_floors[idx].pos_name : tr.cur_pos;
            if (sec[0] && pos[0]) {
                CoopTrialEv ev = {0};
                ev.what = COOP_TRIAL_FLOOR;
                ev.course = (uint8_t)(tr.course >= 1 && tr.course <= 3 ? tr.course : 1);
                ev.floor = (uint8_t)(tr.floor_num >= 1 && tr.floor_num <= 60 ? tr.floor_num : 1);
                ev.run_id = tr.run_id;
                snprintf(ev.sec, sizeof ev.sec, "%s", sec);
                snprintf(ev.pos_name, sizeof ev.pos_name, "%s", pos);
                if (coop_trial_ev_ok(&ev)) {
                    coop_net_send_event(COOP_EV_TRIAL, &ev, (int)sizeof ev);
                    trial_set_banner("Syncing squad to your floor...", false, 3000000000ull);
                }
            }
        }
    }

    // 3. Execute delayed team-wipe restart
    if (tr.wipe_restart_at_ns && now >= tr.wipe_restart_at_ns) {
        tr.wipe_restart_at_ns = 0;
        tr.pend_enter = true;
        tr.pend_course = tr.wipe_course ? tr.wipe_course : (tr.course ? tr.course : 1);
        tr.pend_fair = trial_fair_stats_active();
    }

    // 4. Execute pending Trial quick-launch / wipe restart once game is out of loading/pause
    if (tr.pend_enter && local_in_world() && !local_paused() && !spawn_hold() && !coop_save_busy()) {
        if (trial_ready_to_warp(c) && !framepace_in_event()) {
            tr.pend_enter = false;
            tr.pend_warp = false;
            int course = tr.pend_course >= 1 && tr.pend_course <= 3 ? tr.pend_course : 1;
            trial_prepare_player(c, course, tr.pend_fair, false);
            const char *sec = "A-1", *pos = "Entrance_1";
            trial_course_start_pos(course, &sec, &pos);
            trial_exec_warp(c, sec, pos, course, 1);
            for (int p = 0; p < COOP_MAX_PLAYERS; p++) tr.peers[p].state = COOP_TRIAL_PLAYER_ALIVE;
            tr.all_dead_since_ns = 0;
        }
    }

    // 5. Execute pending synced floor warp
    if (tr.pend_warp && now >= tr.pend_warp_after_ns && local_in_world() && !local_paused() && !spawn_hold() && !coop_save_busy()) {
        if (trial_ready_to_warp(c) && !framepace_in_event()) {
            tr.pend_warp = false;
            // From outside the Trial (joined late, or came back after a crash): the same start as everyone else had
            if (!in_aoc) trial_prepare_player(c, tr.pend_course, trial_fair_stats_active(), true);
            trial_exec_warp(c, tr.pend_sec, tr.pend_pos, tr.pend_course, tr.pend_floor);
        }
    }

    // 6. Active AocField monitoring: room detection, extra-enemy portal gate, synced floor advance, wipe check
    if (in_aoc && trial_mode_active()) {
        int32_t g_course = 0, g_floor = 0;
        if (gdt_get_s32("100enemy_CurrentCourse", &g_course) && g_course >= 0 && g_course <= 2) tr.course = g_course + 1;
        if (gdt_get_s32("100enemy_Now_Floor_Number", &g_floor) && g_floor >= 1 && g_floor <= 60) tr.floor_num = g_floor;

        // Track local alive/downed/spectate state
        int want_st = dn.phase == DN_SPECTATE ? COOP_TRIAL_PLAYER_SPECTATE
                    : dn.phase == DN_DOWN     ? COOP_TRIAL_PLAYER_DOWNED
                                              : COOP_TRIAL_PLAYER_ALIVE;
        if (want_st != tr.local_state || now - tr.state_sent_ns >= TRIAL_STATE_REFRESH_NS) {
            int me = trial_my_pid();
            tr.local_state = want_st;
            tr.peers[me].state = want_st;
            tr.peers[me].state_ns = now;
            trial_send_state(want_st);
        }

        // Count room enemies every 250 ms
        static uint64_t next_scan_ns;
        if (now >= next_scan_ns) {
            next_scan_ns = now + 250000000ull;
            trial_count_room_enemies(&tr.enemies_left, &tr.extra_left);
        }

        // Extra-enemy room-clear portal gate: block Demo204_* exit warp while extra enemies remain alive!
        if (tr.extra_left > 0 && dn.phase == DN_ALIVE) {
            uint64_t mgr = dn_mgr(), ev = 0;
            const char *evn = dn_ev(mgr, &ev);
            if (ev && !strncmp(evn, "Demo204_", 8)) {
                dn_call(c, A_EV_ABORT, ev, 0, 0);
                if (LD32(mgr + 0xe0)) dn_call(c, A_EV_CLEAR_REQUESTS, mgr, 0, 0);
                if (now - tr.last_portal_block_ns > 1500000000ull) {
                    tr.last_portal_block_ns = now;
                    char msg[96];
                    snprintf(msg, sizeof msg, "Clear all enemies first! (%d remaining)", tr.enemies_left);
                    trial_set_banner(msg, true, 3000000000ull);
                    LOG("[coop] trial: blocked %s exit portal (%d extra / %d total enemies still alive)\n",
                        evn, tr.extra_left, tr.enemies_left);
                }
            }
        }

        // Detect room transition -> broadcast COOP_TRIAL_FLOOR to pull entire squad together!
        float me_pos[3];
        if (local_in_world() && !framepace_in_event() && player_pos(me_pos)) {
            int idx = trial_floor_at(me_pos);
            if (idx >= 0 && idx != tr.cur_floor_idx) {
                bool had_prev = tr.cur_floor_idx >= 0;
                tr.cur_floor_idx = idx;
                snprintf(tr.cur_sec, sizeof tr.cur_sec, "%s", trial_floors[idx].sec);
                snprintf(tr.cur_pos, sizeof tr.cur_pos, "%s", trial_floors[idx].pos_name);
                if (had_prev && now >= tr.ignore_room_until_ns) {
                    if (g_floor >= 1 && g_floor <= 60) tr.floor_num = g_floor;
                    else tr.floor_num++;
                    CoopTrialEv ev = {0};
                    ev.what = COOP_TRIAL_FLOOR;
                    ev.course = (uint8_t)(tr.course >= 1 && tr.course <= 3 ? tr.course : 1);
                    ev.floor = (uint8_t)(tr.floor_num >= 1 && tr.floor_num <= 60 ? tr.floor_num : 1);
                    ev.run_id = tr.run_id;
                    snprintf(ev.sec, sizeof ev.sec, "%s", tr.cur_sec);
                    snprintf(ev.pos_name, sizeof ev.pos_name, "%s", tr.cur_pos);
                    if (coop_trial_ev_ok(&ev)) {
                        coop_net_send_event(COOP_EV_TRIAL, &ev, (int)sizeof ev);
                        LOG("[coop] trial: advanced to AocField/%s %s (floor %d): broadcast to squad\n",
                            tr.cur_sec, tr.cur_pos, tr.floor_num);
                    }
                    if (!strcmp(tr.cur_pos, "Goal")) {
                        CoopTrialEv fin = {0};
                        fin.what = COOP_TRIAL_FINISH;
                        fin.course = (uint8_t)(tr.course >= 1 && tr.course <= 3 ? tr.course : 1);
                        fin.floor = (uint8_t)(tr.floor_num >= 1 && tr.floor_num <= 60 ? tr.floor_num : 1);
                        fin.run_id = tr.run_id;
                        coop_net_send_event(COOP_EV_TRIAL, &fin, (int)sizeof fin);
                        char msg[96];
                        snprintf(msg, sizeof msg, "%s CLEARED! Victory!", trial_course_name(tr.course));
                        trial_set_banner(msg, false, 7000000000ull);
                    }
                }
            }
        }

        // Compute alive / total squad counts in AocField & detect Team Wipe (host authoritative)
        int me = trial_my_pid();
        uint32_t live = coop_net_players(4.0) | (1u << me);
        uint32_t aoc_crc = (uint32_t)crc32(0, (const Bytef *)"AocField", 8);
        int alive_n = 0, total_n = 0;
        for (int p = 0; p < COOP_MAX_PLAYERS; p++) {
            if (!(live >> p & 1)) continue;
            if (p == me) {
                total_n++;
                if (tr.local_state == COOP_TRIAL_PLAYER_ALIVE) alive_n++;
            } else {
                CoopState rs;
                double age = 99;
                coop_net_view(p);
                bool have = coop_net_get_remote(&rs, &age) && age < 4.0;
                coop_net_view(-1);
                if (!have || rs.area != aoc_crc) continue;
                total_n++;
                int pst = dn.other[p].on ? COOP_TRIAL_PLAYER_DOWNED : tr.peers[p].state;
                if (pst == COOP_TRIAL_PLAYER_ALIVE) alive_n++;
            }
        }
        tr.alive_count = alive_n;
        tr.total_count = total_n;

        if (coop_net_is_host() && total_n > 0 && !tr.wipe_restart_at_ns && !tr.pend_enter) {
            if (alive_n == 0) {
                if (!tr.all_dead_since_ns) tr.all_dead_since_ns = now;
                else if (now - tr.all_dead_since_ns >= TRIAL_WIPE_GRACE_NS) {
                    tr.all_dead_since_ns = 0;
                    tr.run_id++;
                    int c_id = tr.course >= 1 && tr.course <= 3 ? tr.course : 1;
                    CoopTrialEv w = {0};
                    w.what = COOP_TRIAL_WIPE;
                    w.course = (uint8_t)c_id;
                    w.floor = 1;
                    w.run_id = tr.run_id;
                    coop_net_send_event(COOP_EV_TRIAL, &w, (int)sizeof w);
                    tr.wipe_course = c_id;
                    tr.wipe_restart_at_ns = now + TRIAL_WIPE_DELAY_NS;
                    trial_set_banner("TEAM WIPE! Restarting Trial at Floor 1...", true, TRIAL_WIPE_DELAY_NS + 1500000000ull);
                    LOG("[coop] trial: host detected TEAM WIPE (0/%d alive) -> restarting course %d\n", total_n, c_id);
                }
            } else {
                tr.all_dead_since_ns = 0;
            }
        }
    } else {
        tr.cur_floor_idx = -1;
        tr.enemies_left = 0;
        tr.extra_left = 0;
        tr.all_dead_since_ns = 0;
    }

    // 7. Broadcast local LAN scoreboard stats when dirty (throttled)
    if (tr.score_dirty && now - tr.score_sent_ns >= TRIAL_SCORE_MIN_NS) {
        int me = trial_my_pid();
        CoopScoreEv s = {0};
        s.pid = (uint8_t)me;
        s.run_id = tr.run_id;
        s.kills = tr.peers[me].kills;
        s.deaths = tr.peers[me].deaths;
        s.revives = tr.peers[me].revives;
        s.damage = tr.peers[me].damage;
        s.pvp_hits = tr.peers[me].pvp_hits;
        if (coop_score_ev_ok(&s) && coop_net_send_event(COOP_EV_SCORE, &s, (int)sizeof s)) {
            tr.score_dirty = false;
            tr.score_sent_ns = now;
        }
    }

    trial_hud_publish(now);
}

RT_ON_RESET(coop_trial_reset) {
    memset(&tr, 0, sizeof tr);
    tr.cur_floor_idx = -1;
    tr.host_mode = tr.host_fair_stats = tr.host_pvp_lethal = -1;
    tr.state_sent_val = -1;
}
