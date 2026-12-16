/*
 * Coop Middle M2 / M3 UI (protocol 55). See ui/coop_middle_ui.h and
 * docs/coop-middle.md. Engine files only call the entry points here.
 */
#include "ui/coop_middle_ui.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "game/combat.h"
#include "game/coop_lite.h"
#include "game/coop_subinst.h"
#include "game/coop_middle.h"
#include "game/critter.h"
#include "game/gamelib.h"
#include "game/hrp.h"
#include "game/item.h"
#include "game/location.h"
#include "game/map.h"
#include "game/multiplayer.h"
#include "game/obj.h"
#include "game/obj_flags.h"
#include "game/obj_pool.h"
#include "game/object_node.h"
#include "game/object.h"
#include "game/player.h"
#include "game/reaction.h"
#include "game/trap.h"
#include "net/tig_net.h"
#include "tig/art.h"
#include "tig/color.h"
#include "tig/debug.h"
#include "tig/font.h"
#include "tig/kb.h"
#include "tig/message.h"
#include "tig/mouse.h"
#include "tig/rect.h"
#include "tig/video.h"
#include "tig/window.h"
#include "game/tb.h"
#include "game/ui.h"
#include "ui/broadcast_ui.h"
#include "ui/charedit_ui.h"
#include "ui/schematic_ui.h"
#include "ui/dialog_ui.h"
#include "ui/tb_ui.h"
#include "ui/follower_ui.h"
#include "ui/intgame.h"
#include "ui/inven_ui.h"
#include "ui/mainmenu_ui.h"
#include "ui/textedit_ui.h"
#include "ui/wmap_ui.h"

static bool coop_mid_ui_inited;

static bool coop_mid_ui_session(void)
{
    /* t417u: inside a solo instance the client holds local authority
       (tig_net_is_active() reads false while suspended); F10 / trade /
       pings still belong to the co-op session. */
    return (tig_net_is_active() || coop_subinst_client_active()) && tig_net_is_coop_enabled();
}

static void coop_mid_ui_notice(const char* en, const char* ru, bool good)
{
    coop_lite_mid_notice(coop_lite_lang_ru() ? ru : en, good);
}

/* ---- direct trade ---- */

bool coop_middle_ui_trade_try(int64_t target, bool from_portrait)
{
    int64_t pc;
    char name[128];
    int dist;

    if (!coop_mid_ui_session() || target == OBJ_HANDLE_NULL) {
        return false;
    }
    pc = player_get_local_pc_obj();
    if (pc != OBJ_HANDLE_NULL && target != pc && obj_field_int32_get(target, OBJ_F_TYPE) == OBJ_TYPE_NPC
        && critter_leader_get(target) != OBJ_HANDLE_NULL && critter_leader_get(target) != pc
        && coop_lite_is_teammate_pc(critter_leader_get(target))) {
        /* M4 shared followers: Ctrl+click on a teammate's follower opens
           the free follower exchange (host-validated, 6 tiles). */
        if (!coop_middle_rule_on(COOP_RULE_SHARED_FOLLOWERS) || inven_ui_drag_item_obj_get() != OBJ_HANDLE_NULL) {
            return false;
        }
        if (!coop_middle_shared_follower_ok(pc, target)) {
            coop_mid_ui_notice("Move closer to the follower.", "Подойдите ближе к спутнику.", false);
            return true;
        }
        name[0] = '\0';
        object_examine(target, pc, name);
        if (!inven_ui_open(pc, target, INVEN_UI_MODE_BARTER)) {
            coop_mid_ui_notice("You cannot trade right now.", "Сейчас обмен невозможен.", false);
        }
        tig_debug_printf("CoopMiddle: followers: exchange window with '%s' requested\n", name);
        return true;
    }
    if (pc == OBJ_HANDLE_NULL || target == pc || obj_field_int32_get(target, OBJ_F_TYPE) != OBJ_TYPE_PC
        || !coop_lite_is_teammate_pc(target) || inven_ui_drag_item_obj_get() != OBJ_HANDLE_NULL) {
        return false;
    }
    if (!coop_middle_rule_on(COOP_RULE_DIRECT_TRADE)) {
        if (!from_portrait) {
            return false; /* Ctrl+click goes on as usual */
        }
        coop_mid_ui_notice("Direct trade is turned off by the host.", "Прямой обмен выключен хостом.", false);
        return true;
    }
    if (critter_is_dead(pc) || critter_is_dead(target)) {
        coop_mid_ui_notice("You cannot trade right now.", "Сейчас обмен невозможен.", false);
        return true;
    }
    dist = (int)location_dist(obj_field_int64_get(pc, OBJ_F_LOCATION), obj_field_int64_get(target, OBJ_F_LOCATION));
    if (dist < 0 || dist > COOP_TRADE_RANGE) {
        coop_mid_ui_notice("Move closer to trade.", "Подойдите ближе для обмена.", false);
        return true;
    }
    name[0] = '\0';
    object_examine(target, pc, name);
    coop_middle_trade_local_begin(target);
    if (!inven_ui_open(pc, target, INVEN_UI_MODE_STEAL) || !inven_ui_is_created()) {
        coop_middle_trade_local_end();
        coop_mid_ui_notice("You cannot trade right now.", "Сейчас обмен невозможен.", false);
        tig_debug_printf("CoopMiddle: trade: window with '%s' did not open\n", name);
        return true;
    }
    tig_debug_printf("CoopMiddle: trade: window opened with '%s' (%s, %d tiles)\n", name,
        from_portrait ? "portrait" : "ctrl+click", dist);
    return true;
}

/* ---- status badges ---- */

#define COOP_MID_BADGE 14
#define COOP_MID_FONTS 16

/* One font per colour (the tf.c font setup; fonts carry their colour). */
static struct {
    tig_color_t color;
    tig_font_handle_t font;
} coop_mid_fonts[COOP_MID_FONTS];
static int coop_mid_font_count;
static uint32_t coop_mid_badge_sig; /* what the portraits show now */

static tig_font_handle_t coop_mid_ui_font(uint8_t r, uint8_t g, uint8_t b)
{
    tig_color_t color = tig_color_make(r, g, b);
    TigFont font_desc;
    int i;

    for (i = 0; i < coop_mid_font_count; i++) {
        if (coop_mid_fonts[i].color == color) {
            return coop_mid_fonts[i].font;
        }
    }
    if (coop_mid_font_count >= COOP_MID_FONTS) {
        return coop_mid_fonts[0].font;
    }
    memset(&font_desc, 0, sizeof(font_desc));
    font_desc.flags = TIG_FONT_NO_ALPHA_BLEND | TIG_FONT_SHADOW;
    tig_art_interface_id_create(229, 0, 0, 0, &font_desc.art_id);
    font_desc.color = color;
    coop_mid_fonts[coop_mid_font_count].color = color;
    tig_font_create(&font_desc, &(coop_mid_fonts[coop_mid_font_count].font));
    return coop_mid_fonts[coop_mid_font_count++].font;
}

static void coop_mid_ui_fonts_destroy(void)
{
    int i;

    for (i = 0; i < coop_mid_font_count; i++) {
        if (coop_mid_fonts[i].font != TIG_FONT_HANDLE_INVALID) {
            tig_font_destroy(coop_mid_fonts[i].font);
        }
    }
    coop_mid_font_count = 0;
}

static bool coop_mid_ui_badge_of(int64_t obj, char* tag, uint8_t* r, uint8_t* g, uint8_t* b)
{
    int slot = coop_middle_slot_of_pc(obj);

    if (obj == OBJ_HANDLE_NULL || slot < 0) {
        return false;
    }
    return coop_middle_status_badge_ex(critter_is_dead(obj), !critter_is_dead(obj) && critter_fatigue_current(obj) <= 0,
        coop_subinst_slot_inside(slot), coop_middle_slot_status(slot), tag, r, g, b); /* M6: M = solo instance */
}

void coop_middle_ui_draw_badge(tig_window_handle_t window_handle, int64_t obj, int width)
{
    TigRect rect;
    char tag[4];
    uint8_t r;
    uint8_t g;
    uint8_t b;

    if (!coop_mid_ui_session() || window_handle == TIG_WINDOW_HANDLE_INVALID
        || !coop_mid_ui_badge_of(obj, tag, &r, &g, &b)) {
        return;
    }
    rect.x = width - COOP_MID_BADGE;
    rect.y = 0;
    rect.width = COOP_MID_BADGE;
    rect.height = COOP_MID_BADGE;
    tig_window_fill(window_handle, &rect, tig_color_make(16, 14, 12));
    tig_window_box(window_handle, &rect, tig_color_make(r, g, b));
    rect.x += 1;
    rect.y += 1;
    rect.width -= 2;
    rect.height -= 2;
    tig_font_push(coop_mid_ui_font(r, g, b));
    tig_window_text_write(window_handle, tag, &rect);
    tig_font_pop();
}

/* A signature of every teammate's badge: redraw the portraits on change. */
static uint32_t coop_mid_ui_badge_signature(void)
{
    uint32_t sig = coop_middle_status_packed() * 2654435761u;
    int slot;

    for (slot = 0; slot < 8; slot++) {
        int64_t pc = sub_4A2B60(slot);

        if (pc != OBJ_HANDLE_NULL) {
            if (critter_is_dead(pc)) {
                sig ^= 1u << slot;
            } else if (critter_fatigue_current(pc) <= 0) {
                sig ^= 1u << (slot + 8);
            }
        }
    }
    return sig;
}

/* ---- iso overlay: shared ---- */

static tig_window_handle_t coop_mid_iso_window = TIG_WINDOW_HANDLE_INVALID;
static int coop_mid_iso_w;
static int coop_mid_iso_h;
static tig_color_t coop_mid_key; /* colour key of the off-screen buffers */

static void coop_mid_ui_set_iso(tig_window_handle_t window_handle)
{
    TigWindowData window_data;

    coop_mid_iso_window = window_handle;
    coop_mid_iso_w = hrp_iso_window_width_get();
    coop_mid_iso_h = hrp_iso_window_height_get();
    if (window_handle != TIG_WINDOW_HANDLE_INVALID && tig_window_data(window_handle, &window_data) == TIG_OK) {
        coop_mid_iso_w = window_data.rect.width;
        coop_mid_iso_h = window_data.rect.height;
    }
}

static TigVideoBuffer* coop_mid_ui_vb_create(int w, int h)
{
    TigVideoBufferCreateInfo vb_create_info;
    TigVideoBuffer* vb = NULL;

    coop_mid_key = tig_color_make(0, 0, 255);
    memset(&vb_create_info, 0, sizeof(vb_create_info));
    vb_create_info.flags = TIG_VIDEO_BUFFER_CREATE_COLOR_KEY | TIG_VIDEO_BUFFER_CREATE_VIDEO_MEMORY;
    vb_create_info.width = w;
    vb_create_info.height = h;
    vb_create_info.background_color = coop_mid_key;
    vb_create_info.color_key = coop_mid_key;
    if (tig_video_buffer_create(&vb_create_info, &vb) != TIG_OK) {
        return NULL;
    }
    return vb;
}

/* Blit buffer area (src_x, src_y) of rect's size to rect in the iso view,
   inside the frame's dirty rects only. */
static void coop_mid_ui_blit(GameDrawInfo* draw_info, TigVideoBuffer* vb, const TigRect* rect, int src_x, int src_y)
{
    TigRectListNode* node;
    TigWindowBlitInfo blit;
    TigRect src_rect;
    TigRect dst_rect;

    memset(&blit, 0, sizeof(blit));
    blit.type = TIG_WINDOW_BLIT_VIDEO_BUFFER_TO_WINDOW;
    blit.vb_blit_flags = TIG_VIDEO_BUFFER_BLIT_BLEND_ALPHA_CONST;
    blit.alpha[0] = 255;
    blit.src_video_buffer = vb;
    blit.src_rect = &src_rect;
    blit.dst_rect = &dst_rect;
    blit.dst_window_handle = coop_mid_iso_window;
    for (node = *draw_info->rects; node != NULL; node = node->next) {
        if (tig_rect_intersection(&(node->rect), rect, &dst_rect) != TIG_OK) {
            continue;
        }
        src_rect.x = src_x + dst_rect.x - rect->x;
        src_rect.y = src_y + dst_rect.y - rect->y;
        src_rect.width = dst_rect.width;
        src_rect.height = dst_rect.height;
        tig_window_blit(&blit);
    }
}

static int coop_mid_ui_text_width(tig_font_handle_t font, const char* text)
{
    TigFont font_desc;

    memset(&font_desc, 0, sizeof(font_desc));
    tig_font_push(font);
    font_desc.str = text;
    font_desc.width = 0;
    tig_font_measure(&font_desc);
    tig_font_pop();
    return font_desc.width;
}

/* ---- Alt loot labels ---- */

#define COOP_MID_LABEL_H 16
#define COOP_MID_LABEL_W_MAX 220
#define COOP_MID_LABEL_PAD 4
#define COOP_MID_LABEL_CANDIDATES 256
#define COOP_MID_LABEL_REFRESH_MS 150u

typedef struct CoopMidLabel {
    int64_t obj;
    char text[64];
    uint8_t r;
    uint8_t g;
    uint8_t b;
    int cat; /* 0 ground item, 1 container / corpse */
    long long score; /* squared pixels to the PC or the cursor, nearer first */
    int cx;
    int cy;
} CoopMidLabel;

static CoopMidLabel coop_mid_labels[COOP_LABELS_MAX];
static CoopLabelRect coop_mid_label_rects[COOP_LABELS_MAX];
static int coop_mid_label_count;
static bool coop_mid_labels_on;
static unsigned int coop_mid_labels_ms;
static TigVideoBuffer* coop_mid_label_vb;

static void coop_mid_ui_labels_invalidate(void)
{
    TigRect rect;
    int i;

    for (i = 0; i < coop_mid_label_count; i++) {
        if (coop_mid_label_rects[i].hidden) {
            continue;
        }
        rect.x = coop_mid_label_rects[i].x;
        rect.y = coop_mid_label_rects[i].y;
        rect.width = coop_mid_label_rects[i].w;
        rect.height = coop_mid_label_rects[i].h;
        gamelib_invalidate_rect(&rect);
    }
}

static bool coop_mid_ui_labels_wanted(void)
{
    int64_t pc = player_get_local_pc_obj();

    return coop_mid_ui_session() && coop_mid_iso_window != TIG_WINDOW_HANDLE_INVALID && pc != OBJ_HANDLE_NULL
        && (tig_kb_is_key_pressed(SDL_SCANCODE_LALT) || tig_kb_is_key_pressed(SDL_SCANCODE_RALT))
        && intgame_mode_get() == INTGAME_MODE_MAIN && !mainmenu_ui_is_active() && !textedit_ui_is_focused()
        && !inven_ui_is_created() && !dialog_ui_is_local_pc_in_dialog() && !gamelib_in_load();
}

static int coop_mid_label_cmp(const void* a, const void* b)
{
    const CoopMidLabel* x = (const CoopMidLabel*)a;
    const CoopMidLabel* y = (const CoopMidLabel*)b;

    if (x->cat != y->cat) {
        return x->cat - y->cat;
    }
    return x->score < y->score ? -1 : (x->score > y->score ? 1 : 0);
}

static void coop_mid_label_color(CoopMidLabel* l, int type, bool notable)
{
    if (l->cat == 1) {
        l->r = 195, l->g = 175, l->b = 140; /* containers / corpses */
    } else if (notable || type == OBJ_TYPE_GOLD || type == OBJ_TYPE_KEY || type == OBJ_TYPE_KEY_RING
        || type == OBJ_TYPE_WRITTEN) {
        l->r = 240, l->g = 210, l->b = 90; /* keys, gold, quest items, schematics / notes */
    } else {
        l->r = 215, l->g = 235, l->b = 255;
    }
}

/* One candidate, or false when the object gets no label. */
static bool coop_mid_label_make(int64_t pc, int64_t obj, CoopMidLabel* l)
{
    bool ru = coop_lite_lang_ru();
    char name[64];
    int type;
    unsigned int flags;
    bool locked = false;
    bool trap = false;
    bool quest = false;
    int price = 0;
    int weight = 0;
    unsigned int rgb = 0;
    bool is_item;

    flags = obj_field_int32_get(obj, OBJ_F_FLAGS);
    if ((flags & (OF_INVENTORY | OF_OFF | OF_DESTROYED | OF_DONTDRAW)) != 0) {
        return false;
    }
    type = obj_field_int32_get(obj, OBJ_F_TYPE);
    /* Never reveal an undetected trap; only OF_TRAP_SPOTTED / trap_is_spotted. */
    trap = trap_is_spotted(pc, obj);
    is_item = type >= OBJ_TYPE_WEAPON && type <= OBJ_TYPE_GENERIC;
    memset(l, 0, sizeof(*l));
    l->obj = obj;
    name[0] = '\0';
    if (is_item) {
        unsigned int iflags = obj_field_int32_get(obj, OBJ_F_ITEM_FLAGS);
        quest = (iflags & (OIF_WONT_SELL | OIF_UBER)) != 0
            || type == OBJ_TYPE_KEY || type == OBJ_TYPE_KEY_RING;
        object_examine(obj, pc, name);
        l->cat = 0;
        if (type == OBJ_TYPE_GOLD) {
            snprintf(name, sizeof(name), ru ? "%d золота" : "%d gold", item_gold_get(obj));
        } else if (type == OBJ_TYPE_AMMO && obj_field_int32_get(obj, OBJ_F_AMMO_QUANTITY) > 1) {
            char tmp[64];
            snprintf(tmp, sizeof(tmp), "%d %s", obj_field_int32_get(obj, OBJ_F_AMMO_QUANTITY), name);
            snprintf(name, sizeof(name), "%s", tmp);
        } else if (type != OBJ_TYPE_GOLD) {
            price = item_worth(obj);
            weight = item_weight(obj, OBJ_HANDLE_NULL);
            if (price < 0) {
                price = 0;
            }
            if (weight < 0) {
                weight = 0;
            }
        }
        if (!trap && type == OBJ_TYPE_GENERIC
            && (obj_field_int32_get(obj, OBJ_F_GENERIC_FLAGS) & OGF_IS_TRAP_DEVICE) != 0) {
            return false;
        }
        coop_mid_label_color(l, type, quest);
    } else if (type == OBJ_TYPE_CONTAINER) {
        locked = object_locked_get(obj);
        if (!locked && !trap && obj_field_int32_get(obj, OBJ_F_CONTAINER_INVENTORY_NUM) <= 0
            && (obj_field_int32_get(obj, OBJ_F_CONTAINER_FLAGS) & OCOF_INVEN_SPAWN_ONCE) == 0) {
            return false;
        }
        object_examine(obj, pc, name);
        l->cat = 1;
        coop_mid_label_color(l, type, false);
    } else if (type == OBJ_TYPE_PORTAL) {
        locked = object_locked_get(obj);
        if (!locked && !trap) {
            return false;
        }
        object_examine(obj, pc, name);
        l->cat = 1;
        coop_mid_label_color(l, type, false);
    } else if (type == OBJ_TYPE_NPC && critter_is_dead(obj)) {
        if (obj_field_int32_get(obj, OBJ_F_CRITTER_INVENTORY_NUM) <= 0 && item_gold_get(obj) <= 0) {
            return false;
        }
        object_examine(obj, pc, name);
        l->cat = 1;
        coop_mid_label_color(l, type, false);
    } else if (trap) {
        object_examine(obj, pc, name);
        l->cat = 1;
        coop_mid_label_color(l, type, false);
    } else {
        return false;
    }
    if (coop_middle_alt_label_format(l->text, sizeof(l->text), name, ru, locked, trap, quest, price, weight, &rgb)
        <= 0) {
        return false;
    }
    if (rgb != 0) {
        l->r = (uint8_t)((rgb >> 16) & 0xFF);
        l->g = (uint8_t)((rgb >> 8) & 0xFF);
        l->b = (uint8_t)(rgb & 0xFF);
    }
    coop_lite_chat_sanitize(l->text, sizeof(l->text));
    return l->text[0] != '\0';
}

static void coop_mid_ui_labels_collect(void)
{
    static CoopMidLabel cand[COOP_MID_LABEL_CANDIDATES];
    int64_t pc = player_get_local_pc_obj();
    int64_t loc;
    int64_t sx;
    int64_t sy;
    LocRect loc_rect;
    ObjectList objects;
    ObjectNode* node;
    TigMouseState mouse_state;
    TigWindowData window_data;
    int pcx;
    int pcy;
    int mx = -100000;
    int my = -100000;
    int n = 0;
    int i;

    loc = obj_field_int64_get(pc, OBJ_F_LOCATION);
    location_xy(loc, &sx, &sy);
    pcx = (int)sx + 40;
    pcy = (int)sy + 20;
    if (tig_mouse_get_state(&mouse_state) == TIG_OK
        && tig_window_data(coop_mid_iso_window, &window_data) == TIG_OK) {
        mx = mouse_state.x - window_data.rect.x;
        my = mouse_state.y - window_data.rect.y;
    }
    loc_rect.x1 = LOCATION_GET_X(loc) - COOP_LABELS_RANGE;
    loc_rect.x2 = LOCATION_GET_X(loc) + COOP_LABELS_RANGE;
    loc_rect.y1 = LOCATION_GET_Y(loc) - COOP_LABELS_RANGE;
    loc_rect.y2 = LOCATION_GET_Y(loc) + COOP_LABELS_RANGE;
    object_list_rect(&loc_rect, OBJ_TM_ITEM | OBJ_TM_CONTAINER | OBJ_TM_NPC | OBJ_TM_PORTAL | OBJ_TM_TRAP, &objects);
    for (node = objects.head; node != NULL && n < COOP_MID_LABEL_CANDIDATES; node = node->next) {
        CoopMidLabel* l = &cand[n];
        long long dp;
        long long dm;

        if (!coop_mid_label_make(pc, node->obj, l)) {
            continue;
        }
        location_xy(obj_field_int64_get(node->obj, OBJ_F_LOCATION), &sx, &sy);
        l->cx = (int)sx + 40;
        l->cy = (int)sy + 20 - (l->cat == 1 ? 24 : 4);
        if (l->cx < 0 || l->cx >= coop_mid_iso_w || l->cy < 0 || l->cy >= coop_mid_iso_h) {
            continue; /* off screen */
        }
        dp = (long long)(l->cx - pcx) * (l->cx - pcx) + (long long)(l->cy - pcy) * (l->cy - pcy);
        dm = (long long)(l->cx - mx) * (l->cx - mx) + (long long)(l->cy - my) * (l->cy - my);
        l->score = dp < dm ? dp : dm;
        n++;
    }
    object_list_destroy(&objects);
    qsort(cand, (size_t)n, sizeof(cand[0]), coop_mid_label_cmp);
    if (n > COOP_LABELS_MAX) {
        n = COOP_LABELS_MAX;
    }
    for (i = 0; i < n; i++) {
        tig_font_handle_t font = coop_mid_ui_font(cand[i].r, cand[i].g, cand[i].b);
        int w = coop_mid_ui_text_width(font, cand[i].text) + 2 * COOP_MID_LABEL_PAD;

        if (w > COOP_MID_LABEL_W_MAX) {
            w = COOP_MID_LABEL_W_MAX;
        }
        coop_mid_labels[i] = cand[i];
        coop_mid_label_rects[i].w = w;
        coop_mid_label_rects[i].h = COOP_MID_LABEL_H;
        coop_mid_label_rects[i].x = cand[i].cx - w / 2;
        if (coop_mid_label_rects[i].x < 0) {
            coop_mid_label_rects[i].x = 0;
        }
        if (coop_mid_label_rects[i].x + w > coop_mid_iso_w) {
            coop_mid_label_rects[i].x = coop_mid_iso_w - w;
        }
        coop_mid_label_rects[i].y = cand[i].cy - COOP_MID_LABEL_H;
        coop_mid_label_rects[i].hidden = false;
    }
    coop_mid_label_count = n;
    coop_middle_labels_deoverlap(coop_mid_label_rects, n, 0, coop_mid_iso_h);
}

/* Each label i is pre-rendered in row i of one buffer: solid plate, a
   thin frame, the text. */
static void coop_mid_ui_labels_render(void)
{
    TigRect rect;
    TigRect dirty;
    int i;

    if (coop_mid_label_vb == NULL) {
        coop_mid_label_vb = coop_mid_ui_vb_create(COOP_MID_LABEL_W_MAX, COOP_MID_LABEL_H * COOP_LABELS_MAX);
        if (coop_mid_label_vb == NULL) {
            return;
        }
    }
    for (i = 0; i < coop_mid_label_count; i++) {
        CoopMidLabel* l = &coop_mid_labels[i];
        int w = coop_mid_label_rects[i].w;
        tig_color_t frame = tig_color_make(l->r / 2, l->g / 2, l->b / 2);

        rect.x = 0;
        rect.y = i * COOP_MID_LABEL_H;
        rect.width = COOP_MID_LABEL_W_MAX;
        rect.height = COOP_MID_LABEL_H;
        tig_video_buffer_fill(coop_mid_label_vb, &rect, coop_mid_key);
        rect.width = w;
        tig_video_buffer_fill(coop_mid_label_vb, &rect, tig_color_make(16, 14, 12));
        rect.height = 1;
        tig_video_buffer_fill(coop_mid_label_vb, &rect, frame);
        rect.y = i * COOP_MID_LABEL_H + COOP_MID_LABEL_H - 1;
        tig_video_buffer_fill(coop_mid_label_vb, &rect, frame);
        rect.y = i * COOP_MID_LABEL_H;
        rect.width = 1;
        rect.height = COOP_MID_LABEL_H;
        tig_video_buffer_fill(coop_mid_label_vb, &rect, frame);
        rect.x = w - 1;
        tig_video_buffer_fill(coop_mid_label_vb, &rect, frame);
        rect.x = COOP_MID_LABEL_PAD;
        rect.y = i * COOP_MID_LABEL_H + 1;
        rect.width = w - 2 * COOP_MID_LABEL_PAD;
        rect.height = COOP_MID_LABEL_H - 2;
        tig_font_push(coop_mid_ui_font(l->r, l->g, l->b));
        tig_font_write(coop_mid_label_vb, l->text, &rect, &dirty);
        tig_font_pop();
    }
}

static void coop_mid_ui_labels_off(void)
{
    if (coop_mid_labels_on) {
        coop_mid_ui_labels_invalidate(); /* the map repaints over them */
        coop_mid_labels_on = false;
        coop_mid_label_count = 0;
    }
}

static void coop_mid_ui_labels_tick(unsigned int now_ms)
{
    CoopMidLabel old_labels[COOP_LABELS_MAX];
    CoopLabelRect old_rects[COOP_LABELS_MAX];
    int old_count;

    if (!coop_mid_ui_labels_wanted()) {
        coop_mid_ui_labels_off();
        return;
    }
    if (coop_mid_labels_on && (unsigned int)(now_ms - coop_mid_labels_ms) < COOP_MID_LABEL_REFRESH_MS) {
        return;
    }
    coop_mid_labels_ms = now_ms;
    old_count = coop_mid_labels_on ? coop_mid_label_count : 0;
    memcpy(old_labels, coop_mid_labels, sizeof(old_labels));
    memcpy(old_rects, coop_mid_label_rects, sizeof(old_rects));
    coop_mid_ui_labels_collect();
    if (coop_mid_labels_on && old_count == coop_mid_label_count
        && memcmp(old_rects, coop_mid_label_rects, sizeof(old_rects[0]) * (size_t)old_count) == 0) {
        int i;
        bool same = true;

        for (i = 0; i < old_count && same; i++) {
            same = old_labels[i].obj == coop_mid_labels[i].obj
                && strcmp(old_labels[i].text, coop_mid_labels[i].text) == 0;
        }
        if (same) {
            return; /* nothing moved: no repaint */
        }
    }
    if (old_count > 0) {
        int keep = coop_mid_label_count;

        {
            CoopLabelRect new_rects[COOP_LABELS_MAX];

            memcpy(new_rects, coop_mid_label_rects, sizeof(new_rects));
            memcpy(coop_mid_label_rects, old_rects, sizeof(old_rects));
            coop_mid_label_count = old_count;
            coop_mid_ui_labels_invalidate(); /* where the old ones were */
            memcpy(coop_mid_label_rects, new_rects, sizeof(new_rects));
            coop_mid_label_count = keep;
        }
    }
    if (!coop_mid_labels_on) {
        tig_debug_printf("CoopMiddle: labels: Alt held, %d label(s)\n", coop_mid_label_count);
    }
    coop_mid_labels_on = true;
    coop_mid_ui_labels_render();
    coop_mid_ui_labels_invalidate();
}

static void coop_mid_ui_labels_draw(GameDrawInfo* draw_info)
{
    TigRect rect;
    int i;

    if (!coop_mid_labels_on || coop_mid_label_vb == NULL) {
        return;
    }
    for (i = 0; i < coop_mid_label_count; i++) {
        if (coop_mid_label_rects[i].hidden) {
            continue;
        }
        rect.x = coop_mid_label_rects[i].x;
        rect.y = coop_mid_label_rects[i].y;
        rect.width = coop_mid_label_rects[i].w;
        rect.height = coop_mid_label_rects[i].h;
        coop_mid_ui_blit(draw_info, coop_mid_label_vb, &rect, 0, i * COOP_MID_LABEL_H);
    }
}

/* ---- F9 net HUD ---- */

#define COOP_MID_HUD_W 420
#define COOP_MID_HUD_H 16
#define COOP_MID_HUD_REFRESH_MS 500u
#define COOP_MID_HUD_LAG_MS 6000u /* longer than the 5 s status heartbeat */

static bool coop_mid_hud_on;
static bool coop_mid_hud_shown;
static unsigned int coop_mid_hud_ms;
static char coop_mid_hud_text[160];
static bool coop_mid_hud_lag;
static TigVideoBuffer* coop_mid_hud_vb;
static TigRect coop_mid_hud_rect;

static void coop_mid_ui_hud_area(TigRect* rect)
{
    rect->width = COOP_MID_HUD_W;
    rect->height = COOP_MID_HUD_H;
    rect->x = (coop_mid_iso_w - COOP_MID_HUD_W) / 2;
    if (rect->x < 0) {
        rect->x = 0;
    }
    rect->y = 4;
}

bool coop_middle_ui_hud_toggle(void)
{
    if (!coop_mid_ui_session()) {
        return false;
    }
    coop_mid_hud_on = !coop_mid_hud_on;
    coop_mid_hud_ms = 0;
    coop_mid_hud_text[0] = '\0';
    tig_debug_printf("CoopMiddle: net HUD %s (F9)\n", coop_mid_hud_on ? "on" : "off");
    return true;
}

static void coop_mid_ui_hud_format(const TigNetHudStats* st, char* out, size_t sz, bool* lag)
{
    bool ru = coop_lite_lang_ru();
    char rtt[48];
    char sync[48];

    *lag = st->since_rx_ms > COOP_MID_HUD_LAG_MS;
    if (!st->rtt_known) {
        snprintf(rtt, sizeof(rtt), "RTT ?");
    } else if (st->is_host) {
        snprintf(rtt, sizeof(rtt), ru ? "RTT %d мс (ср. %d)" : "RTT %d ms (avg %d)", st->rtt_ms, st->rtt_avg_ms);
    } else {
        snprintf(rtt, sizeof(rtt), ru ? "RTT %d мс" : "RTT %d ms", st->rtt_ms);
    }
    if (*lag) {
        snprintf(sync, sizeof(sync), ru ? "синхр. ОТСТАЁТ %.1f с" : "sync LAG %.1f s", st->since_rx_ms / 1000.0);
    } else {
        snprintf(sync, sizeof(sync), ru ? "синхр. OK" : "sync OK");
    }
    if (st->rtt_known) {
        snprintf(out, sz, ru ? "%s %d/%d | %s | потери %d%% | %s" : "%s %d/%d | %s | loss %d%% | %s",
            ru ? (st->is_host ? "Хост" : "Клиент") : (st->is_host ? "Host" : "Client"),
            st->active_players, st->max_players, rtt, st->loss_pct, sync);
    } else {
        snprintf(out, sz, "%s %d/%d | %s | %s",
            ru ? (st->is_host ? "Хост" : "Клиент") : (st->is_host ? "Host" : "Client"),
            st->active_players, st->max_players, rtt, sync);
    }
}

static void coop_mid_ui_hud_tick(unsigned int now_ms)
{
    TigNetHudStats st;
    char text[160];
    bool lag = false;
    bool want = coop_mid_hud_on && coop_mid_ui_session() && coop_mid_iso_window != TIG_WINDOW_HANDLE_INVALID
        && !mainmenu_ui_is_active();
    TigRect rect;
    TigRect dirty;

    if (!want) {
        if (coop_mid_hud_shown) {
            gamelib_invalidate_rect(&coop_mid_hud_rect);
            coop_mid_hud_shown = false;
        }
        if (!coop_mid_ui_session()) {
            coop_mid_hud_on = false;
        }
        return;
    }
    if (coop_mid_hud_shown && (unsigned int)(now_ms - coop_mid_hud_ms) < COOP_MID_HUD_REFRESH_MS) {
        return;
    }
    coop_mid_hud_ms = now_ms;
    if (!tig_net_get_hud_stats(&st)) {
        return;
    }
    coop_mid_ui_hud_format(&st, text, sizeof(text), &lag);
    if (coop_mid_hud_shown && strcmp(text, coop_mid_hud_text) == 0) {
        return;
    }
    if (lag != coop_mid_hud_lag) {
        tig_debug_printf("CoopMiddle: net HUD: %s\n", text);
    }
    snprintf(coop_mid_hud_text, sizeof(coop_mid_hud_text), "%s", text);
    coop_mid_hud_lag = lag;
    if (coop_mid_hud_vb == NULL) {
        coop_mid_hud_vb = coop_mid_ui_vb_create(COOP_MID_HUD_W, COOP_MID_HUD_H);
        if (coop_mid_hud_vb == NULL) {
            return;
        }
    }
    rect.x = 0;
    rect.y = 0;
    rect.width = COOP_MID_HUD_W;
    rect.height = COOP_MID_HUD_H;
    tig_video_buffer_fill(coop_mid_hud_vb, &rect, tig_color_make(16, 14, 12));
    rect.x = 4;
    rect.y = 1;
    rect.width = COOP_MID_HUD_W - 8;
    rect.height = COOP_MID_HUD_H - 2;
    tig_font_push(lag ? coop_mid_ui_font(240, 140, 60) : coop_mid_ui_font(215, 235, 255));
    tig_font_write(coop_mid_hud_vb, coop_mid_hud_text, &rect, &dirty);
    tig_font_pop();
    coop_mid_ui_hud_area(&coop_mid_hud_rect);
    coop_mid_hud_shown = true;
    gamelib_invalidate_rect(&coop_mid_hud_rect);
}

static void coop_mid_ui_hud_draw(GameDrawInfo* draw_info)
{
    if (coop_mid_hud_shown && coop_mid_hud_vb != NULL) {
        coop_mid_ui_blit(draw_info, coop_mid_hud_vb, &coop_mid_hud_rect, 0, 0);
    }
}

/* ---- M3: pause banner ---- */

#define COOP_MID_BANNER_H 18
#define COOP_MID_BANNER_W_MAX 520

static bool coop_mid_banner_shown;
static TigRect coop_mid_banner_rect;
static TigVideoBuffer* coop_mid_banner_vb;
static char coop_mid_banner_text[192];

static void coop_mid_ui_banner_hide(void)
{
    if (coop_mid_banner_shown) {
        gamelib_invalidate_rect(&coop_mid_banner_rect);
        coop_mid_banner_shown = false;
    }
}

static void coop_mid_ui_banner_tick(void)
{
    char name[64];
    char text[192];
    TigRect rect;
    TigRect dirty;
    tig_font_handle_t font;
    int w;
    tig_color_t frame;

    /* M5: the same banner carries the unified sleep round (pause first). */
    if (!coop_mid_ui_session() || coop_mid_iso_window == TIG_WINDOW_HANDLE_INVALID || mainmenu_ui_is_active()
        || (!coop_middle_is_paused() && !coop_middle_sleep_banner(text, sizeof(text)))) {
        coop_mid_ui_banner_hide();
        return;
    }
    if (coop_middle_is_paused()) {
        coop_middle_slot_name(coop_middle_paused_by(), name, sizeof(name));
        /* The game fonts have no em dash: " - " stands in for it. */
        snprintf(text, sizeof(text), coop_lite_lang_ru() ? "ПАУЗА (%s) - нажмите Pause для продолжения"
                                                         : "PAUSED (%s) - Press Pause to resume",
            name);
    }
    font = coop_mid_ui_font(240, 220, 160);
    w = coop_mid_ui_text_width(font, text) + 16;
    if (w > COOP_MID_BANNER_W_MAX) {
        w = COOP_MID_BANNER_W_MAX;
    }
    rect.width = w;
    rect.height = COOP_MID_BANNER_H;
    rect.x = (coop_mid_iso_w - w) / 2;
    if (rect.x < 0) {
        rect.x = 0;
    }
    rect.y = 4 + (coop_mid_hud_shown ? COOP_MID_HUD_H + 4 : 0); /* under the F9 HUD */
    if (coop_mid_banner_shown && strcmp(text, coop_mid_banner_text) == 0 && rect.x == coop_mid_banner_rect.x
        && rect.y == coop_mid_banner_rect.y && rect.width == coop_mid_banner_rect.width) {
        return;
    }
    if (coop_mid_banner_vb == NULL) {
        coop_mid_banner_vb = coop_mid_ui_vb_create(COOP_MID_BANNER_W_MAX, COOP_MID_BANNER_H);
        if (coop_mid_banner_vb == NULL) {
            return;
        }
    }
    coop_mid_ui_banner_hide(); /* the old spot repaints */
    snprintf(coop_mid_banner_text, sizeof(coop_mid_banner_text), "%s", text);
    coop_mid_banner_rect = rect;
    frame = tig_color_make(210, 170, 70);
    rect.x = 0;
    rect.y = 0;
    tig_video_buffer_fill(coop_mid_banner_vb, &rect, tig_color_make(20, 16, 12));
    rect.height = 1;
    tig_video_buffer_fill(coop_mid_banner_vb, &rect, frame);
    rect.y = COOP_MID_BANNER_H - 1;
    tig_video_buffer_fill(coop_mid_banner_vb, &rect, frame);
    rect.y = 0;
    rect.width = 1;
    rect.height = COOP_MID_BANNER_H;
    tig_video_buffer_fill(coop_mid_banner_vb, &rect, frame);
    rect.x = w - 1;
    tig_video_buffer_fill(coop_mid_banner_vb, &rect, frame);
    rect.x = 8;
    rect.y = 2;
    rect.width = w - 16;
    rect.height = COOP_MID_BANNER_H - 3;
    tig_font_push(font);
    tig_font_write(coop_mid_banner_vb, coop_mid_banner_text, &rect, &dirty);
    tig_font_pop();
    coop_mid_banner_shown = true;
    gamelib_invalidate_rect(&coop_mid_banner_rect);
    tig_debug_printf("CoopMiddle: banner: %s\n", coop_mid_banner_text);
}

static void coop_mid_ui_banner_draw(GameDrawInfo* draw_info)
{
    if (coop_mid_banner_shown && coop_mid_banner_vb != NULL) {
        coop_mid_ui_blit(draw_info, coop_mid_banner_vb, &coop_mid_banner_rect, 0, 0);
    }
}

/* ---- M3: map pings ---- */

#define COOP_MID_PING_CELL_W 120
#define COOP_MID_PING_LABEL_H 16
#define COOP_MID_PING_DIAMOND_H 44
#define COOP_MID_PING_CELL_H (COOP_MID_PING_LABEL_H + COOP_MID_PING_DIAMOND_H)
#define COOP_MID_PING_STEP_MS 150u
#define COOP_MID_TOWN_BLINK_MS 300u

typedef struct CoopMidPingDraw {
    TigRect rect; /* screen cell: label on top, the diamond below */
    int step; /* pulse phase */
    int kind;
    int label_w;
    char label[40];
} CoopMidPingDraw;

static CoopMidPingDraw coop_mid_ping_draw[COOP_PING_MAX];
static int coop_mid_ping_draw_n;
static TigVideoBuffer* coop_mid_ping_vb;
static unsigned int coop_mid_town_ms;
static bool coop_mid_town_had;

static void coop_mid_ui_pings_invalidate(void)
{
    int i;

    for (i = 0; i < coop_mid_ping_draw_n; i++) {
        gamelib_invalidate_rect(&coop_mid_ping_draw[i].rect);
    }
}

static void coop_mid_ui_pings_off(void)
{
    coop_mid_ui_pings_invalidate();
    coop_mid_ping_draw_n = 0;
}

/* A diamond outline (pct% of a tile) centred in a cell row. */
static void coop_mid_ui_diamond(int cell_y, int pct, int thick, tig_color_t color)
{
    int half_h = 20 * pct / 100;
    int half_w = 40 * pct / 100;
    int cx = COOP_MID_PING_CELL_W / 2;
    int cy = cell_y + COOP_MID_PING_LABEL_H + COOP_MID_PING_DIAMOND_H / 2;
    int r;
    TigRect rect;

    if (half_h < 2) {
        return;
    }
    for (r = -half_h; r <= half_h; r++) {
        int w = half_w * (half_h - (r < 0 ? -r : r)) / half_h;

        rect.y = cy + r;
        rect.height = 1;
        rect.width = thick;
        rect.x = cx - w - thick / 2;
        tig_video_buffer_fill(coop_mid_ping_vb, &rect, color);
        rect.x = cx + w - thick / 2;
        tig_video_buffer_fill(coop_mid_ping_vb, &rect, color);
    }
}

static void coop_mid_ui_pings_render(void)
{
    static const int k_pulse[4] = { 100, 86, 72, 86 };
    TigRect rect;
    TigRect dirty;
    int i;

    if (coop_mid_ping_vb == NULL) {
        coop_mid_ping_vb = coop_mid_ui_vb_create(COOP_MID_PING_CELL_W, COOP_MID_PING_CELL_H * COOP_PING_MAX);
        if (coop_mid_ping_vb == NULL) {
            return;
        }
    }
    for (i = 0; i < coop_mid_ping_draw_n; i++) {
        CoopMidPingDraw* d = &coop_mid_ping_draw[i];
        int y0 = i * COOP_MID_PING_CELL_H;
        bool danger = d->kind == COOP_PING_KIND_DANGER;
        tig_color_t outer = danger ? tig_color_make(235, 60, 40) : tig_color_make(250, 200, 60);
        tig_color_t inner = danger ? tig_color_make(255, 150, 90) : tig_color_make(60, 140, 255);
        int pct = k_pulse[d->step & 3];

        rect.x = 0;
        rect.y = y0;
        rect.width = COOP_MID_PING_CELL_W;
        rect.height = COOP_MID_PING_CELL_H;
        tig_video_buffer_fill(coop_mid_ping_vb, &rect, coop_mid_key);
        coop_mid_ui_diamond(y0, pct, 3, outer);
        coop_mid_ui_diamond(y0, pct * 70 / 100, 1, inner);
        /* [Name] plate */
        rect.width = d->label_w;
        rect.height = COOP_MID_PING_LABEL_H;
        rect.x = (COOP_MID_PING_CELL_W - d->label_w) / 2;
        rect.y = y0;
        tig_video_buffer_fill(coop_mid_ping_vb, &rect, tig_color_make(20, 16, 12));
        rect.x += 4;
        rect.y += 1;
        rect.width -= 8;
        rect.height -= 2;
        tig_font_push(danger ? coop_mid_ui_font(255, 120, 90) : coop_mid_ui_font(250, 210, 110));
        tig_font_write(coop_mid_ping_vb, d->label, &rect, &dirty);
        tig_font_pop();
    }
}

static void coop_mid_ui_pings_tick(unsigned int now_ms)
{
    CoopPingView views[COOP_PING_MAX];
    CoopMidPingDraw next[COOP_PING_MAX];
    int n = 0;
    int count = 0;
    int i;
    bool same;

    if (coop_mid_ui_session() && coop_mid_iso_window != TIG_WINDOW_HANDLE_INVALID && !mainmenu_ui_is_active()) {
        count = coop_middle_pings_get(views, COOP_PING_MAX, coop_middle_now_ms());
    }
    /* Town map: the ping cross blinks (wmap_ui.c draws it). */
    if (wmap_ui_is_town_mode() && (count > 0 || coop_mid_town_had)
        && (unsigned int)(now_ms - coop_mid_town_ms) >= COOP_MID_TOWN_BLINK_MS) {
        coop_mid_town_ms = now_ms;
        coop_mid_town_had = count > 0;
        wmap_ui_coop_town_refresh();
    }
    for (i = 0; i < count; i++) {
        CoopMidPingDraw* d = &next[n];
        int64_t sx;
        int64_t sy;
        int cx;
        int cy;

        location_xy(views[i].loc, &sx, &sy);
        cx = (int)sx + 40;
        cy = (int)sy + 20;
        if (cx < -COOP_MID_PING_CELL_W || cx > coop_mid_iso_w + COOP_MID_PING_CELL_W || cy < -COOP_MID_PING_CELL_H
            || cy > coop_mid_iso_h + COOP_MID_PING_CELL_H) {
            continue; /* off screen */
        }
        memset(d, 0, sizeof(*d));
        d->rect.x = cx - COOP_MID_PING_CELL_W / 2;
        d->rect.y = cy - COOP_MID_PING_DIAMOND_H / 2 - COOP_MID_PING_LABEL_H;
        d->rect.width = COOP_MID_PING_CELL_W;
        d->rect.height = COOP_MID_PING_CELL_H;
        d->step = (int)(views[i].age_ms / COOP_MID_PING_STEP_MS) & 3;
        d->kind = views[i].kind;
        snprintf(d->label, sizeof(d->label), "[%s]", views[i].name[0] != '\0' ? views[i].name : "?");
        d->label_w = coop_mid_ui_text_width(coop_mid_ui_font(250, 210, 110), d->label) + 8;
        if (d->label_w > COOP_MID_PING_CELL_W) {
            d->label_w = COOP_MID_PING_CELL_W;
        }
        n++;
    }
    same = n == coop_mid_ping_draw_n;
    for (i = 0; i < n && same; i++) {
        same = memcmp(&next[i].rect, &coop_mid_ping_draw[i].rect, sizeof(TigRect)) == 0
            && next[i].step == coop_mid_ping_draw[i].step && next[i].kind == coop_mid_ping_draw[i].kind
            && strcmp(next[i].label, coop_mid_ping_draw[i].label) == 0;
    }
    if (same) {
        return;
    }
    coop_mid_ui_pings_invalidate(); /* old spots repaint */
    memcpy(coop_mid_ping_draw, next, sizeof(next[0]) * (size_t)n);
    coop_mid_ping_draw_n = n;
    coop_mid_ui_pings_render();
    coop_mid_ui_pings_invalidate();
}

static void coop_mid_ui_pings_draw(GameDrawInfo* draw_info)
{
    int i;

    if (coop_mid_ping_vb == NULL) {
        return;
    }
    for (i = 0; i < coop_mid_ping_draw_n; i++) {
        coop_mid_ui_blit(draw_info, coop_mid_ping_vb, &coop_mid_ping_draw[i].rect, 0, i * COOP_MID_PING_CELL_H);
    }
}

/* ---- M7: off-screen arrows for fallen / unconscious teammates ---- */

#define COOP_MID_EDGE_N 7
#define COOP_MID_EDGE_PAD 28
#define COOP_MID_EDGE_H 20
#define COOP_MID_EDGE_W_MAX 220
#define COOP_MID_EDGE_ARROW 18

typedef struct CoopMidEdgeDraw {
    TigRect rect;
    bool dead; /* else unconscious */
    int octant;
    int text_w;
    char text[64];
} CoopMidEdgeDraw;

static CoopMidEdgeDraw coop_mid_edge_draw[COOP_MID_EDGE_N];
static int coop_mid_edge_draw_n;
static TigVideoBuffer* coop_mid_edge_vb;

static void coop_mid_ui_edges_invalidate(void)
{
    int i;

    for (i = 0; i < coop_mid_edge_draw_n; i++) {
        gamelib_invalidate_rect(&coop_mid_edge_draw[i].rect);
    }
}

static void coop_mid_ui_edges_off(void)
{
    coop_mid_ui_edges_invalidate();
    coop_mid_edge_draw_n = 0;
}

/* A solid triangle pointing to the octant, in a box at (x0, y0). */
static void coop_mid_ui_edge_arrow(int x0, int y0, int octant, tig_color_t color)
{
    static const int k_dir[8][2] = { { 10, 0 }, { 7, -7 }, { 0, -10 }, { -7, -7 }, { -10, 0 }, { -7, 7 }, { 0, 10 },
        { 7, 7 } };
    int c = COOP_MID_EDGE_ARROW / 2;
    int dx = k_dir[octant & 7][0];
    int dy = k_dir[octant & 7][1];
    /* tip = c + 0.7 d, base = c - 0.5 d +- 0.6 perp (perp = (-dy, dx)) */
    int tx = c * 10 + dx * 7;
    int ty = c * 10 + dy * 7;
    int ax = c * 10 - dx * 5 - dy * 6;
    int ay = c * 10 - dy * 5 + dx * 6;
    int bx = c * 10 - dx * 5 + dy * 6;
    int by = c * 10 - dy * 5 - dx * 6;
    int x;
    int y;
    TigRect rect;

    rect.width = 1;
    rect.height = 1;
    for (y = 0; y < COOP_MID_EDGE_ARROW; y++) {
        for (x = 0; x < COOP_MID_EDGE_ARROW; x++) {
            int px = x * 10 + 5;
            int py = y * 10 + 5;
            long d1 = (long)(px - bx) * (ty - by) - (long)(tx - bx) * (py - by);
            long d2 = (long)(px - tx) * (ay - ty) - (long)(ax - tx) * (py - ty);
            long d3 = (long)(px - ax) * (by - ay) - (long)(bx - ax) * (py - ay);
            bool neg = d1 < 0 || d2 < 0 || d3 < 0;
            bool pos = d1 > 0 || d2 > 0 || d3 > 0;

            if (!(neg && pos)) {
                rect.x = x0 + x;
                rect.y = y0 + y;
                tig_video_buffer_fill(coop_mid_edge_vb, &rect, color);
            }
        }
    }
}

static void coop_mid_ui_edges_render(void)
{
    TigRect rect;
    TigRect dirty;
    int i;

    if (coop_mid_edge_vb == NULL) {
        coop_mid_edge_vb = coop_mid_ui_vb_create(COOP_MID_EDGE_W_MAX, COOP_MID_EDGE_H * COOP_MID_EDGE_N);
        if (coop_mid_edge_vb == NULL) {
            return;
        }
    }
    for (i = 0; i < coop_mid_edge_draw_n; i++) {
        CoopMidEdgeDraw* d = &coop_mid_edge_draw[i];
        int y0 = i * COOP_MID_EDGE_H;
        uint8_t r = d->dead ? 220 : 180;
        uint8_t g = d->dead ? 60 : 130;
        uint8_t b = d->dead ? 60 : 230;
        tig_color_t frame = tig_color_make(r, g, b);

        rect.x = 0;
        rect.y = y0;
        rect.width = COOP_MID_EDGE_W_MAX;
        rect.height = COOP_MID_EDGE_H;
        tig_video_buffer_fill(coop_mid_edge_vb, &rect, coop_mid_key);
        rect.width = d->rect.width;
        tig_video_buffer_fill(coop_mid_edge_vb, &rect, frame); /* solid plate: frame ... */
        rect.x += 2;
        rect.y += 2;
        rect.width -= 4;
        rect.height -= 4;
        tig_video_buffer_fill(coop_mid_edge_vb, &rect, tig_color_make(20, 16, 14)); /* ... and a dark body */
        coop_mid_ui_edge_arrow(2, y0 + (COOP_MID_EDGE_H - COOP_MID_EDGE_ARROW) / 2, d->octant, frame);
        rect.x = COOP_MID_EDGE_ARROW + 4;
        rect.y = y0 + 3;
        rect.width = d->rect.width - COOP_MID_EDGE_ARROW - 6;
        rect.height = COOP_MID_EDGE_H - 4;
        tig_font_push(coop_mid_ui_font(r, g, b));
        tig_font_write(coop_mid_edge_vb, d->text, &rect, &dirty);
        tig_font_pop();
    }
}

static void coop_mid_ui_edges_tick(void)
{
    CoopMidEdgeDraw next[COOP_MID_EDGE_N];
    int64_t me = player_get_local_pc_obj();
    int64_t my_loc;
    int n = 0;
    int slot;
    int i;
    bool same;

    if (coop_mid_ui_session() && coop_mid_iso_window != TIG_WINDOW_HANDLE_INVALID && !mainmenu_ui_is_active()
        && me != OBJ_HANDLE_NULL && !wmap_ui_is_created()) {
        my_loc = obj_field_int64_get(me, OBJ_F_LOCATION);
        for (slot = 0; slot < 8 && n < COOP_MID_EDGE_N; slot++) {
            int64_t pc = sub_4A2B60(slot);
            CoopMidEdgeDraw* d = &next[n];
            bool dead;
            int64_t loc;
            int64_t sx;
            int64_t sy;
            int ex;
            int ey;
            int oct;
            int dist;
            int j;
            char name[48];

            if (pc == OBJ_HANDLE_NULL || pc == me || coop_subinst_slot_inside(slot)
                || (obj_field_int32_get(pc, OBJ_F_FLAGS) & (OF_OFF | OF_DESTROYED)) != 0) {
                continue;
            }
            dead = critter_is_dead(pc);
            if (!dead && critter_fatigue_current(pc) > 0) {
                continue;
            }
            loc = obj_field_int64_get(pc, OBJ_F_LOCATION);
            location_xy(loc, &sx, &sy);
            if (!coop_middle_edge_indicator((int)sx + 40, (int)sy + 20, coop_mid_iso_w, coop_mid_iso_h,
                    COOP_MID_EDGE_PAD, &ex, &ey, &oct)) {
                continue; /* on screen: the portrait badge says it */
            }
            memset(d, 0, sizeof(*d));
            coop_middle_slot_name(slot, name, sizeof(name));
            dist = (int)location_dist(my_loc, loc);
            snprintf(d->text, sizeof(d->text), "%s %s (%d)", dead ? "X" : "Z", name[0] != '\0' ? name : "?", dist);
            d->dead = dead;
            d->octant = oct;
            d->text_w = coop_mid_ui_text_width(coop_mid_ui_font(220, 60, 60), d->text);
            d->rect.width = d->text_w + COOP_MID_EDGE_ARROW + 10;
            if (d->rect.width > COOP_MID_EDGE_W_MAX) {
                d->rect.width = COOP_MID_EDGE_W_MAX;
            }
            d->rect.height = COOP_MID_EDGE_H;
            d->rect.x = ex - d->rect.width / 2;
            d->rect.y = ey - d->rect.height / 2;
            /* keep it inside the view, under the ones placed before */
            for (j = 0; j < n; j++) {
                TigRect tmp;

                if (tig_rect_intersection(&next[j].rect, &d->rect, &tmp) == TIG_OK) {
                    d->rect.y = next[j].rect.y + COOP_MID_EDGE_H + 2;
                }
            }
            if (d->rect.x < 0) {
                d->rect.x = 0;
            }
            if (d->rect.x + d->rect.width > coop_mid_iso_w) {
                d->rect.x = coop_mid_iso_w - d->rect.width;
            }
            if (d->rect.y + d->rect.height > coop_mid_iso_h) {
                d->rect.y = coop_mid_iso_h - d->rect.height;
            }
            if (d->rect.y < 0) {
                d->rect.y = 0;
            }
            n++;
        }
    }
    same = n == coop_mid_edge_draw_n;
    for (i = 0; i < n && same; i++) {
        same = memcmp(&next[i].rect, &coop_mid_edge_draw[i].rect, sizeof(TigRect)) == 0
            && next[i].dead == coop_mid_edge_draw[i].dead && next[i].octant == coop_mid_edge_draw[i].octant
            && strcmp(next[i].text, coop_mid_edge_draw[i].text) == 0;
    }
    if (same) {
        return;
    }
    coop_mid_ui_edges_invalidate(); /* old spots repaint */
    memcpy(coop_mid_edge_draw, next, sizeof(next[0]) * (size_t)n);
    coop_mid_edge_draw_n = n;
    coop_mid_ui_edges_render();
    coop_mid_ui_edges_invalidate();
}

static void coop_mid_ui_edges_draw(GameDrawInfo* draw_info)
{
    int i;

    if (coop_mid_edge_vb == NULL) {
        return;
    }
    for (i = 0; i < coop_mid_edge_draw_n; i++) {
        coop_mid_ui_blit(draw_info, coop_mid_edge_vb, &coop_mid_edge_draw[i].rect, 0, i * COOP_MID_EDGE_H);
    }
}

/* ---- M7: trade auto-close ---- */

static void coop_mid_ui_trade_watch(void)
{
    int64_t pc = player_get_local_pc_obj();
    int64_t partner = coop_middle_trade_partner();
    const char* why = NULL;

    if (partner == OBJ_HANDLE_NULL || !inven_ui_is_created()) {
        return;
    }
    /* review: a partner that left (or a reloaded PC) is a stale handle -
       nothing may read it; close cleanly. */
    if (pc == OBJ_HANDLE_NULL || !obj_handle_is_valid(pc) || !obj_handle_is_valid(partner)) {
        why = "partner / PC gone";
    } else if (coop_subinst_client_active()) {
        why = "solo instance";
    } else if (coop_middle_owt_local_active()) {
        why = "overworld travel";
    } else if (critter_is_dead(pc) || critter_is_dead(partner)) {
        why = "death";
    } else if (combat_critter_is_combat_mode_active(pc) || combat_critter_is_combat_mode_active(partner)
        || combat_turn_based_is_active()) {
        why = "combat";
    } else if (!coop_middle_trade_live(pc, partner)) {
        why = "out of range / gone";
    }
    if (why == NULL) {
        return;
    }
    /* a held item goes back first (a stale one is just dropped) */
    if (!inven_ui_drag_cancel_if_stale() && inven_ui_drag_item_obj_get() != OBJ_HANDLE_NULL) {
        sub_575930();
        intgame_refresh_cursor();
    }
    inven_ui_destroy();
    coop_middle_trade_local_end();
    coop_mid_ui_notice("Trade closed.", "Обмен закрыт.", false);
    tig_debug_printf("CoopMiddle: trade: window auto-closed (%s)\n", why);
}

/* Danger when a hostile NPC or a spotted trap is under the cursor. */
static bool coop_mid_ui_is_danger(int64_t pc, int64_t obj)
{
    int type;

    if (obj == OBJ_HANDLE_NULL || pc == OBJ_HANDLE_NULL) {
        return false;
    }
    type = obj_field_int32_get(obj, OBJ_F_TYPE);
    if (type == OBJ_TYPE_TRAP) {
        return trap_is_spotted(pc, obj);
    }
    if (type != OBJ_TYPE_NPC || critter_is_dead(obj) || coop_lite_party_no_fight(pc, obj)) {
        return false;
    }
    return obj_field_handle_get(obj, OBJ_F_NPC_COMBAT_FOCUS) != OBJ_HANDLE_NULL
        || reaction_translate(reaction_get(obj, pc)) >= REACTION_DISLIKE;
}

static bool coop_mid_ui_ping_here(TigMessage* msg)
{
    int64_t pc = player_get_local_pc_obj();
    int64_t hover;
    int64_t loc = 0;
    int kind = COOP_PING_KIND_LOOK;

    if (pc == OBJ_HANDLE_NULL || intgame_mode_get() != INTGAME_MODE_MAIN || mainmenu_ui_is_active()
        || inven_ui_is_created() || dialog_ui_is_local_pc_in_dialog() || !sub_5517A0(msg)) {
        return false;
    }
    hover = object_hover_obj_get();
    if (hover != OBJ_HANDLE_NULL && coop_mid_ui_is_danger(pc, hover)) {
        kind = COOP_PING_KIND_DANGER;
        loc = obj_field_int64_get(hover, OBJ_F_LOCATION);
    } else if (!intgame_get_location_under_cursor(&loc)) {
        return false;
    } else {
        ObjectList objects;
        ObjectNode* node;

        object_list_location(loc, OBJ_TM_NPC | OBJ_TM_TRAP, &objects);
        for (node = objects.head; node != NULL; node = node->next) {
            if (coop_mid_ui_is_danger(pc, node->obj)) {
                kind = COOP_PING_KIND_DANGER;
                break;
            }
        }
        object_list_destroy(&objects);
    }
    coop_middle_ping_send(loc, kind);
    return true;
}

/* ---- M8: host sleep-consent window and F10 cheat sheet ---- */

#define COOP_MID_CONSENT_W 400
#define COOP_MID_CONSENT_H 132
#define COOP_MID_HELP_W 560
#define COOP_MID_HELP_H 280

static tig_window_handle_t coop_mid_consent_win = TIG_WINDOW_HANDLE_INVALID;
static bool coop_mid_help_on;
static bool coop_mid_help_shown;
static TigRect coop_mid_help_rect;
static TigVideoBuffer* coop_mid_help_vb;
static TigRect coop_mid_agree_rect;
static TigRect coop_mid_refuse_rect;
static bool coop_mid_consent_rest;
static int coop_mid_consent_map;


static void coop_mid_win_destroy(tig_window_handle_t* win)
{
    if (win != NULL && *win != TIG_WINDOW_HANDLE_INVALID) {
        tig_window_destroy(*win);
        *win = TIG_WINDOW_HANDLE_INVALID;
    }
}

static void coop_mid_fill_box(tig_window_handle_t win, const TigRect* r, tig_color_t fill, tig_color_t frame)
{
    TigRect box = *r;

    tig_window_fill(win, &box, fill);
    tig_window_box(win, &box, frame);
}

static void coop_mid_win_text(tig_window_handle_t win, const char* text, TigRect* r, uint8_t r8, uint8_t g8, uint8_t b8)
{
    tig_font_push(coop_mid_ui_font(r8, g8, b8));
    tig_window_text_write(win, text, r);
    tig_font_pop();
}

static bool coop_mid_pt_in(const TigRect* r, int x, int y)
{
    return x >= r->x && y >= r->y && x < r->x + r->width && y < r->y + r->height;
}

void coop_middle_ui_sleep_consent_close(void)
{
    coop_mid_win_destroy(&coop_mid_consent_win);
}

static bool coop_mid_consent_filter(TigMessage* msg)
{
    int x;
    int y;

    if (msg == NULL || msg->type != TIG_MESSAGE_MOUSE) {
        return false;
    }
    if (msg->data.mouse.event != TIG_MESSAGE_MOUSE_LEFT_BUTTON_DOWN
        && msg->data.mouse.event != TIG_MESSAGE_MOUSE_LEFT_BUTTON_UP) {
        return true; /* swallow other clicks on the window */
    }
    if (msg->data.mouse.event == TIG_MESSAGE_MOUSE_LEFT_BUTTON_UP) {
        return true;
    }
    {
        TigWindowData wd;

        x = msg->data.mouse.x;
        y = msg->data.mouse.y;
        if (tig_window_data(coop_mid_consent_win, &wd) == TIG_OK) {
            x -= wd.rect.x;
            y -= wd.rect.y;
        }
    }
    if (coop_mid_pt_in(&coop_mid_agree_rect, x, y)) {
        coop_middle_ui_sleep_consent_close();
        if (coop_mid_consent_rest) {
            coop_middle_rest_key(true);
        } else {
            coop_middle_sleep_key(true);
        }
        return true;
    }
    if (coop_mid_pt_in(&coop_mid_refuse_rect, x, y)) {
        coop_middle_ui_sleep_consent_close();
        if (coop_mid_consent_rest) {
            coop_middle_rest_key(false);
        } else {
            coop_middle_sleep_key(false);
        }
        return true;
    }
    return true; /* click on the panel, not a button: swallow */
}

static void coop_mid_sleep_consent_open(const char* name, const char* mode, int ready, int total, bool rest)
{
    TigWindowData wd;
    TigRect r;
    char title[64];
    char body[192];
    char agree[48];
    char refuse[48];
    bool ru = coop_lite_lang_ru();
    int w = hrp_iso_window_width_get();
    int h = hrp_iso_window_height_get();

    bool proposal = !tig_net_is_host(); /* t411u: a client answers the host's proposal */

    if (!coop_mid_ui_inited || !coop_mid_ui_session() || mainmenu_ui_is_active()) {
        return;
    }
    coop_middle_ui_sleep_consent_close();
    coop_mid_consent_rest = rest;
    coop_mid_consent_map = map_current_map();
    memset(&wd, 0, sizeof(wd));
    wd.flags = TIG_WINDOW_MESSAGE_FILTER;
    wd.message_filter = coop_mid_consent_filter;
    wd.background_color = tig_color_make(20, 16, 12);
    wd.rect.width = COOP_MID_CONSENT_W;
    wd.rect.height = COOP_MID_CONSENT_H;
    wd.rect.x = w > wd.rect.width ? (w - wd.rect.width) / 2 : 0;
    wd.rect.y = h > wd.rect.height ? (h - wd.rect.height) / 2 : 0;
    if (tig_window_create(&wd, &coop_mid_consent_win) != TIG_OK) {
        coop_mid_consent_win = TIG_WINDOW_HANDLE_INVALID;
        tig_debug_printf("CoopMiddle: sleep consent window failed to create\n");
        return;
    }
    r.x = 0;
    r.y = 0;
    r.width = COOP_MID_CONSENT_W;
    r.height = COOP_MID_CONSENT_H;
    coop_mid_fill_box(coop_mid_consent_win, &r, tig_color_make(20, 16, 12), tig_color_make(180, 145, 80));
    if (ru) {
        snprintf(title, sizeof(title), proposal ? "Предложение отдохнуть" : "Запрос на сон");
        snprintf(body, sizeof(body), "%s предлагает отдохнуть (%s). Готовы: %d/%d",
            name != NULL && name[0] != '\0' ? name : "?", mode != NULL ? mode : "?", ready, total);
        snprintf(agree, sizeof(agree), "[ Согласиться (Y) ]");
        snprintf(refuse, sizeof(refuse), proposal ? "[ Отказаться (N) ]" : "[ Отказать (N) ]");
    } else {
        snprintf(title, sizeof(title), proposal ? "Rest Proposal" : "Sleep Request");
        snprintf(body, sizeof(body), proposal ? "%s proposes to rest (%s). Ready: %d/%d"
                                              : "%s wants to sleep (%s). Ready: %d/%d",
            name != NULL && name[0] != '\0' ? name : "?", mode != NULL ? mode : "?", ready, total);
        snprintf(agree, sizeof(agree), "[ Agree (Y) ]");
        snprintf(refuse, sizeof(refuse), "[ Refuse (N) ]");
    }
    r.x = 12;
    r.y = 8;
    r.width = COOP_MID_CONSENT_W - 24;
    r.height = 20;
    coop_mid_win_text(coop_mid_consent_win, title, &r, 220, 200, 140);
    r.y = 32;
    r.height = 36;
    coop_mid_win_text(coop_mid_consent_win, body, &r, 220, 210, 190);
    coop_mid_agree_rect.x = 24;
    coop_mid_agree_rect.y = 82;
    coop_mid_agree_rect.width = 170;
    coop_mid_agree_rect.height = 32;
    coop_mid_refuse_rect.x = 206;
    coop_mid_refuse_rect.y = 82;
    coop_mid_refuse_rect.width = 170;
    coop_mid_refuse_rect.height = 32;
    coop_mid_fill_box(coop_mid_consent_win, &coop_mid_agree_rect, tig_color_make(24, 36, 20), tig_color_make(60, 150, 60));
    coop_mid_fill_box(coop_mid_consent_win, &coop_mid_refuse_rect, tig_color_make(40, 16, 16), tig_color_make(170, 50, 50));
    r = coop_mid_agree_rect;
    r.x += 8;
    r.y += 8;
    r.width -= 16;
    r.height -= 12;
    coop_mid_win_text(coop_mid_consent_win, agree, &r, 180, 230, 160);
    r = coop_mid_refuse_rect;
    r.x += 8;
    r.y += 8;
    r.width -= 16;
    r.height -= 12;
    coop_mid_win_text(coop_mid_consent_win, refuse, &r, 230, 180, 160);
    tig_debug_printf("CoopMiddle: %s sleep-consent window opened (%s)\n", proposal ? "client" : "host",
        rest ? "rest" : "sleep");
}

void coop_middle_ui_help_close(void)
{
    if (coop_mid_help_shown) {
        gamelib_invalidate_rect(&coop_mid_help_rect);
        coop_mid_help_shown = false;
    }
    coop_mid_help_on = false;
}

static void coop_mid_help_write_col(const char* const* lines, int n, int x, int y, uint8_t r, uint8_t g, uint8_t b)
{
    TigRect rect;
    TigRect dirty;
    int i;

    tig_font_push(coop_mid_ui_font(r, g, b));
    for (i = 0; i < n; i++) {
        rect.x = x;
        rect.y = y + i * 16;
        rect.width = COOP_MID_HELP_W / 2 - 16;
        rect.height = 16;
        tig_font_write(coop_mid_help_vb, lines[i], &rect, &dirty);
    }
    tig_font_pop();
}

static void coop_mid_help_render(void)
{
    TigRect r;
    TigRect dirty;
    bool ru = coop_lite_lang_ru();
    const char* title = coop_middle_help_title(ru);
    const char* const* keys = NULL;
    const char* const* cmds = NULL;
    int keys_n = coop_middle_help_lines(ru, 0, &keys);
    int cmds_n = coop_middle_help_lines(ru, 1, &cmds);
    int w = coop_mid_iso_w > 0 ? coop_mid_iso_w : hrp_iso_window_width_get();
    int h = coop_mid_iso_h > 0 ? coop_mid_iso_h : hrp_iso_window_height_get();

    if (coop_mid_help_vb == NULL) {
        coop_mid_help_vb = coop_mid_ui_vb_create(COOP_MID_HELP_W, COOP_MID_HELP_H);
        if (coop_mid_help_vb == NULL) {
            return;
        }
    }
    r.x = 0;
    r.y = 0;
    r.width = COOP_MID_HELP_W;
    r.height = COOP_MID_HELP_H;
    tig_video_buffer_fill(coop_mid_help_vb, &r, tig_color_make(20, 16, 12));
    {
        tig_color_t frame = tig_color_make(180, 145, 80);
        TigRect e = r;
        e.height = 1;
        tig_video_buffer_fill(coop_mid_help_vb, &e, frame);
        e.y = r.height - 1;
        tig_video_buffer_fill(coop_mid_help_vb, &e, frame);
        e.y = 0;
        e.width = 1;
        e.height = r.height;
        tig_video_buffer_fill(coop_mid_help_vb, &e, frame);
        e.x = r.width - 1;
        tig_video_buffer_fill(coop_mid_help_vb, &e, frame);
    }
    r.x = 16;
    r.y = 10;
    r.width = COOP_MID_HELP_W - 32;
    r.height = 18;
    tig_font_push(coop_mid_ui_font(220, 200, 140));
    tig_font_write(coop_mid_help_vb, title, &r, &dirty);
    tig_font_pop();
    coop_mid_help_write_col(keys, keys_n, 16, 36, 220, 210, 190);
    coop_mid_help_write_col(cmds, cmds_n, COOP_MID_HELP_W / 2 + 4, 36, 220, 210, 190);
    coop_mid_help_rect.width = COOP_MID_HELP_W;
    coop_mid_help_rect.height = COOP_MID_HELP_H;
    coop_mid_help_rect.x = w > COOP_MID_HELP_W ? (w - COOP_MID_HELP_W) / 2 : 0;
    coop_mid_help_rect.y = h > COOP_MID_HELP_H ? (h - COOP_MID_HELP_H) / 2 : 0;
}

static void coop_mid_ui_help_draw(GameDrawInfo* draw_info)
{
    if (coop_mid_help_shown && coop_mid_help_vb != NULL) {
        coop_mid_ui_blit(draw_info, coop_mid_help_vb, &coop_mid_help_rect, 0, 0);
    }
}

bool coop_middle_ui_help_toggle(void)
{
    if (!coop_mid_ui_inited || !coop_mid_ui_session() || mainmenu_ui_is_active() || textedit_ui_is_focused()) {
        return false;
    }
    if (coop_mid_help_on) {
        coop_middle_ui_help_close();
        return true;
    }
    coop_mid_help_on = true;
    coop_mid_help_render();
    coop_mid_help_shown = coop_mid_help_vb != NULL;
    if (coop_mid_help_shown) {
        gamelib_invalidate_rect(&coop_mid_help_rect);
    }
    return true;
}

static bool coop_mid_help_hit(const TigMessage* msg)
{
    TigWindowData wd;
    int x;
    int y;

    if (!coop_mid_help_shown || msg == NULL || msg->type != TIG_MESSAGE_MOUSE) {
        return false;
    }
    x = msg->data.mouse.x;
    y = msg->data.mouse.y;
    if (coop_mid_iso_window != TIG_WINDOW_HANDLE_INVALID && tig_window_data(coop_mid_iso_window, &wd) == TIG_OK) {
        x -= wd.rect.x;
        y -= wd.rect.y;
    }
    return x >= coop_mid_help_rect.x && y >= coop_mid_help_rect.y
        && x < coop_mid_help_rect.x + coop_mid_help_rect.width
        && y < coop_mid_help_rect.y + coop_mid_help_rect.height;
}

static void coop_mid_ui_panels_reset(void)
{
    coop_middle_ui_sleep_consent_close();
    coop_middle_ui_help_close();
}

static bool coop_mid_host_in_combat_ui(void)
{
    int64_t pc = player_get_local_pc_obj();

    return combat_turn_based_is_active()
        || (pc != OBJ_HANDLE_NULL && combat_critter_is_combat_mode_active(pc));
}

static void coop_mid_ui_panels_tick(void)
{
    if (coop_mid_consent_win != TIG_WINDOW_HANDLE_INVALID) {
        if (!coop_mid_ui_session() || mainmenu_ui_is_active()
            || (coop_mid_consent_map != 0 && map_current_map() != coop_mid_consent_map)
            || coop_mid_host_in_combat_ui()) {
            coop_middle_ui_sleep_consent_close();
        }
    }
    if (coop_mid_help_on) {
        if (!coop_mid_ui_session() || mainmenu_ui_is_active()) {
            coop_middle_ui_help_close();
        }
    }
}


bool coop_middle_ui_world_event(TigMessage* msg)
{
    TigMessageMouseEvent ev;
    bool alt;

    if (!coop_mid_ui_inited || msg == NULL || !coop_mid_ui_session()) {
        return false;
    }
    if (msg->type == TIG_MESSAGE_KEYBOARD && !msg->data.keyboard.pressed && !textedit_ui_is_focused()
        && !mainmenu_ui_is_active()) {
        if (msg->data.keyboard.scancode == SDL_SCANCODE_F10) {
            return coop_middle_ui_help_toggle();
        }
        if (msg->data.keyboard.scancode == SDL_SCANCODE_ESCAPE) {
            if (coop_mid_help_on) {
                coop_middle_ui_help_close();
                return true;
            }
            if (coop_mid_consent_win != TIG_WINDOW_HANDLE_INVALID) {
                coop_middle_ui_sleep_consent_close();
                if (coop_mid_consent_rest) {
                    coop_middle_rest_key(false);
                } else {
                    coop_middle_sleep_key(false);
                }
                return true;
            }
        }
    }
    if (msg->type != TIG_MESSAGE_MOUSE) {
        return false;
    }
    ev = msg->data.mouse.event;
    if (coop_mid_help_hit(msg)) {
        return true; /* clicks on the F10 overlay stay on the panel */
    }
    alt = tig_kb_is_key_pressed(SDL_SCANCODE_LALT) || tig_kb_is_key_pressed(SDL_SCANCODE_RALT);
    if (ev == TIG_MESSAGE_MOUSE_MIDDLE_BUTTON_UP || (alt && ev == TIG_MESSAGE_MOUSE_RIGHT_BUTTON_UP)) {
        if (coop_mid_ui_ping_here(msg)) {
            return true;
        }
    } else if (alt && ev == TIG_MESSAGE_MOUSE_RIGHT_BUTTON_DOWN && sub_5517A0(msg)
        && intgame_mode_get() == INTGAME_MODE_MAIN) {
        return true; /* the ping fires on the release */
    }
    if (coop_middle_is_paused()
        && (ev == TIG_MESSAGE_MOUSE_LEFT_BUTTON_DOWN || ev == TIG_MESSAGE_MOUSE_RIGHT_BUTTON_DOWN
            || ev == TIG_MESSAGE_MOUSE_RIGHT_BUTTON_UP)
        && sub_5517A0(msg)) {
        coop_middle_orders_blocked(true); /* move / attack / cast / throw wait for the resume */
        return true;
    }
    return false;
}

void coop_middle_ui_draw(GameDrawInfo* draw_info)
{
    if (!coop_mid_ui_inited || draw_info == NULL || coop_mid_iso_window == TIG_WINDOW_HANDLE_INVALID) {
        return;
    }
    coop_mid_ui_labels_draw(draw_info);
    coop_mid_ui_pings_draw(draw_info);
    coop_mid_ui_edges_draw(draw_info); /* M7 */
    coop_mid_ui_hud_draw(draw_info);
    coop_mid_ui_banner_draw(draw_info);
    coop_mid_ui_help_draw(draw_info);
}

void coop_middle_ui_on_scroll(int dx, int dy)
{
    TigRect rect;
    int i;

    if (!coop_mid_ui_inited) {
        return;
    }
    /* The scroll moved the window pixels (overlays included) and repaints
       only the exposed strip: repaint the overlays and their shifted copies. */
    if (coop_mid_hud_shown) {
        gamelib_invalidate_rect(&coop_mid_hud_rect);
        rect = coop_mid_hud_rect;
        rect.x += dx;
        rect.y += dy;
        gamelib_invalidate_rect(&rect);
    }
    if (coop_mid_help_shown) {
        gamelib_invalidate_rect(&coop_mid_help_rect);
        rect = coop_mid_help_rect;
        rect.x += dx;
        rect.y += dy;
        gamelib_invalidate_rect(&rect);
    }
    if (coop_mid_banner_shown) {
        gamelib_invalidate_rect(&coop_mid_banner_rect);
        rect = coop_mid_banner_rect;
        rect.x += dx;
        rect.y += dy;
        gamelib_invalidate_rect(&rect);
    }
    for (i = 0; i < coop_mid_ping_draw_n; i++) {
        rect = coop_mid_ping_draw[i].rect;
        rect.x += dx;
        rect.y += dy;
        gamelib_invalidate_rect(&rect); /* the shifted copy; the tick moves the ping */
    }
    for (i = 0; i < coop_mid_edge_draw_n; i++) {
        rect = coop_mid_edge_draw[i].rect;
        rect.x += dx;
        rect.y += dy;
        gamelib_invalidate_rect(&rect); /* M7: the shifted copy of an arrow plate */
        gamelib_invalidate_rect(&coop_mid_edge_draw[i].rect);
    }
    if (coop_mid_labels_on) {
        for (i = 0; i < coop_mid_label_count; i++) {
            if (coop_mid_label_rects[i].hidden) {
                continue;
            }
            rect.x = coop_mid_label_rects[i].x + dx;
            rect.y = coop_mid_label_rects[i].y + dy;
            rect.width = coop_mid_label_rects[i].w;
            rect.height = coop_mid_label_rects[i].h;
            gamelib_invalidate_rect(&rect);
        }
        coop_mid_ui_labels_invalidate();
        coop_mid_labels_ms = 0; /* labels follow the map on the next tick */
    }
}

/* ---- M5: world map ally markers ---- */

static unsigned int coop_mid_wmap_serial;
static unsigned int coop_mid_wmap_ms;

static void coop_mid_ui_wmap_tick(unsigned int now_ms)
{
    CoopWorldMarker marks[8];
    int n;
    int i;
    bool blink = false;
    unsigned int serial;

    if (!wmap_ui_is_created() || (unsigned int)(now_ms - coop_mid_wmap_ms) < 150u) {
        return;
    }
    n = coop_middle_world_markers(marks, 8);
    for (i = 0; i < n; i++) {
        blink = blink || marks[i].encounter;
    }
    serial = coop_middle_world_markers_serial();
    if (serial != coop_mid_wmap_serial || blink) {
        coop_mid_wmap_serial = serial;
        coop_mid_wmap_ms = now_ms;
        wmap_ui_coop_refresh();
    }
}

/* ---- tick / lifecycle ---- */

static void coop_mid_ui_tick(unsigned int now_ms)
{
    uint8_t bits = 0;
    uint32_t sig;

    if (!coop_mid_ui_inited) {
        return;
    }
    if (!inven_ui_is_created()) {
        coop_middle_trade_local_end(); /* window closed (no-op if none) */
    }
    coop_mid_ui_trade_watch(); /* M7 */
    if (!coop_mid_ui_session()) {
        coop_mid_ui_panels_reset();
        coop_mid_ui_labels_off();
        coop_mid_ui_hud_tick(now_ms); /* hides it */
        coop_mid_ui_banner_tick();
        coop_mid_ui_pings_tick(now_ms);
        coop_mid_ui_edges_tick(); /* hides them */
        return;
    }
    if (inven_ui_is_created()) {
        bits |= COOP_STATUS_INVEN;
    }
    if (dialog_ui_is_local_pc_in_dialog()) {
        bits |= COOP_STATUS_DIALOG;
    }
    coop_middle_status_set_local(bits);
    sig = coop_mid_ui_badge_signature();
    if (sig != coop_mid_badge_sig) {
        coop_mid_badge_sig = sig;
        follower_ui_update(); /* portraits redraw with the new badges */
        wmap_ui_coop_town_refresh(); /* M7: dead teammates turn red on the town map */
    }
    coop_mid_ui_labels_tick(now_ms);
    coop_mid_ui_hud_tick(now_ms);
    coop_mid_ui_banner_tick(); /* after the HUD: it sits under it */
    coop_mid_ui_pings_tick(now_ms);
    coop_mid_ui_edges_tick(); /* M7 */
    coop_mid_ui_wmap_tick(now_ms); /* M5 */
    coop_mid_ui_panels_tick();
}

/* ---- T-48: native dialog window for a host-run (party) dialog ----------------
   The host runs the dialog engine for our PC; we only show its state in the
   game's own dialog window (intgame_dialog_*, NPC text bubble, portrait /
   examine line, voice) and send the answer as CHOOSE. No dialog script or
   dialog_ui_process_option ever runs here. */
static bool cmu_dlg_open;
static ObjectID cmu_dlg_npc;
static unsigned int cmu_dlg_line;
static int cmu_dlg_num;
static char cmu_dlg_opts[COOP_DIALOG_MAX_OPTIONS][COOP_DIALOG_OPT_MAX];

static int64_t cmu_dlg_npc_obj(void)
{
    return cmu_dlg_open ? obj_pool_perm_lookup(cmu_dlg_npc) : OBJ_HANDLE_NULL;
}

bool coop_middle_ui_native_dialog_open(void)
{
    if (cmu_dlg_open && !intgame_dialog_is_active()) {
        cmu_dlg_open = false; /* someone ended the dialog mode under us */
    }
    return cmu_dlg_open;
}

static void cmu_dlg_close(void)
{
    int64_t npc = cmu_dlg_npc_obj();

    if (!cmu_dlg_open) {
        return;
    }
    cmu_dlg_open = false;
    if (intgame_dialog_is_active()) {
        intgame_dialog_end();
    }
    if (npc != OBJ_HANDLE_NULL) {
        tb_expire_in(npc, TB_EXPIRE_DEFAULT);
    }
    dialog_ui_coop_speech(OBJ_HANDLE_NULL, OBJ_HANDLE_NULL, -1);
    tig_debug_printf("CoopMiddle: dialog: native window closed\n");
}

static bool cmu_dlg_filter(TigMessage* msg)
{
    int option;

    if (msg->type == TIG_MESSAGE_KEYBOARD && msg->data.keyboard.pressed
        && msg->data.keyboard.scancode == SDL_SCANCODE_ESCAPE) {
        if (!coop_lite_client_dialog_leave()) {
            cmu_dlg_close(); /* no longer the speaker: nothing to tell the host */
        }
        return true;
    }
    /* Enter opens the chat, as in the host's own dialog (PT77d). */
    switch (coop_lite_dialog_chat_route(true, textedit_ui_is_focused(), msg->type == TIG_MESSAGE_KEYBOARD,
        msg->type == TIG_MESSAGE_TEXT_INPUT,
        msg->type == TIG_MESSAGE_KEYBOARD && msg->data.keyboard.pressed && msg->data.keyboard.key == SDLK_RETURN)) {
    case 1:
        broadcast_ui_open();
        return true;
    case 2:
        textedit_ui_process_message(msg);
        return true;
    default:
        break;
    }
    option = intgame_dialog_get_option(msg);
    if (option < 0 || option >= cmu_dlg_num) {
        sub_5517A0(msg);
        return true;
    }
    if (coop_lite_client_dialog_vote(option)) {
        int64_t pc = player_get_local_pc_obj();

        if (pc != OBJ_HANDLE_NULL) {
            tb_add(pc, TB_TYPE_GREEN, cmu_dlg_opts[option]); /* our answer, as the game shows it */
            tb_expire_in(pc, TB_EXPIRE_DEFAULT);
        }
    }
    return true;
}

static bool cmu_dlg_show(const CoopDialogView* view, int64_t npc)
{
    int64_t pc = player_get_local_pc_obj();
    char str[2000];
    int i;

    if (pc == OBJ_HANDLE_NULL || npc == OBJ_HANDLE_NULL || view == NULL || !view->open) {
        return false;
    }
    if (cmu_dlg_open && !intgame_dialog_is_active()) {
        cmu_dlg_open = false;
    }
    if (!cmu_dlg_open) {
        if (intgame_dialog_is_active() || intgame_mode_get() != INTGAME_MODE_MAIN) {
            return false; /* another window / dialog is up: the panel shows it */
        }
        if (!intgame_dialog_begin(cmu_dlg_filter)) {
            return false;
        }
        cmu_dlg_open = true;
        cmu_dlg_line = 0;
        if (!intgame_is_compact_interface()) {
            str[0] = '\0';
            sub_57CD60(pc, npc, str);
            intgame_examine_object(pc, npc, str);
            object_hover_obj_set(npc);
        }
        tig_debug_printf("CoopMiddle: dialog: native window opened\n");
    }
    cmu_dlg_npc = obj_get_id(npc);
    if (view->line != cmu_dlg_line) {
        cmu_dlg_line = view->line;
        tb_remove(npc);
        tb_add(npc, TB_TYPE_WHITE, view->reply);
        tb_expire_in(npc, TB_EXPIRE_NEVER);
        dialog_ui_coop_speech(npc, pc, view->speech_id);
    }
    cmu_dlg_num = view->num_options;
    intgame_dialog_clear();
    for (i = 0; i < view->num_options && i < COOP_DIALOG_MAX_OPTIONS; i++) {
        memcpy(cmu_dlg_opts[i], view->options[i], sizeof(cmu_dlg_opts[i]));
        intgame_dialog_set_option(i, cmu_dlg_opts[i]);
    }
    return true;
}

/* T-48: a dialog result window on the speaking client (after the host ended
   the dialog). Presentation only: charedit is the passive NPC sheet; the
   schematic window crafts via PACKET_COOP_CRAFT; identify / repair pay on the
   host (packet 125, checked against the service the dialog opened). */
static bool cmu_dlg_result_open(int kind, int64_t pc, int64_t npc)
{
    if (intgame_mode_get() != INTGAME_MODE_MAIN) {
        return false;
    }
    switch (kind) {
    case COOP_DIALOG_RESULT_CHAREDIT:
        charedit_open(npc, CHAREDIT_MODE_PASSIVE);
        return true;
    case COOP_DIALOG_RESULT_SCHEMATIC:
        schematic_ui_toggle(npc, pc);
        return true;
    case COOP_DIALOG_RESULT_IDENTIFY:
        ui_show_inven_npc_identify(pc, npc);
        return inven_ui_is_created();
    case COOP_DIALOG_RESULT_REPAIR:
        return inven_ui_open(pc, npc, INVEN_UI_MODE_NPC_REPAIR) && inven_ui_is_created();
    default:
        return false;
    }
}

bool coop_middle_ui_init(GameInitInfo* init_info)
{
    coop_lite_set_native_dialog_hooks(cmu_dlg_show, cmu_dlg_close, coop_middle_ui_native_dialog_open);
    coop_lite_set_dialog_result_hook(cmu_dlg_result_open);
    coop_mid_ui_set_iso(init_info != NULL ? init_info->iso_window_handle : TIG_WINDOW_HANDLE_INVALID);
    coop_middle_set_ui_tick(coop_mid_ui_tick);
    coop_middle_set_sleep_consent(coop_mid_sleep_consent_open, coop_middle_ui_sleep_consent_close);
    coop_mid_ui_inited = true;
    return true;
}

void coop_middle_ui_exit(void)
{
    coop_middle_set_ui_tick(NULL);
    coop_middle_set_sleep_consent(NULL, NULL);
    coop_mid_ui_panels_reset();
    coop_mid_ui_fonts_destroy();
    if (coop_mid_label_vb != NULL) {
        tig_video_buffer_destroy(coop_mid_label_vb);
        coop_mid_label_vb = NULL;
    }
    if (coop_mid_hud_vb != NULL) {
        tig_video_buffer_destroy(coop_mid_hud_vb);
        coop_mid_hud_vb = NULL;
    }
    if (coop_mid_banner_vb != NULL) {
        tig_video_buffer_destroy(coop_mid_banner_vb);
        coop_mid_banner_vb = NULL;
    }
    if (coop_mid_ping_vb != NULL) {
        tig_video_buffer_destroy(coop_mid_ping_vb);
        coop_mid_ping_vb = NULL;
    }
    if (coop_mid_edge_vb != NULL) {
        tig_video_buffer_destroy(coop_mid_edge_vb);
        coop_mid_edge_vb = NULL;
    }
    if (coop_mid_help_vb != NULL) {
        tig_video_buffer_destroy(coop_mid_help_vb); /* t417u: leaked per session */
        coop_mid_help_vb = NULL;
    }
    coop_mid_help_shown = false;
    coop_mid_help_on = false;
    coop_mid_edge_draw_n = 0;
    coop_mid_banner_shown = false;
    coop_mid_ping_draw_n = 0;
    coop_mid_labels_on = false;
    coop_mid_label_count = 0;
    coop_mid_hud_shown = false;
    coop_mid_iso_window = TIG_WINDOW_HANDLE_INVALID;
    coop_mid_ui_inited = false;
}

void coop_middle_ui_reset(void)
{
    cmu_dlg_close(); /* T-48 */
    coop_middle_trade_local_end();
    coop_mid_ui_panels_reset();
    if (!coop_mid_ui_inited) {
        /* M7: also called from coop_middle_session_reset; nothing on screen */
        coop_mid_labels_on = false;
        coop_mid_label_count = 0;
        coop_mid_hud_on = false;
        coop_mid_hud_shown = false;
        coop_mid_banner_shown = false;
        coop_mid_ping_draw_n = 0;
        coop_mid_edge_draw_n = 0;
        return;
    }
    coop_mid_ui_labels_off();
    coop_mid_hud_on = false;
    if (coop_mid_hud_shown) {
        gamelib_invalidate_rect(&coop_mid_hud_rect);
        coop_mid_hud_shown = false;
    }
    coop_mid_ui_banner_hide();
    coop_mid_ui_pings_off();
    coop_mid_ui_edges_off(); /* M7 */
}

void coop_middle_ui_resize(GameResizeInfo* resize_info)
{
    if (!coop_mid_ui_inited || resize_info == NULL) {
        return;
    }
    coop_mid_ui_labels_off();
    coop_mid_ui_set_iso(resize_info->window_handle);
    coop_mid_hud_shown = false;
    coop_mid_banner_shown = false;
    coop_mid_ping_draw_n = 0;
    coop_mid_edge_draw_n = 0;
    /* t417u: the panel was placed for the old window size - F10 again
       re-renders it centred. */
    coop_mid_help_shown = false;
    coop_mid_help_on = false;
}
