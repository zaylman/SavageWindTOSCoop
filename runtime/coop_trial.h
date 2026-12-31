// Trial of the Sword multiplayer mode (runtime/coop/trial.inc): synced floor warps, quick-launch,
// bleed-out spectate + next-floor respawn, team wipe restart, extra-enemy room-clear gate, and live LAN scoreboard.
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "coop_net.h"

#ifdef __cplusplus
extern "C" {
#endif

enum {
    COOP_TRIAL_PLAYER_ALIVE = 0,
    COOP_TRIAL_PLAYER_DOWNED = 1,
    COOP_TRIAL_PLAYER_SPECTATE = 2,
};

typedef struct {
    int pid;
    int tint;
    int state;             // COOP_TRIAL_PLAYER_*
    int down_secs;         // remaining revive seconds when DOWNED
    uint32_t kills;
    uint32_t deaths;
    uint32_t revives;
    uint32_t damage;
    uint32_t pvp_hits;
    bool local;
    char name[COOP_NAME_LEN];
} CoopTrialScoreRow;

typedef struct {
    bool show_panel;       // true when scoreboard/Trial HUD should be drawn
    bool in_trial;         // true when local player is in AocField
    int course;            // 0 unknown, 1 Beginning, 2 Middle, 3 Final
    int floor_num;         // 1..23 (or 0 unknown)
    int alive_count;
    int total_count;
    int enemies_left;      // alive enemies in current room (placed + extra)
    int extra_left;        // alive extra enemies blocking portal
    int local_state;       // COOP_TRIAL_PLAYER_*
    char floor_name[24];   // StartPos name (e.g. "Entrance_1", "Grass_3")
    char banner[96];       // transient center-top status banner ("" = none)
    float banner_alpha;    // 0..1
    bool banner_warn;      // red/amber emphasis (wipe / blocked / eliminated)
    int count;
    CoopTrialScoreRow rows[COOP_MAX_PLAYERS];
} CoopTrialHud;

bool coop_trial_hud(CoopTrialHud *out);          // (any thread) fills snapshot; returns true if anything to draw
bool coop_trial_request_start(int course);       // host: 1 Beginning, 2 Middle, 3 Final
bool coop_trial_request_sync_floor(void);        // host: pull everyone to host's current Trial floor
bool coop_trial_request_reset_scores(void);      // host: clear LAN scoreboard counters
const char *coop_trial_status_text(void);        // short status string for Co-op menu
bool coop_trial_in_aocfield(void);               // (any thread) local player currently in AocField
bool coop_trial_pvp_lethal_active(void);         // (any thread) host's lethal friendly-fire toggle

#ifdef __cplusplus
}
#endif
