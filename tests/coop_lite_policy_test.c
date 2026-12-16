/*
 * Policy + follow-packet + dialog/save gates for Coop Lite.
 * Host/client via fork; verifies worldmap/time/save gates, talk classify,
 * per-slot follow offset, and PACKET_COOP_FOLLOW_HOST.
 */
#include "net/coop_upnp.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/wait.h>

#include "game/coop_lite.h"

typedef unsigned int TeleportFlags;
typedef struct TeleportData {
    TeleportFlags flags;
    int64_t obj;
    int64_t loc;
    int map;
    int movie1;
    unsigned int movie_flags1;
    int movie2;
    unsigned int movie_flags2;
    char fade_pad[40];
    int sound_id;
    int time;
} TeleportData;
#include "net/tig_net.h"

static int coop_lite_party_death_tests(void);

#define TEST_PORT 17888
#define LOCATION_MAKE(x, y) ((int64_t)((x) & 0xFFFFFFFF) | (((int64_t)(y) & 0xFFFFFFFF) << 32))
#define LOCATION_GET_X(l) ((int64_t)((l) & 0xFFFFFFFF))
#define LOCATION_GET_Y(l) ((int64_t)(((l) >> 32) & 0xFFFFFFFF))
#define SECTOR_MAKE(a, b) ((a) | ((b) << 26))

static int g_applied_map = -1;
static int64_t g_applied_loc = 0;
static int g_teleport_calls = 0;

extern int g_coop_lite_test_merchant;
extern int g_coop_lite_test_story;

int64_t player_get_local_pc_obj(void)
{
    return 1;
}

bool teleport_do(TeleportData* teleport_data)
{
    g_teleport_calls++;
    g_applied_map = teleport_data->map;
    g_applied_loc = teleport_data->loc;
    return true;
}

static void pump_ms(int ms)
{
    int i;
    for (i = 0; i < ms; i++) {
        tig_net_pump();
        usleep(1000);
    }
}

static void on_message(void* msg)
{
    int type = *(int*)msg;
    if (type == PACKET_COOP_FOLLOW_HOST) {
        coop_lite_handle_follow_packet((PacketCoopFollowHost*)msg);
    }
}

static bool on_validate(void* msg)
{
    int type = *(int*)msg;
    return type > 0 && type < PACKET_COOP_TYPE_LIMIT;
}


static int test_mp_packet_roles(void)
{
    if (coop_lite_mp_packet_role(4) != COOP_MP_PKT_HOST_RESOLVE) {
        fprintf(stderr, "pkt4 should be host-resolve\n");
        return 1;
    }
    if (coop_lite_mp_packet_role(8) != COOP_MP_PKT_BOTH) {
        fprintf(stderr, "pkt8 (anim modify) is sent by host and clients\n");
        return 1;
    }
    if (coop_lite_mp_packet_role(10) != COOP_MP_PKT_CLIENT_APPLY) {
        fprintf(stderr, "pkt10 should be client-apply\n");
        return 1;
    }
    if (coop_lite_mp_packet_role(11) != COOP_MP_PKT_BOTH) { /* PT12: client toggles own PC */
        fprintf(stderr, "pkt11 combat mode should be BOTH (client own-PC toggle)\n");
        return 1;
    }
    if (coop_lite_mp_packet_role(PACKET_COOP_ATTACK_INTENT) != COOP_MP_PKT_HOST_RESOLVE) {
        fprintf(stderr, "attack intent should be HOST_RESOLVE\n");
        return 1;
    }
    if (coop_lite_mp_packet_role(57) != COOP_MP_PKT_HOST_RESOLVE) {
        fprintf(stderr, "pkt57 should be host-resolve\n");
        return 1;
    }
    if (coop_lite_mp_packet_role(58) != COOP_MP_PKT_CLIENT_APPLY) {
        fprintf(stderr, "pkt58 should be client-apply\n");
        return 1;
    }
    if (coop_lite_mp_packet_role(99) != COOP_MP_PKT_CLIENT_APPLY) {
        fprintf(stderr, "pkt99 should be client-apply\n");
        return 1;
    }
    if (coop_lite_mp_packet_role(100) != COOP_MP_PKT_BOTH) {
        fprintf(stderr, "pkt100 should be both\n");
        return 1;
    }
    printf("mp packet roles: OK\n");
    return 0;
}

static int test_classify_and_offsets(void)
{
    int dx, dy;
    int64_t host = LOCATION_MAKE(100, 200);
    int64_t loc1;
    int64_t loc2;

    if (coop_lite_classify_talk(false, false, false, true) != COOP_TALK_ALLOW) {
        fprintf(stderr, "SP classify should ALLOW\n");
        return 1;
    }
    if (coop_lite_classify_talk(true, true, false, true) != COOP_TALK_ALLOW) {
        fprintf(stderr, "host classify should ALLOW\n");
        return 1;
    }
    if (coop_lite_classify_talk(true, false, true, true) != COOP_TALK_ALLOW) {
        fprintf(stderr, "merchant should ALLOW even with story\n");
        return 1;
    }
    /* PT8 design: clients only talk to merchants; everyone else barks. */
    if (coop_lite_classify_talk(true, false, false, true) != COOP_TALK_BARK) {
        fprintf(stderr, "story NPC should BARK for a client\n");
        return 1;
    }
    if (coop_lite_classify_talk(true, false, false, false) != COOP_TALK_BARK) {
        fprintf(stderr, "ordinary NPC should BARK for a client\n");
        return 1;
    }
    /* Another player's follower (Virgil) barks even if it could trade. */
    if (coop_lite_classify_client_talk(true, true) != COOP_TALK_BARK_FOLLOWER
        || coop_lite_classify_client_talk(false, true) != COOP_TALK_BARK_FOLLOWER
        || coop_lite_classify_client_talk(true, false) != COOP_TALK_ALLOW
        || coop_lite_classify_client_talk(false, false) != COOP_TALK_BARK) {
        fprintf(stderr, "classify_client_talk wrong\n");
        return 1;
    }
    if (coop_lite_bark_text(COOP_TALK_BARK) == NULL
        || coop_lite_bark_text(COOP_TALK_BARK_FOLLOWER) == NULL
        || coop_lite_bark_text(COOP_TALK_ALLOW) != NULL) {
        fprintf(stderr, "bark text wrong\n");
        return 1;
    }
    printf("classify: OK\n");

    coop_lite_slot_preferred_offset(0, &dx, &dy);
    if (dx != 0 || dy != 0) {
        fprintf(stderr, "slot0 offset expected 0,0 got %d,%d\n", dx, dy);
        return 1;
    }
    coop_lite_slot_preferred_offset(1, &dx, &dy);
    if (dx != 1 || dy != 0) {
        fprintf(stderr, "slot1 offset expected 1,0 got %d,%d\n", dx, dy);
        return 1;
    }
    loc1 = coop_lite_follow_loc_for_slot(host, 1);
    loc2 = coop_lite_follow_loc_for_slot(host, 2);
    if (loc1 == host || loc2 == host || loc1 == loc2) {
        fprintf(stderr, "slot offsets should differ from host and each other (%lld %lld host=%lld)\n",
            (long long)loc1, (long long)loc2, (long long)host);
        return 1;
    }
    if (LOCATION_GET_X(loc1) != 101 || LOCATION_GET_Y(loc1) != 200) {
        fprintf(stderr, "slot1 loc wrong\n");
        return 1;
    }
    printf("follow offsets: OK\n");
    return 0;
}

static int run_client(void)
{
    int64_t host_loc = 0x1234;
    int64_t expect;
    int slot;

    tig_net_set_coop_enabled(true);
    tig_net_configure_join("127.0.0.1", TEST_PORT);
    tig_net_on_message(on_message);
    tig_net_on_message_validation(on_validate);
    tig_net_local_client_set_name("Client");

    if (tig_net_start_client() != TIG_OK) {
        fprintf(stderr, "client: start failed\n");
        return 1;
    }

    {
        int waits = 0;
        while (sub_529520() < 1 && waits < 3000) {
            tig_net_pump();
            usleep(1000);
            waits++;
        }
    }
    if (!tig_net_is_active() || tig_net_is_host() || sub_529520() < 1) {
        fprintf(stderr, "client: not a connected client (active=%d host=%d slot=%d)\n",
            tig_net_is_active(), tig_net_is_host(), sub_529520());
        return 1;
    }
    if (coop_lite_can_use_worldmap()) {
        fprintf(stderr, "client: worldmap should be blocked\n");
        return 1;
    }
    if (coop_lite_can_advance_game_time()) {
        fprintf(stderr, "client: time advance should be blocked\n");
        return 1;
    }
    if (coop_lite_can_save_world()) {
        fprintf(stderr, "client: world save should be blocked\n");
        return 1;
    }

    g_coop_lite_test_merchant = 0;
    g_coop_lite_test_story = 1;
    if (coop_lite_can_talk(99, 1) != COOP_TALK_BARK) {
        fprintf(stderr, "client: story NPC should BARK\n");
        return 1;
    }
    if (coop_lite_client_may_open_dialog(99, 1)) {
        fprintf(stderr, "client: non-merchant must not open dialog\n");
        return 1;
    }
    g_coop_lite_test_merchant = 1;
    /* Middle default (not lite=1): merchants go through party talk like
       other NPCs. Lite still ALLOW via coop_lite_classify_client_talk. */
    if (coop_lite_can_talk(99, 1) != COOP_TALK_BARK) {
        fprintf(stderr, "client: merchant should BARK (Middle party talk)\n");
        return 1;
    }
    g_coop_lite_test_merchant = 0;
    g_coop_lite_test_story = 0;
    printf("client: worldmap/time/save/talk gates OK\n");

    slot = sub_529520();
    expect = coop_lite_follow_loc_for_slot(host_loc, slot);

    /* The host's follow broadcast can arrive while the client still waits
       for WELCOME (pumped above): keep what was applied, do not reset. */
    {
        int waits = 0;
        while (g_teleport_calls == 0 && waits < 5000) {
            tig_net_pump();
            usleep(1000);
            waits++;
        }
    }
    if (g_teleport_calls != 1 || g_applied_map != 42 || g_applied_loc != expect) {
        fprintf(stderr, "client: follow not applied (calls=%d map=%d loc=%lld expect=%lld slot=%d)\n",
            g_teleport_calls, g_applied_map, (long long)g_applied_loc,
            (long long)expect, slot);
        return 1;
    }
    printf("client: follow applied map=%d loc=%lld (offset from host)\n",
        g_applied_map, (long long)g_applied_loc);
    tig_net_reset_connection();
    printf("client: PASS\n");
    return 0;
}

static int run_host(void)
{
    tig_net_set_coop_enabled(true);
    tig_net_configure_host(TEST_PORT);
    tig_net_on_message(on_message);
    tig_net_on_message_validation(on_validate);
    tig_net_local_client_set_name("Host");
    tig_net_local_server_set_max_players(8);

    if (tig_net_start_client() != TIG_OK || !tig_net_is_host()) {
        fprintf(stderr, "host: start failed\n");
        return 1;
    }
    if (!coop_lite_can_use_worldmap() || !coop_lite_can_advance_game_time()
        || !coop_lite_can_save_world()) {
        fprintf(stderr, "host: should allow worldmap/time/save\n");
        return 1;
    }
    if (coop_lite_can_talk(1, 1) != COOP_TALK_ALLOW) {
        fprintf(stderr, "host: talk should ALLOW\n");
        return 1;
    }
    printf("host: worldmap/time/save/talk gates OK\n");

    {
        int waits = 0;
        while (!tig_net_client_is_active(1) && waits < 10000) {
            tig_net_pump();
            usleep(1000);
            waits++;
        }
    }
    if (!tig_net_client_is_active(1)) {
        fprintf(stderr, "host: no client\n");
        return 1;
    }

    /* First notify arms follow (skips New-Game spawn); second broadcasts. */
    coop_lite_session_reset();
    coop_lite_notify_host_teleported(42, 0x1234); /* arm only */
    coop_lite_notify_host_teleported(42, 0x1234); /* real travel broadcast */
    pump_ms(800);

    printf("host: PASS\n");
    return 0;
}

static int test_pc_pos_helpers(void)
{
    PacketCoopPcPos a;
    PacketCoopPcPos b;

    memset(&a, 0, sizeof(a));
    a.type = PACKET_COOP_PC_POS;
    a.loc = 0x0000001200000034LL;
    a.offset_x = 3;
    a.art_id = 0x1234u;
    b = a;
    if (coop_lite_pc_pos_changed(&a, &b)) {
        fprintf(stderr, "pc_pos: identical samples flagged changed\n");
        return 1;
    }
    b.offset_y = 1;
    if (!coop_lite_pc_pos_changed(&a, &b)) {
        fprintf(stderr, "pc_pos: offset change missed\n");
        return 1;
    }
    b = a;
    b.art_id = 0x1235u;
    if (!coop_lite_pc_pos_changed(&a, &b)) {
        fprintf(stderr, "pc_pos: art change missed\n");
        return 1;
    }
    b = a;
    b.loc += 1;
    if (!coop_lite_pc_pos_changed(&a, &b) || !coop_lite_pc_pos_changed(NULL, &a)) {
        fprintf(stderr, "pc_pos: loc/NULL change missed\n");
        return 1;
    }

    /* Rate limit: 100 ms, wrap-safe. */
    if (coop_lite_interval_elapsed(1000u, 1000u + COOP_LITE_PC_POS_INTERVAL_MS - 1u, COOP_LITE_PC_POS_INTERVAL_MS)) {
        fprintf(stderr, "rate: interval-1 should not elapse\n");
        return 1;
    }
    if (!coop_lite_interval_elapsed(1000u, 1000u + COOP_LITE_PC_POS_INTERVAL_MS, COOP_LITE_PC_POS_INTERVAL_MS)) {
        fprintf(stderr, "rate: interval should elapse\n");
        return 1;
    }
    if (!coop_lite_interval_elapsed(0xFFFFFFF0u, 0x00000060u, COOP_LITE_PC_POS_INTERVAL_MS)) {
        fprintf(stderr, "rate: wraparound failed\n");
        return 1;
    }
    if (coop_lite_interval_elapsed(0xFFFFFFF0u, 0x00000008u, COOP_LITE_PC_POS_INTERVAL_MS)) {
        fprintf(stderr, "rate: wraparound short interval elapsed\n");
        return 1;
    }

    if (coop_lite_mp_packet_role(PACKET_COOP_PC_POS) != COOP_MP_PKT_BOTH
        || coop_lite_mp_packet_role(PACKET_COOP_CHAR_OFFER) != COOP_MP_PKT_HOST_RESOLVE) {
        fprintf(stderr, "pc_pos/char_offer role wrong\n");
        return 1;
    }
    if (PACKET_COOP_PC_POS >= PACKET_COOP_TYPE_LIMIT) {
        fprintf(stderr, "PC_POS not under validate limit\n");
        return 1;
    }
    if (sizeof(PacketCoopPcPos) != 0x68 || offsetof(PacketCoopPcPos, map) != 0x38
        || sizeof(PacketCoopCharOffer) != 0x78
        || offsetof(PacketCoopCharOffer, token) != 0x68
        || offsetof(PacketCoopSessionSync, flags) != 0xDC) {
        fprintf(stderr, "packet layout changed: pcpos=%zu offer=%zu\n",
            sizeof(PacketCoopPcPos), sizeof(PacketCoopCharOffer));
        return 1;
    }
    printf("pc_pos helpers / rate limit OK\n");
    return 0;
}

static bool bundle_visit(void* ctx, int index, const uint8_t* blob, size_t size)
{
    int* seen = (int*)ctx;

    if (size != (size_t)(index + 1) * 3 || blob[0] != (uint8_t)(0xA0 + index)) {
        return false;
    }
    seen[0]++;
    return true;
}

/* P0-2: stale poses cannot undo a correction. */
static int test_pose_order(void)
{
    CoopPoseOrder host;
    CoopPoseOrder peer;
    uint16_t e;

    memset(&host, 0, sizeof(host));
    memset(&peer, 0, sizeof(peer));
    if (offsetof(PacketCoopPcPos, epoch) != 0x3C || offsetof(PacketCoopPcPos, seq) != 0x3E
        || sizeof(PacketCoopPcPos) != 0x68 || sizeof(PacketCoopFollowHost) != 0x18
        || offsetof(PacketCoopSessionSync, map_gen) != 0xD4
        || offsetof(PacketCoopSessionSync, pose_epoch) != 0xD8) {
        fprintf(stderr, "pose ordering fields misplaced\n");
        return 1;
    }
    /* Host side (owner link): join bumps to epoch 1. */
    e = coop_lite_pose_order_bump(&host);
    if (e != 1 || coop_lite_pose_order_accept(&host, 0, 1, false, true)) {
        fprintf(stderr, "pre-join epoch accepted\n");
        return 1;
    }
    if (!coop_lite_pose_order_accept(&host, 1, 5, false, true)
        || !coop_lite_pose_order_accept(&host, 1, 6, false, true)
        || coop_lite_pose_order_accept(&host, 1, 6, false, true)
        || coop_lite_pose_order_accept(&host, 1, 4, false, true)) {
        fprintf(stderr, "seq ordering wrong\n");
        return 1;
    }
    /* The host corrects: epoch 2. The in-flight pose (epoch 1, seq 7) that
       arrives after the FORCE must not be applied (the PT race). */
    e = coop_lite_pose_order_bump(&host);
    if (e != 2 || coop_lite_pose_order_accept(&host, 1, 7, false, true)) {
        fprintf(stderr, "stale pose undid a correction\n");
        return 1;
    }
    /* A client may not invent a newer epoch. */
    if (coop_lite_pose_order_accept(&host, 3, 8, false, true)) {
        fprintf(stderr, "client-minted epoch accepted\n");
        return 1;
    }
    /* After adopting epoch 2 the owner's poses (any seq) flow again. */
    if (!coop_lite_pose_order_accept(&host, 2, 8, false, true)
        || !coop_lite_pose_order_accept(&host, 2, 9, false, true)) {
        fprintf(stderr, "post-correction pose refused\n");
        return 1;
    }
    /* Wrap-safe seq. */
    if (!coop_lite_pose_order_accept(&host, 2, 0x7000, false, true)
        || !coop_lite_pose_order_accept(&host, 2, 0xE000, false, true)
        || !coop_lite_pose_order_accept(&host, 2, 0x0001, false, true)
        || coop_lite_pose_order_accept(&host, 2, 0xE001, false, true)) {
        fprintf(stderr, "seq wrap refused\n");
        return 1;
    }
    /* Peer side (from host): newer epoch adopted (e.g. relayed pose overtakes
       the reliable FORCE), older dropped, FORCE in same epoch accepted. */
    if (!coop_lite_pose_order_accept(&peer, 4, 10, false, false)
        || !coop_lite_pose_order_accept(&peer, 5, 2, false, false)
        || coop_lite_pose_order_accept(&peer, 4, 11, false, false)
        || !coop_lite_pose_order_accept(&peer, 5, 2, true, false)) {
        fprintf(stderr, "peer epoch handling wrong\n");
        return 1;
    }
    /* Map identity: same index, new load generation = different map. */
    if (coop_lite_pose_map_key(7, 1) == coop_lite_pose_map_key(7, 2)
        || coop_lite_pose_map_key(7, 1) == coop_lite_pose_map_key(8, 1)
        || coop_lite_pose_map_key(7, 3) != coop_lite_pose_map_key(7, 3)) {
        fprintf(stderr, "map key wrong\n");
        return 1;
    }
    printf("pose epoch/seq + map generation OK\n");
    return 0;
}

/* P0-1: the .coopchar character bundle round-trips and rejects damage. */
static int test_char_bundle(void)
{
    CoopCharBundleBuf buf;
    uint8_t blob[16];
    int seen = 0;
    int count = 0;
    const char* rule = NULL;
    const char* name = NULL;
    int i;
    size_t cut;

    if (!coop_char_bundle_begin(&buf, 3)) {
        fprintf(stderr, "bundle begin failed\n");
        return 1;
    }
    for (i = 0; i < 3; i++) {
        memset(blob, 0xA0 + i, sizeof(blob));
        if (!coop_char_bundle_add_blob(&buf, blob, (size_t)(i + 1) * 3)) {
            fprintf(stderr, "bundle add failed\n");
            return 1;
        }
    }
    if (!coop_char_bundle_finish(&buf, "Fighter", "Melee")) {
        fprintf(stderr, "bundle finish failed\n");
        return 1;
    }
    if (!coop_char_bundle_parse(buf.data, buf.size, bundle_visit, &seen, &count, &rule, &name)
        || seen != 3 || count != 3 || strcmp(rule, "Fighter") != 0 || strcmp(name, "Melee") != 0) {
        fprintf(stderr, "bundle round trip failed (seen=%d count=%d)\n", seen, count);
        return 1;
    }
    /* Every truncation must be refused before the visitor runs. */
    for (cut = 0; cut < buf.size; cut++) {
        seen = 0;
        if (coop_char_bundle_parse(buf.data, cut, bundle_visit, &seen, NULL, NULL, NULL) || seen != 0) {
            fprintf(stderr, "truncated bundle (%zu/%zu) accepted\n", cut, buf.size);
            return 1;
        }
    }
    /* Trailing junk, wrong magic, oversized blob length. */
    {
        uint8_t* copy = (uint8_t*)malloc(buf.size + 1);

        memcpy(copy, buf.data, buf.size);
        copy[buf.size] = 0;
        if (coop_char_bundle_parse(copy, buf.size + 1, NULL, NULL, NULL, NULL, NULL)) {
            fprintf(stderr, "trailing junk accepted\n");
            return 1;
        }
        copy[0] ^= 0xFF;
        if (coop_char_bundle_parse(copy, buf.size, NULL, NULL, NULL, NULL, NULL)) {
            fprintf(stderr, "bad magic accepted\n");
            return 1;
        }
        copy[0] ^= 0xFF;
        copy[12] = 0xFF;
        copy[13] = 0xFF;
        copy[14] = 0xFF;
        copy[15] = 0x7F;
        if (coop_char_bundle_parse(copy, buf.size, NULL, NULL, NULL, NULL, NULL)) {
            fprintf(stderr, "huge blob length accepted\n");
            return 1;
        }
        free(copy);
    }
    coop_char_bundle_free(&buf);
    if (coop_char_bundle_begin(&buf, 0) || coop_char_bundle_begin(&buf, COOP_CHAR_BUNDLE_MAX_OBJECTS + 1)) {
        fprintf(stderr, "bundle object count limits wrong\n");
        return 1;
    }
    coop_char_bundle_free(&buf);
    printf("character bundle format OK\n");
    return 0;
}

static int test_packet_hardening(void)
{
    char name[8];

    /* Direction matrix. */
    if (coop_lite_packet_allowed(PACKET_COOP_SESSION_SYNC, true, 1)) {
        fprintf(stderr, "host must drop SESSION_SYNC from a client\n");
        return 1;
    }
    if (coop_lite_packet_allowed(PACKET_COOP_FOLLOW_HOST, true, 2)
        || coop_lite_packet_allowed(2, true, 1) || coop_lite_packet_allowed(70, true, 1)
        || coop_lite_packet_allowed(10, true, 1)) {
        fprintf(stderr, "host must drop host->client state from clients\n");
        return 1;
    }
    if (!coop_lite_packet_allowed(PACKET_COOP_CHAR_OFFER, true, 1)
        || !coop_lite_packet_allowed(4, true, 3)
        || !coop_lite_packet_allowed(PACKET_COOP_PC_POS, true, 1)) {
        fprintf(stderr, "host must accept client intents\n");
        return 1;
    }
    if (coop_lite_packet_allowed(PACKET_COOP_CHAR_OFFER, false, 0)
        || coop_lite_packet_allowed(4, false, 0)
        || coop_lite_packet_allowed(PACKET_COOP_ATTACK_INTENT, false, 0)) {
        fprintf(stderr, "client must drop client->host intents\n");
        return 1;
    }
    if (coop_lite_packet_allowed(PACKET_COOP_SESSION_SYNC, false, 2)) {
        fprintf(stderr, "client must only listen to the host\n");
        return 1;
    }
    if (!coop_lite_packet_allowed(PACKET_COOP_SESSION_SYNC, false, 0)
        || !coop_lite_packet_allowed(PACKET_COOP_PC_POS, false, 0)) {
        fprintf(stderr, "client must accept host state\n");
        return 1;
    }
    if (coop_lite_packet_allowed(0, true, 0) || coop_lite_packet_allowed(-7, false, 0)
        || coop_lite_packet_allowed(PACKET_COOP_TYPE_LIMIT, true, 0)
        || coop_lite_packet_allowed(4, true, -1) || coop_lite_packet_allowed(4, true, 8)) {
        fprintf(stderr, "bad type/slot must be dropped\n");
        return 1;
    }

    /* Size table. */
    if (coop_lite_coop_packet_min_size(PACKET_COOP_CHAR_OFFER) != sizeof(PacketCoopCharOffer)
        || coop_lite_coop_packet_min_size(PACKET_COOP_SESSION_SYNC) != sizeof(PacketCoopSessionSync)
        || coop_lite_coop_packet_min_size(PACKET_COOP_PC_POS) != sizeof(PacketCoopPcPos)
        || coop_lite_coop_packet_min_size(4) != 0) {
        fprintf(stderr, "coop min sizes wrong\n");
        return 1;
    }

    /* Proto sanity (player_obj_create_player exit()s on garbage). */
    if (coop_lite_pc_proto_plausible(0) || coop_lite_pc_proto_plausible(-16066)
        || coop_lite_pc_proto_plausible(COOP_LITE_MAX_PROTO) || !coop_lite_pc_proto_plausible(16066)) {
        fprintf(stderr, "proto plausibility wrong\n");
        return 1;
    }

    memset(name, 'A', sizeof(name));
    coop_lite_terminate_name(name, sizeof(name));
    if (name[sizeof(name) - 1] != '\0' || strlen(name) != sizeof(name) - 1) {
        fprintf(stderr, "terminate_name failed\n");
        return 1;
    }
    /*
     * Audit against real senders (Playtest 6: Packet8 from a client was
     * dropped as "wrong direction"). Every type a client really sends must
     * pass on the host, every type the host sends must pass on a client.
     */
    {
        static const int client_sends[] = {
            4, 8, 9, 11, 26, 27, 28, 29, 57, 81, 98, 100, 125,
            PACKET_COOP_ATTACK_INTENT, PACKET_COOP_CHAR_OFFER, PACKET_COOP_PC_POS,
            PACKET_COOP_BARTER, PACKET_COOP_OBJ_REQ, PACKET_COOP_CHAR_BUNDLE,
            PACKET_COOP_WORLD_REQ, PACKET_COOP_DOOR_USE, PACKET_COOP_SKILL_USE, PACKET_COOP_CRAFT,
        };
        static const int host_sends[] = {
            2, 3, 8, 9, 10, 11, 58, 60, 61, 68, 69, 70, 71, 72, 73, 74, 75, 76,
            77, 92, 94, 98, 99, 100, 106, 118, 121,
            PACKET_COOP_FOLLOW_HOST, PACKET_COOP_SESSION_SYNC, PACKET_COOP_PC_POS,
            PACKET_COOP_FOLLOWERS, PACKET_COOP_NPC_POS, PACKET_COOP_PARTY_STATE,
            PACKET_COOP_INVEN_SYNC, PACKET_COOP_ROSTER, PACKET_COOP_OBJ_BLOB, 54,
            PACKET_COOP_WORLD_STATE,
        };
        size_t i;

        for (i = 0; i < sizeof(client_sends) / sizeof(client_sends[0]); i++) {
            if (!coop_lite_packet_allowed(client_sends[i], true, 1)) {
                fprintf(stderr, "host drops client-sent type %d\n", client_sends[i]);
                return 1;
            }
        }
        for (i = 0; i < sizeof(host_sends) / sizeof(host_sends[0]); i++) {
            if (!coop_lite_packet_allowed(host_sends[i], false, 0)) {
                fprintf(stderr, "client drops host-sent type %d\n", host_sends[i]);
                return 1;
            }
        }
    }

    /* PT11 review H2: the host takes only whitelisted types from clients. */
    {
        static const int never_from_client[] = {
            54, 71, 94, 106, 118, 121, 97, 6, 64,
            PACKET_COOP_INVEN_SYNC, PACKET_COOP_ROSTER, PACKET_COOP_SESSION_SYNC,
            PACKET_COOP_OBJ_BLOB,
        };
        size_t i;

        for (i = 0; i < sizeof(never_from_client) / sizeof(never_from_client[0]); i++) {
            if (coop_lite_packet_allowed(never_from_client[i], true, 1)) {
                fprintf(stderr, "host accepts client-sent type %d\n", never_from_client[i]);
                return 1;
            }
        }
        /* The host's own loopback stays trusted. */
        if (!coop_lite_packet_allowed(121, true, 0)) {
            fprintf(stderr, "host loopback 121 dropped\n");
            return 1;
        }
        /* Clients never take barter requests / item transfers. */
        if (coop_lite_packet_allowed(PACKET_COOP_BARTER, false, 0)
            || coop_lite_packet_allowed(81, false, 0)) {
            fprintf(stderr, "client accepts host-resolve barter types\n");
            return 1;
        }
    }
    printf("packet whitelist (H2) OK\n");

    /* PT11 barter: inventory sync wire checks + transfer flags. */
    {
        PacketCoopInvenSync sync;

        memset(&sync, 0, sizeof(sync));
        sync.type = PACKET_COOP_INVEN_SYNC;
        sync.flags = COOP_INVEN_BATCH_FIRST | COOP_INVEN_BATCH_LAST;
        sync.count = 3;
        sync.gold = 400;
        if (coop_lite_inven_sync_size(3) != offsetof(PacketCoopInvenSync, entries) + 3 * sizeof(PacketCoopInvenEntry)
            || coop_lite_inven_sync_size(1000) != sizeof(PacketCoopInvenSync)
            || coop_lite_inven_sync_size(-5) != offsetof(PacketCoopInvenSync, entries)) {
            fprintf(stderr, "inven_sync_size wrong\n");
            return 1;
        }
        if (!coop_lite_inven_sync_valid(&sync, (int)coop_lite_inven_sync_size(3))) {
            fprintf(stderr, "valid inven sync rejected\n");
            return 1;
        }
        if (coop_lite_inven_sync_valid(&sync, (int)coop_lite_inven_sync_size(2))) {
            fprintf(stderr, "short inven sync accepted\n");
            return 1;
        }
        sync.count = COOP_INVEN_CHUNK_ENTRIES + 1;
        if (coop_lite_inven_sync_valid(&sync, (int)sizeof(sync))) {
            fprintf(stderr, "oversized count accepted\n");
            return 1;
        }
        sync.count = 0;
        sync.gold = -1;
        if (coop_lite_inven_sync_valid(&sync, (int)sizeof(sync))) {
            fprintf(stderr, "negative gold accepted\n");
            return 1;
        }
        sync.gold = 0;
        sync.flags = 0x10;
        if (coop_lite_inven_sync_valid(&sync, (int)sizeof(sync))) {
            fprintf(stderr, "unknown batch flag accepted\n");
            return 1;
        }
        /* Packet81 location: a negative cell indexed before the slots array */
        if (!coop_lite_client_transfer_loc_ok(-1) || !coop_lite_client_transfer_loc_ok(0)
            || !coop_lite_client_transfer_loc_ok(119) || !coop_lite_client_transfer_loc_ok(959)
            || !coop_lite_client_transfer_loc_ok(1000) || !coop_lite_client_transfer_loc_ok(1008)
            || !coop_lite_client_transfer_loc_ok(2000) || !coop_lite_client_transfer_loc_ok(2009)
            || coop_lite_client_transfer_loc_ok(-2) || coop_lite_client_transfer_loc_ok(-11)
            || coop_lite_client_transfer_loc_ok(960) || coop_lite_client_transfer_loc_ok(1009)
            || coop_lite_client_transfer_loc_ok(2010) || coop_lite_client_transfer_loc_ok(-2147483647 - 1)) {
            fprintf(stderr, "transfer location check wrong\n");
            return 1;
        }
        /* pt443u F-siloc: locations item_insert may take as is (commit quantities, item blobs) */
        if (!coop_lite_pack_loc_ok(0, false) || !coop_lite_pack_loc_ok(119, false) || !coop_lite_pack_loc_ok(959, true)
            || !coop_lite_pack_loc_ok(1004, false) || !coop_lite_pack_loc_ok(2009, false)
            || coop_lite_pack_loc_ok(120, false) || coop_lite_pack_loc_ok(965, false) || coop_lite_pack_loc_ok(960, true)
            || coop_lite_pack_loc_ok(-1, false) || coop_lite_pack_loc_ok(1009, true) || coop_lite_pack_loc_ok(50000, false)
            || coop_lite_pack_loc_ok(2010, false)) {
            fprintf(stderr, "pack location check wrong\n");
            return 1;
        }
        if (!coop_lite_client_transfer_flags_allowed(0x01)
            || !coop_lite_client_transfer_flags_allowed(0x21)
            || !coop_lite_client_transfer_flags_allowed(0x02)
            || !coop_lite_client_transfer_flags_allowed(0x22)
            || coop_lite_client_transfer_flags_allowed(0x03)
            || coop_lite_client_transfer_flags_allowed(0x06)
            || coop_lite_client_transfer_flags_allowed(0x0A)
            || coop_lite_client_transfer_flags_allowed(0x04)
            || coop_lite_client_transfer_flags_allowed(0x24)
            || coop_lite_client_transfer_flags_allowed(0x08)
            || coop_lite_client_transfer_flags_allowed(0x11)
            || coop_lite_client_transfer_flags_allowed(0x12)
            || coop_lite_client_transfer_flags_allowed(0)) {
            fprintf(stderr, "transfer flag policy wrong\n");
            return 1;
        }
        /* PT39: throws are host-only (0x04 stays refused, so a client throw
           would duplicate the item); clients may not throw. */
        if (!coop_lite_throw_allowed(false, false, false) || !coop_lite_throw_allowed(true, true, true)
            || !coop_lite_throw_allowed(true, false, false) || coop_lite_throw_allowed(true, false, true)) {
            fprintf(stderr, "throw policy wrong\n");
            return 1;
        }
        /* PT18: pickpocket bits only as 0x41 / 0x81. */
        if (!coop_lite_client_transfer_flags_allowed(0x01 | COOP_XFER_STEAL)
            || !coop_lite_client_transfer_flags_allowed(0x01 | COOP_XFER_PLANT)
            || coop_lite_client_transfer_flags_allowed(COOP_XFER_STEAL)
            || coop_lite_client_transfer_flags_allowed(0x21 | COOP_XFER_STEAL)
            || coop_lite_client_transfer_flags_allowed(0x01 | COOP_XFER_STEAL | COOP_XFER_PLANT)
            || coop_lite_client_transfer_flags_allowed(0x02 | COOP_XFER_STEAL)) {
            fprintf(stderr, "pickpocket flag policy wrong\n");
            return 1;
        }
        /* PT18 target sessions. */
        if (coop_lite_target_kind(true, false, false, false, false, 2) != COOP_TARGET_LOOT
            || coop_lite_target_kind(true, true, false, false, false, 2) != COOP_TARGET_NONE
            || coop_lite_target_kind(false, false, true, true, false, 1) != COOP_TARGET_LOOT
            || coop_lite_target_kind(false, false, true, false, false, 1) != COOP_TARGET_STEAL
            || coop_lite_target_kind(false, false, true, false, true, 0) != COOP_TARGET_NONE
            || coop_lite_target_kind(false, false, true, true, false, COOP_TARGET_REACH + 1) != COOP_TARGET_NONE
            || coop_lite_target_kind(false, false, false, false, false, 1) != COOP_TARGET_NONE) {
            fprintf(stderr, "target kind policy wrong\n");
            return 1;
        }
        if (!coop_lite_target_transfer_ok(COOP_TARGET_LOOT, 0x01, true, true)
            || !coop_lite_target_transfer_ok(COOP_TARGET_LOOT, 0x21, false, false)
            || coop_lite_target_transfer_ok(COOP_TARGET_LOOT, 0x01 | COOP_XFER_STEAL, true, false)
            || coop_lite_target_transfer_ok(COOP_TARGET_LOOT, 0x02, false, false)
            || !coop_lite_target_transfer_ok(COOP_TARGET_STEAL, 0x01 | COOP_XFER_STEAL, true, false)
            || coop_lite_target_transfer_ok(COOP_TARGET_STEAL, 0x01 | COOP_XFER_STEAL, true, true)
            || coop_lite_target_transfer_ok(COOP_TARGET_STEAL, 0x01, true, false)
            || !coop_lite_target_transfer_ok(COOP_TARGET_STEAL, 0x01 | COOP_XFER_PLANT, false, false)
            || coop_lite_target_transfer_ok(COOP_TARGET_STEAL, 0x01 | COOP_XFER_STEAL, false, false)
            || coop_lite_target_transfer_ok(COOP_TARGET_NONE, 0x01, true, false)) {
            fprintf(stderr, "target transfer policy wrong\n");
            return 1;
        }
        {
            /* PT19 PC build: legal spend, inflation, decreases, caps. */
            CoopPcBuild have;
            CoopPcBuild want;

            memset(&have, 0, sizeof(have));
            have.stats[0] = 8;
            have.stats[COOP_PCB_STAT_UNSPENT] = 3;
            have.basic[2] = 4;
            want = have;
            if (!coop_lite_pc_build_spend_ok(&have, &want)) {
                fprintf(stderr, "pc build: no-op spend refused\n");
                return 1;
            }
            want.stats[0] = 9; /* +1 STR */
            want.basic[2] = 5; /* +1 melee */
            want.spell_tech[3] = 1; /* first Earth spell */
            want.stats[COOP_PCB_STAT_UNSPENT] = 0;
            if (!coop_lite_pc_build_spend_ok(&have, &want)
                || coop_lite_pc_build_sig(&have) == coop_lite_pc_build_sig(&want)) {
                fprintf(stderr, "pc build: legal spend refused\n");
                return 1;
            }
            want = have;
            want.stats[0] = 13; /* inflated: +5 STR, no points spent */
            if (coop_lite_pc_build_spend_ok(&have, &want)) {
                fprintf(stderr, "pc build: inflation accepted\n");
                return 1;
            }
            want = have;
            want.basic[2] = 3; /* a skill fell, a point came back */
            want.stats[COOP_PCB_STAT_UNSPENT] = 4;
            if (coop_lite_pc_build_spend_ok(&have, &want)) {
                fprintf(stderr, "pc build: refund accepted\n");
                return 1;
            }
            have.stats[COOP_PCB_STAT_UNSPENT] = 30;
            want = have;
            want.stats[0] = 21; /* over the 20 cap */
            want.stats[COOP_PCB_STAT_UNSPENT] = 17;
            if (coop_lite_pc_build_spend_ok(&have, &want)) {
                fprintf(stderr, "pc build: stat cap ignored\n");
                return 1;
            }
            want = have;
            want.spell_tech[0] = 6; /* 6 spells in a college */
            want.stats[COOP_PCB_STAT_UNSPENT] = 24;
            if (coop_lite_pc_build_spend_ok(&have, &want)) {
                fprintf(stderr, "pc build: college cap ignored\n");
                return 1;
            }
            want = have;
            want.stats[COOP_PCB_STAT_UNSPENT] = -1;
            if (coop_lite_pc_build_spend_ok(&have, &want)) {
                fprintf(stderr, "pc build: negative points accepted\n");
                return 1;
            }
            /* PT20: a trained skill (bits 6-7) still takes a point; the
               training itself and the mastery college are not spends. */
            have.stats[COOP_PCB_STAT_UNSPENT] = 3;
            have.basic[5] = (1 << 6) | 7; /* apprentice, 7 points */
            want = have;
            want.basic[5] = (1 << 6) | 8;
            want.stats[COOP_PCB_STAT_UNSPENT] = 2;
            if (!coop_lite_pc_build_spend_ok(&have, &want)) {
                fprintf(stderr, "pc build: trained skill spend refused\n");
                return 1;
            }
            want = have;
            want.basic[5] = (2 << 6) | 7; /* self-promoted to expert */
            if (coop_lite_pc_build_spend_ok(&have, &want)) {
                fprintf(stderr, "pc build: training change accepted\n");
                return 1;
            }
            want = have;
            want.tech[1] = 1 << 6;
            if (coop_lite_pc_build_spend_ok(&have, &want)) {
                fprintf(stderr, "pc build: tech training change accepted\n");
                return 1;
            }
            want = have;
            want.spell_tech[COOP_PCB_MASTERY] = 3;
            if (coop_lite_pc_build_spend_ok(&have, &want)) {
                fprintf(stderr, "pc build: mastery change accepted\n");
                return 1;
            }
            {
                /* PT20 party XP split, with the per-PC carry. */
                int out[8];
                int carry[8] = { 0 };
                int total[3] = { 0, 0, 0 };
                int k;

                if (coop_lite_xp_split(100, 2, carry, out) != 2 || out[0] != 50 || out[1] != 50
                    || carry[0] != 0 || carry[1] != 0
                    || coop_lite_xp_split(50, 0, carry, out) != 0
                    || coop_lite_xp_split(-5, 2, carry, out) != 0
                    || coop_lite_xp_split(10, 9, carry, out) != 0) {
                    fprintf(stderr, "party xp split wrong\n");
                    return 1;
                }
                for (k = 0; k < 9; k++) { /* nine 1-XP hits, three PCs */
                    coop_lite_xp_split(1, 3, carry, out);
                    total[0] += out[0];
                    total[1] += out[1];
                    total[2] += out[2];
                }
                if (total[0] != 3 || total[1] != 3 || total[2] != 3) {
                    fprintf(stderr, "party xp carry wrong (%d %d %d)\n", total[0], total[1], total[2]);
                    return 1;
                }
            }
            if (!coop_lite_packet_allowed(PACKET_COOP_PC_STATS, true, 1)
                || !coop_lite_packet_allowed(PACKET_COOP_PC_STATS, false, 0)
                || coop_lite_packet_allowed(PACKET_COOP_PC_STATS, false, 2)
                || coop_lite_coop_packet_min_size(PACKET_COOP_PC_STATS) != sizeof(PacketCoopPcStats)
                || PACKET_COOP_TYPE_LIMIT <= PACKET_COOP_PC_STATS) {
                fprintf(stderr, "pc stats packet policy wrong\n");
                return 1;
            }
        }
        if (!coop_lite_party_notice_is_good(COOP_PARTY_STEAL_OK)
            || !coop_lite_party_notice_is_good(COOP_PARTY_HOST_UP)
            || coop_lite_party_notice_is_good(COOP_PARTY_STEAL_FAILED)
            || coop_lite_party_notice_is_good(COOP_PARTY_CAUGHT_THIEF)
            || coop_lite_party_notice_is_good(COOP_PARTY_HOST_DOWN)) {
            fprintf(stderr, "party notice colour policy wrong\n");
            return 1;
        }
        if (coop_lite_coop_packet_min_size(PACKET_COOP_BARTER) != sizeof(PacketCoopBarter)
            || coop_lite_coop_packet_min_size(PACKET_COOP_INVEN_SYNC) != offsetof(PacketCoopInvenSync, entries)
            || coop_lite_coop_packet_min_size(PACKET_COOP_ROSTER) != sizeof(PacketCoopRoster)) {
            fprintf(stderr, "barter/roster min sizes wrong\n");
            return 1;
        }
    }
    printf("barter inventory sync rules OK\n");

    /* Review M2/M3: client PC_POS plausibility on the host. */
    if (!coop_lite_pc_pos_plausible(1, 1, 0, 2, 2)
        || !coop_lite_pc_pos_plausible(1, 1, COOP_LITE_PC_POS_MAX_STEP, 2, 2)
        || coop_lite_pc_pos_plausible(2, 1, 0, 2, 2)
        || coop_lite_pc_pos_plausible(1, 1, COOP_LITE_PC_POS_MAX_STEP + 1, 2, 2)
        || coop_lite_pc_pos_plausible(1, 1, -1, 2, 2)
        || coop_lite_pc_pos_plausible(1, 1, 1, 3, 2)) {
        fprintf(stderr, "pc_pos_plausible wrong\n");
        return 1;
    }
    /* Review H3: roster entries only for other clients' slots. */
    if (!coop_lite_roster_slot_ok(2, 1) || coop_lite_roster_slot_ok(1, 1)
        || coop_lite_roster_slot_ok(0, 1) || coop_lite_roster_slot_ok(8, 1)
        || coop_lite_roster_slot_ok(-1, 1)) {
        fprintf(stderr, "roster_slot_ok wrong\n");
        return 1;
    }
    printf("pose plausibility + roster rules OK\n");

    /* PT8 world replication: host-only state, clients may not inject it. */
    if (coop_lite_packet_allowed(PACKET_COOP_FOLLOWERS, true, 1)
        || coop_lite_packet_allowed(PACKET_COOP_NPC_POS, true, 1)
        || coop_lite_packet_allowed(PACKET_COOP_NPC_POS, false, 2)) {
        fprintf(stderr, "FOLLOWERS/NPC_POS direction wrong\n");
        return 1;
    }
    /* PT57: client travel request: both ways, kind / map checked. */
    {
        PacketCoopTravelReq r;

        memset(&r, 0, sizeof(r));
        r.type = PACKET_COOP_TRAVEL_REQ;
        r.kind = COOP_TREQ_ASK;
        r.map = 5;
        if (PACKET_COOP_TRAVEL_REQ != 155 || sizeof(PacketCoopTravelReq) != 0x18
            || !coop_lite_packet_allowed(PACKET_COOP_TRAVEL_REQ, true, 1)
            || !coop_lite_packet_allowed(PACKET_COOP_TRAVEL_REQ, false, 0)
            || coop_lite_coop_packet_min_size(PACKET_COOP_TRAVEL_REQ) != (int)sizeof(PacketCoopTravelReq)
            || !coop_lite_travel_req_valid(&r, (int)sizeof(r))
            || coop_lite_travel_req_valid(&r, (int)sizeof(r) - 1)) {
            fprintf(stderr, "PT57 travel request layout / role wrong\n");
            return 1;
        }
        r.kind = 9;
        if (coop_lite_travel_req_valid(&r, (int)sizeof(r))) {
            fprintf(stderr, "PT57 bad kind accepted\n");
            return 1;
        }
        r.kind = COOP_TREQ_REFUSED;
        r.map = 0;
        if (coop_lite_travel_req_valid(&r, (int)sizeof(r))) {
            fprintf(stderr, "PT57 map 0 accepted\n");
            return 1;
        }
    }
    /* PT37: fatigue rides in the old reserved slot (size unchanged); door use */
    if (offsetof(PacketCoopNpcPosEntry, fatigue_damage) != 0x34 || sizeof(PacketCoopNpcPosEntry) != 0x38
        || sizeof(PacketCoopDoorUse) != 0x20 || PACKET_COOP_DOOR_USE != 149
        || PACKET_COOP_TYPE_LIMIT < 161 || TIG_NET_PROTOCOL < 37
        || coop_lite_coop_packet_min_size(PACKET_COOP_DOOR_USE) != (int)sizeof(PacketCoopDoorUse)
        || coop_lite_packet_allowed(PACKET_COOP_DOOR_USE, false, 0)
        || !coop_lite_packet_allowed(PACKET_COOP_DOOR_USE, true, 1)) {
        fprintf(stderr, "PT37 fatigue/door packet layout or role wrong\n");
        return 1;
    }
    /* PT61: save/load requests, trap visuals, wall kind, slot description */
    {
        PacketCoopSaveReq q;
        PacketCoopTrapFx f;
        char desc[64];

        memset(&q, 0, sizeof(q));
        q.type = PACKET_COOP_SAVE_REQ;
        q.kind = COOP_SREQ_SAVE;
        if (!coop_lite_save_req_valid(&q, (int)sizeof(q)) || coop_lite_save_req_valid(&q, (int)sizeof(q) - 1)) {
            fprintf(stderr, "PT61 save req size check wrong\n");
            return 1;
        }
        q.kind = 0;
        if (coop_lite_save_req_valid(&q, (int)sizeof(q))) {
            fprintf(stderr, "PT61 save req kind 0 accepted\n");
            return 1;
        }
        memset(&f, 0, sizeof(f));
        f.type = PACKET_COOP_TRAP_FX;
        f.count = COOP_TRAP_FX_VICTIMS + 1;
        if (coop_lite_trap_fx_valid(&f, (int)sizeof(f))) {
            fprintf(stderr, "PT61 trap fx too many victims accepted\n");
            return 1;
        }
        f.count = 1;
        if (!coop_lite_trap_fx_valid(&f, (int)sizeof(f))) {
            fprintf(stderr, "PT61 trap fx rejected\n");
            return 1;
        }
        coop_lite_coop_save_desc("Big Bob!", desc, sizeof(desc));
        if (strcmp(desc, "coop-Big_Bob") != 0) {
            fprintf(stderr, "PT61 desc '%s'\n", desc);
            return 1;
        }
        coop_lite_coop_save_desc("", desc, sizeof(desc));
        if (strcmp(desc, "coop-player") != 0) {
            fprintf(stderr, "PT61 empty desc '%s'\n", desc);
            return 1;
        }
        if (!coop_lite_object_state_kind_ok(COOP_WORLD_WALL) || coop_lite_object_state_kind_ok(COOP_WORLD_NPC)
            || coop_lite_packet_allowed(PACKET_COOP_TRAP_FX, true, 1)) {
            fprintf(stderr, "PT61 wall kind / trap fx role wrong\n");
            return 1;
        }
    }
    {
        PacketCoopDoorUse d;

        memset(&d, 0, sizeof(d));
        d.type = PACKET_COOP_DOOR_USE;
        if (!coop_lite_door_use_valid(&d, sizeof(d)) || coop_lite_door_use_valid(&d, sizeof(d) - 1)
            || coop_lite_door_use_valid(NULL, sizeof(d))) {
            fprintf(stderr, "door use validity wrong\n");
            return 1;
        }
        d.type = PACKET_COOP_DOOR_USE + 1;
        if (coop_lite_door_use_valid(&d, sizeof(d))) {
            fprintf(stderr, "door use accepted a wrong type\n");
            return 1;
        }
    }
    /* PT41: party dialog START / CHOOSE, speaker slot in STATE votes[7] */
    {
        PacketCoopDialogState d;
        unsigned char oid[24];
        const char* opts[2] = { "a", "b" };

        memset(oid, 7, sizeof(oid));
        coop_dialog_fill_start(&d, oid);
        if (coop_dialog_wire_size(&d) != COOP_DIALOG_HDR_SIZE + 24
            || !coop_dialog_packet_valid(&d, COOP_DIALOG_HDR_SIZE + 24, false)
            || coop_dialog_packet_valid(&d, COOP_DIALOG_HDR_SIZE, false)
            || coop_dialog_packet_valid(&d, COOP_DIALOG_HDR_SIZE + 24, true)) {
            fprintf(stderr, "PT41 start packet wrong\n");
            return 1;
        }
        d.line = 3;
        if (coop_dialog_packet_valid(&d, COOP_DIALOG_HDR_SIZE + 24, false)) {
            fprintf(stderr, "PT41 start accepted junk\n");
            return 1;
        }
        coop_dialog_fill_choose(&d, 9, -1);
        if (!coop_dialog_packet_valid(&d, COOP_DIALOG_HDR_SIZE, false) || d.kind != COOP_DIALOG_KIND_CHOOSE
            || coop_dialog_packet_valid(&d, COOP_DIALOG_HDR_SIZE + 1, false)) {
            fprintf(stderr, "PT41 choose packet wrong\n");
            return 1;
        }
        d.vote_index = 5;
        if (coop_dialog_packet_valid(&d, COOP_DIALOG_HDR_SIZE, false)) {
            fprintf(stderr, "PT41 choose accepted index 5\n");
            return 1;
        }
        coop_dialog_fill_state(&d, 4, 2, "npc", "hi", 2, opts, NULL);
        d.votes[COOP_DIALOG_SPEAKER_AT] = 3;
        if (!coop_dialog_packet_valid(&d, sizeof(d), true)) {
            fprintf(stderr, "PT41 speaker slot rejected\n");
            return 1;
        }
        d.votes[COOP_DIALOG_SPEAKER_AT] = 8;
        if (coop_dialog_packet_valid(&d, sizeof(d), true)) {
            fprintf(stderr, "PT41 speaker slot 8 accepted\n");
            return 1;
        }
        if (coop_lite_party_talk_check(2, 1, 10, false) != 0 || coop_lite_party_talk_check(0, 1, 1, false) != 1
            || coop_lite_party_talk_check(2, COOP_PARTY_TALK_MAX_DIST + 1, 1, false) != 2
            || coop_lite_party_talk_check(2, 1, COOP_PARTY_TALK_MAX_HOST_DIST + 1, false) != 3
            || coop_lite_party_talk_check(2, 1, -1, false) != 3 || coop_lite_party_talk_check(2, 1, 1, true) != 4) {
            fprintf(stderr, "PT41 party talk check wrong\n");
            return 1;
        }
        if (!coop_lite_party_choose_ok(2, 2, 5, 5, 1, 2) || !coop_lite_party_choose_ok(2, 2, 5, 5, -1, 2)
            || coop_lite_party_choose_ok(2, 3, 5, 5, 1, 2) /* not the speaker */
            || coop_lite_party_choose_ok(2, 2, 4, 5, 1, 2) /* stale line */
            || coop_lite_party_choose_ok(2, 2, 5, 5, 2, 2) /* out of range */
            || coop_lite_party_choose_ok(-1, -1, 5, 5, 0, 2)) {
            fprintf(stderr, "PT41 choose check wrong\n");
            return 1;
        }
        if (sizeof(CoopWorldEntry) != 0x40) {
            fprintf(stderr, "PT41 world entry size changed\n");
            return 1;
        }
    }
    /* PT40: skill use / craft intents, fate recipients */
    {
        PacketCoopSkillUse k;
        PacketCoopCraft c;

        if (sizeof(PacketCoopSkillUse) != 0x48 || sizeof(PacketCoopCraft) != 8
            || PACKET_COOP_SKILL_USE != 150 || PACKET_COOP_CRAFT != 151
            || coop_lite_coop_packet_min_size(PACKET_COOP_SKILL_USE) != (int)sizeof(PacketCoopSkillUse)
            || coop_lite_coop_packet_min_size(PACKET_COOP_CRAFT) != (int)sizeof(PacketCoopCraft)
            || coop_lite_packet_allowed(PACKET_COOP_SKILL_USE, false, 0)
            || !coop_lite_packet_allowed(PACKET_COOP_SKILL_USE, true, 1)
            || coop_lite_packet_allowed(PACKET_COOP_CRAFT, false, 0)
            || !coop_lite_packet_allowed(PACKET_COOP_CRAFT, true, 1)) {
            fprintf(stderr, "PT40 packet layout or role wrong\n");
            return 1;
        }
        memset(&k, 0, sizeof(k));
        k.type = PACKET_COOP_SKILL_USE;
        if (!coop_lite_skill_use_valid(&k, sizeof(k)) || coop_lite_skill_use_valid(&k, sizeof(k) - 1)
            || coop_lite_skill_use_valid(NULL, sizeof(k))) {
            fprintf(stderr, "skill use validity wrong\n");
            return 1;
        }
        k.flags = 0x10; /* e.g. FORCED: never from a client */
        if (coop_lite_skill_use_valid(&k, sizeof(k))) {
            fprintf(stderr, "skill use accepted client flags\n");
            return 1;
        }
        k.flags = 0;
        k.modifier = 500;
        if (coop_lite_skill_use_valid(&k, sizeof(k))) {
            fprintf(stderr, "skill use accepted an absurd modifier\n");
            return 1;
        }
        memset(&c, 0, sizeof(c));
        c.type = PACKET_COOP_CRAFT;
        c.schematic = 12;
        if (!coop_lite_craft_valid(&c, sizeof(c)) || coop_lite_craft_valid(&c, 4)) {
            fprintf(stderr, "craft validity wrong\n");
            return 1;
        }
        c.schematic = -1;
        if (coop_lite_craft_valid(&c, sizeof(c))) {
            fprintf(stderr, "craft accepted a negative schematic\n");
            return 1;
        }
        /* pt443u F-schem: the host's stack int[3] parser */
        if (!coop_lite_schematic_items_line_ok("1234") || !coop_lite_schematic_items_line_ok("12 34 56")
            || !coop_lite_schematic_items_line_ok(" 12  34 ")
            || coop_lite_schematic_items_line_ok("Error! Missing line 6 in rules\\schematic.mes")
            || coop_lite_schematic_items_line_ok("1 2 3 4") || coop_lite_schematic_items_line_ok("")
            || coop_lite_schematic_items_line_ok("   ") || coop_lite_schematic_items_line_ok(NULL)) {
            fprintf(stderr, "schematic item line check wrong\n");
            return 1;
        }
        if (!coop_lite_fate_party_target(true, false, false, 0) /* host PC */
            || !coop_lite_fate_party_target(true, true, false, 2)
            || coop_lite_fate_party_target(true, false, false, 2) /* inactive slot */
            || coop_lite_fate_party_target(true, true, true, 2) /* earner: already got it */
            || coop_lite_fate_party_target(false, true, false, 3)
            || coop_lite_fate_party_target(true, true, false, 8)) {
            fprintf(stderr, "fate recipients wrong\n");
            return 1;
        }
        /* PT78: known areas - union merge and packet checks. */
        {
            uint8_t dst[COOP_AREA_KNOWN_MAX / 8];
            uint8_t src[COOP_AREA_KNOWN_MAX / 8];
            PacketCoopAreaKnown ak;

            memset(dst, 0, sizeof(dst));
            memset(src, 0, sizeof(src));
            dst[0] = 0x06; /* areas 1, 2 */
            src[0] = 0x0C; /* areas 2, 3 */
            src[2] = 0x01; /* area 16 */
            src[255] = 0x80; /* area 2047 */
            if (coop_lite_area_bits_merge(dst, src, 17) != 2 || dst[0] != 0x0E || dst[2] != 0x01
                || dst[255] != 0 /* beyond count */
                || coop_lite_area_bits_merge(dst, src, 17) != 0
                || coop_lite_area_bits_merge(dst, src, 99999) != 1 || dst[255] != 0x80) {
                fprintf(stderr, "PT78 area merge wrong\n");
                return 1;
            }
            memset(&ak, 0, sizeof(ak));
            ak.type = PACKET_COOP_AREA_KNOWN;
            ak.count = 500;
            if (!coop_lite_area_known_valid(&ak, (int)sizeof(ak))
                || coop_lite_area_known_valid(&ak, (int)sizeof(ak) - 1)) {
                fprintf(stderr, "PT78 area packet size check wrong\n");
                return 1;
            }
            ak.count = COOP_AREA_KNOWN_MAX + 1;
            if (coop_lite_area_known_valid(&ak, (int)sizeof(ak))) {
                fprintf(stderr, "PT78 area packet count check wrong\n");
                return 1;
            }
            if (coop_lite_mp_packet_role(PACKET_COOP_AREA_KNOWN) != COOP_MP_PKT_BOTH || TIG_NET_PROTOCOL < 50
                || !coop_lite_packet_allowed(PACKET_COOP_AREA_KNOWN, true, 2)
                || !coop_lite_packet_allowed(PACKET_COOP_AREA_KNOWN, false, 0)
                || coop_lite_packet_allowed(PACKET_COOP_AREA_KNOWN, false, 2)) {
                fprintf(stderr, "PT78 area packet role wrong\n");
                return 1;
            }
        }
        /* PT79: truncated full snapshot flag, follower build packet. */
        {
            PacketCoopNpcStats ns;

            if ((COOP_WORLD_F_TRUNCATED & (COOP_WORLD_F_FIRST | COOP_WORLD_F_LAST | COOP_WORLD_F_FULL)) != 0
                || TIG_NET_PROTOCOL < 51 || PACKET_COOP_NPC_STATS >= PACKET_COOP_TYPE_LIMIT
                || coop_lite_mp_packet_role(PACKET_COOP_NPC_STATS) != COOP_MP_PKT_CLIENT_APPLY
                || coop_lite_packet_allowed(PACKET_COOP_NPC_STATS, false, 2)) {
                fprintf(stderr, "PT79 flag / packet role wrong\n");
                return 1;
            }
            memset(&ns, 0, sizeof(ns));
            ns.type = PACKET_COOP_NPC_STATS;
            ns.stats[17] = 12;
            ns.hp_pts = 30;
            if (!coop_lite_npc_stats_valid(&ns, (int)sizeof(ns))
                || coop_lite_npc_stats_valid(&ns, (int)sizeof(ns) - 1)) {
                fprintf(stderr, "PT79 npc stats size check wrong\n");
                return 1;
            }
            ns.stats[17] = 0;
            if (coop_lite_npc_stats_valid(&ns, (int)sizeof(ns))) {
                fprintf(stderr, "PT79 npc stats level check wrong\n");
                return 1;
            }
            ns.stats[17] = 12;
            ns.hp_pts = -1;
            if (coop_lite_npc_stats_valid(&ns, (int)sizeof(ns))) {
                fprintf(stderr, "PT79 npc stats hp check wrong\n");
                return 1;
            }
        }
        /* PT80: follower exchange close action (host -> client only). */
        {
            PacketCoopDialogState d;

            coop_dialog_fill_close(&d, 9, 3);
            d.action = COOP_DIALOG_ACT_EXCHANGE;
            d.votes[COOP_DIALOG_SPEAKER_AT] = 1;
            if (TIG_NET_PROTOCOL < 52 || coop_dialog_wire_size(&d) != COOP_DIALOG_HDR_SIZE
                || !coop_dialog_packet_valid(&d, COOP_DIALOG_HDR_SIZE, true)
                || coop_dialog_packet_valid(&d, COOP_DIALOG_HDR_SIZE, false)
                || coop_dialog_packet_valid(&d, (int)sizeof(d), true)) {
                fprintf(stderr, "PT80 exchange action check wrong\n");
                return 1;
            }
            d.votes[COOP_DIALOG_SPEAKER_AT] = 0;
            if (coop_dialog_packet_valid(&d, COOP_DIALOG_HDR_SIZE, true)) {
                fprintf(stderr, "PT80 exchange without speaker accepted\n");
                return 1;
            }
            d.votes[COOP_DIALOG_SPEAKER_AT] = 8;
            if (coop_dialog_packet_valid(&d, COOP_DIALOG_HDR_SIZE, true)) {
                fprintf(stderr, "PT80 exchange bad speaker accepted\n");
                return 1;
            }
        }
        /* PT77af: an NPC alive on the host never dies here from its damage. */
        if (coop_lite_npc_rx_hp_damage(120, false, 90) != 89
            || coop_lite_npc_rx_hp_damage(40, false, 90) != 40
            || coop_lite_npc_rx_hp_damage(32000, true, 90) != 32000
            || coop_lite_npc_rx_hp_damage(5, false, 0) != 5) {
            fprintf(stderr, "npc rx hp damage wrong\n");
            return 1;
        }
        /* PT44: death marker 32000 must not float as a 31988 hit. */
        if (coop_lite_float_delta(12, 32000, 40) != 28
            || coop_lite_float_delta(0, 3999, 51) != 51
            || coop_lite_float_delta(5, 9, 40) != 4
            || coop_lite_float_delta(40, 32000, 40) != 0
            || coop_lite_float_delta(9, 5, 40) != 0
            || coop_lite_float_delta(-1, 5, 40) != 0
            || coop_lite_float_delta(0, 5, 0) != 0) {
            fprintf(stderr, "float damage delta wrong\n");
            return 1;
        }
        {
            int64_t h[6] = { 7, 0, 9, 7, 0, 3 };
            if (coop_lite_inv_compact_handles(h, 6) != 3 || h[0] != 7 || h[1] != 9 || h[2] != 3
                || coop_lite_inv_compact_handles(h, 0) != 0) {
                fprintf(stderr, "PT48 inventory compact wrong\n");
                return 1;
            }
        }
        {
            /* PT54d: the f18c drift shapes (sparse array keys) */
            int64_t ok[6] = { 5, 6, 7, 0, 0, 0 };
            int64_t hole[6] = { 5, 0, 7, 8, 0, 0 };      /* keys {0,2,3}: count 3 */
            int64_t tail[6] = { 5, 6, 7, 6, 7, 0 };      /* repair truncated by one key */
            int64_t dup[6] = { 5, 6, 5, 0, 0, 0 };
            if (coop_lite_inv_keys_check(ok, 6, 3, 3) != COOP_INV_KEYS_OK
                || coop_lite_inv_keys_check(ok, 6, 3, 2) != COOP_INV_KEYS_NUM_MISMATCH
                || coop_lite_inv_keys_check(hole, 6, 3, 3) != COOP_INV_KEYS_HOLE
                || coop_lite_inv_keys_check(tail, 6, 3, 3) != COOP_INV_KEYS_STALE_TAIL
                || coop_lite_inv_keys_check(dup, 6, 3, 3) != COOP_INV_KEYS_DUPLICATE
                || coop_lite_inv_keys_check(ok, 0, 0, 0) != COOP_INV_KEYS_OK
                || strcmp(coop_lite_inv_keys_check_name(COOP_INV_KEYS_HOLE), "null entry (hole)") != 0) {
                fprintf(stderr, "PT54d inventory key check wrong\n");
                return 1;
            }
        }
        if (coop_lite_skill_merge_training(5, (2 << 6) | 9) != ((2 << 6) | 5)
            || coop_lite_skill_merge_training((1 << 6) | 3, 3) != 3
            || coop_lite_pcs_portrait_unpack(coop_lite_pcs_portrait_pack(1, 4021)) != 4021
            || (coop_lite_pcs_portrait_pack(1, 4021) & 0xFFFFu) != 1
            || coop_lite_pcs_portrait_unpack(coop_lite_pcs_portrait_pack(0, -5)) != 0
            || coop_lite_pcs_portrait_unpack(coop_lite_pcs_portrait_pack(0, 0x9000)) != 0) {
            fprintf(stderr, "PT47 training/portrait wrong\n");
            return 1;
        }
        if (!coop_lite_loot_retry_auto_slot(false, false, true) || coop_lite_loot_retry_auto_slot(true, false, true)
            || coop_lite_loot_retry_auto_slot(false, true, true) || coop_lite_loot_retry_auto_slot(false, false, false)) {
            fprintf(stderr, "loot retry rule wrong\n");
            return 1;
        }
        if (!coop_lite_party_gift(true, true, false) || coop_lite_party_gift(true, true, true)
            || coop_lite_party_gift(true, false, false) || coop_lite_party_gift(false, true, false)) {
            fprintf(stderr, "party gift rule wrong\n");
            return 1;
        }
        /* PT77o: an intact gifted item stays intact; host-broken follows. */
        if (coop_lite_inven_state_flags(false, false) != COOP_INVEN_E_STATE
            || coop_lite_inven_state_flags(false, true) != (COOP_INVEN_E_STATE | COOP_INVEN_E_BROKEN)
            || coop_lite_inven_state_flags(true, true) != COOP_INVEN_E_STACK
            || coop_lite_inven_broken_fix(coop_lite_inven_state_flags(false, false), true) != 0
            || coop_lite_inven_broken_fix(coop_lite_inven_state_flags(false, false), false) != -1
            || coop_lite_inven_broken_fix(coop_lite_inven_state_flags(false, true), false) != 1
            || coop_lite_inven_broken_fix(coop_lite_inven_state_flags(false, true), true) != -1
            || coop_lite_inven_broken_fix(coop_lite_inven_state_flags(true, false), true) != -1) {
            fprintf(stderr, "PT77o item broken-state sync wrong\n");
            return 1;
        }
        if (!coop_lite_oid_unmap_ok(5, 5) || !coop_lite_oid_unmap_ok(0, 5)
            || coop_lite_oid_unmap_ok(7, 5)) {
            fprintf(stderr, "duplicate OID unmap wrong\n");
            return 1;
        }
        if (!coop_lite_worldmap_open_allowed(true, true, 0)
            || !coop_lite_worldmap_open_allowed(false, false, 3)
            || coop_lite_worldmap_open_allowed(false, false, 0)
            || coop_lite_worldmap_open_allowed(false, true, 3)) {
            fprintf(stderr, "town map gate wrong\n");
            return 1;
        }
        if (!coop_lite_worldmap_client_open_ok(true, false, false)
            || !coop_lite_worldmap_client_open_ok(false, true, false)
            || !coop_lite_worldmap_client_open_ok(false, false, true)
            || coop_lite_worldmap_client_open_ok(false, false, false)) {
            fprintf(stderr, "client worldmap propose open gate wrong\n");
            return 1;
        }
        if (coop_lite_merchant_drop_blocked(false, true, true)
            || coop_lite_merchant_drop_blocked(true, false, false)
            || !coop_lite_merchant_drop_blocked(true, true, false)
            || !coop_lite_merchant_drop_blocked(true, false, true)
            || coop_lite_refuse_merchant_stock_drop(0)) {
            fprintf(stderr, "merchant drop-slot rule wrong\n");
            return 1;
        }
        {
            PacketCoopSkillUse u;

            memset(&u, 0, sizeof(u));
            u.type = PACKET_COOP_SKILL_USE;
            u.skill = COOP_SKILL_USE_ITEM;
            if (coop_lite_use_item_valid(&u, sizeof(u))) {
                fprintf(stderr, "item use accepted without an item\n");
                return 1;
            }
            u.item_oid[0] = 1;
            if (!coop_lite_use_item_valid(&u, sizeof(u)) || coop_lite_use_item_valid(&u, sizeof(u) - 1)) {
                fprintf(stderr, "item use validation wrong\n");
                return 1;
            }
            u.skill = 1;
            if (coop_lite_use_item_valid(&u, sizeof(u))) {
                fprintf(stderr, "item use accepted a skill packet\n");
                return 1;
            }
        }
    }
    if (coop_lite_coop_packet_min_size(PACKET_COOP_FOLLOWERS) != 8
        || coop_lite_coop_packet_min_size(PACKET_COOP_NPC_POS) != 8
        || coop_lite_batch_size(0, COOP_NPC_POS_MAX, sizeof(PacketCoopNpcPosEntry)) != 8
        || coop_lite_batch_size(3, COOP_NPC_POS_MAX, sizeof(PacketCoopNpcPosEntry)) != 8 + 3 * 0x38
        || coop_lite_batch_size(COOP_NPC_POS_MAX + 1, COOP_NPC_POS_MAX, 0x38) != 0
        || coop_lite_batch_size(-1, COOP_NPC_POS_MAX, 0x38) != 0
        || sizeof(PacketCoopNpcPos) > 1200 /* ENet fragments bigger unreliable datagrams */
        || coop_lite_batch_size(COOP_NPC_POS_MAX, COOP_NPC_POS_MAX, sizeof(PacketCoopNpcPosEntry)) > TIG_NET_MAX_PACKET
        || coop_lite_batch_size(COOP_FOLLOWERS_MAX, COOP_FOLLOWERS_MAX, sizeof(PacketCoopFollowerEntry)) != sizeof(PacketCoopFollowers)) {
        fprintf(stderr, "batch sizes wrong\n");
        return 1;
    }
    /* A short datagram claiming many entries is rejected. */
    if (coop_lite_batch_valid(5, COOP_NPC_POS_MAX, 0x38, 8 + 4 * 0x38)
        || !coop_lite_batch_valid(5, COOP_NPC_POS_MAX, 0x38, 8 + 5 * 0x38)
        || coop_lite_batch_valid(COOP_NPC_POS_MAX + 1, COOP_NPC_POS_MAX, 0x38, 4096)
        || coop_lite_batch_valid(-2, COOP_NPC_POS_MAX, 0x38, 4096)) {
        fprintf(stderr, "batch_valid wrong\n");
        return 1;
    }
    /* PT10: no auto-revive; party death state machine. */
    if (coop_lite_party_death_tests() != 0) {
        return 1;
    }
    /* Camera: recentre only when the PC leaves the visible area. */
    if (coop_lite_follow_needs_jump(0, 0, COOP_LITE_FOLLOW_JUMP_X, COOP_LITE_FOLLOW_JUMP_Y)
        || coop_lite_follow_needs_jump(COOP_LITE_FOLLOW_JUMP_X, -COOP_LITE_FOLLOW_JUMP_Y,
            COOP_LITE_FOLLOW_JUMP_X, COOP_LITE_FOLLOW_JUMP_Y)
        || !coop_lite_follow_needs_jump(COOP_LITE_FOLLOW_JUMP_X + 1, 0,
            COOP_LITE_FOLLOW_JUMP_X, COOP_LITE_FOLLOW_JUMP_Y)
        || !coop_lite_follow_needs_jump(0, -(COOP_LITE_FOLLOW_JUMP_Y + 1),
            COOP_LITE_FOLLOW_JUMP_X, COOP_LITE_FOLLOW_JUMP_Y)
        || COOP_LITE_FOLLOW_JUMP_X <= COOP_LITE_FOLLOW_DEADZONE_X
        || COOP_LITE_FOLLOW_JUMP_Y <= COOP_LITE_FOLLOW_DEADZONE_Y) {
        fprintf(stderr, "follow_needs_jump wrong\n");
        return 1;
    }
    printf("PT8 world replication helpers: OK\n");

    /* PT9: no host world packets outside a synced, loaded world. */
    if (!coop_lite_world_ready_rule(true, false, false, true, false, true)
        || coop_lite_world_ready_rule(false, false, false, true, false, true)
        || coop_lite_world_ready_rule(true, true, false, true, false, true)
        || coop_lite_world_ready_rule(true, false, true, true, false, true)
        || coop_lite_world_ready_rule(true, false, false, false, false, true)
        || coop_lite_world_ready_rule(true, false, false, true, true, true)
        || coop_lite_world_ready_rule(true, false, false, true, false, false)) {
        fprintf(stderr, "world_ready_rule wrong\n");
        return 1;
    }
    {
        int x = 0;
        int y = 0;

        if (!coop_lite_parse_dev_loc("shrouded", &x, &y)
            || x != COOP_LITE_DEV_SHROUDED_X || y != COOP_LITE_DEV_SHROUDED_Y
            || !coop_lite_parse_dev_loc("merchant", &x, &y) || x != COOP_LITE_DEV_SHROUDED_X
            || !coop_lite_parse_dev_loc("1200,3400", &x, &y) || x != 1200 || y != 3400
            || coop_lite_parse_dev_loc("", &x, &y)
            || coop_lite_parse_dev_loc(NULL, &x, &y)
            || coop_lite_parse_dev_loc("12", &x, &y)
            || coop_lite_parse_dev_loc("12,34x", &x, &y)
            || coop_lite_parse_dev_loc("-1,5", &x, &y)) {
            fprintf(stderr, "parse_dev_loc wrong\n");
            return 1;
        }
    }
    printf("PT9 world-ready / dev loc helpers: OK\n");

    /* Camera dead zone follow. */
    {
        int64_t sx;
        int64_t sy;

        if (coop_lite_follow_delta(100, -50, 200, 120, &sx, &sy) || sx != 0 || sy != 0) {
            fprintf(stderr, "follow: inside dead zone must not scroll\n");
            return 1;
        }
        if (!coop_lite_follow_delta(260, -50, 200, 120, &sx, &sy) || sx != 60 || sy != 0) {
            fprintf(stderr, "follow: right of zone should scroll 60 (got %lld)\n", (long long)sx);
            return 1;
        }
        if (!coop_lite_follow_delta(-230, 150, 200, 120, &sx, &sy) || sx != -30 || sy != 30) {
            fprintf(stderr, "follow: corner case wrong (%lld,%lld)\n", (long long)sx, (long long)sy);
            return 1;
        }
    }

    printf("packet hardening (direction/size/proto/name/sender audit/follow) OK\n");
    return 0;
}

/* ---- PT10 coop death state machine ---- */
static void party_set(bool present[8], bool dead[8], int n_present)
{
    int s;

    for (s = 0; s < 8; s++) {
        present[s] = s < n_present;
        dead[s] = false;
    }
}

#define PARTY_FAIL(msg) do { fprintf(stderr, "party: %s\n", msg); return 1; } while (0)

static int coop_lite_party_death_tests(void)
{
    CoopPartyWatch w;
    bool present[8];
    bool dead[8];
    unsigned int fell;
    unsigned int rose;
    unsigned int acts;
    unsigned int t;

    /* 1. Client dies -> corpse (no revive, no reload) -> carried across a
          host map change -> resurrected. */
    memset(&w, 0, sizeof(w));
    party_set(present, dead, 2);
    if (coop_lite_party_step(&w, present, dead, 1, 1000u, &fell, &rose) != 0) PARTY_FAIL("idle");
    dead[1] = true;
    acts = coop_lite_party_step(&w, present, dead, 1, 2000u, &fell, &rose);
    if (acts != 0 || fell != 0x2u || rose != 0) PARTY_FAIL("client fell");
    for (t = 2000u; t < 600000u; t += 5000u) {
        if (coop_lite_party_step(&w, present, dead, 1, t, &fell, &rose) != 0 || fell != 0) {
            PARTY_FAIL("client corpse must just stay");
        }
    }
    if (!coop_lite_should_carry_slot(1, 0, true) /* host travel carries the corpse */
        || coop_lite_should_carry_slot(0, 0, true) /* not the mover itself */
        || coop_lite_should_carry_slot(2, 0, false) /* nothing bound */
        || !coop_lite_should_carry_slot(0, 1, true) /* client follow carries the host proxy */
        || coop_lite_should_carry_slot(8, 0, true)) {
        PARTY_FAIL("carry rule");
    }
    /* Host (alive) changes map with the corpse: still no action. */
    if (coop_lite_party_step(&w, present, dead, 2, 610000u, &fell, &rose) != 0) PARTY_FAIL("map change, host alive");
    dead[1] = false;
    acts = coop_lite_party_step(&w, present, dead, 2, 611000u, &fell, &rose);
    if (acts != 0 || rose != 0x2u) PARTY_FAIL("client resurrected");

    /* 2. Host dies, client alive -> notice, waits indefinitely, resurrected
          by the client. */
    memset(&w, 0, sizeof(w));
    party_set(present, dead, 2);
    coop_lite_party_step(&w, present, dead, 1, 0u, NULL, NULL);
    dead[0] = true;
    acts = coop_lite_party_step(&w, present, dead, 1, 1000u, &fell, NULL);
    if (acts != COOP_PARTY_ACT_HOST_DOWN || fell != 0x1u) PARTY_FAIL("host down");
    for (t = 1000u; t < 900000u; t += 7000u) {
        if (coop_lite_party_step(&w, present, dead, 1, t, NULL, NULL) != 0) PARTY_FAIL("host down must wait");
    }
    dead[0] = false;
    if (coop_lite_party_step(&w, present, dead, 1, 900000u, NULL, &rose) != COOP_PARTY_ACT_HOST_UP || rose != 0x1u) {
        PARTY_FAIL("host up");
    }

    /* 3. Everyone dead -> countdown -> reload once after the grace. */
    memset(&w, 0, sizeof(w));
    party_set(present, dead, 3);
    coop_lite_party_step(&w, present, dead, 1, 0u, NULL, NULL);
    dead[1] = true;
    coop_lite_party_step(&w, present, dead, 1, 100u, NULL, NULL);
    dead[0] = true;
    acts = coop_lite_party_step(&w, present, dead, 1, 200u, NULL, NULL);
    if (acts != COOP_PARTY_ACT_HOST_DOWN) PARTY_FAIL("host down with client 2 alive");
    dead[2] = true;
    if (coop_lite_party_step(&w, present, dead, 1, 300u, NULL, NULL) != COOP_PARTY_ACT_WIPE_COUNTDOWN) PARTY_FAIL("wipe countdown");
    if (coop_lite_party_step(&w, present, dead, 1, 300u + COOP_LITE_WIPE_GRACE_MS - 1, NULL, NULL) != 0) PARTY_FAIL("grace");
    if (coop_lite_party_step(&w, present, dead, 1, 300u + COOP_LITE_WIPE_GRACE_MS, NULL, NULL) != COOP_PARTY_ACT_RELOAD) PARTY_FAIL("reload");
    if (coop_lite_party_step(&w, present, dead, 1, 400000u, NULL, NULL) != 0) PARTY_FAIL("reload only once");

    /* 3b. Someone gets up during the grace -> cancel. */
    memset(&w, 0, sizeof(w));
    party_set(present, dead, 2);
    dead[0] = dead[1] = true;
    acts = coop_lite_party_step(&w, present, dead, 1, 50u, NULL, NULL);
    if (acts != (COOP_PARTY_ACT_HOST_DOWN | COOP_PARTY_ACT_WIPE_COUNTDOWN)) PARTY_FAIL("wipe at once");
    dead[1] = false;
    if (coop_lite_party_step(&w, present, dead, 1, 5000u, NULL, NULL) != COOP_PARTY_ACT_WIPE_CANCEL) PARTY_FAIL("cancel");
    if (coop_lite_party_step(&w, present, dead, 1, 60000u, NULL, NULL) != 0) PARTY_FAIL("no reload after cancel");

    /* 4. Host down and the location is left -> reload at once. */
    memset(&w, 0, sizeof(w));
    party_set(present, dead, 2);
    dead[0] = true;
    coop_lite_party_step(&w, present, dead, 5, 10u, NULL, NULL);
    if (coop_lite_party_step(&w, present, dead, 6, 20u, NULL, NULL) != COOP_PARTY_ACT_RELOAD) PARTY_FAIL("left location");

    /* 5. Host alone dies -> wipe; host not in the world -> nothing. */
    memset(&w, 0, sizeof(w));
    party_set(present, dead, 1);
    dead[0] = true;
    if (coop_lite_party_step(&w, present, dead, 1, 10u, NULL, NULL) != (COOP_PARTY_ACT_HOST_DOWN | COOP_PARTY_ACT_WIPE_COUNTDOWN)) {
        PARTY_FAIL("solo host wipe");
    }
    memset(&w, 0, sizeof(w));
    party_set(present, dead, 0);
    if (coop_lite_party_step(&w, present, dead, 1, 10u, NULL, NULL) != 0) PARTY_FAIL("no host");

    /* Packet. */
    if (!coop_lite_packet_allowed(PACKET_COOP_PARTY_STATE, false, 0)
        || coop_lite_packet_allowed(PACKET_COOP_PARTY_STATE, true, 1)
        || coop_lite_coop_packet_min_size(PACKET_COOP_PARTY_STATE) != sizeof(PacketCoopPartyState)
        || PACKET_COOP_PARTY_STATE >= PACKET_COOP_TYPE_LIMIT) {
        PARTY_FAIL("PARTY_STATE packet rules");
    }
    printf("PT10 party death state machine: OK\n");
    return 0;
}

/* P1-2: item blob request / reply validation. */
static int test_obj_blob(void)
{
    static PacketCoopObjBlob blob;
    PacketCoopObjReq req;
    const int hdr = (int)offsetof(PacketCoopObjBlob, data);
    int i;

    if (coop_lite_packet_allowed(PACKET_COOP_OBJ_BLOB, true, 1)
        || !coop_lite_packet_allowed(PACKET_COOP_OBJ_REQ, true, 1)
        || coop_lite_packet_allowed(PACKET_COOP_OBJ_REQ, false, 0)
        || !coop_lite_packet_allowed(PACKET_COOP_OBJ_BLOB, false, 0)) {
        fprintf(stderr, "obj blob: packet roles wrong\n");
        return 1;
    }
    if (coop_lite_coop_packet_min_size(PACKET_COOP_OBJ_REQ) != 8
        || coop_lite_coop_packet_min_size(PACKET_COOP_OBJ_BLOB) != 0x40) {
        fprintf(stderr, "obj blob: min sizes wrong\n");
        return 1;
    }

    memset(&req, 0, sizeof(req));
    req.type = PACKET_COOP_OBJ_REQ;
    req.count = 2;
    if (!coop_lite_obj_req_valid(&req, 8 + 48)
        || coop_lite_obj_req_valid(&req, 8 + 47)
        || coop_lite_obj_req_valid(&req, 7)) {
        fprintf(stderr, "obj req: size checks wrong\n");
        return 1;
    }
    req.count = 0;
    if (coop_lite_obj_req_valid(&req, (int)sizeof(req))) {
        fprintf(stderr, "obj req: empty accepted\n");
        return 1;
    }
    req.count = COOP_OBJ_REQ_MAX + 1;
    if (coop_lite_obj_req_valid(&req, (int)sizeof(req))) {
        fprintf(stderr, "obj req: count over max accepted\n");
        return 1;
    }

    memset(&blob, 0, sizeof(blob));
    blob.type = PACKET_COOP_OBJ_BLOB;
    for (i = 0; i < 24; i++) {
        blob.oid[i] = (uint8_t)(0x40 + i);
    }
    blob.size = 200;
    memcpy(blob.data + 4 + 24, blob.oid, 24);
    if (!coop_lite_obj_blob_valid(&blob, hdr + 200)) {
        fprintf(stderr, "obj blob: good blob refused\n");
        return 1;
    }
    if (coop_lite_obj_blob_valid(&blob, hdr + 199)) {
        fprintf(stderr, "obj blob: truncated blob accepted\n");
        return 1;
    }
    blob.data[4 + 24] ^= 1;
    if (coop_lite_obj_blob_valid(&blob, hdr + 200)) {
        fprintf(stderr, "obj blob: blob of another object accepted\n");
        return 1;
    }
    blob.data[4 + 24] ^= 1;
    /* PT77ae: a pushed ground drop carries its location in owner_oid. */
    blob.flags = COOP_OBJ_BLOB_F_GROUND;
    coop_lite_obj_blob_ground_loc_put(&blob, 0x0000123400005678LL);
    if (!coop_lite_obj_blob_valid(&blob, hdr + 200)
        || coop_lite_obj_blob_ground_loc_get(&blob) != 0x0000123400005678LL
        || blob.owner_oid[8] != 0 || blob.owner_oid[23] != 0
        || TIG_NET_PROTOCOL < 49 || COOP_DROP_PUSH_RADIUS < COOP_WORLD_RADIUS) {
        fprintf(stderr, "obj blob: ground push wrong\n");
        return 1;
    }
    blob.flags = 0;
    memset(blob.owner_oid, 0, sizeof(blob.owner_oid));
    blob.size = COOP_OBJ_BLOB_MAX + 1;
    if (coop_lite_obj_blob_valid(&blob, (int)sizeof(blob))) {
        fprintf(stderr, "obj blob: oversize accepted\n");
        return 1;
    }
    blob.size = 10;
    if (coop_lite_obj_blob_valid(&blob, hdr + 10)) {
        fprintf(stderr, "obj blob: tiny blob accepted\n");
        return 1;
    }
    blob.size = -5;
    if (coop_lite_obj_blob_valid(&blob, hdr)) {
        fprintf(stderr, "obj blob: negative size accepted\n");
        return 1;
    }
    blob.size = 0;
    blob.flags = COOP_OBJ_BLOB_F_GONE;
    if (!coop_lite_obj_blob_valid(&blob, hdr)) {
        fprintf(stderr, "obj blob: gone marker refused\n");
        return 1;
    }
    blob.size = 200;
    if (coop_lite_obj_blob_valid(&blob, hdr + 200)) {
        fprintf(stderr, "obj blob: gone marker with data accepted\n");
        return 1;
    }
    blob.flags = 0;
    blob.type = PACKET_COOP_INVEN_SYNC;
    if (coop_lite_obj_blob_valid(&blob, hdr + 200)) {
        fprintf(stderr, "obj blob: wrong type accepted\n");
        return 1;
    }
    return 0;
}

/* Parked PCs and rejoin tokens. */
static int test_char_rx(void)
{
    static PacketCoopCharChunk c;
    CoopCharRx rx;
    int stats[8] = { 8, 8, 8, 8, 8, 8, 8, 8 };
    int hdr = (int)offsetof(PacketCoopCharChunk, data);
    int i;

    memset(&rx, 0, sizeof(rx));
    memset(&c, 0, sizeof(c));
    c.type = PACKET_COOP_CHAR_BUNDLE;
    c.total = 1500;
    c.offset = 0;
    c.len = COOP_CHAR_CHUNK;
    for (i = 0; i < COOP_CHAR_CHUNK; i++) {
        c.data[i] = (uint8_t)i;
    }
    if (!coop_char_rx_accept(&rx, &c, hdr + c.len) || rx.complete || rx.got != COOP_CHAR_CHUNK) {
        fprintf(stderr, "char rx: first chunk\n");
        return 1;
    }
    /* Out of order / duplicate: refused, transfer dropped. */
    if (coop_char_rx_accept(&rx, &c, hdr + c.len - 0) == false) {
        /* offset 0 restarts: accepted */
        fprintf(stderr, "char rx: restart refused\n");
        return 1;
    }
    c.offset = COOP_CHAR_CHUNK;
    c.len = 1500 - COOP_CHAR_CHUNK;
    if (coop_char_rx_accept(&rx, &c, hdr + c.len - 1)) {
        fprintf(stderr, "char rx: short packet accepted\n");
        return 1;
    }
    if (rx.data != NULL) {
        fprintf(stderr, "char rx: refused chunk kept the transfer\n");
        return 1;
    }
    c.offset = 0;
    c.len = COOP_CHAR_CHUNK;
    coop_char_rx_accept(&rx, &c, hdr + c.len);
    c.offset = COOP_CHAR_CHUNK;
    c.len = 1500 - COOP_CHAR_CHUNK;
    if (!coop_char_rx_accept(&rx, &c, hdr + c.len) || !rx.complete || rx.data[1023] != (uint8_t)1023) {
        fprintf(stderr, "char rx: completion\n");
        return 1;
    }
    /* Past the end, oversize totals, skipped offsets. */
    if (coop_char_rx_accept(&rx, &c, hdr + c.len)) {
        fprintf(stderr, "char rx: chunk after completion accepted\n");
        return 1;
    }
    c.offset = 0;
    c.total = COOP_CHAR_WIRE_MAX + 1;
    c.len = 16;
    if (coop_char_rx_accept(&rx, &c, hdr + 16)) {
        fprintf(stderr, "char rx: oversize total\n");
        return 1;
    }
    c.total = 100;
    c.offset = 90;
    c.len = 16;
    if (coop_char_rx_accept(&rx, &c, hdr + 16)) {
        fprintf(stderr, "char rx: chunk past total\n");
        return 1;
    }
    c.offset = 0;
    c.len = 16;
    coop_char_rx_accept(&rx, &c, hdr + 16);
    c.offset = 32;
    if (coop_char_rx_accept(&rx, &c, hdr + 16)) {
        fprintf(stderr, "char rx: gap accepted\n");
        return 1;
    }
    coop_char_rx_free(&rx);

    if (!coop_lite_char_plausible(1, 0, stats, 8, 400, 3)
        || !coop_lite_char_plausible(50, 5000000, stats, 8, 0, 0)) {
        fprintf(stderr, "char plausible: normal characters refused\n");
        return 1;
    }
    /* pt443u F-pcid */
    if (!coop_lite_pc_race_gender_ok(0, 0) || !coop_lite_pc_race_gender_ok(7, 1)
        || coop_lite_pc_race_gender_ok(8, 0) || coop_lite_pc_race_gender_ok(11, 0)
        || coop_lite_pc_race_gender_ok(-1, 0) || coop_lite_pc_race_gender_ok(0, 2)
        || coop_lite_pc_race_gender_ok(0, -1)
        || !coop_lite_effect_id_ok(0) || !coop_lite_effect_id_ok(399)
        || coop_lite_effect_id_ok(400) || coop_lite_effect_id_ok(0xFFFFFFFFu)
        || coop_lite_commit_copies_stat(27) || coop_lite_commit_copies_stat(26)
        || !coop_lite_commit_copies_stat(0) || !coop_lite_commit_copies_stat(17)) {
        fprintf(stderr, "pc race/gender/effect bounds\n");
        return 1;
    }
    {
        unsigned int st[25];
        int k;

        for (k = 0; k < 25; k++) {
            st[k] = k < 16 ? 5u : (k == 16 ? 0xFFFFFFFFu : 7u);
        }
        if (!coop_lite_spell_tech_ok(st, 25) || coop_lite_spell_tech_ok(st, 24)) {
            fprintf(stderr, "spell tech: max build refused\n");
            return 1;
        }
        st[16] = 15u;
        if (!coop_lite_spell_tech_ok(st, 25)) {
            fprintf(stderr, "spell tech: mastery 15 refused\n");
            return 1;
        }
        st[16] = 16u;
        if (coop_lite_spell_tech_ok(st, 25)) {
            fprintf(stderr, "spell tech: mastery 16 accepted\n");
            return 1;
        }
        st[16] = 0xFFFFFFFFu;
        st[3] = 6u;
        if (coop_lite_spell_tech_ok(st, 25)) {
            fprintf(stderr, "spell tech: college level 6 accepted\n");
            return 1;
        }
        st[3] = 0u;
        st[20] = 200u;
        if (coop_lite_spell_tech_ok(st, 25)) {
            fprintf(stderr, "spell tech: degree 200 accepted\n");
            return 1;
        }
    }
    stats[3] = 99;
    if (coop_lite_char_plausible(1, 0, stats, 8, 400, 3)) {
        fprintf(stderr, "char plausible: stat 99\n");
        return 1;
    }
    stats[3] = 8;
    if (coop_lite_char_plausible(0, 0, stats, 8, 0, 0)
        || coop_lite_char_plausible(500, 0, stats, 8, 0, 0)
        || coop_lite_char_plausible(52, 0, stats, 8, 0, 0)
        || coop_lite_char_plausible(127, 0, stats, 8, 0, 0)
        || coop_lite_char_plausible(10, 2147483647, stats, 8, 0, 0)
        || coop_lite_char_plausible(1, -1, stats, 8, 0, 0)
        || coop_lite_char_plausible(1, 0, stats, 8, 2000000, 0)
        || coop_lite_char_plausible(1, 0, stats, 8, 0, COOP_CHAR_MAX_ITEMS + 1)) {
        fprintf(stderr, "char plausible: limits\n");
        return 1;
    }
    return 0;
}

static int test_parked_save(void)
{
    static uint8_t buf[COOP_PARKED_SAVE_MAX];
    unsigned char oid_a[24];
    unsigned char oid_b[24];
    unsigned char extra_oid[1][24];
    unsigned char out[24];
    uint64_t extra_hash[1] = { 0x2222 };
    int size;

    memset(oid_a, 0xA1, sizeof(oid_a));
    memset(oid_b, 0xB2, sizeof(oid_b));
    memcpy(extra_oid[0], oid_b, 24);
    coop_lite_parked_reset();
    coop_lite_parked_put(0x1111, oid_a);
    size = coop_lite_parked_serialize(buf, (int)sizeof(buf), extra_hash,
        (const unsigned char(*)[24])extra_oid, 1);
    if (size != 8 + 2 * COOP_PARKED_SAVE_ENTRY || coop_lite_parked_count() != 1) {
        fprintf(stderr, "parked save: size %d / live table changed\n", size);
        return 1;
    }
    if (coop_lite_parked_serialize(buf, 16, NULL, NULL, 0) != -1) {
        fprintf(stderr, "parked save: small buffer accepted\n");
        return 1;
    }
    coop_lite_parked_reset();
    if (!coop_lite_parked_deserialize(buf, size) || coop_lite_parked_count() != 2
        || !coop_lite_parked_has_oid(oid_b)
        || !coop_lite_parked_take(0x2222, out) || memcmp(out, oid_b, 24) != 0
        || !coop_lite_parked_take(0x1111, out) || memcmp(out, oid_a, 24) != 0) {
        fprintf(stderr, "parked save: round trip\n");
        return 1;
    }
    /* Malformed: wrong length, wrong magic, too many entries. */
    if (coop_lite_parked_deserialize(buf, size - 1) || coop_lite_parked_count() != 0) {
        fprintf(stderr, "parked save: short block accepted\n");
        return 1;
    }
    buf[0] ^= 1;
    if (coop_lite_parked_deserialize(buf, size)) {
        fprintf(stderr, "parked save: bad magic accepted\n");
        return 1;
    }
    buf[0] ^= 1;
    {
        uint32_t big = COOP_PARKED_MAX + 1;

        memcpy(buf + 4, &big, 4);
        if (coop_lite_parked_deserialize(buf, 8 + (int)big * COOP_PARKED_SAVE_ENTRY)) {
            fprintf(stderr, "parked save: oversize count accepted\n");
            return 1;
        }
    }
    coop_lite_parked_reset();
    return 0;
}

static int test_parked(void)
{
    unsigned char zero[16] = { 0 };
    unsigned char a[16];
    unsigned char b[16];
    unsigned char oid1[24];
    unsigned char oid2[24];
    unsigned char out[24];
    uint64_t ha;
    uint64_t hb;
    int i;

    for (i = 0; i < 16; i++) {
        a[i] = (unsigned char)(i + 1);
        b[i] = (unsigned char)(i + 1);
    }
    b[15] ^= 0x80;
    memset(oid1, 0x11, sizeof(oid1));
    memset(oid2, 0x22, sizeof(oid2));
    ha = coop_lite_token_hash(a);
    hb = coop_lite_token_hash(b);
    if (coop_lite_token_hash(zero) != 0 || ha == 0 || hb == 0 || ha == hb
        || ha != coop_lite_token_hash(a)) {
        fprintf(stderr, "parked: token hash wrong\n");
        return 1;
    }
    coop_lite_parked_reset();
    if (coop_lite_parked_put(0, oid1) || coop_lite_parked_take(0, out)) {
        fprintf(stderr, "parked: no-token entry accepted\n");
        return 1;
    }
    if (!coop_lite_parked_put(ha, oid1) || !coop_lite_parked_put(hb, oid2)
        || coop_lite_parked_count() != 2) {
        fprintf(stderr, "parked: put failed\n");
        return 1;
    }
    /* Same token again: replaces, does not duplicate. */
    if (!coop_lite_parked_put(ha, oid2) || coop_lite_parked_count() != 2) {
        fprintf(stderr, "parked: same token duplicated\n");
        return 1;
    }
    if (!coop_lite_parked_take(ha, out) || memcmp(out, oid2, 24) != 0
        || coop_lite_parked_take(ha, out) || coop_lite_parked_count() != 1) {
        fprintf(stderr, "parked: take wrong (must hand out once)\n");
        return 1;
    }
    if (!coop_lite_parked_take(hb, out) || memcmp(out, oid2, 24) != 0) {
        fprintf(stderr, "parked: other token lost\n");
        return 1;
    }
    for (i = 0; i < COOP_PARKED_MAX; i++) {
        a[0] = (unsigned char)(0xA0 + i);
        if (!coop_lite_parked_put(coop_lite_token_hash(a), oid1)) {
            fprintf(stderr, "parked: table smaller than COOP_PARKED_MAX\n");
            return 1;
        }
    }
    a[0] = 0xFF;
    if (coop_lite_parked_put(coop_lite_token_hash(a), oid1)) {
        fprintf(stderr, "parked: overfull table accepted\n");
        return 1;
    }
    coop_lite_parked_reset();
    if (coop_lite_parked_count() != 0) {
        fprintf(stderr, "parked: reset failed\n");
        return 1;
    }
    return 0;
}

/* Remote-PC interpolation helpers. */
static int test_interp(void)
{
    CoopInterpRing ring;
    CoopInterpSample a = { 100, 0, 0, 7, 1000 };
    CoopInterpSample b = { 101, 0, 0, 8, 1050 };
    CoopInterpSample c = { 102, 4, 0, 9, 1100 };
    CoopInterpSample far = { 500, 0, 0, 9, 1150 };
    int ia = -1;
    int ib = -1;
    unsigned int num = 0;
    unsigned int den = 0;

    coop_interp_reset(&ring);
    if (coop_interp_pick(&ring, 5000, &ia, &ib, &num, &den) != 0) {
        fprintf(stderr, "interp: empty ring picked something\n");
        return 1;
    }
    if (coop_interp_push(&ring, &a, -1) || ring.n != 1) {
        fprintf(stderr, "interp: first sample must snap\n");
        return 1;
    }
    if (!coop_interp_push(&ring, &b, 1) || !coop_interp_push(&ring, &c, 1) || ring.n != 3) {
        fprintf(stderr, "interp: adjacent samples refused\n");
        return 1;
    }
    /* Same pose again (keyframe): ignored, time kept. */
    c.t_ms = 2000;
    if (!coop_interp_push(&ring, &c, 0) || ring.n != 3 || ring.s[2].t_ms != 1100) {
        fprintf(stderr, "interp: keyframe repeat changed the ring\n");
        return 1;
    }
    /* Protocol 64: a late (out-of-order) pose fills its gap, in time order;
       outside the held span or a duplicate time it is not taken. */
    {
        CoopInterpRing late = ring;
        CoopInterpSample m = b;

        m.t_ms = 1075;
        if (!coop_interp_insert(&late, &m) || late.n != 4 || late.s[2].t_ms != 1075 || late.s[3].t_ms != 1100) {
            fprintf(stderr, "interp: late pose not inserted in order\n");
            return 1;
        }
        if (coop_interp_insert(&late, &m)) {
            fprintf(stderr, "interp: duplicate time inserted\n");
            return 1;
        }
        m.t_ms = 990;
        if (coop_interp_insert(&late, &m) || late.n != 4) {
            fprintf(stderr, "interp: pose older than the ring inserted\n");
            return 1;
        }
        m.t_ms = 1200;
        if (coop_interp_insert(&late, &m) || late.n != 4) {
            fprintf(stderr, "interp: newer pose must go through push, not insert\n");
            return 1;
        }
    }
    /* Protocol 64: inserting into a FULL ring drops the oldest and keeps
       every other sample once, in time order. */
    {
        CoopInterpRing full;
        CoopInterpSample x = a;
        int q;
        bool ordered = true;

        coop_interp_reset(&full);
        for (q = 0; q < COOP_INTERP_RING; q++) {
            x.t_ms = 1000u + (unsigned int)q * 100u;
            x.offset_x = q;
            if (q == 0) {
                (void)coop_interp_push(&full, &x, -1);
            } else {
                (void)coop_interp_push(&full, &x, 1);
            }
        }
        if (full.n != COOP_INTERP_RING) {
            fprintf(stderr, "interp: full ring not filled (%d)\n", full.n);
            return 1;
        }
        x.t_ms = 1000u + (unsigned int)(COOP_INTERP_RING - 3) * 100u + 50u;
        x.offset_x = 99;
        if (!coop_interp_insert(&full, &x) || full.n != COOP_INTERP_RING) {
            fprintf(stderr, "interp: insert into full ring failed\n");
            return 1;
        }
        for (q = 1; q < full.n; q++) {
            if (full.s[q].t_ms <= full.s[q - 1].t_ms) {
                ordered = false;
            }
        }
        if (!ordered || full.s[0].t_ms != 1100u || full.s[COOP_INTERP_RING - 1].t_ms != 1000u + (unsigned int)(COOP_INTERP_RING - 1) * 100u
            || full.s[COOP_INTERP_RING - 3].offset_x != 99) {
            fprintf(stderr, "interp: insert into full ring corrupted it (first %u, last %u)\n",
                full.s[0].t_ms, full.s[full.n - 1].t_ms);
            return 1;
        }
    }
    /* PT32: motion resumes after a long stand: the stale ring is dropped. */
    {
        CoopInterpRing stale = ring;
        CoopInterpSample d = c;

        d.offset_x += 4;
        d.t_ms = 5000;
        if (coop_interp_push(&stale, &d, 1) || stale.n != 1 || stale.s[0].t_ms != 5000) {
            fprintf(stderr, "interp: stale ring not reset on resumed motion\n");
            return 1;
        }
        d.t_ms = ring.s[2].t_ms + 40;
        stale = ring;
        if (!coop_interp_push(&stale, &d, 1) || stale.n != 4) {
            fprintf(stderr, "interp: fresh step wrongly reset the ring\n");
            return 1;
        }
    }
    if (coop_interp_pick(&ring, 900, &ia, &ib, &num, &den) != 1 || ia != 0) {
        fprintf(stderr, "interp: before oldest must hold it\n");
        return 1;
    }
    if (coop_interp_pick(&ring, 1025, &ia, &ib, &num, &den) != 2 || ia != 0 || ib != 1
        || num != 25 || den != 50) {
        fprintf(stderr, "interp: mid a-b wrong\n");
        return 1;
    }
    if (coop_interp_pick(&ring, 1075, &ia, &ib, &num, &den) != 2 || ia != 1 || ib != 2) {
        fprintf(stderr, "interp: mid b-c wrong\n");
        return 1;
    }
    if (coop_interp_pick(&ring, 1500, &ia, &ib, &num, &den) != 1 || ia != 2) {
        fprintf(stderr, "interp: past newest must show it\n");
        return 1;
    }
    /* Wrap of the ms clock. */
    {
        CoopInterpRing w;
        CoopInterpSample p = { 1, 0, 0, 1, 0xFFFFFFF0u };
        CoopInterpSample q = { 2, 0, 0, 1, 0x00000010u };

        coop_interp_reset(&w);
        coop_interp_push(&w, &p, -1);
        coop_interp_push(&w, &q, 1);
        if (coop_interp_pick(&w, 0, &ia, &ib, &num, &den) != 2 || num != 16 || den != 32) {
            fprintf(stderr, "interp: clock wrap wrong\n");
            return 1;
        }
    }
    /* Jump: snap and restart. */
    if (coop_interp_push(&ring, &far, 40) || ring.n != 1 || ring.s[0].loc != 500) {
        fprintf(stderr, "interp: jump did not snap\n");
        return 1;
    }
    /* Offsets: tile b is 40 px right of a; halfway = 20 px from a, -20 from b. */
    if (coop_interp_offset(0, 0, 40, 1, 2, false) != 20
        || coop_interp_offset(0, 0, 40, 1, 2, true) != -20
        || coop_interp_offset(0, 0, 40, 0, 4, false) != 0
        || coop_interp_offset(0, 0, 40, 4, 4, true) != 0
        || coop_interp_offset(5, -5, 40, 9, 4, true) != -5 /* clamped to b */
        || coop_interp_offset(3, 3, 0, 1, 0, false) != 3) {
        fprintf(stderr, "interp: offset math wrong\n");
        return 1;
    }
    return 0;
}

static int test_world_state(void)
{
    static PacketCoopWorldState pkt;
    static CoopOidSet set;
    uint8_t oid[24];
    int i;

    if (!coop_lite_packet_allowed(PACKET_COOP_WORLD_REQ, true, 1)
        || coop_lite_packet_allowed(PACKET_COOP_WORLD_REQ, false, 0)
        || !coop_lite_packet_allowed(PACKET_COOP_WORLD_STATE, false, 0)
        || coop_lite_packet_allowed(PACKET_COOP_WORLD_STATE, true, 1)
        || coop_lite_coop_packet_min_size(PACKET_COOP_WORLD_REQ) != 8
        || coop_lite_coop_packet_min_size(PACKET_COOP_WORLD_STATE) != 16) {
        fprintf(stderr, "world: packet role/size\n");
        return 1;
    }
    memset(&pkt, 0, sizeof(pkt));
    pkt.type = PACKET_COOP_WORLD_STATE;
    pkt.count = 2;
    pkt.entries[0].kind = COOP_WORLD_PORTAL;
    pkt.entries[1].kind = COOP_WORLD_GROUND_ITEM;
    if (!coop_lite_world_state_valid(&pkt, coop_lite_world_state_size(2))
        || coop_lite_world_state_size(2) != 16 + 128) {
        fprintf(stderr, "world: good chunk refused\n");
        return 1;
    }
    if (coop_lite_world_state_valid(&pkt, coop_lite_world_state_size(2) - 1)
        || coop_lite_world_state_valid(&pkt, coop_lite_world_state_size(3))
        || coop_lite_world_state_valid(&pkt, 8)
        || coop_lite_world_state_valid(NULL, 16)) {
        fprintf(stderr, "world: size mismatch accepted\n");
        return 1;
    }
    /* PT42: floor traps */
    pkt.entries[1].kind = COOP_WORLD_TRAP;
    if (!coop_lite_world_state_valid(&pkt, coop_lite_world_state_size(2))) {
        fprintf(stderr, "world: trap entry refused\n");
        return 1;
    }
    pkt.entries[1].kind = COOP_WORLD_SCENERY; /* PT60b */
    if (!coop_lite_world_state_valid(&pkt, coop_lite_world_state_size(2))) {
        fprintf(stderr, "world: scenery entry refused\n");
        return 1;
    }
    pkt.entries[1].kind = COOP_WORLD_KIND_MAX + 1;
    if (coop_lite_world_state_valid(&pkt, coop_lite_world_state_size(2))) {
        fprintf(stderr, "world: kind past max accepted\n");
        return 1;
    }
    if (coop_lite_world_trap_flags_merge(COOP_WORLD_OF_DONTDRAW, COOP_WORLD_OF_TRAP_SPOTTED)
            != COOP_WORLD_OF_TRAP_SPOTTED
        || coop_lite_world_trap_flags_merge(COOP_WORLD_OF_TRAP_SPOTTED, COOP_WORLD_OF_DONTDRAW)
            != COOP_WORLD_OF_TRAP_SPOTTED /* own spot kept */
        || coop_lite_world_trap_flags_merge(COOP_WORLD_OF_DONTDRAW | 0x4u, 0u) != (COOP_WORLD_OF_DONTDRAW | 0x4u)
        || (COOP_WORLD_TRAP_OF_MASK & 0x02000100u) != 0x02000100u) {
        fprintf(stderr, "world: trap flag merge wrong\n");
        return 1;
    }
    {
        int64_t have[2] = { 11, 12 };
        if (coop_lite_teammate_accept(0, 5, have, 0, 8) || coop_lite_teammate_accept(5, 5, have, 0, 8)
            || coop_lite_teammate_accept(12, 5, have, 2, 8) || coop_lite_teammate_accept(13, 5, have, 2, 2)
            || !coop_lite_teammate_accept(13, 5, have, 2, 8)) {
            fprintf(stderr, "party: teammate accept wrong\n");
            return 1;
        }
    }
    pkt.entries[1].kind = 9;
    if (coop_lite_world_state_valid(&pkt, coop_lite_world_state_size(2))) {
        fprintf(stderr, "world: bad kind accepted\n");
        return 1;
    }
    pkt.entries[1].kind = 0;
    if (coop_lite_world_state_valid(&pkt, coop_lite_world_state_size(2))) {
        fprintf(stderr, "world: kind 0 accepted\n");
        return 1;
    }
    pkt.count = COOP_WORLD_CHUNK + 1;
    if (coop_lite_world_state_valid(&pkt, coop_lite_world_state_size(COOP_WORLD_CHUNK + 1))) {
        fprintf(stderr, "world: over-long chunk accepted\n");
        return 1;
    }
    pkt.count = -1;
    if (coop_lite_world_state_valid(&pkt, 16)) {
        fprintf(stderr, "world: negative count accepted\n");
        return 1;
    }
    pkt.count = 0;
    pkt.type = PACKET_COOP_INVEN_SYNC;
    if (coop_lite_world_state_valid(&pkt, 16)) {
        fprintf(stderr, "world: wrong type accepted\n");
        return 1;
    }

    /* Request timing: new map waits 0.5 s settled (PT77ad), same map every 30 s. */
    if (coop_lite_world_req_due(5, 6, 1000, 0, 1499)
        || !coop_lite_world_req_due(5, 6, 1000, 0, 1500)
        || !coop_lite_world_req_due(-1, 6, 0xFFFFFF00u, 0, 1300)
        || coop_lite_world_req_due(6, 6, 0, 1000, 30999)
        || !coop_lite_world_req_due(6, 6, 0, 1000, 31000)) {
        fprintf(stderr, "world: request timing wrong\n");
        return 1;
    }
    /* PT77ad: a sector change asks again, at most every 3 s. */
    if (coop_lite_world_req_sector_due(7, 7, 0, 99999)
        || coop_lite_world_req_sector_due(7, 8, 1000, 3999)
        || !coop_lite_world_req_sector_due(7, 8, 1000, 4000)
        || COOP_WORLD_CONTENTS_RADIUS > COOP_WORLD_RADIUS || COOP_WORLD_FULL_PAGE_MS < 50u) {
        fprintf(stderr, "world: PT77ad sector request wrong\n");
        return 1;
    }

    /* Seen set: dedupe, membership, overflow disables pruning. */
    coop_oid_set_reset(&set);
    memset(oid, 0, sizeof(oid));
    oid[0] = 7;
    coop_oid_set_add(&set, oid);
    coop_oid_set_add(&set, oid);
    if (set.count != 1 || !coop_oid_set_has(&set, oid)) {
        fprintf(stderr, "world: seen set dedupe\n");
        return 1;
    }
    oid[23] = 1;
    if (coop_oid_set_has(&set, oid)) {
        fprintf(stderr, "world: seen set false hit\n");
        return 1;
    }
    for (i = 0; i < COOP_OID_SET_MAX + 5; i++) {
        memcpy(oid, &i, sizeof(i));
        oid[20] = 0xAA;
        coop_oid_set_add(&set, oid);
    }
    if (!set.overflow || set.count != COOP_OID_SET_MAX) {
        fprintf(stderr, "world: seen set overflow\n");
        return 1;
    }
    coop_oid_set_reset(&set);
    if (set.overflow || set.count != 0) {
        fprintf(stderr, "world: seen set reset\n");
        return 1;
    }
    printf("world state: validator, timing, seen set OK\n");
    return 0;
}

/* Argon review: pickup queue (P0-2), item state (P1-3), blob walk (P1-4). */
static int test_review_fixes(void)
{
    CoopPickupQueue q;
    uint8_t oid[24];
    uint8_t out[COOP_PICKUP_QUEUE_MAX][24];
    unsigned int keys_a[3] = { 11, 22, 33 };
    unsigned int keys_b[3] = { 11, 33, 22 };
    uint8_t buf[256];
    uint8_t kinds[8];
    int elem[8];
    int at;
    int v;
    int i;

    /* P0-2: several pickups queue, dedupe, map-tagged, bounded. */
    coop_pickup_queue_reset(&q);
    for (i = 0; i < COOP_PICKUP_QUEUE_MAX; i++) {
        memset(oid, 0, sizeof(oid));
        oid[0] = (uint8_t)(i + 1);
        if (!coop_pickup_queue_push(&q, oid, i < 5 ? 0x10002 : 0x10003)) {
            fprintf(stderr, "pickup: push %d refused\n", i);
            return 1;
        }
    }
    memset(oid, 0, sizeof(oid));
    oid[0] = 1;
    if (!coop_pickup_queue_push(&q, oid, 0x10002) || q.count != COOP_PICKUP_QUEUE_MAX) {
        fprintf(stderr, "pickup: duplicate not merged\n");
        return 1;
    }
    oid[0] = 99;
    if (coop_pickup_queue_push(&q, oid, 0x10002)) {
        fprintf(stderr, "pickup: overflow accepted\n");
        return 1;
    }
    if (coop_pickup_queue_take(&q, 0x10002, out, COOP_PICKUP_QUEUE_MAX) != 5 || out[4][0] != 5
        || q.count != 0 || coop_pickup_queue_take(&q, 0x10002, out, COOP_PICKUP_QUEUE_MAX) != 0) {
        fprintf(stderr, "pickup: take by map key wrong\n");
        return 1;
    }

    /* P1-3: key ring hash is order sensitive, empty = 0, sizes fit. */
    if (coop_lite_keyring_hash(keys_a, 0) != 0
        || coop_lite_keyring_hash(keys_a, 3) == 0
        || coop_lite_keyring_hash(keys_a, 3) == coop_lite_keyring_hash(keys_b, 3)
        || coop_lite_keyring_hash(keys_a, 3) != coop_lite_keyring_hash(keys_a, 3)
        || coop_lite_keyring_hash(keys_a, 2) == coop_lite_keyring_hash(keys_a, 3)) {
        fprintf(stderr, "item state: keyring hash\n");
        return 1;
    }
    if (sizeof(PacketCoopInvenEntry) != 0x38
        || coop_lite_inven_sync_size(COOP_INVEN_CHUNK_ENTRIES) > 4096) {
        fprintf(stderr, "item state: entry/packet size\n");
        return 1;
    }

    /* P1-4: i32, i64 (present), string "ab", int array of 2 with bitset 0b11. */
    memset(buf, 0, sizeof(buf));
    at = 0;
    v = 7;
    memcpy(buf + at, &v, 4);
    at += 4;
    buf[at++] = 1;
    at += 8;
    buf[at++] = 1;
    v = 2;
    memcpy(buf + at, &v, 4);
    at += 4;
    memcpy(buf + at, "ab", 3);
    at += 3;
    buf[at++] = 1;
    v = 4;
    memcpy(buf + at, &v, 4);
    v = 2;
    memcpy(buf + at + 4, &v, 4);
    at += 12 + 8;
    v = 1;
    memcpy(buf + at, &v, 4);
    v = 3;
    memcpy(buf + at + 4, &v, 4);
    at += 8;
    kinds[0] = OBJ_MEM_K_I32;
    kinds[1] = OBJ_MEM_K_I64;
    kinds[2] = OBJ_MEM_K_STRING;
    kinds[3] = OBJ_MEM_K_ARRAY;
    memset(elem, 0, sizeof(elem));
    elem[3] = 4;
    if (coop_lite_blob_walk(buf, at, kinds, elem, 4) != at) {
        fprintf(stderr, "blob walk: valid blob refused (%d)\n", coop_lite_blob_walk(buf, at, kinds, elem, 4));
        return 1;
    }
    for (i = 0; i < at; i++) {
        if (coop_lite_blob_walk(buf, i, kinds, elem, 4) != -1) {
            fprintf(stderr, "blob walk: truncated at %d accepted\n", i);
            return 1;
        }
    }
    /* Huge string length. */
    v = 0x7FFFFFF0;
    memcpy(buf + 4 + 9 + 1, &v, 4);
    if (coop_lite_blob_walk(buf, at, kinds, elem, 4) != -1) {
        fprintf(stderr, "blob walk: huge string accepted\n");
        return 1;
    }
    v = 2;
    memcpy(buf + 4 + 9 + 1, &v, 4);
    /* Unterminated string. */
    buf[4 + 9 + 1 + 4 + 2] = 'x';
    if (coop_lite_blob_walk(buf, at, kinds, elem, 4) != -1) {
        fprintf(stderr, "blob walk: unterminated string accepted\n");
        return 1;
    }
    buf[4 + 9 + 1 + 4 + 2] = 0;
    /* Wrong element size, then count overflow, then bitset > count. */
    elem[3] = 8;
    if (coop_lite_blob_walk(buf, at, kinds, elem, 4) != -1) {
        fprintf(stderr, "blob walk: element size mismatch accepted\n");
        return 1;
    }
    elem[3] = 4;
    {
        int sa_at = 4 + 9 + 1 + 4 + 3 + 1;

        v = 0x40000000;
        memcpy(buf + sa_at + 4, &v, 4);
        if (coop_lite_blob_walk(buf, at, kinds, elem, 4) != -1) {
            fprintf(stderr, "blob walk: huge array accepted\n");
            return 1;
        }
        v = 2;
        memcpy(buf + sa_at + 4, &v, 4);
        /* 2 elements but the bitset names 3 */
        v = 7;
        memcpy(buf + sa_at + 12 + 8 + 4, &v, 4);
        if (coop_lite_blob_walk(buf, at, kinds, elem, 4) != -1) {
            fprintf(stderr, "blob walk: bitset beyond count accepted\n");
            return 1;
        }
        v = 3;
        memcpy(buf + sa_at + 12 + 8 + 4, &v, 4);
        v = 0x7FFFFFFF;
        memcpy(buf + sa_at + 12 + 8, &v, 4);
        if (coop_lite_blob_walk(buf, at, kinds, elem, 4) != -1) {
            fprintf(stderr, "blob walk: huge bitset accepted\n");
            return 1;
        }
    }
    kinds[0] = 77;
    if (coop_lite_blob_walk(buf, at, kinds, elem, 4) != -1) {
        fprintf(stderr, "blob walk: unknown kind accepted\n");
        return 1;
    }
    printf("review fixes: pickup queue, keyring hash, blob walk OK\n");
    return 0;
}

/* PT53c: inventory batch handle helpers and ObjectID value equality. */
static int test_pt53c(void)
{
    /* Ring freed while also doomed (ring moved PC -> container in one batch). */
    int64_t rings[16];
    int num_rings = 0;
    int64_t doomed[4] = { 0x100, 0x200, 0x100, 0x300 };
    int64_t listed[3] = { 0x200, 0x500, 0x200 }; /* 0x200 listed by two owners */
    int i;

    for (i = 0; i < 3; i++) {
        if (!coop_lite_handle_list_contains(rings, num_rings, listed[i])) {
            rings[num_rings++] = listed[i];
        }
    }
    if (num_rings != 2) {
        fprintf(stderr, "PT53c: cross-owner duplicate ring queued twice (%d)\n", num_rings);
        return 1;
    }
    if (coop_lite_handle_list_clear(doomed, 4, 0x100) != 2 || doomed[0] != 0 || doomed[2] != 0
        || doomed[1] != 0x200 || doomed[3] != 0x300) {
        fprintf(stderr, "PT53c: freed ring left in the doomed list\n");
        return 1;
    }
    if (coop_lite_handle_list_clear(doomed, 4, 0x999) != 0 || coop_lite_handle_list_contains(rings, 0, 0x200)) {
        fprintf(stderr, "PT53c: handle list helpers wrong on misses\n");
        return 1;
    }

    /* Same OID (24-byte layout: int16 type at 0, payload at 8) with
       different padding / union tail bytes. */
    {
        uint8_t a[24];
        uint8_t b[24];
        int16_t type = 1; /* A */
        int v = 1234;

        memset(a, 0x00, sizeof(a));
        memset(b, 0xAB, sizeof(b));
        memcpy(a, &type, 2);
        memcpy(b, &type, 2);
        memcpy(a + 8, &v, 4);
        memcpy(b + 8, &v, 4);
        if (!coop_lite_oid_raw_equal(a, b)) {
            fprintf(stderr, "PT53c: type-A OIDs with dirty padding compared unequal\n");
            return 1;
        }
        b[8] ^= 1;
        if (coop_lite_oid_raw_equal(a, b)) {
            fprintf(stderr, "PT53c: different OIDs compared equal\n");
            return 1;
        }
        type = 3; /* P: 16 payload bytes */
        memset(a, 0x00, sizeof(a));
        memset(b, 0x55, sizeof(b));
        memcpy(a, &type, 2);
        memcpy(b, &type, 2);
        memset(a + 8, 7, 16);
        memset(b + 8, 7, 16);
        if (!coop_lite_oid_raw_equal(a, b)) {
            fprintf(stderr, "PT53c: type-P OIDs with dirty padding compared unequal\n");
            return 1;
        }
        type = 1;
        memcpy(b, &type, 2);
        if (coop_lite_oid_raw_equal(a, b)) {
            fprintf(stderr, "PT53c: OIDs of different types compared equal\n");
            return 1;
        }
    }
    printf("PT53c helpers OK\n");
    return 0;
}

int main(int argc, char** argv)
{
    tig_net_set_coop_enabled(false);
    if (!coop_lite_can_use_worldmap() || !coop_lite_can_advance_game_time()
        || !coop_lite_can_save_world()) {
        fprintf(stderr, "SP: gates should allow\n");
        return 1;
    }
    printf("SP: worldmap/time/save allowed OK\n");

    if (test_classify_and_offsets() != 0) {
        return 1;
    }
    if (test_mp_packet_roles() != 0) {
        return 1;
    }
    if (test_pc_pos_helpers() != 0) {
        return 1;
    }
    if (test_packet_hardening() != 0) {
        return 1;
    }
    if (test_char_bundle() != 0) {
        return 1;
    }
    if (test_pose_order() != 0) {
        return 1;
    }
    if (test_obj_blob() != 0) {
        return 1;
    }
    if (test_pt53c() != 0) {
        return 1;
    }
    if (test_review_fixes() != 0) {
        return 1;
    }
    if (test_parked() != 0) {
        return 1;
    }
    if (test_char_rx() != 0) {
        return 1;
    }
    if (test_parked_save() != 0) {
        return 1;
    }
    if (!coop_lite_packet_allowed(PACKET_COOP_CHAR_BUNDLE, true, 1)
        || coop_lite_packet_allowed(PACKET_COOP_CHAR_BUNDLE, false, 0)
        || coop_lite_coop_packet_min_size(PACKET_COOP_CHAR_BUNDLE) != 16) {
        fprintf(stderr, "char bundle packet role/size\n");
        return 1;
    }
    if (test_interp() != 0) {
        return 1;
    }
    if (test_world_state() != 0) {
        return 1;
    }
    /* PT76b */
    if (!coop_lite_cosmetic_swing_speed_scaled(true, false, true, true)
        || coop_lite_cosmetic_swing_speed_scaled(true, true, true, true)
        || coop_lite_cosmetic_swing_speed_scaled(false, false, true, true)
        || coop_lite_cosmetic_swing_speed_scaled(true, false, false, true)
        || coop_lite_cosmetic_swing_speed_scaled(true, false, true, false)) {
        fprintf(stderr, "PT76b swing speed policy wrong\n");
        return 1;
    }
    if (coop_lite_host_left_menu_due(false, 1, 99999)
        || coop_lite_host_left_menu_due(true, 1000, 3499)
        || !coop_lite_host_left_menu_due(true, 1000, 3500)
        || !coop_lite_host_left_menu_due(true, 0xFFFFF000u, 3000u)) {
        fprintf(stderr, "host-left menu timing wrong\n");
        return 1;
    }
    /* PT62 */
    if (!coop_lite_wait_host_enabled(NULL) || !coop_lite_wait_host_enabled("1")
        || coop_lite_wait_host_enabled("0") || !coop_lite_autoload_wanted("latest")
        || !coop_lite_autoload_wanted("1") || coop_lite_autoload_wanted(NULL)
        || coop_lite_autoload_wanted("") || coop_lite_autoload_wanted("0")) {
        fprintf(stderr, "PT62 wait-host / autoload switches wrong\n");
        return 1;
    }
    coop_lite_wait_host_set(true);
    if (!coop_lite_wait_host_active()) {
        return 1;
    }
    coop_lite_wait_host_set(false);

    if (argc >= 2 && strcmp(argv[1], "--client") == 0) {
        return run_client();
    }
    if (argc >= 2 && strcmp(argv[1], "--host") == 0) {
        return run_host();
    }

    {
        char self[512];
        pid_t child;
        int status;
        ssize_t n = readlink("/proc/self/exe", self, sizeof(self) - 1);
        if (n < 0) {
            return 1;
        }
        self[n] = '\0';
        child = fork();
        if (child == 0) {
            usleep(400000);
            execl(self, self, "--client", (char*)NULL);
            _exit(1);
        }
        if (run_host() != 0) {
            return 1;
        }
        waitpid(child, &status, 0);
        tig_net_reset_connection();
        if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
            fprintf(stderr, "client failed\n");
            return 1;
        }
        printf("PASS: coop_lite dialog/save/follow-offset policy\n");
        /* PT50: travel ready check + client spell-end packet */
    {
        PacketCoopPartyCtrl c = { PACKET_COOP_PARTY_CTRL, COOP_CTRL_TRAVEL_STATE, COOP_TRAVEL_READY, 0 };

        if (PACKET_COOP_PARTY_CTRL != 152 || TIG_NET_PROTOCOL < 33 || sizeof(PacketCoopPartyCtrl) != 16
            || coop_lite_coop_packet_min_size(PACKET_COOP_PARTY_CTRL) != (int)sizeof(PacketCoopPartyCtrl)
            || !coop_lite_party_ctrl_valid(&c, 16) || coop_lite_party_ctrl_valid(&c, 12)
            || !coop_lite_travel_slot_ready(COOP_TRAVEL_READY, 500)
            || !coop_lite_travel_slot_ready(COOP_TRAVEL_IDLE, 25)
            || coop_lite_travel_slot_ready(COOP_TRAVEL_IDLE, 26)
            || coop_lite_travel_slot_ready(COOP_TRAVEL_BUSY, 1)
            || coop_lite_travel_slot_ready(-1, 1)) {
            fprintf(stderr, "PT50 party ctrl / travel ready rules wrong\n");
            return 1;
        }
        c.op = 14; /* 12 is M8 COOP_CTRL_FOLLOW, 13 is M9 COOP_CTRL_LOCAL_FADE */
        if (coop_lite_party_ctrl_valid(&c, 16)) {
            fprintf(stderr, "PT50 bad op accepted\n");
            return 1;
        }
        printf("PT50 travel ready check OK\n");
    }
    /* PT51: full-map snapshot sector scope + UPnP status line */
    {
        int64_t list[3];
        int cnt = 0;
        char buf[256];

        /* PT66: player / companion / marked bodies are kept; others decay */
        if (!coop_lite_corpse_keep(true, false, false) || !coop_lite_corpse_keep(false, true, false)
            || !coop_lite_corpse_keep(false, false, true) || coop_lite_corpse_keep(false, false, false)) {
            fprintf(stderr, "PT66 corpse keep\n");
            return 1;
        }
        /* PT73: world-map marker packet */
        {
            PacketCoopWmapPos wp;

            memset(&wp, 0, sizeof(wp));
            wp.type = PACKET_COOP_WMAP_POS;
            wp.x = 1200;
            wp.y = 900;
            if (!coop_lite_wmap_pos_valid(&wp, (int)sizeof(wp)) || coop_lite_wmap_pos_valid(&wp, 8)
                || !coop_lite_wmap_pos_should_send(false, 0, 0, 0, 0, 1, 1)
                || coop_lite_wmap_pos_should_send(true, 1000, 1100, 1, 1, 2, 2)
                || !coop_lite_wmap_pos_should_send(true, 1000, 1150, 1, 1, 2, 2)
                || coop_lite_wmap_pos_should_send(true, 1000, 1900, 2, 2, 2, 2)
                || !coop_lite_wmap_pos_should_send(true, 1000, 2000, 2, 2, 2, 2)
                || TIG_NET_PROTOCOL < 43
                || coop_lite_coop_packet_min_size(PACKET_COOP_WMAP_POS) != (int)sizeof(PacketCoopWmapPos)
                || coop_lite_packet_allowed(PACKET_COOP_WMAP_POS, false, 0) != coop_lite_packet_allowed(PACKET_COOP_TRAP_FX, false, 0)
                || coop_lite_packet_allowed(PACKET_COOP_WMAP_POS, true, 1) != coop_lite_packet_allowed(PACKET_COOP_TRAP_FX, true, 1)) {
                fprintf(stderr, "PT73 wmap pos\n");
                return 1;
            }
            wp.x = -1;
            if (coop_lite_wmap_pos_valid(&wp, (int)sizeof(wp))) {
                fprintf(stderr, "PT73 wmap pos bounds\n");
                return 1;
            }
        }
        /* PT77: chat packet, sanitize, fade */
        {
            PacketCoopChat ch;
            char buf[64];
            char line[96];

            memset(&ch, 0, sizeof(ch));
            ch.type = PACKET_COOP_CHAT;
            ch.slot = 1;
            strcpy(ch.name, "Alice");
            strcpy(ch.text, "Hello");
            if (!coop_lite_chat_valid(&ch, (int)sizeof(ch)) || coop_lite_chat_valid(&ch, 8)
                || TIG_NET_PROTOCOL < 45 || PACKET_COOP_CHAT != 160
                || PACKET_COOP_TYPE_LIMIT <= PACKET_COOP_CHAT
                || coop_lite_coop_packet_min_size(PACKET_COOP_CHAT) != (int)sizeof(PacketCoopChat)
                || coop_lite_packet_allowed(PACKET_COOP_CHAT, true, 1) != true
                || coop_lite_packet_allowed(PACKET_COOP_CHAT, false, 0) != true
                || coop_lite_packet_allowed(PACKET_COOP_CHAT, false, 1)) {
                fprintf(stderr, "PT77 chat packet/role\n");
                return 1;
            }
            strcpy(buf, "  hi\tthere\r\n ");
            coop_lite_chat_sanitize(buf, sizeof(buf));
            if (strcmp(buf, "hi there") != 0) {
                fprintf(stderr, "PT77 sanitize got '%s'\n", buf);
                return 1;
            }
            /* UTF-8 Cyrillic must stay; raw 0x80 (CP1251) must stay. */
            strcpy(buf, "\xD0\x9F\xD1\x80\xD0\xB8\xD0\xB2\xD0\xB5\xD1\x82");
            coop_lite_chat_sanitize(buf, sizeof(buf));
            if (strcmp(buf, "\xD0\x9F\xD1\x80\xD0\xB8\xD0\xB2\xD0\xB5\xD1\x82") != 0) {
                fprintf(stderr, "sanitize cyrillic\n");
                return 1;
            }
            strcpy(buf, "\x80hi");
            coop_lite_chat_sanitize(buf, sizeof(buf));
            if (strcmp(buf, "\x80hi") != 0) {
                fprintf(stderr, "sanitize cp1251 high byte\n");
                return 1;
            }
            /* UTF-8 bidi U+202E and C1 U+009D become spaces and are trimmed. */
            strcpy(buf, "ab\xE2\x80\xAE""cd");
            coop_lite_chat_sanitize(buf, sizeof(buf));
            if (strcmp(buf, "ab cd") != 0) /* bidi U+202E stripped */ {
                fprintf(stderr, "sanitize bidi got '%s'\n", buf);
                return 1;
            }
            strcpy(buf, "x\xC2\x9Dy");
            coop_lite_chat_sanitize(buf, sizeof(buf));
            if (strcmp(buf, "x y") != 0) {
                fprintf(stderr, "sanitize C1 got '%s'\n", buf);
                return 1;
            }
            {
                unsigned char tok[16];
                const char* good = "0123456789abcdef0123456789abcdef";
                const char* gap = "0123456789abcdef 123456789abcdef0";

                if (!coop_lite_token_parse_hex(good, tok) || tok[0] != 0x01 || tok[15] != 0xef) {
                    fprintf(stderr, "token parse hex\n");
                    return 1;
                }
                if (coop_lite_token_parse_hex(gap, tok)) {
                    fprintf(stderr, "token parse whitespace\n");
                    return 1;
                }
                /* pt442u: a refused string leaves the token untouched. */
                memset(tok, 0x5A, sizeof(tok));
                if (coop_lite_token_parse_hex("0123", tok) || tok[0] != 0x5A || tok[1] != 0x5A) {
                    fprintf(stderr, "token parse partial write\n");
                    return 1;
                }
            }
            /* PT83: idle critters (no effects, no light) keyframe slower. */
            if (coop_lite_fx_keyframe_ms(0, false) != COOP_FX_KEYFRAME_IDLE_MS
                || coop_lite_fx_keyframe_ms(2, false) != COOP_FX_KEYFRAME_MS
                || coop_lite_fx_keyframe_ms(0, true) != COOP_FX_KEYFRAME_MS
                || COOP_FX_KEYFRAME_IDLE_MS <= COOP_FX_KEYFRAME_MS) {
                fprintf(stderr, "PT83 fx keyframe policy\n");
                return 1;
            }
            if (coop_lite_chat_prepare("   ", buf, sizeof(buf)) || !coop_lite_chat_prepare("yo", buf, sizeof(buf))) {
                fprintf(stderr, "PT77 prepare\n");
                return 1;
            }
            coop_lite_chat_format_line("Bob", "hi", line, sizeof(line));
            if (strcmp(line, "[Bob]: hi") != 0) {
                fprintf(stderr, "PT77 format '%s'\n", line);
                return 1;
            }
            if (!coop_lite_chat_log_visible(true, 0, 1000, COOP_CHAT_FADE_MS)
                || coop_lite_chat_log_visible(false, 0, 1000, COOP_CHAT_FADE_MS)
                || !coop_lite_chat_log_visible(false, 1000, 5000, COOP_CHAT_FADE_MS)
                || coop_lite_chat_log_visible(false, 1000, 1000 + COOP_CHAT_FADE_MS, COOP_CHAT_FADE_MS)
                || !coop_lite_chat_log_visible(false, 1000, 1000 + COOP_CHAT_FADE_MS - 1, COOP_CHAT_FADE_MS)) {
                fprintf(stderr, "PT77 fade timing\n");
                return 1;
            }
            ch.text[0] = '\x01';
            if (coop_lite_chat_valid(&ch, (int)sizeof(ch))) {
                fprintf(stderr, "PT77 control char accepted\n");
                return 1;
            }
            {
                int lx = -1, ly = -1;

                /* PT77d: 800x600 - above the bottom HUD (top at 441), left edge. */
                coop_lite_chat_log_origin(800, 600, 104, &lx, &ly);
                if (lx != 8 || ly != 600 - COOP_CHAT_HUD_H - 104 - 4 || ly + 104 > 441) {
                    fprintf(stderr, "PT77d log origin 800x600 %d,%d\n", lx, ly);
                    return 1;
                }
                /* high-res: follows the centred HUD, stays above it */
                coop_lite_chat_log_origin(1920, 1080, 104, &lx, &ly);
                if (lx != (1920 - 800) / 2 + 8 || ly + 104 > 1080 - COOP_CHAT_HUD_H) {
                    fprintf(stderr, "PT77d log origin 1920x1080 %d,%d\n", lx, ly);
                    return 1;
                }
                coop_lite_chat_log_origin(640, 100, 104, &lx, &ly);
                if (lx != 8 || ly != 0) {
                    fprintf(stderr, "PT77d log origin clamp %d,%d\n", lx, ly);
                    return 1;
                }
                /* PT77h: body drag packet validation */
                {
                    PacketCoopBodyDrag bd;
                    memset(&bd, 0, sizeof(bd));
                    bd.type = PACKET_COOP_BODY_DRAG;
                    bd.oid[0] = 1;
                    if (!coop_lite_body_drag_valid(&bd, sizeof(bd))
                        || coop_lite_body_drag_valid(&bd, sizeof(bd) - 1)
                        || coop_lite_body_drag_valid(NULL, sizeof(bd))) {
                        fprintf(stderr, "PT77h body drag valid\n");
                        return 1;
                    }
                    bd.oid[0] = 0;
                    if (coop_lite_body_drag_valid(&bd, sizeof(bd))) {
                        fprintf(stderr, "PT77h body drag empty oid\n");
                        return 1;
                    }
                }
                /* PT77g: trap devices may target doors, potions only critters */
                if (!coop_lite_use_item_target_ok(true, 1)
                    || !coop_lite_use_item_target_ok(true, 2)
                    || !coop_lite_use_item_target_ok(false, 16)
                    || !coop_lite_use_item_target_ok(true, 15)
                    || coop_lite_use_item_target_ok(false, 1)
                    || coop_lite_use_item_target_ok(true, 3)
                    || coop_lite_use_item_target_ok(true, 5)) {
                    fprintf(stderr, "PT77g use item target\n");
                    return 1;
                }
                /* PT77f: quit-to-menu leaves the session whenever connected */
                if (!coop_lite_client_leave_on_reset(true, false, false, true)
                    || !coop_lite_client_leave_on_reset(true, false, true, false)
                    || !coop_lite_client_leave_on_reset(true, false, false, false)
                    || coop_lite_client_leave_on_reset(true, true, true, true)
                    || coop_lite_client_leave_on_reset(false, false, true, true)) {
                    fprintf(stderr, "PT77f leave on reset\n");
                    return 1;
                }
                /* PT77e: plain text area right above the HUD strip */
                {
                    int ax, ay, aw, ah;
                    char fl[256];

                    coop_lite_chat_text_area(800, 600, 6, 16, &ax, &ay, &aw, &ah);
                    if (ax != 8 || ah != 96 || ay + ah > 600 - COOP_CHAT_HUD_H || ay + ah < 600 - COOP_CHAT_HUD_H - 8
                        || aw <= 0 || ax + aw > 800) {
                        fprintf(stderr, "PT77e area 800x600 %d,%d %dx%d\n", ax, ay, aw, ah);
                        return 1;
                    }
                    coop_lite_chat_text_area(1920, 1080, 6, 16, &ax, &ay, &aw, &ah);
                    if (ax != 568 || ay + ah > 1080 - COOP_CHAT_HUD_H || ay + ah < 1080 - COOP_CHAT_HUD_H - 8 || ax + aw > 1920) {
                        fprintf(stderr, "PT77e area 1920x1080 %d,%d %dx%d\n", ax, ay, aw, ah);
                        return 1;
                    }
                    coop_lite_chat_text_area(320, 50, 6, 16, &ax, &ay, &aw, &ah);
                    if (ay < 0 || ah > 50 || aw < 0) {
                        fprintf(stderr, "PT77e area clamp\n");
                        return 1;
                    }
                    coop_lite_chat_format_full("Denis", 9, 5, "Virgil", "hi", fl, sizeof(fl));
                    if (strcmp(fl, "(Denis) [09:05] Virgil: hi") != 0) {
                        fprintf(stderr, "PT77e format '%s'\n", fl);
                        return 1;
                    }
                    coop_lite_chat_format_full("", 23, 59, "Virgil", "x", fl, sizeof(fl));
                    if (strcmp(fl, "[23:59] Virgil: x") != 0) {
                        fprintf(stderr, "PT77e no nick '%s'\n", fl);
                        return 1;
                    }
                    coop_lite_chat_format_full("Denis", 7, 0, NULL, "x", fl, sizeof(fl));
                    if (strcmp(fl, "[07:00] Denis: x") != 0) {
                        fprintf(stderr, "PT77e no char '%s'\n", fl);
                        return 1;
                    }
                    coop_lite_chat_format_full(NULL, 99, -1, NULL, "x", fl, sizeof(fl));
                    if (strcmp(fl, "[00:00] Player: x") != 0) {
                        fprintf(stderr, "PT77e none '%s'\n", fl);
                        return 1;
                    }
                }
                /* PT77d: dialog key routing */
                if (coop_lite_dialog_chat_route(false, true, true, false, true) != 0
                    || coop_lite_dialog_chat_route(true, false, true, false, true) != 1
                    || coop_lite_dialog_chat_route(true, false, true, false, false) != 0
                    || coop_lite_dialog_chat_route(true, false, false, true, false) != 0
                    || coop_lite_dialog_chat_route(true, true, false, true, false) != 2
                    || coop_lite_dialog_chat_route(true, true, true, false, true) != 2) {
                    fprintf(stderr, "PT77d dialog chat route\n");
                    return 1;
                }
            }
            printf("PT77 chat OK\n");
        }
        /* PT72: no-local-PC sync is retried, bounded */
        if (coop_lite_sync_retry_allowed(0) || !coop_lite_sync_retry_allowed(1)
            || !coop_lite_sync_retry_allowed(40) || coop_lite_sync_retry_allowed(41)
            /* PT77ae: in-world restore asked from ~1 s on, every ~1 s */
            || coop_lite_sync_restore_due(1) || coop_lite_sync_restore_due(3)
            || !coop_lite_sync_restore_due(4) || coop_lite_sync_restore_due(5)
            || !coop_lite_sync_restore_due(8) || !coop_lite_sync_restore_due(40)
            || coop_lite_sync_restore_due(44)) {
            fprintf(stderr, "PT72 sync retry\n");
            return 1;
        }
        /* PT67: orphaned dialog window after the craft menu closed */
        if (!coop_lite_dialog_ui_orphaned(true, false, false) || !coop_lite_dialog_ui_orphaned(true, true, true)
            || coop_lite_dialog_ui_orphaned(true, true, false) || coop_lite_dialog_ui_orphaned(false, false, true)) {
            fprintf(stderr, "PT67 dialog orphan\n");
            return 1;
        }
        if (!coop_lite_sector_list_add(list, &cnt, 3, 10) || !coop_lite_sector_list_add(list, &cnt, 3, 10)
            || cnt != 1 || !coop_lite_sector_list_add(list, &cnt, 3, 11) || !coop_lite_sector_list_add(list, &cnt, 3, 12)
            || coop_lite_sector_list_add(list, &cnt, 3, 13) || !coop_lite_sector_list_has(list, cnt, 11)
            || coop_lite_sector_list_has(list, cnt, 13) || COOP_OID_SET_MAX < 4096
            || (COOP_WORLD_F_FULL & (COOP_WORLD_F_FIRST | COOP_WORLD_F_LAST)) != 0) {
            fprintf(stderr, "PT51 sector list wrong\n");
            return 1;
        }
        coop_upnp_format(COOP_UPNP_MAPPED, 7777, "1.2.3.4", NULL, buf, sizeof(buf));
        if (strstr(buf, "7777") == NULL || strstr(buf, "1.2.3.4") == NULL) {
            fprintf(stderr, "PT51 upnp status wrong: %s\n", buf);
            return 1;
        }
        coop_upnp_format(COOP_UPNP_FAILED, 7777, NULL, "no UPnP router found", buf, sizeof(buf));
        if (strstr(buf, "failed") == NULL || coop_upnp_state() != COOP_UPNP_OFF) {
            fprintf(stderr, "PT51 upnp fail status wrong: %s\n", buf);
            return 1;
        }
        printf("PT51 full snapshot scope + upnp status OK\n");
    }
    /* PT52: proactive BUSY/IDLE drives the no-panel path; stub resets are safe */
    {
        if (!coop_lite_travel_slot_ready(COOP_TRAVEL_IDLE, COOP_TRAVEL_RANGE)
            || coop_lite_travel_slot_ready(COOP_TRAVEL_BUSY, 1)
            || coop_lite_travel_slot_ready(COOP_TRAVEL_IDLE, COOP_TRAVEL_RANGE + 1)
            || !coop_lite_travel_slot_ready(COOP_TRAVEL_READY, 999)) {
            fprintf(stderr, "PT52 travel readiness wrong\n");
            return 1;
        }
        coop_lite_travel_reset();
        coop_lite_travel_session_reset();
        if (coop_lite_host_travel_gate(NULL)) {
            fprintf(stderr, "PT52 gate with no data must not hold\n");
            return 1;
        }
        printf("PT52 travel gate state OK\n");
    }
    /* PT77y: always keep the 3x3 around a PC (origin clips negatives). */
    {
        int64_t ids[9];
        int n;
        int i;
        int saw;

        n = coop_lite_keep_ids(LOCATION_MAKE(96, 96), ids, 9);
        if (n != 9) {
            fprintf(stderr, "PT77y keep mid-map: %d not 9\n", n);
            return 1;
        }
        saw = 0;
        for (i = 0; i < n; i++) {
            int x = (int)(ids[i] & 0x3FFFFFF);
            int y = (int)((ids[i] >> 26) & 0x3FFFFFF);
            if (x >= 0 && x <= 2 && y >= 0 && y <= 2) {
                saw++;
            }
        }
        if (saw != 9) {
            fprintf(stderr, "PT77y keep mid-map missing neighbours\n");
            return 1;
        }
        n = coop_lite_keep_ids(LOCATION_MAKE(10, 10), ids, 9);
        if (n != 4) {
            fprintf(stderr, "PT77y keep origin: %d not 4\n", n);
            return 1;
        }
        n = coop_lite_keep_ids(LOCATION_MAKE(96, 96), ids, 3);
        if (n != 3) {
            fprintf(stderr, "PT77y keep max cap\n");
            return 1;
        }
        printf("PT77y keep 3x3 OK\n");
    }
    {
        PacketCoopWorldState pkt;
        memset(&pkt, 0, sizeof(pkt));
        pkt.type = PACKET_COOP_WORLD_STATE;
        pkt.count = 1;
        pkt.entries[0].kind = COOP_WORLD_SECTOR_SCOPE;
        pkt.entries[0].loc = LOCATION_MAKE(0, 0);
        if (!coop_lite_world_state_valid(&pkt, coop_lite_world_state_size(1))) {
            fprintf(stderr, "PT77y SECTOR_SCOPE should be valid\n");
            return 1;
        }
        if (coop_lite_object_state_kind_ok(COOP_WORLD_SECTOR_SCOPE)) {
            fprintf(stderr, "PT77y SECTOR_SCOPE is not an object-state kind\n");
            return 1;
        }
        printf("PT77y sector scope kind OK\n");
    }
    {
        if (coop_lite_npc_pos_force(0x01, 0x01, true)
            || !coop_lite_npc_pos_force(0x01, 0x81, true)
            || !coop_lite_npc_pos_force(0x81, 0x81, false)
            || coop_lite_npc_pos_force(0x81, 0x81, true)) {
            fprintf(stderr, "PT77y npc_pos_force wrong\n");
            return 1;
        }
        printf("PT77y npc seen-by-slot force OK\n");
    }
    /* PT77z: compact critter-effects packet + signature. */
    {
        PacketCoopCritterEffects pkt;
        unsigned int effects[3] = { 1, 2, 3 };
        unsigned int causes[3] = { 4, 5, 6 };
        unsigned int sig;
        int sz;

        memset(&pkt, 0, sizeof(pkt));
        pkt.type = PACKET_COOP_CRITTER_EFFECTS;
        pkt.count = 3;
        memcpy(pkt.data, effects, sizeof(effects));
        memcpy(pkt.data + 3, causes, sizeof(causes));
        sz = coop_lite_critter_effects_size(3);
        if (sz <= (int)offsetof(PacketCoopCritterEffects, data) || !coop_lite_critter_effects_valid(&pkt, sz)) {
            fprintf(stderr, "PT77z effects valid packet rejected\n");
            return 1;
        }
        if (coop_lite_critter_effects_valid(&pkt, sz - 1)
            || coop_lite_critter_effects_valid(&pkt, sz + 1)
            || coop_lite_critter_effects_size(-1) != 0
            || coop_lite_critter_effects_size(COOP_CRITTER_EFFECTS_MAX + 1) != 0) {
            fprintf(stderr, "PT77z effects size checks failed\n");
            return 1;
        }
        pkt.count = COOP_CRITTER_EFFECTS_MAX + 1;
        if (coop_lite_critter_effects_valid(&pkt, coop_lite_critter_effects_size(3))) {
            fprintf(stderr, "PT77z oversize count accepted\n");
            return 1;
        }
        pkt.count = 3;
        pkt.data[1] = 400u; /* pt443u: past EFFECT_LIST_CAPACITY */
        if (coop_lite_critter_effects_valid(&pkt, sz)) {
            fprintf(stderr, "PT77z effect id 400 accepted\n");
            return 1;
        }
        pkt.data[1] = 2u;
        if (!coop_lite_critter_effects_valid(&pkt, sz)) {
            fprintf(stderr, "PT77z effects packet rejected after restore\n");
            return 1;
        }
        pkt.count = 3;
        pkt.type = PACKET_COOP_CHAT;
        if (coop_lite_critter_effects_valid(&pkt, sz)) {
            fprintf(stderr, "PT77z wrong type accepted\n");
            return 1;
        }
        sig = coop_lite_critter_effects_sig(3, effects, causes, 1, 2, 3);
        if (sig == 0
            || sig == coop_lite_critter_effects_sig(3, effects, causes, 1, 2, 4)
            || sig != coop_lite_critter_effects_sig(3, effects, causes, 1, 2, 3)) {
            fprintf(stderr, "PT77z effects sig unstable\n");
            return 1;
        }
        if (coop_lite_mp_packet_role(PACKET_COOP_CRITTER_EFFECTS) != COOP_MP_PKT_CLIENT_APPLY) {
            fprintf(stderr, "PT77z effects role wrong\n");
            return 1;
        }
        printf("PT77z critter effects packet OK\n");
    }
    /* PT77z: throw intent + projectile FX policy. */
    {
        PacketCoopThrowIntent th;
        PacketCoopProjectileFx fx;

        memset(&th, 0, sizeof(th));
        th.type = PACKET_COOP_THROW_INTENT;
        th.item_oid[0] = 1;
        th.target_loc = LOCATION_MAKE(10, 10);
        if (!coop_lite_throw_intent_valid(&th, (int)sizeof(th))) {
            fprintf(stderr, "PT77z throw intent valid packet rejected\n");
            return 1;
        }
        th.target_loc = 0;
        if (coop_lite_throw_intent_valid(&th, (int)sizeof(th))) {
            fprintf(stderr, "PT77z throw intent loc 0 accepted\n");
            return 1;
        }
        th.target_loc = LOCATION_MAKE(10, 10);
        memset(th.item_oid, 0, sizeof(th.item_oid));
        if (coop_lite_throw_intent_valid(&th, (int)sizeof(th))) {
            fprintf(stderr, "PT77z throw intent empty oid accepted\n");
            return 1;
        }
        if (!coop_lite_throw_in_range(5, 4)
            || !coop_lite_throw_in_range(7, 4)
            || coop_lite_throw_in_range(8, 4)
            || coop_lite_throw_in_range(-1, 10)
            || coop_lite_throw_in_range(1, 0)) {
            fprintf(stderr, "PT77z throw range slack wrong\n");
            return 1;
        }
        memset(&fx, 0, sizeof(fx));
        fx.type = PACKET_COOP_PROJECTILE_FX;
        fx.missile_art_id = 7;
        fx.src_loc = LOCATION_MAKE(1, 1);
        fx.dst_loc = LOCATION_MAKE(2, 2);
        if (!coop_lite_projectile_fx_valid(&fx, (int)sizeof(fx))
            || coop_lite_projectile_fx_valid(&fx, (int)sizeof(fx) - 1)) {
            fprintf(stderr, "PT77z projectile fx valid failed\n");
            return 1;
        }
        fx.dst_loc = 0;
        if (coop_lite_projectile_fx_valid(&fx, (int)sizeof(fx))) {
            fprintf(stderr, "PT77z projectile fx zero dest accepted\n");
            return 1;
        }
        if (coop_lite_mp_packet_role(PACKET_COOP_THROW_INTENT) != COOP_MP_PKT_HOST_RESOLVE
            || coop_lite_mp_packet_role(PACKET_COOP_PROJECTILE_FX) != COOP_MP_PKT_CLIENT_APPLY) {
            fprintf(stderr, "PT77z throw/fx roles wrong\n");
            return 1;
        }
        if (coop_lite_throw_allowed(true, false, true)) {
            fprintf(stderr, "PT77z client must still not throw locally\n");
            return 1;
        }
        printf("PT77z throw intent + projectile fx OK\n");
    }
    /* PT77aa: same-map host-reload wipe must not delete the carried PC's mobile.mdy. */
    {
        char side[260];
        char buf[260];
        const char* p;
        const char* wipe = "Save\\Current\\maps\\BMC";

        if (!coop_lite_carry_mdy_needs_side_file(wipe, wipe)
            || coop_lite_carry_mdy_needs_side_file(wipe, "Save\\Current\\maps\\Other")
            || coop_lite_carry_mdy_needs_side_file(wipe, "")
            || coop_lite_carry_mdy_needs_side_file(NULL, wipe)
            || coop_lite_carry_mdy_needs_side_file(wipe, NULL)
            || !coop_lite_carry_mdy_needs_side_file("save\\current\\maps\\bmc", wipe)) {
            fprintf(stderr, "PT77aa needs_side_file\n");
            return 1;
        }
        coop_lite_carry_mdy_side_path(side, sizeof(side));
        if (side[0] == '\0'
            || strstr(side, "maps\\BMC") != NULL
            || strstr(side, "maps/BMC") != NULL
            || strstr(side, "mobile.mdy") != NULL) {
            fprintf(stderr, "PT77aa side path inside wipe dir: %s\n", side);
            return 1;
        }
        coop_lite_test_set_map_wipe_path(NULL);
        p = coop_lite_teleport_mobile_mdy_path(wipe, buf, sizeof(buf));
        if (p == NULL || strstr(p, "mobile.mdy") == NULL || strstr(p, "BMC") == NULL) {
            fprintf(stderr, "PT77aa default mdy path %s\n", p ? p : "(null)");
            return 1;
        }
        coop_lite_test_set_map_wipe_path(wipe);
        p = coop_lite_teleport_mobile_mdy_path(wipe, buf, sizeof(buf));
        if (p == NULL || strcmp(p, side) != 0) {
            fprintf(stderr, "PT77aa pending wipe should use side file, got %s\n", p ? p : "(null)");
            coop_lite_test_set_map_wipe_path(NULL);
            return 1;
        }
        p = coop_lite_teleport_mobile_mdy_path("Save\\Current\\maps\\Other", buf, sizeof(buf));
        if (p == NULL || strstr(p, "Other") == NULL || strstr(p, "mobile.mdy") == NULL) {
            fprintf(stderr, "PT77aa other map should write its own mdy, got %s\n", p ? p : "(null)");
            coop_lite_test_set_map_wipe_path(NULL);
            return 1;
        }
        coop_lite_test_set_map_wipe_path(NULL);
        printf("PT77aa carry mdy around PT63 wipe OK\n");
    }
    return 0;
    }
}
