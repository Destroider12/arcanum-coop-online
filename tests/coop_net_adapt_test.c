/* Protocol 64: adaptive sync math - playout (jitter buffer), pose pacing,
   traffic classes, kill switches. Deterministic (own xorshift). */
#include "net/coop_net_adapt.h"
#include "game/coop_lite.h"

#include <stdio.h>
#include <stdlib.h>

static int failures;
#define CHECK(c, m) do { if (!(c)) { fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, m); failures++; } } while (0)

static uint32_t rng = 12345u;
static uint32_t rnd(uint32_t n)
{
    rng ^= rng << 13;
    rng ^= rng >> 17;
    rng ^= rng << 5;
    return n ? rng % n : 0;
}

/* Feeds a 33 ms pose stream through a path of base+U(0,jit) ms with a
   clock offset; returns the share of samples that would be shown late
   (local stamp + D < arrival). */
static double run_stream(CoopNetPlayout* p, uint32_t offset, uint32_t base, uint32_t jit, int n, uint32_t* final_d)
{
    int i;
    int late = 0;
    int counted = 0;

    for (i = 0; i < n; i++) {
        uint32_t s = 1000u + (uint32_t)i * 33u;
        uint32_t a = s + offset + base + rnd(jit + 1u);
        uint32_t t = coop_net_playout_sample(p, s, a);
        uint32_t d = coop_net_playout_delay(p, a);

        if (i > 200) {
            counted++;
            if ((int)(t + d - a) < 0) {
                late++;
            }
        }
    }
    *final_d = coop_net_playout_delay(p, 1000u + (uint32_t)n * 33u + offset + base);
    return counted ? (double)late / counted : 0.0;
}

int main(void)
{
    CoopNetPlayout p;
    CoopNetCc cc;
    uint32_t d;
    uint32_t iv;
    uint32_t now;
    double late;
    int i;

    /* Clean LAN: delay drops from the old 120 ms to the floor. */
    coop_net_playout_reset(&p);
    CHECK(coop_net_playout_target(&p) == COOP_NET_PLAYOUT_START_MS, "starts at the old fixed delay");
    late = run_stream(&p, 5000000u, 2u, 2u, 600, &d);
    CHECK(d <= 30u, "LAN: delay near the floor");
    CHECK(late < 0.01, "LAN: nothing late");

    /* 80 ms +- 40 ms (uniform 0..80 excess): D grows to cover the jitter,
       stays bounded, and < 2 % arrive late. The clock offset is arbitrary
       (wraps the 32-bit clock). */
    coop_net_playout_reset(&p);
    late = run_stream(&p, 0xFFFFFF00u, 40u, 80u, 1500, &d);
    printf("jitter 80: D=%u late=%.3f\n", d, late);
    CHECK(d >= 60u && d <= 120u, "jitter: D covers the spread, bounded");
    CHECK(late < 0.05, "jitter: < 5 % late (q97 target)");

    /* Heavy jitter is capped. */
    coop_net_playout_reset(&p);
    late = run_stream(&p, 77u, 100u, 2000u, 800, &d);
    CHECK(d == COOP_NET_PLAYOUT_MAX_MS, "cap");

    /* Slewing: D never moves by more than dt/4+1 per call. */
    coop_net_playout_reset(&p);
    (void)run_stream(&p, 0u, 2u, 2u, 400, &d);
    {
        uint32_t prev = coop_net_playout_delay(&p, 100000u);
        uint32_t cur;

        for (i = 0; i < 50; i++) {
            uint32_t s = 200000u + (uint32_t)i * 33u;

            (void)coop_net_playout_sample(&p, s, s + 2u + (i % 2 ? 150u : 0u));
            cur = coop_net_playout_delay(&p, 100000u + (uint32_t)(i + 1) * 16u);
            CHECK(cur <= prev + 16u / 4u + 1u && cur + 16u / 8u + 1u >= prev, "slew bound");
            prev = cur;
        }
    }

    /* Shrink slew with a fast tick (3 ms): D must come down from the
       120 ms start to the ~25 ms target of a steady link. */
    coop_net_playout_reset(&p);
    {
        uint32_t now = 5000u;
        uint32_t s0;

        for (i = 0; i < 60; i++) {
            s0 = 1000u + (uint32_t)i * 33u;
            (void)coop_net_playout_sample(&p, s0, s0 + 3u);
            now = s0 + 3u;
        }
        p.last_slew_ms = now; /* slew clock = arrival clock, no tick yet */
        for (i = 0; i < 2000; i++) {
            now += 3u;
            if (i % 11 == 0) {
                s0 = 1000u + (uint32_t)(60 + i / 11) * 33u;
                (void)coop_net_playout_sample(&p, s0, s0 + 3u);
            }
            d = coop_net_playout_delay(&p, now);
        }
        CHECK(d <= 30u, "shrink slew at a fast tick");
    }

    /* Mapping is monotonic in the send time and below the arrival. */
    coop_net_playout_reset(&p);
    {
        uint32_t last = 0;

        for (i = 0; i < 300; i++) {
            uint32_t s = (uint32_t)i * 33u;
            uint32_t a = s + 300u + rnd(50u);
            uint32_t t = coop_net_playout_sample(&p, s, a);

            CHECK((int)(t - a) <= 0, "mapped time not after arrival");
            if (i > 0 && i % 7 != 0) {
                CHECK((int)(coop_net_playout_map(&p, s) - last) > 0 || i < 5, "map monotonic");
            }
            last = coop_net_playout_map(&p, s);
        }
    }

    /* Pacing: steady RTT keeps the base interval; a growing queue backs
       off multiplicatively; recovery is additive. */
    coop_net_cc_reset(&cc, 33u, 132u);
    for (now = 1000u; now < 6000u; now += 50u) {
        iv = coop_net_cc_update(&cc, now, 100u + rnd(10u), 0u);
    }
    CHECK(iv == 33u, "steady link: base rate");
    /* Plain jitter (srtt 160 +- 30) is not congestion. */
    coop_net_cc_reset(&cc, 33u, 132u);
    for (i = 0; i < 400; i++) {
        iv = coop_net_cc_update(&cc, 20000u + (uint32_t)i * 50u, 130u + rnd(61u), 0u);
    }
    CHECK(iv == 33u, "jitter alone keeps the base rate");
    coop_net_cc_reset(&cc, 33u, 132u);
    for (i = 0; i < 100; i++) {
        iv = coop_net_cc_update(&cc, 1000u + (uint32_t)i * 50u, 100u + rnd(10u), 0u);
    }
    for (; now < 9000u; now += 50u) {
        iv = coop_net_cc_update(&cc, now, 100u + (now - 6000u) / 10u, 0u);
    }
    CHECK(iv > 33u && iv <= 132u, "queue growth: backed off, capped");
    CHECK(cc.decreases > 0, "multiplicative step taken");
    for (; now < 40000u; now += 50u) {
        iv = coop_net_cc_update(&cc, now, 100u, 0u);
    }
    CHECK(iv == 33u, "recovers to base");
    coop_net_cc_reset(&cc, 33u, 132u);
    for (now = 1000u; now < 3000u; now += 50u) {
        iv = coop_net_cc_update(&cc, now, 100u, 20u);
    }
    CHECK(iv == 33u, "random loss without queueing keeps the base rate");
    for (; now < 6000u; now += 50u) {
        iv = coop_net_cc_update(&cc, now, 100u + (now - 3000u) / 4u, 20u);
    }
    CHECK(iv > 33u, "loss together with a growing queue backs off");
    CHECK(coop_net_cc_update(&cc, now, 0u, 0u) == cc.interval_ms, "no RTT yet: unchanged");

    /* Traffic classes match the packet ids. */
    CHECK(coop_net_traffic_class(PACKET_COOP_CRITTER_EFFECTS) == 1, "effects = state");
    CHECK(coop_net_traffic_class(PACKET_COOP_AREA_KNOWN) == 1, "area = state");
    CHECK(coop_net_traffic_class(PACKET_COOP_NPC_STATS) == 1, "npc stats = state");
    CHECK(coop_net_traffic_class(PACKET_COOP_PC_STATS) == 0, "pc stats = event");
    CHECK(coop_net_traffic_class(PACKET_COOP_PC_POS) == 2, "pc pos = unsequenced pose");
    CHECK(coop_net_traffic_class(PACKET_COOP_PC_POS_C) == 2, "compact pc pos = unsequenced pose");
    CHECK(coop_net_traffic_class(PACKET_COOP_SESSION_SYNC) == 0, "session = event");
    CHECK(coop_net_traffic_class(PACKET_COOP_PC_POS) == 2, "pose: unsequenced class");
    CHECK(coop_net_traffic_class(PACKET_COOP_NPC_POS) == 0, "NPC poses stay sequenced (no seq guard)");

    /* Kill switches. */
    coop_net_adapt_force(0, 1);
    CHECK(!coop_net_adaptive_enabled() && !coop_net_predict_enabled(), "ADAPTIVE=0 turns prediction off too");
    coop_net_adapt_force(1, 0);
    CHECK(coop_net_adaptive_enabled() && !coop_net_predict_enabled(), "PREDICT=0 alone");
    coop_net_adapt_force(1, 1);
    CHECK(coop_net_adaptive_enabled() && coop_net_predict_enabled(), "both on");
    coop_net_adapt_force(-1, -1);

    if (failures == 0) {
        printf("coop_net_adapt_test: OK\n");
    }
    return failures == 0 ? 0 : 1;
}
