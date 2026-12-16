#include "net/coop_net_adapt.h"

#include <stdlib.h>
#include <string.h>

static int coop_net_adaptive_forced = -1;
static int coop_net_predict_forced = -1;

static bool coop_net_env_off(const char* name)
{
    const char* v = getenv(name);

    return v != NULL && (strcmp(v, "0") == 0 || strcmp(v, "off") == 0 || strcmp(v, "false") == 0);
}

bool coop_net_adaptive_enabled(void)
{
    static int cached = -1;

    if (coop_net_adaptive_forced >= 0) {
        return coop_net_adaptive_forced != 0;
    }
    if (cached < 0) {
        cached = coop_net_env_off("ARCANUM_COOP_ADAPTIVE") ? 0 : 1;
    }
    return cached != 0;
}

bool coop_net_predict_enabled(void)
{
    static int cached = -1;

    if (!coop_net_adaptive_enabled()) {
        return false;
    }
    if (coop_net_predict_forced >= 0) {
        return coop_net_predict_forced != 0;
    }
    if (cached < 0) {
        cached = coop_net_env_off("ARCANUM_COOP_PREDICT") ? 0 : 1;
    }
    return cached != 0;
}

void coop_net_adapt_force(int adaptive, int predict)
{
    coop_net_adaptive_forced = adaptive;
    coop_net_predict_forced = predict;
}

/* ---- playout ---- */

void coop_net_playout_reset(CoopNetPlayout* p)
{
    memset(p, 0, sizeof(*p));
    p->delay_ms = COOP_NET_PLAYOUT_START_MS;
}

static uint32_t coop_net_clamp(int64_t v, uint32_t lo, uint32_t hi)
{
    if (v < (int64_t)lo) {
        return lo;
    }
    if (v > (int64_t)hi) {
        return hi;
    }
    return (uint32_t)v;
}

uint32_t coop_net_playout_sample(CoopNetPlayout* p, uint32_t send_ms, uint32_t arrival_ms)
{
    int32_t d = (int32_t)(arrival_ms - send_ms);
    int32_t e;
    int32_t err;

    if (!p->have) {
        p->have = true;
        p->min_cur = d;
        p->min_prev = d;
        p->prev_valid = false;
        p->bucket_start = arrival_ms;
        p->base = d;
        p->m8 = 0;
        p->v8 = 0;
        p->last_slew_ms = arrival_ms;
        p->last_send_ms = send_ms;
        p->n = 1;
        return send_ms + (uint32_t)p->base;
    }
    /* Sliding minimum over two half-window buckets: the base can rise again
       (route change, clock drift) within one window. */
    if ((uint32_t)(arrival_ms - p->bucket_start) >= COOP_NET_PLAYOUT_WINDOW_MS / 2u) {
        p->min_prev = p->min_cur;
        p->prev_valid = true;
        p->min_cur = d;
        p->bucket_start = arrival_ms;
    } else if (d < p->min_cur) {
        p->min_cur = d;
    }
    p->base = p->prev_valid && p->min_prev < p->min_cur ? p->min_prev : p->min_cur;
    e = d - p->base;
    if (e < 0) {
        e = 0;
    }
    /* Jacobson/Karels, 1/8 ms fixed point: m += (e-m)/8, v += (|e-m|-v)/4. */
    err = e * 8 - p->m8;
    p->m8 += err / 8;
    if (err < 0) {
        err = -err;
    }
    p->v8 += (err - p->v8) / 4;
    if (p->n < 1000000u) {
        p->n++;
    }
    p->hist[p->hist_pos] = (uint16_t)(e > 65535 ? 65535 : e);
    p->hist_pos = (p->hist_pos + 1u) % COOP_NET_PLAYOUT_HIST;
    if (p->hist_n < COOP_NET_PLAYOUT_HIST) {
        p->hist_n++;
    }
    if ((int32_t)(send_ms - p->last_send_ms) > 0) {
        p->last_send_ms = send_ms;
    }
    return send_ms + (uint32_t)p->base;
}

uint32_t coop_net_playout_map(const CoopNetPlayout* p, uint32_t send_ms)
{
    return send_ms + (uint32_t)p->base;
}

uint32_t coop_net_playout_target(const CoopNetPlayout* p)
{
    uint16_t v[COOP_NET_PLAYOUT_HIST];
    unsigned int n = p->hist_n;
    unsigned int k;
    unsigned int i;
    unsigned int j;
    int64_t q;
    int64_t cap;

    if (!p->have || n < 16u) {
        return COOP_NET_PLAYOUT_START_MS;
    }
    memcpy(v, p->hist, sizeof(v[0]) * n);
    /* k-th smallest, k = ceil(0.75 n) - 1 (insertion sort, n <= 64). */
    for (i = 1; i < n; i++) {
        uint16_t x = v[i];

        for (j = i; j > 0 && v[j - 1] > x; j--) {
            v[j] = v[j - 1];
        }
        v[j] = x;
    }
    k = (n * 75u + 99u) / 100u - 1u;
    q = (int64_t)v[k];
    cap = ((int64_t)p->m8 + 4 * (int64_t)p->v8) / 8;
    if (q > cap) {
        q = cap;
    }
    return coop_net_clamp(q + COOP_NET_PLAYOUT_FRAME_MS, COOP_NET_PLAYOUT_MIN_MS, COOP_NET_PLAYOUT_MAX_MS);
}

uint32_t coop_net_playout_delay(CoopNetPlayout* p, uint32_t now_ms)
{
    uint32_t target = coop_net_playout_target(p);
    uint32_t dt = now_ms - p->last_slew_ms;
    uint32_t step;

    p->last_slew_ms = now_ms;
    if (dt > 1000u) {
        dt = 1000u;
    }
    /* Grow fast (late samples are visible stalls), shrink slowly. */
    /* The tick runs every few ms, so dt / 8 truncates to 0 and D could
       never shrink (it stayed at the 120 ms start on a good link and kept
       every spike). Sum dt across calls: shrink 1 ms per 8 ms elapsed. */
    if (target > p->delay_ms) {
        step = dt / 4u + 1u;
    } else {
        p->slew_rem += dt;
        step = p->slew_rem / 8u;
        p->slew_rem %= 8u;
    }
    if (target > p->delay_ms) {
        p->delay_ms = target - p->delay_ms <= step ? target : p->delay_ms + step;
    } else if (target < p->delay_ms) {
        p->delay_ms = p->delay_ms - target <= step ? target : p->delay_ms - step;
    }
    return p->delay_ms;
}

/* ---- congestion control ---- */

void coop_net_cc_reset(CoopNetCc* cc, uint32_t base_ms, uint32_t max_ms)
{
    memset(cc, 0, sizeof(*cc));
    cc->base_ms = base_ms;
    cc->max_ms = max_ms;
    cc->interval_ms = base_ms;
}

uint32_t coop_net_cc_update(CoopNetCc* cc, uint32_t now_ms, uint32_t srtt_ms, uint32_t loss_pct)
{
    uint32_t q;
    uint32_t thr;
    bool congested;

    if (srtt_ms == 0) {
        return cc->interval_ms;
    }
    if (cc->min_rtt == 0 || srtt_ms <= cc->min_rtt || (uint32_t)(now_ms - cc->min_rtt_ms) > 10000u) {
        cc->min_rtt = srtt_ms;
        cc->min_rtt_ms = now_ms;
    }
    if (cc->last_ms != 0 && (uint32_t)(now_ms - cc->last_ms) < 250u) {
        return cc->interval_ms;
    }
    cc->last_ms = now_ms != 0 ? now_ms : 1u;
    if (cc->last_srtt != 0) {
        uint32_t dev = srtt_ms > cc->last_srtt ? srtt_ms - cc->last_srtt : cc->last_srtt - srtt_ms;

        if (dev > cc->rttvar) {
            cc->rttvar += (dev - cc->rttvar) / 4u;
        } else {
            cc->rttvar -= (cc->rttvar - dev) / 4u;
        }
    }
    cc->last_srtt = srtt_ms;
    q = srtt_ms - cc->min_rtt;
    /* A standing queue of 100 ms over the 10 s minimum (or 4 deviations
       on a noisy link) is congestion; plain jitter is not. */
    thr = 4u * cc->rttvar > 100u ? 4u * cc->rttvar : 100u;
    /* Random loss (radio, Wi-Fi) is not congestion: it only counts together
       with some queueing delay, otherwise the pose rate would drop on a
       lossy but uncongested link and motion would get choppier. */
    congested = q > thr || (loss_pct > 8u && q > thr / 2u);
    if (congested) {
        if (++cc->strikes >= 2) {
            cc->strikes = 0;
            cc->interval_ms = cc->interval_ms * 3u / 2u;
            if (cc->interval_ms > cc->max_ms) {
                cc->interval_ms = cc->max_ms;
            }
            cc->decreases++;
        }
    } else {
        cc->strikes = 0;
        cc->interval_ms = cc->interval_ms > cc->base_ms + 4u ? cc->interval_ms - 4u : cc->base_ms;
    }
    return cc->interval_ms;
}

/* ---- traffic classes ---- */

int coop_net_traffic_class(int type)
{
    switch (type) {
    /* PC_STATS (144) stays an event: it carries rejected-spend FORCE
       replies whose order against other events matters. */
    case 162: /* PACKET_COOP_CRITTER_EFFECTS: whole effect list of one critter */
    case 165: /* PACKET_COOP_AREA_KNOWN: known-area set, merged as a union */
    case 166: /* PACKET_COOP_NPC_STATS: whole build of one follower */
        return 1;
    case 132: /* PACKET_COOP_PC_POS (unreliable ones): unsequenced, the
                 receiver orders by seq / t_send */
    case 175: /* PACKET_COOP_PC_POS_C (protocol 66): the same, compact */
        return 2;
    default:
        return 0;
    }
}
