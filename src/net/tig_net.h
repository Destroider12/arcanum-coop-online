#ifndef ARCANUM_NET_TIG_NET_H_
#define ARCANUM_NET_TIG_NET_H_

#include <stddef.h>
#include <stdbool.h>

#ifdef TIG_NET_TEST_STUB_DEBUG
/* Headless test binary: avoid pulling SDL via tig/types.h. */
#ifndef TIG_OK
#define TIG_OK 0
#define TIG_ERR_GENERIC 16
#endif
#else
#include "tig/types.h"
#endif

#ifdef __cplusplus
extern "C" {
#endif

#define TIG_NET_SERVER_PLAYER_KILLING 0x0001
#define TIG_NET_SERVER_FRIENDLY_FIRE 0x0002
#define TIG_NET_SERVER_AUTO_EQUIP 0x0020
#define TIG_NET_SERVER_KEY_SHARING 0x0040

#define TIG_NET_MAX_PLAYERS 8
#define TIG_NET_DEFAULT_PORT 7777
#define TIG_NET_MAX_NAME 32
/* PT20 (review): a full world-state chunk is 0x10 + 64 * 0x40 = 4112 bytes and
   an object blob carries up to 8 KB; ENet fragments larger packets. */
#define TIG_NET_MAX_PACKET 16384
/* Co-op wire protocol revision, exchanged in WELCOME / NAME. Bump it when a
   packet layout changes: mismatched builds refuse each other cleanly. */
#define TIG_NET_PROTOCOL 68 /* protocol 68: T-48 dialog OPEN carries the NPC OID + voice id (native client dialog window); (67 = T-47 dialog EXCHANGE carries the barter flag; an old client would read it as a follower exchange; (66 = compact PC_POS, zlib WORLD_STATE pages; (65 = compact NPC_POS (35-byte entries); (64 = Adaptive sync: PC_POS t_send (playout on the sender timeline), state channel 3, own pose pacing instead of the ENet throttle; (63 = Coop Middle M10: HELLO carries the data manifest (module + .dat hashes), CTRL_REFUSE with a reason text; (62 = M9, was 61 after M8 NpcStats spell_tech 25; M8 was 61, autolevel/M7 60; Coop Lite 1.0 stays on 52; M1 53, M2 54, M3 55, M4 56, M5 57, M6 58, M7 59):
                               M1 PACKET_COOP_RULES + REST_ASK / REST_REFUSE + loot feed;
                               M2 COOP_BARTER_OPEN_TRADE, COOP_CTRL_SLOT_STATUS, trade chat lines;
                               M3 PACKET_COOP_PING (168), COOP_CTRL_PAUSE, /tp chat lines;
                               M4 PACKET_COOP_TOWNMAP_FOG (169), PacketCoopNpcStats + skills
                               (0x120), [Quest] chat line, per-slot dialog routing;
                               M5 PACKET_COOP_OVERWORLD_TRAVEL (170), COOP_CTRL_SLEEP_VOTE /
                               SLEEP_STATE, addressed NPC_POS;
                               M5 fixes: COOP_OWT_SELECT / WAYPOINT, F_TELEPORT;
                               M6 PACKET_COOP_SUBINST_CTRL / CHUNK / DELTA (171-173),
                               [Co-op] solo instance chat line;
                               M7 CoopRules.autosave_min, COOP_CTRL_SLEEP_APPLY (11),
                               [Party] collapse + [AutoSave] chat lines;
                               after M7 (same 59): COOP_RULE_LITE_MODE 0x800 in
                               CoopRules.flags (the host sends effective rules);
                               60: rule bits COOP_RULE_FOLLOWER_LEVEL 0x1000 (flvl) and
                               COOP_RULE_PARTY_LEVEL 0x2000 (plvl) */

typedef enum TigNetEvent {
    TIG_NET_EVENT_CONNECT = 1,
    TIG_NET_EVENT_DISCONNECT = 2,
} TigNetEvent;

typedef void (*TigNetMessageFunc)(void* msg);
typedef bool (*TigNetMessageValidationFunc)(void* msg);
typedef bool (*TigNetNetworkEventFunc)(int type, int client_id, void* data, int size);

/* --- lifecycle / mode (coop-gated; inactive unless coop enabled) --- */
void tig_net_set_coop_enabled(bool enabled);
bool tig_net_is_coop_enabled(void);
bool tig_net_describe_coop_mode(char* buf, size_t size); /* PT37: main menu status line */
/* -join host[:port] was given (client can reconnect). */
bool tig_net_join_configured(void);

void tig_net_configure_host(int port);
void tig_net_configure_join(const char* host, int port);
/* Client: the host was refused for a protocol mismatch (no rejoin). */
bool tig_net_host_refused(void);

/* M10: extra HELLO payload. build() fills the client's manifest (returns the
   byte count, <= cap); verify() runs on the host with the bytes after the
   fixed HELLO and returns false (with a reason text) to refuse the join. */
typedef size_t (*TigNetHelloBuildFn)(unsigned char* out, size_t cap);
typedef bool (*TigNetHelloVerifyFn)(int slot, const unsigned char* extra, size_t len, char* reason, size_t cap);
#define TIG_NET_REFUSE_TEXT_MAX 420
void tig_net_set_hello_hooks(TigNetHelloBuildFn build, TigNetHelloVerifyFn verify);
/* Client: the text the host sent when it refused us ("" if none). */
const char* tig_net_host_refuse_reason(void);

int tig_net_start_client(void);
void tig_net_start_server(void);
int tig_net_connect_configured(void);
/* Called during a blocking connect wait. Return true to abort.
   The game pumps SDL events so the window stays responsive and Esc can
   cancel immediately. Tests leave this NULL. */
typedef bool (*TigNetConnectWaitFn)(void);
void tig_net_set_connect_wait(TigNetConnectWaitFn fn);
void tig_net_reset_connection(void);
int sub_5280F0(void);

void tig_net_pump(void);

bool tig_net_is_active(void);
bool tig_net_is_host(void);
/* PT33: a coop client, whether or not its calls are locally suspended. */
bool tig_net_is_coop_client(void);

void tig_net_on_message(TigNetMessageFunc func);
void tig_net_on_message_validation(TigNetMessageValidationFunc func);
void tig_net_on_network_event(TigNetNetworkEventFunc func);

void tig_net_send_app_all(void* data, int size);
void tig_net_send_app(void* data, int size, int client_id);
void tig_net_send_app_except(void* data, int size, int client_id);

int tig_net_local_client_set_name(const char* name);
int tig_net_local_server_set_max_players(int max_players);
int tig_net_local_server_set_description(const char* description);
void tig_net_local_server_set_name(const char* name);
int tig_net_local_server_get_max_players(void);
unsigned int tig_net_local_server_get_options(void);
void tig_net_local_server_set_options(unsigned int options);

/* Coop Middle M2: read-only numbers for the F9 net HUD. */
typedef struct TigNetHudStats {
    bool active; /* a co-op session is running */
    bool is_host;
    int active_players; /* connected slots, this machine included */
    int max_players;
    bool rtt_known; /* the transport reports RTT / loss (ENet: yes) */
    int rtt_ms; /* client: to the host; host: the worst client */
    int rtt_avg_ms; /* host: average over clients; client: = rtt_ms */
    int loss_pct; /* client: host link; host: the worst client */
    unsigned int since_rx_ms; /* client: since the host's last packet; host: the most silent client */
} TigNetHudStats;
bool tig_net_get_hud_stats(TigNetHudStats* out);

bool tig_net_client_is_active(int client_id);
int tig_net_client_rtt_ms(int client_id); /* 0 = host or unknown (M8 /who) */
bool tig_net_kick_slot(int slot); /* PT77n: host drops a stale slot now */
/* Unreliable+sequenced pose traffic on its own channel (review M7). */
void tig_net_send_pose_all(void* data, int size);
void tig_net_send_pose_except(void* data, int size, int client_id);
void tig_net_send_pose(void* data, int size, int client_id); /* Coop Middle M5: one slot */
/* Client: mark another client's slot as present (host roster, review H3). */
void tig_net_set_remote_slot_present(int slot, bool present);
bool tig_net_client_is_waiting(int client_id);
bool tig_net_client_is_loading(int client_id);
const char* tig_net_client_info_get_name(int client_id);

/* File xfer not implemented yet — safe no-ops for CE call sites. */
int tig_net_xfer_count(int client_id);
void tig_net_xfer_send_as(const char* src, const char* dst, int client_id, void* unused);
void tig_net_xfer_send(const char* path, int client_id, void* unused);

/* Opaque Troika helpers used by multiplayer.c / timeevent.c */
int sub_529520(void); /* local client slot */
int sub_52A530(void); /* last message sender slot (local slot outside dispatch) */
int tig_net_last_message_size(void);
/* PT55: true for the first 20 calls, then every 1000th (log rate limit). */
bool tig_net_log_budget(unsigned int* counter); /* size of the app message being dispatched */
bool tig_net_welcome_slot_valid(int slot);

/*
 * Coop: run a block of code as if single-player (tig_net_is_active() and
 * tig_net_is_host() return false, sends are suppressed). Used for the
 * client driving its own PC's movement/talk locally. Nestable.
 */
void tig_net_local_suspend_begin(void);
void tig_net_local_suspend_end(void);
bool tig_net_is_locally_suspended(void);
int tig_net_local_suspend_depth(void);
/* Leave local suspension for one network request (returns the depth). */
int tig_net_local_suspend_pause(void);
void tig_net_local_suspend_resume(int depth);
/* Coop Middle M6: a client inside a solo instance has full local authority
   while suspended (tig_net_is_coop_client() and the co-op client role read
   false then); a pause (pumping the net) is a client again. */
void tig_net_set_local_authority(bool on);
bool tig_net_has_local_authority(void);
#ifdef TIG_NET_TEST_STUB_DEBUG
void tig_net_test_force_role(bool coop, bool is_active, bool host);
#endif
int sub_52A900(void); /* non-zero blocks time advance */
void sub_52A940(void);
void sub_52A950(void);
void sub_52B210(void);
void sub_5286E0(void);
void sub_52A9E0(int client_id);

#ifdef __cplusplus
}
#endif

#endif /* ARCANUM_NET_TIG_NET_H_ */
