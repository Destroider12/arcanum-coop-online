#ifndef ARCANUM_GAME_COOP_MIDDLE_H_
#define ARCANUM_GAME_COOP_MIDDLE_H_

/*
 * Coop Middle M1 (protocol 53): gold split, loot feed, client rest request.
 * Coop Middle M2 (protocol 54): direct trade, status badges (+ the UI-only
 * Alt loot labels and F9 net HUD in ui/coop_middle_ui.c).
 * Coop Middle M3 (protocol 55): shared tactical pause, enemy damage / XP
 * scaling, no party friendly fire, map pings (PACKET_COOP_PING), /tp
 * /stuck /gather.
 * Coop Middle M4 (protocol 56): shared quest items, town map fog sync
 * (PACKET_COOP_TOWNMAP_FOG), parallel dialogs, shared followers.
 * Coop Middle M5 (protocol 57): interest management (sector keep window,
 * addressed NPC_POS, distance-filtered doors / effects on map 1), free world
 * map travel on map 1 (PACKET_COOP_OVERWORLD_TRAVEL), unified sleep.
 *
 * All Middle logic lives in coop_middle.c (and coop_rules.c). coop_lite.c and
 * the engine files only call the hooks below, so Coop Lite bugfixes merge in
 * without conflicts. Pure helpers are built into the headless tests; the
 * game side is compiled out under COOP_LITE_TEST_STUBS (no-op stubs).
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "game/coop_lite.h"
#include "game/coop_rules.h"

#ifdef __cplusplus
extern "C" {
#endif

/* PACKET_COOP_PARTY_CTRL ops added by Middle (Lite uses 1..4). */
#define COOP_CTRL_REST_ASK 5 /* client -> host: a = COOP_REST_MODE_* */
#define COOP_CTRL_REST_REFUSE 6 /* host -> client: a = COOP_REST_REFUSE_* */
/* M2: client -> host: a = own COOP_STATUS_INVEN | _DIALOG bits;
   host -> clients: a = all slots, 4 bits each (coop_middle_status_pack). */
#define COOP_CTRL_SLOT_STATUS 7
/* M3: client -> host: a = 1 pause / 0 resume, b = 0;
   host -> all: a = state, b = paused_by_slot (0..7). */
#define COOP_CTRL_PAUSE 8
#define COOP_PAUSE_RATE_MS 2000u /* per slot, client asks and host accepts */

#define COOP_STATUS_INVEN 0x1 /* inventory / loot / trade window open */
#define COOP_STATUS_DIALOG 0x2 /* in a dialog */
#define COOP_STATUS_POISON 0x4 /* STAT_POISON_LEVEL > 0 (host) */
#define COOP_STATUS_COMBAT 0x8 /* combat mode on (host) */
#define COOP_STATUS_CLIENT_MASK (COOP_STATUS_INVEN | COOP_STATUS_DIALOG)
#define COOP_STATUS_SEND_MS 5000u /* resend even without a change */
#define COOP_STATUS_POLL_MS 250u

#define COOP_REST_MODE_NIGHT 1 /* until morning / 8 hours (bed) */
#define COOP_REST_MODE_HEALED 2 /* until healed (rest button) */

#define COOP_REST_REFUSE_HOST 0 /* host pressed N */
#define COOP_REST_REFUSE_COMBAT 1
#define COOP_REST_REFUSE_BUSY 2 /* another Y / N prompt or rest request */
#define COOP_REST_REFUSE_RULE_OFF 3
#define COOP_REST_REFUSE_CANCELLED 4 /* map change, asker died */
#define COOP_REST_REFUSE_CANT_REST 5 /* sleep window refused (town, unconscious) */
#define COOP_REST_REFUSE_TIMEOUT 6
#define COOP_REST_REFUSE_MAX 6

#define COOP_REST_ASK_INTERVAL_MS 5000u
#define COOP_REST_PROMPT_TIMEOUT_MS 60000u

/* PacketCoopChat.reserved for host system lines (clients compose the text
   in their own language). Clients' chat never carries it: the host relay
   rebuilds every client line with reserved = 0. */
#define COOP_MID_CHAT_SYS_MAGIC 0x4D490000 /* 'MI' << 16 */
#define COOP_MID_CHAT_LOOT 1 /* name = player, text = item */
#define COOP_MID_CHAT_GOLD 2 /* name = player, text = "total each" */
#define COOP_MID_CHAT_MORE 3 /* name = "", text = count of collapsed lines */
#define COOP_MID_CHAT_TRADE 4 /* M2: name = giver, text = "receiver|item" */
#define COOP_MID_CHAT_TRADE_GOLD 5 /* M2: name = giver, text = "receiver|amount" */
#define COOP_MID_CHAT_REGROUP 6 /* M3: name = player, text = "0" (/tp, /stuck) or "1" (/gather) */
#define COOP_MID_CHAT_CMD_REFUSE 7 /* M3: name = "", text = "reason seconds" (COOP_TP_REFUSE_*) */
#define COOP_MID_CHAT_PAUSE_DROP 8 /* M3: name = the pauser who left, text = "-" */
#define COOP_MID_CHAT_QUEST 9 /* M4: name = owner, text = item */
#define COOP_MID_CHAT_SUBINST 10 /* M6: name = player, text = "1|map" entered / "0|map" left a solo instance */
#define COOP_MID_CHAT_COLLAPSE 11 /* M7: name = player, text = "-" (fell unconscious from fatigue) */
#define COOP_MID_CHAT_AUTOSAVE 12 /* M7: name = "", text = "N" (AutoSave N written) */
#define COOP_MID_CHAT_INFO 13 /* M8: name unused, text shown as-is (/who, /rules, /help) */
#define COOP_MID_CHAT_PM_FROM 14 /* M9: name = sender, text = body; only the target sees it */
#define COOP_MID_CHAT_PM_TO 15 /* M9: name = target, text = body; only the sender sees it */
#define COOP_MID_CHAT_KIND_MAX 15

/* M3 chat commands (pure parse; the host runs them, never relayed). */
#define COOP_CMD_NONE 0
#define COOP_CMD_TP 1 /* /tp: a client to the host */
#define COOP_CMD_STUCK 2 /* /stuck: the same */
#define COOP_CMD_GATHER 3 /* /gather or /tp all: the host pulls everyone */
#define COOP_CMD_TP_NAME 4 /* /tp <Name>: prefix match on the same map (M8) */
#define COOP_CMD_WHO 5
#define COOP_CMD_RULES 6
#define COOP_CMD_HELP 7
#define COOP_CMD_WHISPER 8 /* /w or /pm <Name> <text> */
#define COOP_CMD_COOLDOWN_MS 30000u /* per slot */
#define COOP_TP_ENEMY_RANGE 20 /* tiles: a hostile NPC focused on you blocks /tp */

#define COOP_TP_REFUSE_DEAD 1
#define COOP_TP_REFUSE_MAP 2
#define COOP_TP_REFUSE_COMBAT 3
#define COOP_TP_REFUSE_TARGETED 4
#define COOP_TP_REFUSE_COOLDOWN 5 /* + seconds left */
#define COOP_TP_REFUSE_HOST_ONLY 6 /* /gather from a client */
#define COOP_TP_REFUSE_NOBODY 7 /* /gather: nobody could be moved */
#define COOP_TP_REFUSE_SELF 8 /* bare /tp from the host */
#define COOP_TP_REFUSE_BUSY 9 /* in a solo instance */
#define COOP_TP_REFUSE_NOT_FOUND 10 /* /tp or /w <Name> matched nobody */
#define COOP_TP_REFUSE_AMBIGUOUS 11 /* /w <Name> matched more than one player */
#define COOP_TP_REFUSE_MAX 11

/* M3 pings: a marked tile, shown to everyone on the same map. */
#define PACKET_COOP_PING 168
typedef struct PacketCoopPing {
    /* 0000 */ int type; /* PACKET_COOP_PING */
    /* 0004 */ int slot; /* the host stamps the sender's slot */
    /* 0008 */ int map; /* map_current_map() */
    /* 000C */ int kind; /* COOP_PING_KIND_* */
    /* 0010 */ int64_t loc; /* target tile */
} PacketCoopPing;
_Static_assert(sizeof(PacketCoopPing) == 0x18, "PacketCoopPing size");
_Static_assert(offsetof(PacketCoopPing, loc) == 0x10, "PacketCoopPing.loc");

#define COOP_PING_KIND_LOOK 0 /* blue-gold: look here */
#define COOP_PING_KIND_DANGER 1 /* red: enemy / trap */
#define COOP_PING_KIND_MAX 1
#define COOP_PING_RATE_MS 1000u /* per slot */
#define COOP_PING_LIFE_MS 4500u
#define COOP_PING_MAX 16 /* ring buffer */
#define COOP_PING_SOUND_RANGE 40 /* tiles from the local PC */

/* M2 direct trade: a free give between two players, in the pickpocket
   (STEAL) inventory window. COOP_BARTER_OPEN_TRADE extends Lite's
   PacketCoopBarter kinds (0..4); COOP_TARGET_TRADE its target kinds (0..2). */
#define COOP_BARTER_OPEN_TRADE 5
#define COOP_TARGET_TRADE 3
#define COOP_TRADE_RANGE 6 /* tiles */

#define COOP_LOOT_FEED_COST 250 /* equipment at or above this is worth a line */
#define COOP_LOOT_FEED_PER_SEC 5
#define COOP_GOLD_FEED_MIN 10

/* Item types / flags the pure filter needs, mirrored from obj.h and
   obj_flags.h (checked by _Static_assert in coop_middle.c's game part) so
   the headless tests need no engine headers. */
#define COOP_MID_T_WEAPON 5
#define COOP_MID_T_AMMO 6
#define COOP_MID_T_ARMOR 7
#define COOP_MID_T_GOLD 8
#define COOP_MID_T_FOOD 9
#define COOP_MID_T_SCROLL 10
#define COOP_MID_T_KEY 11
#define COOP_MID_T_KEY_RING 12
#define COOP_MID_T_WRITTEN 13
#define COOP_MID_T_GENERIC 14
#define COOP_MID_T_NPC 16
#define COOP_MID_OIF_WONT_SELL 0x00000002
#define COOP_MID_OIF_UBER 0x00040000

/* ---- pure ---- */

/* Splits amount + *carry_inout among living_count players: *each_out per
   player, returns the remainder that goes to the picker (nothing is ever
   lost: each * n + remainder == amount + carry). *carry_inout is consumed
   (0 after the call); living_count < 1 counts as 1. Overflow saturates. */
int coop_middle_split_gold(int amount, int living_count, int* carry_inout, int* each_out);

/* Worth a [Loot] line: keys, scrolls, written notes / schematics, quest or
   unique items, or anything (but gold and ammo) costing COOP_LOOT_FEED_COST+. */
bool coop_middle_loot_feed_worthy(int obj_type, int item_flags, int base_cost, bool is_quest_or_key);

typedef struct CoopFeedLimiter {
    unsigned int window_ms; /* start of the current 1 s window */
    int count; /* lines in this window */
    int suppressed; /* collapsed lines since the window filled */
    bool started;
} CoopFeedLimiter;

void coop_middle_feed_reset(CoopFeedLimiter* l);
/* True when one more line may go out now (<= COOP_LOOT_FEED_PER_SEC per s). */
bool coop_middle_feed_admit(CoopFeedLimiter* l, unsigned int now_ms);
/* After the window: how many lines were collapsed (then 0). */
int coop_middle_feed_take_suppressed(CoopFeedLimiter* l, unsigned int now_ms);

/* "[Loot] Name picked up: Item" / "[Лут] Name подобрал: Item", etc. */
void coop_middle_feed_format(int kind, const char* who, const char* what, bool ru, char* out, size_t sz);
const char* coop_middle_rest_refuse_text(int reason, bool ru);

/* REST_ASK / REST_REFUSE operands (direction is checked by the handler). */
bool coop_middle_party_ctrl_valid(const PacketCoopPartyCtrl* pkt);
bool coop_middle_rest_ask_allowed(bool have_last, unsigned int last_ms, unsigned int now_ms);

/* M2 trade partner: the rule is on, the partner is the PC of another
   active slot, both alive, within COOP_TRADE_RANGE tiles (dist < 0 =
   different map / unknown). */
bool coop_middle_trade_partner_ok(bool rule_on, int self_slot, int partner_slot, bool partner_is_pc,
    bool partner_active, bool self_dead, bool partner_dead, int dist);
/* M2: a Packet81 inside a TRADE session: giving from your own pack
   (flags 0x01, optionally with COOP_XFER_PLANT) is allowed, taking from the
   teammate never. Other kinds: false (Lite decides those). */
bool coop_middle_trade_transfer_ok(int kind, unsigned int flags, bool from_target);

/* M2 status badges: 4 bits per slot, slot 0 in the low nibble. */
uint32_t coop_middle_status_pack(const uint8_t bits[8]);
uint8_t coop_middle_status_get(uint32_t packed, int slot);
/* The portrait badge: false = none. Priority X dead, Z unconscious,
   P poisoned, D dialog, I inventory, C combat. tag gets 2 chars. */
bool coop_middle_status_badge(bool dead, bool unconscious, uint8_t bits, char* tag, uint8_t* r, uint8_t* g,
    uint8_t* b);
/* M6: the same with M (in a solo instance) between Z and P. */
bool coop_middle_status_badge_ex(bool dead, bool unconscious, bool solo_instance, uint8_t bits, char* tag, uint8_t* r,
    uint8_t* g, uint8_t* b);

/* M2 Alt loot labels (screen rects, priority order: index 0 first). */
#define COOP_LABELS_MAX 32
#define COOP_LABELS_RANGE 22 /* tiles around the PC */
typedef struct CoopLabelRect {
    int x;
    int y;
    int w;
    int h;
    bool hidden; /* out: no room left above */
} CoopLabelRect;

/* Moves each label up past the higher-priority labels it overlaps (a
   1 px gap), keeps it inside [min_y, max_y); a label that runs out of room
   above min_y is hidden. Returns the visible count. */
int coop_middle_labels_deoverlap(CoopLabelRect* rects, int count, int min_y, int max_y);

/* M3: damage to a non-party enemy when enemies have pct% HP: (raw * 100 +
   *rem) / pct, the remainder carried in *frac_rem_inout (may be NULL);
   at least 1 when raw > 0, 0 when raw <= 0. pct < 100 counts as 100. */
int coop_middle_scale_enemy_damage(int raw_dmg, int enemy_hp_pct, int* frac_rem_inout);
/* M3: raw * pct / 100 (64-bit, clamped to INT_MAX), never below raw for
   pct >= 100; raw <= 0 stays as is. */
int coop_middle_scale_xp(int raw_xp, int pct);
/* M3: "/tp", "/stuck", "/gather", "/tp all" (case-insensitive, spaces
   trimmed) -> COOP_CMD_*; anything else (plain text, "/unknown") -> NONE. */
int coop_middle_parse_cmd(const char* text);
/* M8: also fills name_out for /tp <Name> (original spelling, trimmed). */
int coop_middle_parse_cmd_ex(const char* text, char* name_out, size_t name_cap);
/* M9: also fills msg_out for /w and /pm (original text after the name). */
int coop_middle_parse_cmd_msg(const char* text, char* name_out, size_t name_cap, char* msg_out, size_t msg_cap);
/* Case-insensitive prefix among ok[i] names. -1 = none or ambiguous, else index. */
int coop_middle_name_prefix_slot(const char* prefix, const char* const* names, const bool* ok, int n);
/* M3: once per interval: true (and *last_ms = now) when nothing was
   admitted yet or interval_ms passed. */
bool coop_middle_rate_admit(bool* have_last, unsigned int* last_ms, unsigned int now_ms, unsigned int interval_ms);
/* M3: whole seconds left of a cooldown (rounded up, 0 = ready). */
int coop_middle_cooldown_left_s(bool have_last, unsigned int last_ms, unsigned int now_ms, unsigned int interval_ms);
/* M3: PACKET_COOP_PING wire check: exact size, type, kind, slot 0..7. */
bool coop_middle_ping_valid(const PacketCoopPing* pkt, int size);

/* ---- M4 ---- */

/* Shared quest items: radius around the asker, in tiles. */
#define COOP_SHARED_QUEST_RADIUS 30
#define COOP_QITEM_MATCH_NAME 0 /* OBJ_F_NAME (dialog "in"/"ni", script "has item named") */
#define COOP_QITEM_MATCH_PROTO 1 /* prototype number */
/* M4: may the asker's quest check look into this ally's pack? Host only,
   rule on, another live, connected, living slot on the same map within
   COOP_SHARED_QUEST_RADIUS (dist < 0 = unknown = no). */
bool coop_middle_quest_pocket_eligible(bool rule_on, bool is_host, int asker_slot, int ally_slot, bool ally_active,
    bool ally_dead, bool same_map, int dist);
/* M4: preference of an item at inventory location loc in an ally's pack:
   0 = backpack (loc < 1000), 1 = worn (1000..1008), -1 = not usable. */
int coop_middle_quest_item_rank(int inventory_location);

/* M4 town map fog: the town map's known-tile bit array (townmap.c kstate,
   saved as Save/Current/<name>.tmf), in chunks. */
#define PACKET_COOP_TOWNMAP_FOG 169
#define COOP_TOWNMAP_FOG_CHUNK 1024
#define COOP_TOWNMAP_FOG_F_REPLACE 0x1 /* host -> client snapshot: overwrite, not OR */
#define COOP_TOWNMAP_FOG_MAX_BYTES 65536 /* sanity cap on offset + len */
#define COOP_TOWNMAP_FOG_TICK_MS 1500u
typedef struct PacketCoopTownmapFog {
    /* 0000 */ int type;
    /* 0004 */ int townmap_id;
    /* 0008 */ uint32_t offset;
    /* 000C */ uint16_t len; /* <= COOP_TOWNMAP_FOG_CHUNK */
    /* 000E */ uint16_t flags;
    /* 0010 */ uint8_t data[COOP_TOWNMAP_FOG_CHUNK];
} PacketCoopTownmapFog;
_Static_assert(offsetof(PacketCoopTownmapFog, townmap_id) == 0x04, "PacketCoopTownmapFog.townmap_id");
_Static_assert(offsetof(PacketCoopTownmapFog, offset) == 0x08, "PacketCoopTownmapFog.offset");
_Static_assert(offsetof(PacketCoopTownmapFog, len) == 0x0C, "PacketCoopTownmapFog.len");
_Static_assert(offsetof(PacketCoopTownmapFog, flags) == 0x0E, "PacketCoopTownmapFog.flags");
_Static_assert(offsetof(PacketCoopTownmapFog, data) == 0x10, "PacketCoopTownmapFog.data");
_Static_assert(sizeof(PacketCoopTownmapFog) == 0x10 + COOP_TOWNMAP_FOG_CHUNK, "PacketCoopTownmapFog size");
#define COOP_TOWNMAP_FOG_HDR ((int)offsetof(PacketCoopTownmapFog, data))
/* Wire check: header + len bytes (size may be the full struct), type,
   townmap_id > 0, len 1..CHUNK, known flags, offset + len within the cap. */
bool coop_middle_townmap_fog_valid(const PacketCoopTownmapFog* pkt, int size);
/* dst |= src (or dst = src with replace); returns the bits newly set in
   dst (replace: bits set now that were clear before). */
int coop_middle_fog_merge(uint8_t* dst, const uint8_t* src, size_t len, bool replace);
/* FNV-1a 32 over len bytes (fog change signature). */
uint32_t coop_middle_fnv1a(const uint8_t* data, size_t len);

/* M4 parallel dialogs: which session (= owner slot) a viewer gets.
   active[s]: slot s's session is open (0 = the host's own dialog).
   Own session first, then the attached one (watch), then the host's, then
   the most recent client session; -1 = nothing to show. */
int coop_middle_dialog_route(int viewer_slot, const bool active[8], int watch_slot, int recent_slot);

/* M4 shared followers: may `slot` manage / barter with a follower?
   The leader always may; with the rule, any party player within range. */
#define COOP_SHARED_FOLLOWER_RANGE 6
bool coop_middle_follower_access_ok(bool rule_on, bool is_leader, bool leader_in_party, bool alive, int dist);

/* ---- M5 ---- */

/* Interest management. The co-op sector cache is 128 (engine cap). Remote
   slots keep the 3x3 around their PC (PT77y) while there are <= 4 of them or
   >= 36 cache slots would stay free; otherwise the adaptive window: the PC's
   sector plus the neighbours within COOP_KEEP_MARGIN tiles (1..4 sectors). */
#define COOP_SECTOR_CACHE_COOP 128
#define COOP_KEEP_FULL_MAX_REMOTE 4
#define COOP_KEEP_FREE_MIN 36
#define COOP_KEEP_MARGIN 32
/* 0 = full 3x3, else the margin in tiles of the adaptive window. */
int coop_middle_keep_sector_margin(int active_remote_slots, int free_cache_slots);
/* Sector ids to keep around loc (margin 0 = 3x3), skipping negative ids. */
int coop_middle_keep_ids(int64_t loc, int margin, int64_t* ids, int max);
/* Square (Chebyshev) tile distance test used by every M5 range check. */
bool coop_middle_loc_within(int64_t a, int64_t b, int radius);
#define COOP_IM_NPC_RADIUS 44 /* NPC_POS goes to slots whose PC is this close */
#define COOP_IM_DOOR_RADIUS 96 /* DOOR_STATE (doors, scenery, walls) on map 1 */
#define COOP_IM_FX_RADIUS 56 /* TRAP_FX, PROJECTILE_FX, 106 sounds, 77 eye candy on map 1 */
/* Radius for a host packet type (0 = everyone). Only map 1 filters; the
   NPC_POS radius applies on every map. */
int coop_middle_interest_radius(int packet_type, bool start_map);

/* Free world map (COOP_RULE_FREE_OVERWORLD, map 1 only). */
#define PACKET_COOP_OVERWORLD_TRAVEL 170
#define COOP_OWT_START 1 /* client -> host: start a trip to loc (world_x = waypoints sent before it;
                                 with F_TELEPORT: an instant Teleport spell hop, world_x = spell) */
#define COOP_OWT_CANCEL 2 /* client -> host: stop now, land where the marker is */
#define COOP_OWT_PROGRESS 3 /* host -> all: a slot's marker on the world map */
#define COOP_OWT_ARRIVED 4 /* host -> all: landed at loc (flags: encounter) */
#define COOP_OWT_REFUSED 5 /* host -> client: world_x = COOP_OWT_REFUSE_* */
#define COOP_OWT_SELECT 6 /* host -> client: your Teleport spell: pick a place (world_x = spell) */
#define COOP_OWT_WAYPOINT 7 /* client -> host: route waypoint world_x of world_y (before START) */
#define COOP_OWT_F_MOVING 0x1
#define COOP_OWT_F_ENCOUNTER 0x2
#define COOP_OWT_F_TELEPORT 0x4 /* START only */
#define COOP_OWT_F_MASK 0x7
#define COOP_OWT_ROUTE_MAX 30 /* vanilla WmapRoute.waypoints[30] */
#define COOP_OWT_PATH_MAX 5000 /* vanilla byte_64E828[5000] rotations */
#define COOP_OWT_SPELL_MAX 512
#define COOP_OWT_REFUSE_RULE 1
#define COOP_OWT_REFUSE_MAP 2
#define COOP_OWT_REFUSE_DEAD 3
#define COOP_OWT_REFUSE_COMBAT 4
#define COOP_OWT_REFUSE_DEST 5
#define COOP_OWT_REFUSE_BUSY 6 /* a party map change / sleep is running */
#define COOP_OWT_REFUSE_BLOCKED 7 /* no world map path (sea, mountains): vanilla message 601 */
#define COOP_OWT_REFUSE_MAX 7
#define COOP_OWT_STEP_MS 62u /* vanilla: one sector per world map step */
#define COOP_OWT_PROGRESS_MS 150u
#define COOP_OWT_MARKERS_MS 1000u
#define COOP_OWT_MARKER_LIFE_MS 3500u
#define COOP_OWT_ENCOUNTER_MARK_MS 15000u
#define COOP_OWT_ENEMY_RANGE 15
#define COOP_OWT_ENC_MIN_STEPS 5 /* vanilla: a roll every 300..700 game minutes = 5..11 sectors */
#define COOP_OWT_ENC_MAX_STEPS 11

typedef struct PacketCoopOverworldTravel {
    /* 0000 */ int type; /* PACKET_COOP_OVERWORLD_TRAVEL */
    /* 0004 */ int op; /* COOP_OWT_* */
    /* 0008 */ int slot;
    /* 000C */ int flags; /* COOP_OWT_F_* */
    /* 0010 */ int64_t loc; /* target / landing tile on map 1 */
    /* 0018 */ int world_x; /* sector x (tile x / 64) */
    /* 001C */ int world_y;
} PacketCoopOverworldTravel;

_Static_assert(sizeof(PacketCoopOverworldTravel) == 0x20, "PacketCoopOverworldTravel size");
_Static_assert(offsetof(PacketCoopOverworldTravel, loc) == 0x10, "PacketCoopOverworldTravel.loc");
_Static_assert(offsetof(PacketCoopOverworldTravel, world_x) == 0x18, "PacketCoopOverworldTravel.world_x");

/* from_host: the packet came from the host (PROGRESS / ARRIVED / REFUSED),
   else from a client (START / CANCEL). */
bool coop_middle_overworld_pkt_valid(const PacketCoopOverworldTravel* pkt, int size, bool from_host);

/* A client's route, collected from WAYPOINT packets (host). */
typedef struct CoopOwtRoute {
    int count;
    int expect;
    int64_t locs[COOP_OWT_ROUTE_MAX];
} CoopOwtRoute;

void coop_middle_owt_route_reset(CoopOwtRoute* r);
/* Waypoint idx of count (idx 0 restarts); false = out of order / bad. */
bool coop_middle_owt_route_add(CoopOwtRoute* r, int idx, int count, int64_t loc);
/* The whole route for START (before = waypoints the client says it sent):
   the collected points + dest, or only dest when they do not match.
   Returns the number of points written (>= 1), 0 on bad input. */
int coop_middle_owt_route_finish(CoopOwtRoute* r, int before, int64_t dest, int64_t* out, int max);

/* Unified sleep (COOP_RULE_UNIFIED_SLEEP). */
#define COOP_CTRL_SLEEP_VOTE 9 /* client -> host: a = COOP_SLEEP_MODE_* (0 = cancel), b = 0 */
#define COOP_CTRL_SLEEP_STATE 10 /* host -> all: a = ready_mask | agreed_mode << 8,
                                    b = initiator_slot | living_count << 8 (initiator 0xFF = none) */
#define COOP_SLEEP_MODE_CANCEL 0
#define COOP_SLEEP_MODE_MORNING 1 /* until 08:00 */
#define COOP_SLEEP_MODE_EVENING 2 /* until 20:00 */
#define COOP_SLEEP_MODE_HEALED 3 /* until every living PC is healed (7 day cap) */
#define COOP_SLEEP_MODE_8H 4
#define COOP_SLEEP_MODE_1H 5 /* M5 deviation: the sleep window's other buttons */
#define COOP_SLEEP_MODE_2H 6
#define COOP_SLEEP_MODE_4H 7
#define COOP_SLEEP_MODE_24H 8
#define COOP_SLEEP_MODE_MAX 8
#define COOP_SLEEP_HEAL_CAP_HOURS (7 * 24)
#define COOP_SLEEP_REGEN_MS 1000u
#define COOP_SLEEP_REGEN_FATIGUE 2

typedef struct CoopSleepState {
    uint8_t ready_mask;
    uint8_t mode; /* the agreed mode (the initiator's) */
    int initiator; /* -1 = no round */
} CoopSleepState;

#define COOP_SLEEP_EV_VOTE 1 /* slot is ready with `mode` */
#define COOP_SLEEP_EV_CANCEL 2 /* slot dropped out (N, moved, combat, dialog) */
#define COOP_SLEEP_EV_CHECK 3 /* living set changed (death, leave) */

#define COOP_SLEEP_RES_NONE 0
#define COOP_SLEEP_RES_WAIT 1 /* state changed: broadcast, keep waiting */
#define COOP_SLEEP_RES_EXECUTE 2 /* everyone living is ready: sleep st->mode */
#define COOP_SLEEP_RES_SOLO 3 /* one living player: vanilla sleep at once */
#define COOP_SLEEP_RES_CLEARED 4 /* round over (nobody ready) */
#define COOP_SLEEP_RES_REFUSED 5 /* bad vote (not a living slot, bad mode) */

void coop_middle_sleep_reset(CoopSleepState* st);
int coop_middle_sleep_step(CoopSleepState* st, uint8_t living_mask, int ev, int slot, int mode);
/* Game minutes to sleep for a fixed mode at hh:mm (always > 0); -1 for HEALED / bad mode. */
int coop_middle_sleep_minutes(int mode, int hour, int minute);
/* sleep_ui's hours value (1, 2, 4, 8, 24, -1 morning, -2 evening, -3 healed) -> mode, 0 if none. */
int coop_middle_sleep_mode_from_ui(int hours_value);
int coop_middle_sleep_count(uint8_t mask);
/* Banner line, EN or RU (fills out, returns out). */
bool coop_middle_sleep_prompt_wanted(bool valid, int a, int b, int self_slot, bool answered); /* t411u */
const char* coop_middle_sleep_banner_text(char* out, size_t sz, int ready, int living, const char* name, int mode,
    bool ru);

/* ---- M7 ---- */

/* Host -> a client inside a solo instance (M6): the party slept `a` hours
   (1..168); heal the PC + its followers locally under a fade. b = 0. */
#define COOP_CTRL_SLEEP_APPLY 11
#define COOP_CTRL_FOLLOW 12 /* client -> host: a = follow-target slot (0-7) or -1 (off), b = 0 */
#define COOP_CTRL_LOCAL_FADE 13 /* host -> slot: a = 1 fade out / 0 fade in, b = 0; trains/ships */
#define COOP_SLEEP_APPLY_MAX_HOURS 168
/* Slots that get SLEEP_APPLY when a unified sleep runs: living clients
   with a solo-instance lease (never the host, slot 0). */
uint8_t coop_middle_sleep_apply_mask(uint8_t living_mask, uint8_t subinst_mask);

/* Off-screen teammate arrow: false when (sx, sy) lies inside
   [pad..w-pad] x [pad..h-pad]; else the point where the ray from the view
   centre (w/2, h/2) to (sx, sy) crosses that pad border, and the octant
   0..7 (0 = right, counter-clockwise in screen terms: 2 = up, 4 = left,
   6 = down; odd = the corners between). */
bool coop_middle_edge_indicator(int sx, int sy, int view_w, int view_h, int pad, int* out_x, int* out_y,
    int* octant_out);

/* Host: "<Name> collapsed from exhaustion" once per fall, 10 s per slot. */
#define COOP_COLLAPSE_SPAM_MS 10000u
typedef struct CoopCollapseTrack {
    uint8_t down_mask; /* unconscious (fatigue <= 0) at the last step */
    uint8_t sent_mask; /* sent_ms[slot] valid */
    unsigned int sent_ms[8];
} CoopCollapseTrack;
/* true = announce now (slot went down and the 10 s window passed). */
bool coop_middle_collapse_step(CoopCollapseTrack* t, int slot, bool down, unsigned int now_ms);

/* Host autosave (CoopRules.autosave_min). */
#define COOP_AUTOSAVE_SLOT_FIRST 9690
#define COOP_AUTOSAVE_SLOT_COUNT 5 /* Slot9690..Slot9694, "[Host] AutoSave 1".."5" */
#define COOP_AUTOSAVE_CHECK_MS 1000u
#define COOP_AUTOSAVE_RETRY_MS 15000u
typedef struct CoopAutosaveGate {
    bool in_world; /* a valid map, the host PC alive, no main menu */
    bool paused; /* M3 pause */
    bool combat;
    bool dialog;
    bool world_map; /* world / town map window up */
    bool teleport; /* teleport, map load, a Lite travel / reload in progress */
    bool commit; /* a solo-instance client's COMMIT / checkpoint is arriving */
} CoopAutosaveGate;
bool coop_middle_autosave_ready(int autosave_min, unsigned int now_ms, unsigned int last_save_ms,
    const CoopAutosaveGate* gate);
/* index 0.. -> Slot number 9690..9694 (round robin). */
int coop_middle_autosave_slot(int index);
/* The index after the newest existing autosave slot number (any other -> 0). */
int coop_middle_autosave_next_index(int newest_slot_num);
/* After M7 (rules flvl / plvl). The level a follower is raised to: its
   leader PC's level, capped below max_level (0 = none); 0 = leave it (it is
   not below). */
int coop_middle_follower_level_target(int follower_level, int leader_level, int max_level);
/* The XP every PC follows: the highest of n (-1 = none). */
int coop_middle_party_xp_target(const int* xp, int n);
/* t403u/t405u (pure): a hop that stays on this map is solo in Middle.
   dest <= 0 or dest == cur_map counts as the same map. */
bool coop_middle_solo_hop_rule(bool middle, int cur_map, int dest_map);
/* t405u (pure): Middle keeps a valid saved/merge loc; Lite or a bad loc uses follow_loc. */
int64_t coop_middle_place_loc(bool middle, int64_t saved_loc, bool saved_ok, int64_t follow_loc);
/* M8: enemy HP/XP when dynamic difficulty is on (living_count includes solo instances). */
int coop_middle_effective_hp_pct(int base_hp_pct, bool dynamic, int living_count);
int coop_middle_effective_xp_pct(int base_xp_pct, bool dynamic, int living_count);
/* M8 convoy: a living slot on map 1, following the leader, within 15 tiles,
   not in combat/dialog/subinst/own travel. */
bool coop_middle_convoy_eligible(bool free_ow, int map, int leader, int slot, int follow_target_slot,
    int dist_tiles, bool alive, bool in_combat, bool in_dialog, bool in_subinst, bool in_own_travel);
#define COOP_CONVOY_RANGE 15
/* M8: host should show the sleep-consent window. */
bool coop_middle_sleep_consent_needed(bool host, bool usleep, bool rest_vote, bool host_ready, bool rest_prompt,
    bool sleep_round);
/* M9 Alt labels: fills out (NUL-terminated). Returns the written length (excluding NUL).
   trap color (245,110,80) beats quest (255,220,90); *rgb is packed 0xRRGGBB, or 0 for default.
   The name is truncated so [Locked]/[Trap] and the price/weight tag always fit. */
#define COOP_MID_ALT_TRAP_RGB 0xF56E50
#define COOP_MID_ALT_QUEST_RGB 0xFFDC5A
int coop_middle_alt_label_format(char* out, size_t cap, const char* name, bool ru,
    bool locked, bool trap, bool quest, int price, int weight, unsigned int* rgb);
/* UI registers these; tests leave them NULL. rest=true is a rest-ask window. */
typedef void (*CoopMiddleSleepConsentOpenFn)(const char* name, const char* mode, int ready, int total, bool rest);
void coop_middle_set_sleep_consent(CoopMiddleSleepConsentOpenFn open, void (*close)(void));
void coop_middle_follow_notify(int target_slot); /* -1 = off; host stores the G-follow target */
/* t402u (pure): a client's follower list rebuilt from the host table (see .c). */
int coop_middle_follower_list_plan(const int64_t* have, const bool* have_ok, int n_have, const int64_t* want,
    int n_want, int64_t* out, int max, bool* changed);
bool coop_middle_autosave_is_slot(int slot_num);
/* t404u (pure): length of one mobile.md dif record (after its leading id),
   or 0 when the layout does not check out. Lets a load skip the record of an
   object the map does not have instead of failing the whole save. */
size_t coop_middle_dif_record_len(const uint8_t* buf, size_t len, const void* oid, size_t oid_size);

/* ---- game hooks (no-ops in test stubs) ---- */

const CoopRules* coop_middle_rules(void);
bool coop_middle_rule_on(uint32_t flag);
/* Coop Lite mode (rule lite=1): the gates that are not a rule bit read this. */
bool coop_middle_lite_mode(void);
/* pt426u: Lite keeps the reduced merchant dialog; Middle sends every talk
   (merchants and other players' followers included) to the host. */
int coop_middle_classify_client_talk(bool is_merchant, bool follows_other, bool lite);
/* true: the client UI blanks story / quest options ("Only the party leader..."). Lite only. */
bool coop_middle_dialog_filter_options(bool lite);
/* T-47: what "let's trade" (dialog result 3) in a client's host-run dialog
   opens on the speaker: COOP_MIDDLE_PARTY_TRADE_* (follower exchange wins). */
#define COOP_MIDDLE_PARTY_TRADE_NONE 0
#define COOP_MIDDLE_PARTY_TRADE_EXCHANGE 1
#define COOP_MIDDLE_PARTY_TRADE_BARTER 2
int coop_middle_party_trade_kind(bool follower, bool merchant_ok);
/* T-47: the dialog panel's bottom hint, "RU / EN" (pass through coop_lite_lang). */
const char* coop_middle_dialog_hint(bool speaker);
/* T-48: ARCANUM_COOP_NATIVE_DIALOG (NULL/empty = on; 0/off/no/false = off). */
bool coop_middle_native_dialog_switch(const char* env_value);
/* T-48: engine dialog result (field_17E8) -> COOP_DIALOG_RESULT_* window
   opened on the speaker (5 charedit, 7 schematic, 8 identify, 9 repair), -1 none. */
int coop_middle_party_result_kind(int engine_result);
/* T-48: why the host ends a client's dialog: 0 keep, 1 speaker gone/down,
   2 NPC gone/down, 3 combat, 4 walked away (> COOP_MIDDLE_DIALOG_WALK_DIST tiles). */
#define COOP_MIDDLE_DIALOG_WALK_DIST 10
int coop_middle_party_dialog_watch(bool speaker_ok, bool npc_ok, bool combat, int dist);
/* T-48: a paid service (identify / repair) is allowed when the slot's dialog
   opened that service window with that NPC less than 10 minutes ago. */
bool coop_middle_service_ok(int granted_kind, int want_kind, bool same_npc, unsigned int elapsed_ms);
/* T-48: repair price as inven_ui sub_578760; 0 = nothing to repair. */
int coop_middle_repair_price(int hp_dam, int hp_max, int item_cost);
/* T-48: show a host-run dialog in the game's own dialog window on this client?
   Coop Middle only, the speaker only (watchers keep the vote panel), switch on,
   the state names the NPC (protocol 68 OID not all zero). */
bool coop_middle_native_dialog_use(bool lite, bool speaker, bool switch_on, const unsigned char* oid24);
/* Party-talk refuse lines (reason from coop_lite_party_talk_check / 5 = NPC missing). */
void coop_middle_talk_refuse_text(int reason, bool lite, bool ru, char* buf, size_t sz);
/* Client: SAP_USE was refused by the vanilla script gate; still open the book UI
   only when scripts did not actually run (shared-map client, not a solo instance). */
bool coop_middle_client_written_open_local(bool script_ok);
/* true: local_suspend_depth has been held with no UI / local-authority / apply
   scope for held_ms — reset it (and log) to recover a leaked suspend. */
#define COOP_SUSPEND_LEAK_MS 2000u
bool coop_middle_suspend_watchdog_should_reset(int depth, bool local_authority, bool ui_busy,
    bool apply_scope, unsigned int held_ms);
void coop_middle_session_reset(void);
void coop_middle_tick(unsigned int now_ms);
void coop_middle_host_slot_synced(int slot); /* after SESSION_SYNC (join, rejoin) */
/* pt425u: SESSION_SYNC reloads a pristine map on the client. Host-party
   followers are not in that file. Mark the slot so the next WORLD_REQ
   starts a full snapshot (same map key would otherwise get a radius
   reply) and host NPC_POS / FOLLOWERS are re-announced. */
void coop_middle_host_mark_slot_map_reload(int slot);
bool coop_middle_host_slot_map_reload_pending(int slot);
bool coop_middle_host_take_slot_map_reload(int slot); /* true once, then clear */
void coop_middle_host_slot_map_reload_clear(int slot);
void coop_middle_host_slot_map_reload_reset(void);
typedef enum CoopWorldReqKind {
    COOP_WORLD_REQ_IGNORE = 0, /* 3 s rate limit, same map, no reload */
    COOP_WORLD_REQ_BUSY = 1,   /* full snapshot already paging */
    COOP_WORLD_REQ_RADIUS = 2,
    COOP_WORLD_REQ_FULL = 3
} CoopWorldReqKind;
CoopWorldReqKind coop_middle_world_req_kind(int stored_key, int req_key, bool same_pc,
    bool slot_reloaded, bool rate_limited, bool full_active);
void coop_middle_slot_gone(int slot);
void coop_middle_map_changed(void);
/* M6: a host system chat line (COOP_MID_CHAT_*) to everyone, shown here too. */
void coop_middle_sys_line_all(int kind, int slot, const char* who, const char* what);
void coop_middle_handle_rules(PacketCoopRules* pkt);
/* M7: any save (manual or auto) restarts the autosave interval. */
void coop_middle_note_save(void);
/* M7 main loop (outside gamelib_ping): an autosave is due -> slot / desc. */
bool coop_middle_take_autosave(char* slot, size_t slot_size, char* desc, size_t desc_size);
void coop_middle_autosave_done(bool ok);
/* M7 client inside a solo instance, net suspended: pending SLEEP_APPLY heal. */
void coop_middle_subinst_local_tick(void);
/* Consumes REST_ASK / REST_REFUSE; false for Lite ops. */
bool coop_middle_handle_party_ctrl(const PacketCoopPartyCtrl* pkt);
/* Client rest button / bed: true when a request went (or is pending). */
bool coop_middle_client_rest_ask(int mode);
/* Host Y / N on the rest prompt; false when no rest request waits. */
bool coop_middle_rest_key(bool yes);
/* Client: a host system chat line (loot feed); true when consumed. */
bool coop_middle_client_chat(const PacketCoopChat* pkt);
/* A PC dropped this gold / ammo pile (never split again). */
void coop_middle_note_player_drop(int64_t item);

/* Host: an item moves into a PC from the ground (from = 0) or from a
   container / corpse; or a PC puts gold into a container (stash). Call
   begin before the move (it reads the item), done after it. */
typedef struct CoopMiddleTake {
    bool armed;
    bool stash; /* PC -> container gold: remembered, not split later */
    int64_t taker; /* PC */
    int64_t other; /* container / corpse (or 0 for the ground) */
    int slot;
    int type;
    int qty; /* gold to split */
    int gold_before; /* taker's gold before the move */
    int64_t item; /* non-gold: must end up in the taker's pack */
    int64_t stash_qty;
    bool feed;
    char item_name[64];
} CoopMiddleTake;

void coop_middle_take_begin(CoopMiddleTake* t, int64_t from, int64_t item, int64_t to, int qty);
void coop_middle_take_done(CoopMiddleTake* t, bool ok);

/* M2: ui/coop_middle_ui.c's per-frame tick (game code cannot call UI). */
void coop_middle_set_ui_tick(void (*fn)(unsigned int now_ms));

/* M2 status: the UI reports this machine's INVEN / DIALOG bits each tick;
   the badge reads one slot's bits (host: merged, client: last broadcast). */
void coop_middle_status_set_local(uint8_t bits);
uint8_t coop_middle_slot_status(int slot);
uint32_t coop_middle_status_packed(void);
int coop_middle_slot_of_pc(int64_t obj);

/* M2 trade (game side). */
bool coop_middle_trade_live(int64_t pc, int64_t partner);
/* Host: a client asked for COOP_BARTER_OPEN_TRADE on `target`. */
bool coop_middle_host_trade_open(int slot, int64_t pc, int64_t target);
/* Host: a give inside a TRADE session landed (Lite's gift branch). qty is
   the gold amount for gold, the count for ammo, 1 otherwise. */
void coop_middle_trade_given(int64_t giver, int64_t receiver, const char* item_name, int type, int qty);
/* This machine's trade window: begin before inven_ui_open, end when closed. */
void coop_middle_trade_local_begin(int64_t partner);
void coop_middle_trade_local_end(void);
bool coop_middle_trade_local_is(int64_t partner);
int64_t coop_middle_trade_partner(void); /* M7: the open trade window's partner PC, or 0 */
bool coop_middle_owt_local_active(void); /* M7: this client's own overworld trip runs */
/* Client inven_ui_open: OPEN_TRADE for the trade partner, else `kind`. */
int coop_middle_trade_barter_kind(int64_t target, int kind);
/* Inventory window drag from the partner's pack: true = refused (notice). */
bool coop_middle_trade_refuse_take(int64_t partner);
/* Host's own give in its trade window: true = done here (vanilla skipped). */
bool coop_middle_host_trade_give(int64_t pc, int64_t partner, int64_t item);

/* M3 pause: one shared state (host owns it). While paused timeevent_ping
   advances only real time: no game / anim time, AI, combat, spell ticks.
   Net, render, camera, chat and the UI windows keep running. */
bool coop_middle_is_paused(void);
int coop_middle_paused_by(void); /* slot, -1 when not paused */
/* The Pause key: true when consumed (an active co-op session). */
bool coop_middle_pause_key(void);
/* New world orders (move / attack / cast / throw / hotkey) are refused
   while paused; notice = show the "paused" line (rate limited). */
bool coop_middle_orders_blocked(bool notice);

/* M3 difficulty (host only, no-ops elsewhere). */
int coop_middle_host_enemy_damage(int64_t target, int dam);
/* True: this hit is party on party with the rule on (zero it, no aggro). */
bool coop_middle_host_ff_block(int64_t attacker, int64_t target);
int coop_middle_host_scale_xp(int xp);

/* M4 shared quest items (host). Looks for the item in the asker's pack,
   then in eligible allies' packs (backpack before worn). *owner_out gets
   the pack it was found in. Remembers an ally hit for _handed_over. */
int64_t coop_middle_find_party_item(int64_t asker_pc, int proto_or_name_key, int match_mode, int64_t* owner_out);
/* After a remove / transfer of the item found in owner_pc (an ally):
   resync that player's pack and say "[Quest] <item> handed over from <owner>". */
void coop_middle_quest_handed_over(int64_t owner_pc);
/* M4 town map fog. */
void coop_middle_handle_townmap_fog(PacketCoopTownmapFog* pkt);
/* M4 shared followers (both sides; rules as the host sent them). */
bool coop_middle_shared_follower_ok(int64_t pc, int64_t npc);

/* M5 interest management (host). */
int coop_middle_keep_sector_set(int64_t loc, int64_t* ids, int max); /* coop_lite_keep_sector's window */
bool coop_middle_slot_in_range(int slot, int64_t loc, int radius);
unsigned int coop_middle_slots_in_range(int64_t loc, int radius); /* client slots 1..7 */
/* Host co-op send of a positional packet: on map 1 only to slots near
   loc_a or loc_b (0 = unused), else (and outside co-op) to everyone. */
void coop_middle_send_app_near(void* data, int size, int packet_type, int64_t loc_a, int64_t loc_b);

/* M5 free world map. */
bool coop_middle_overworld_free(void); /* rule on, co-op, current map is map 1 */
/* Host: the local PC's same-map hop on map 1 carries nobody and sends no FOLLOW_HOST. */
bool coop_middle_overworld_solo_hop(int dest_map);
/* t403u: host teleport staying on its map: only its PC and followers move
   (Middle; no carry, no FOLLOW_HOST, no ready check). */
bool coop_middle_host_solo_hop(int dest_map);
/* t405u: FREE_OVERWORLD or SUBINSTANCES is on in this coop session. */
bool coop_middle_free_or_sub(void);
/* t405u: host moves only this client + followers on the current map, or
   grants/denies a solo instance. True = handled (no Y/N). False = fall
   through to the party travel ask (a reason is logged when subinst is on). */
bool coop_middle_host_client_travel(int slot, int map, int64_t loc, const char* via);
/* t405u: before a party map change, checkpoint+merge a client already on dest_map. */
void coop_middle_host_prepare_travel(int dest_map);
/* t405u: after a party carry, use a merge loc when valid, else follow_loc. */
int64_t coop_middle_host_carry_place(int slot, int64_t follow_loc);
/* t405u: spawn/rejoin: keep the saved loc in Middle when it is on this map. */
int64_t coop_middle_client_keep_loc(int64_t saved_loc, int64_t follow_loc);
/* t405u: SAT_FADE_AND_TELEPORT retarget. Lite: party PCs become the host
   (PT79b). Middle: a client actor stays the actor (no host redirect). */
void coop_middle_script_fade_retarget(int64_t* obj);
/* t405u: true when a client's SESSION_SYNC should keep client_loc (Middle). */
bool coop_middle_keep_client_place(void);
/* t402u: client: slot PCs' follower lists after a FOLLOWERS table. */
void coop_middle_client_followers_fix(const PacketCoopFollowers* pkt);
/* t404u: map load, co-op only: the dif record of a missing object is skipped
   (stream left at the next record). False = vanilla failure. */
bool coop_middle_mobile_dif_skip(void* stream, const void* oid, size_t oid_size);
/* World map step on this machine: true = skip the game time advance. */
bool coop_middle_overworld_freeze_time(void);
/* Host's own world map step at loc; true = an encounter fired (close the map). */
bool coop_middle_overworld_local_step(int64_t loc);
/* Client "Travel" on the world map: true = handled (OWT_START sent / refused). */
bool coop_middle_owt_client_propose(int64_t dest_loc);
/* Client closed its world map while its trip runs: stop (CANCEL). */
void coop_middle_owt_client_closed(void);
bool coop_middle_owt_in_transit(int slot); /* host: slot; client: any slot it knows */
/* T-53: the client's own route while the host walks it (vanilla MOVING on the
   client): passed waypoints drop, map clicks do not edit it, Travel / right
   click stop. ARCANUM_COOP_WMAP_ROUTE=0 (launcher [ui] wmap_route=0) = old. */
bool coop_middle_owt_route_fix_on(void);
bool coop_middle_owt_client_route_locked(void);
bool coop_middle_owt_client_stop(void); /* true = a stop (CANCEL) was sent */
/* Pure (tests): waypoints sent before START. n = plotted waypoints,
   last_is_dest = the last one is the destination itself (no town snap). */
int coop_middle_owt_route_before(int n, bool last_is_dest, bool fix_on);
/* Pure (tests): the route's sector list position after a PROGRESS at sec
   (searched forward from pos, up to window entries); pos when not found. */
int coop_middle_owt_track_advance(const int64_t* secs, int n, int pos, int64_t sec, int window);
/* Pure (tests): legs fully walked at pos (leg_end[k] = list index after leg k). */
int coop_middle_owt_track_legs_done(const int* leg_end, int legs, int pos);
bool coop_middle_owt_local_in_transit(void);
/* Host: a party map change carries everyone: land every trip where it is. */
void coop_middle_owt_abort_all(const char* why);
void coop_middle_handle_overworld(PacketCoopOverworldTravel* pkt);
/* Teleport spell in co-op (both sides): the caster picks the place on the
   world map like single player (vanilla MP used the map's start location). */
void coop_middle_teleport_spell(int64_t source_obj, int64_t target_obj, int spell);
/* Client: the picked Teleport place on map 1 -> the host hops us (true = sent). */
bool coop_middle_owt_client_teleport(int64_t loc, int spell);
typedef struct CoopWorldMarker {
    int slot;
    int world_x; /* sector coords */
    int world_y;
    bool moving;
    bool encounter; /* red: a fight there (15 s) */
} CoopWorldMarker;
int coop_middle_world_markers(CoopWorldMarker* out, int max);
unsigned int coop_middle_world_markers_serial(void); /* bumps when a marker moves */

/* M5 unified sleep. */
bool coop_middle_unified_sleep_on(void); /* co-op session with the rule */
/* sleep_ui button (both sides): true = taken over (vote sent / counted). */
bool coop_middle_sleep_choose(int hours_value);
bool coop_middle_sleep_key(bool yes); /* Y / N on the banner */
/* Banner text while a round runs (false = none). */
bool coop_middle_sleep_banner(char* out, size_t sz);

/* M3 pings. */
void coop_middle_handle_ping(PacketCoopPing* pkt);
/* Local trigger (MMB / Alt+RMB on the map): true when sent. */
bool coop_middle_ping_send(int64_t loc, int kind);
typedef struct CoopPingView {
    int slot;
    int kind;
    int64_t loc;
    unsigned int age_ms;
    char name[32];
} CoopPingView;
/* Live pings on the current map, oldest first. */
int coop_middle_pings_get(CoopPingView* out, int max, unsigned int now_ms);
unsigned int coop_middle_pings_serial(void); /* bumps on add / clear */
unsigned int coop_middle_now_ms(void); /* the Middle tick clock */
/* A slot's player name (PC name, else the net nick). */
void coop_middle_slot_name(int slot, char* out, size_t sz);

/* M3 chat commands: the host runs them before the relay (or on its own
   send); true = consumed (not chat). */
bool coop_middle_try_chat_command(int sender_slot, const char* text);

/* ---- t417u: review fixes (pure) ---- */
typedef void (*CoopArrDropFn)(void* ctx, int key);
int coop_middle_arr_drop_keys(int lo, int hi, CoopArrDropFn drop, void* ctx);
int coop_middle_commit_xp(int host_xp, int client_xp);
const char* coop_middle_help_title(bool ru);
/* col 0 = hotkeys, 1 = chat commands; returns the line count. */
int coop_middle_help_lines(bool ru, int col, const char* const** out);
const char* coop_middle_help_cmd_text(bool ru);

/* ---- pt412u: NPC sync (pure; coop_lite.c hooks) ---- */
#define COOP_NPC_PENDING_MAX 256
#define COOP_NPC_PENDING_TTL_MS 10000u
#define COOP_NPC_RESCAN_GAP_MS 1000u
#define COOP_NPC_AGAIN_MS 300u /* host: one repeat of a forced send once it stops changing */
#define COOP_NPC_TRACK_MAX 1024
#define COOP_NPC_TRACK_PROBES 8
#define COOP_NPC_TRACK_STALE_MS 15000u
#define COOP_NPC_UNLISTED_NEW_MS 2500u
#define COOP_NPC_UNLISTED_MS 7000u
#define COOP_NPC_SUSPECT_RADIUS 16 /* < COOP_WORLD_PRUNE_RADIUS: the asked prune covers it */
#define COOP_NPC_SUSPECT_REQ_MS 3200u /* the host answers a slot at most every 3 s */
typedef bool (*CoopNpcPendingFn)(const PacketCoopNpcPosEntry* e, void* ctx);
void coop_middle_npc_pending_reset(void);
int coop_middle_npc_pending_count(void);
void coop_middle_npc_pending_put(const PacketCoopNpcPosEntry* e, unsigned int now_ms);
bool coop_middle_npc_pending_drop(const unsigned char* oid);
/* fn true = applied (entry goes); false = keep until the TTL. */
int coop_middle_npc_pending_run(unsigned int now_ms, CoopNpcPendingFn fn, void* ctx);
bool coop_middle_npc_rescan_reset(unsigned int last_scan_ms, unsigned int now_ms);
void coop_middle_npc_track_reset(void);
void coop_middle_npc_track_rx(int64_t obj, unsigned int now_ms);
bool coop_middle_npc_unlisted(unsigned int first_ms, unsigned int rx_ms, unsigned int now_ms);
/* true: near us and the host has not listed it for a while (gone there?) */
bool coop_middle_npc_track_suspect(int64_t obj, unsigned int now_ms);

/* ---- bridge: small helpers coop_lite.c exports for Middle (game only) ---- */
void coop_lite_mid_notice(const char* str, bool good);
void coop_lite_mid_prompt(const char* text); /* NULL hides the Y / N panel */
bool coop_lite_mid_prompt_busy(void); /* a Lite Y / N (travel, load) is up */
void coop_lite_mid_chat_line(const char* line);
void coop_lite_host_sync_slot_inven(int slot);
bool coop_lite_container_is_store(int64_t container, int64_t pc);
/* M3: host moves a slot's PC to loc (lock, stop anims, keep the sector);
   the pose tick then sends the owner a FORCE with a fresh epoch. */
void coop_lite_mid_move_pc(int slot, int64_t pc, int64_t loc);
/* M5 bridges. */
int coop_lite_mid_keep_locked(void);
void coop_lite_mid_keep(int slot, int64_t loc);
void coop_lite_mid_center_local(void);
/* t417u: bumps each time the pose tick sends slot's PC a FORCE pose. */
unsigned int coop_lite_mid_force_serial(int slot);

#ifdef __cplusplus
}
#endif

#endif /* ARCANUM_GAME_COOP_MIDDLE_H_ */
