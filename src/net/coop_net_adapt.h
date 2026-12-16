#ifndef ARCANUM_NET_COOP_NET_ADAPT_H_
#define ARCANUM_NET_COOP_NET_ADAPT_H_

/*
 * Adaptive network sync (protocol 64). Pure logic, no engine calls, so it
 * is unit-tested on its own (tests/coop_net_adapt_test.c).
 *
 * 1. Playout (jitter buffer) for remote poses on a client, presentation
 *    only. Each PC_POS carries the sender's ms clock s. For every arrival a:
 *        d = a - s                      (clock offset + path delay + jitter)
 *        b = min d over ~8 s            (lower envelope: offset + base delay)
 *        e = d - b >= 0                 (queuing + jitter of this sample)
 *    Target delay D* = clamp(q75(e) + frame, lo, hi), q75 = the 75th
 *    percentile of e over the last 64 poses (~2 s): a quantile, not
 *    m + 4v, because path jitter is not Gaussian (reorder spikes and
 *    duplicates inflate a deviation estimate; measured: m + 4v gave
 *    D = 180-240 ms on an 80 ms uniform-jitter link, q75 keeps D near 90 ms on the bad link and
 *    ~165 ms on the heavy one; the few late poses are still used, which only skip one step). The delay used, D,
 *    slews to D* by at most 1/8 of the elapsed time (a 12 % time warp, not
 *    a jump). A sample is shown at local time s + b + D, i.e. on the
 *    SENDER's timeline, so network jitter no longer turns into uneven steps.
 *    (Jacobson/Karels m, v of e are still kept: m + 4v caps D* from above
 *    so one burst of reordering cannot raise the quantile without bound.)
 * 2. Congestion control for the pose stream (replaces ENet's packet
 *    throttle, which drops unreliable packets on plain jitter): delay
 *    based AIMD on the send interval. q = srtt - min_rtt(10 s);
 *    congested when q > max(100, 4 * rttvar) ms twice in a row or loss (with some queueing, q > thr/2)
 *    > 8 %: interval *= 1.5 (cap 133 ms); otherwise interval -= 4 ms per
 *    250 ms check, down to the base 33 ms.
 * 3. Traffic classes: idempotent state snapshots travel on their own
 *    reliable channel, so a retransmit on the event channel no longer
 *    holds them back (head-of-line blocking).
 *
 * Kill switch: ARCANUM_COOP_ADAPTIVE=0 turns all of it off (old fixed
 * 120 ms delay, ENet throttle, one reliable channel for sends);
 * ARCANUM_COOP_PREDICT=0 turns off only the client-side presentation
 * (playout / smoothing). The host stays authoritative either way.
 */

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define COOP_NET_PLAYOUT_MIN_MS 25u
#define COOP_NET_PLAYOUT_MAX_MS 400u
#define COOP_NET_PLAYOUT_FRAME_MS 17u
#define COOP_NET_PLAYOUT_WINDOW_MS 8000u
#define COOP_NET_PLAYOUT_START_MS 120u /* until enough samples: the old fixed delay */

typedef struct CoopNetPlayout {
    bool have;
    unsigned int n; /* samples seen (saturating) */
    /* two-bucket sliding minimum of d = arrival - send */
    int32_t min_cur;
    int32_t min_prev;
    unsigned int bucket_start;
    bool prev_valid;
    int32_t base; /* b */
    /* Jacobson/Karels on e = d - b (in 1/8 ms fixed point) */
    int32_t m8;
    int32_t v8;
    uint32_t delay_ms; /* D (slewed) */
    uint32_t last_slew_ms;
    uint32_t slew_rem; /* sub-millisecond remainder of the shrink slew (dt summed) */
    uint32_t last_send_ms;
    /* last COOP_NET_PLAYOUT_HIST excess delays e (ms, saturated at 65535) */
    uint16_t hist[64];
    unsigned int hist_n;
    unsigned int hist_pos;
} CoopNetPlayout;
#define COOP_NET_PLAYOUT_HIST 64

void coop_net_playout_reset(CoopNetPlayout* p);
/* One arrival. send_ms: sender clock in the packet; arrival_ms: local clock.
   Returns the sample's time on the local timeline (send_ms + base). */
uint32_t coop_net_playout_sample(CoopNetPlayout* p, uint32_t send_ms, uint32_t arrival_ms);
/* Target D* now (no slewing). */
uint32_t coop_net_playout_target(const CoopNetPlayout* p);
/* Slewed D for this frame. */
uint32_t coop_net_playout_delay(CoopNetPlayout* p, uint32_t now_ms);
/* Maps a sender time to the local timeline with the current base. */
uint32_t coop_net_playout_map(const CoopNetPlayout* p, uint32_t send_ms);

typedef struct CoopNetCc {
    uint32_t interval_ms;
    uint32_t base_ms;
    uint32_t max_ms;
    uint32_t last_ms;
    uint32_t min_rtt;
    uint32_t min_rtt_ms; /* when min_rtt was taken */
    uint32_t last_srtt;
    uint32_t rttvar; /* mean deviation of successive srtt readings */
    int strikes;
    unsigned int decreases; /* multiplicative steps taken (diagnostics) */
} CoopNetCc;

void coop_net_cc_reset(CoopNetCc* cc, uint32_t base_ms, uint32_t max_ms);
/* Feed one RTT/loss reading (call often; acts every 250 ms). Returns the
   send interval to use. */
uint32_t coop_net_cc_update(CoopNetCc* cc, uint32_t now_ms, uint32_t srtt_ms, uint32_t loss_pct);

/* Traffic class of an app packet type: 0 = event (in-order reliable app
   channel), 1 = state snapshot (own reliable channel), 2 = pose sent
   unreliable AND unsequenced (PC_POS; reliable FORCE copies stay events). */
int coop_net_traffic_class(int type);

bool coop_net_adaptive_enabled(void);
bool coop_net_predict_enabled(void);
/* Tests: -1 = from the environment again. */
void coop_net_adapt_force(int adaptive, int predict);

#ifdef __cplusplus
}
#endif

#endif
