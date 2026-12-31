// (GitHub #145) `multi-farhost`: two guests fight the same enemies while the host is far away, with `busy` entries of its
// own (its enemies, animals, townspeople). Every enemy must be run by exactly one guest, the other must get its position.
static int farhost_case(const char *what, int busy, bool host_hurt, int foes) {
    uint64_t now = plat_now_ns();
    memset(wl, 0, sizeof wl); memset(relay_own, 0, sizeof relay_own); memset(local_enemies, 0, sizeof local_enemies);
    local_enemy_count = 0;
    for (int i = 0; i < busy; i++)
        local_enemies[local_enemy_count++] = (CoopEnemyDamage){.hash = 5000u + i, .flags = COOP_ENEMY_LOADED | COOP_ENEMY_POS};
    if (host_hurt)  // (the host hit them once, then left: damage only, not loaded)
        for (int i = 0; i < foes; i++) local_enemies[local_enemy_count++] = (CoopEnemyDamage){.hash = 100u + i, .damage = 3};
    for (int g = 1; g < 3; g++) {
        conn[g].used = true, conn[g].session = 10u + g, conn[g].last_ns = now;
        views[g].at_ns = now, views[g].st.pos[0] = g == 1 ? 1.0f : 12.0f;
        for (int i = 0; i < foes; i++) {
            wl[g].en[i] = (CoopEnemyDamage){.hash = 100u + i, .flags = COOP_ENEMY_LOADED | COOP_ENEMY_POS, .pos = {0, 0, (float)i}};
            wl[g].heard[i] = wl[g].pos_at[i] = now;
        }
        wl[g].n = foes;
    }
    partner_pid = 1;
    CoopEnemyPacket q[3];
    for (int g = 1; g < 3; g++) memset(&q[g], 0, sizeof q[g]), q[g].seq = 2, build_enemies_for(g, &q[g], now);
    int good = 0, missing = 0, two = 0;
    for (int i = 0; i < foes; i++) {
        int runs = 0, follows = 0, absent = 0;
        for (int g = 1; g < 3; g++) {
            const CoopEnemyDamage *e = NULL;
            for (int k = 0; k < q[g].count; k++) if (q[g].e[k].hash == 100u + i) e = &q[g].e[k];
            if (!e) absent++, runs++;                                  // (the guest then runs it itself)
            else if (!(e->flags & COOP_ENEMY_LOADED) || (e->flags & COOP_ENEMY_GUEST_RUNS)) runs++;
            else if (e->flags & COOP_ENEMY_POS) follows++;
        }
        good += runs == 1 && follows == 1, two += runs == 2, missing += absent > 0;
    }
    printf("%s: %s: %d of %d enemies run by one guest and followed by the other (%d run twice, %d missing)\n",
           good == foes ? "PASS" : "FAIL", what, good, foes, two, missing);
    return good != foes;
}
// A room with more enemies than one packet holds: over a few sends the guest hears of every one, none twice in one send,
// and the nearest (the first COOP_ENEMY_MAX) in each.
static int overflow_case(int guests, int foes) {
    uint64_t now = plat_now_ns();
    farhost_case("(set up)", foes, false, 0);
    if (guests < 2) memset(&conn[2], 0, sizeof conn[2]);
    int seen[COOP_ENEMY_LOCAL_MAX] = {0}, sends = 4, twice = 0, late = 0;
    for (int s = 0; s < sends; s++) {
        CoopEnemyPacket q[1 + COOP_ENEMY_MORE] = {0};
        int now_seen[COOP_ENEMY_LOCAL_MAX] = {0};
        build_enemies_for(1, &q[0], now);
        int n = 1 + enemies_more(1, &q[0], &q[1]);
        for (int k = 0; k < n; k++)
            for (int i = 0; i < q[k].count; i++) now_seen[q[k].e[i].hash - 5000u]++;
        for (int i = 0; i < foes; i++) seen[i] += now_seen[i], twice += now_seen[i] > 1;
        for (int i = 0; i < COOP_ENEMY_MAX && i < foes; i++) late += !now_seen[i];
    }
    int missing = 0;
    for (int i = 0; i < foes; i++) missing += !seen[i];
    printf("%s: %d enemies, %d guest(s): %d never sent, %d twice in one send, %d near ones late\n",
           missing || twice || late ? "FAIL" : "PASS", foes, guests, missing, twice, late);
    return missing || twice || late;
}
static int farhost_main(void) {
    host_mode = true, my_id = 0;
    int f = farhost_case("host alone", 0, false, 3);
    f += farhost_case("host near 10 townspeople", 10, false, 3);
    f += farhost_case("host near 14", 14, false, 3);
    f += farhost_case("host near 16", 16, false, 3);
    f += farhost_case("host near 40", 40, false, 3);
    f += farhost_case("host hit them earlier and left", 0, true, 3);
    f += farhost_case("host hit them earlier, now near 40", 40, true, 3);
    f += farhost_case("a big camp, host near 40", 40, false, 12);
    for (int g = 1; g < 3; g++)
        f += overflow_case(g, 10) + overflow_case(g, 24) + overflow_case(g, COOP_ENEMY_LOCAL_MAX);
    puts(f ? "FAILED" : "PASS all far-host tests");
    return f != 0;
}
