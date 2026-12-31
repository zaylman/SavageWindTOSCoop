// Unit tests for Trial of the Sword co-op protocol events (COOP_EV_TRIAL, COOP_EV_SCORE)
// and host <-> multi-guest UDP reliable delivery.
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifndef _WIN32
#include <time.h>
#endif

#include "../runtime/coop_net.c"
#include "../runtime/coop_steam.c"

uint64_t rt_log_bytes;
void rt_log_capped(void) {}
uint64_t plat_now_ns(void) {
#ifdef _WIN32
    return (uint64_t)GetTickCount64() * 1000000ull;
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
#endif
}
void coop_upnp_start(int port) { (void)port; }
void coop_upnp_stop(void) {}
void coop_upnp_shutdown(void) {}
void coop_upnp_status(CoopUpnpStatus *out) { memset(out, 0, sizeof *out); }

static void test_trial_validation(void) {
    CoopTrialEv e;
    memset(&e, 0, sizeof e);
    assert(!coop_trial_ev_ok(&e));  // what=0 invalid

    // Valid START
    e.what = COOP_TRIAL_START;
    e.course = 1;
    e.floor = 1;
    e.state = COOP_TRIAL_OPT_FAIR_STATS;
    e.run_id = 1;
    assert(coop_trial_ev_ok(&e));

    // Invalid course on START
    e.course = 0;
    assert(!coop_trial_ev_ok(&e));
    e.course = 4;
    assert(!coop_trial_ev_ok(&e));

    // Valid FLOOR
    memset(&e, 0, sizeof e);
    e.what = COOP_TRIAL_FLOOR;
    e.course = 2;
    e.floor = 7;
    e.run_id = 3;
    snprintf(e.sec, sizeof e.sec, "A-2");
    snprintf(e.pos_name, sizeof e.pos_name, "Dark_1");
    assert(coop_trial_ev_ok(&e));

    // Bad section / missing pos_name / path injection on FLOOR
    snprintf(e.sec, sizeof e.sec, "Z-9");
    assert(!coop_trial_ev_ok(&e));
    snprintf(e.sec, sizeof e.sec, "A-2");
    snprintf(e.pos_name, sizeof e.pos_name, "../evil");
    assert(!coop_trial_ev_ok(&e));
    e.pos_name[0] = 0;
    assert(!coop_trial_ev_ok(&e));

    // Valid STATE & bounds
    memset(&e, 0, sizeof e);
    e.what = COOP_TRIAL_STATE;
    e.course = 1;
    e.floor = 5;
    e.state = 2;  // SPECTATE
    assert(coop_trial_ev_ok(&e));
    e.state = 3;
    assert(!coop_trial_ev_ok(&e));

    // Valid OPT & reserved bit check
    memset(&e, 0, sizeof e);
    e.what = COOP_TRIAL_OPT;
    e.state = COOP_TRIAL_OPT_MODE | COOP_TRIAL_OPT_FAIR_STATS | COOP_TRIAL_OPT_PVP_LETHAL;
    assert(coop_trial_ev_ok(&e));
    e.state |= 0x80u;
    assert(!coop_trial_ev_ok(&e));

    // Valid WIPE / FINISH / RESET_SCORE
    memset(&e, 0, sizeof e);
    e.what = COOP_TRIAL_WIPE;
    e.course = 3;
    e.run_id = 9;
    assert(coop_trial_ev_ok(&e));
    e.what = COOP_TRIAL_FINISH;
    assert(coop_trial_ev_ok(&e));
    e.what = COOP_TRIAL_RESET_SCORE;
    assert(coop_trial_ev_ok(&e));

    // Size fits reliable event frame
    assert(sizeof(CoopTrialEv) <= COOP_EVENT_DATA);
    printf("test_trial_validation: OK (sizeof CoopTrialEv = %zu)\n", sizeof(CoopTrialEv));
}

static void test_score_validation(void) {
    CoopScoreEv s;
    memset(&s, 0, sizeof s);
    s.pid = 0;
    s.run_id = 2;
    s.kills = 17;
    s.deaths = 2;
    s.revives = 4;
    s.damage = 4250;
    s.pvp_hits = 3;
    assert(coop_score_ev_ok(&s));

    s.pid = COOP_MAX_PLAYERS;
    assert(!coop_score_ev_ok(&s));
    s.pid = 1;
    s.flags = 1;
    assert(!coop_score_ev_ok(&s));
    s.flags = 0;
    s.pad = 1;
    assert(!coop_score_ev_ok(&s));
    s.pad = 0;
    s.kills = 2000000u;
    assert(!coop_score_ev_ok(&s));

    assert(sizeof(CoopScoreEv) <= COOP_EVENT_DATA);
    printf("test_score_validation: OK (sizeof CoopScoreEv = %zu)\n", sizeof(CoopScoreEv));
}

int main(void) {
    test_trial_validation();
    test_score_validation();
    printf("ALL TRIAL COOP TESTS PASSED\n");
    return 0;
}
