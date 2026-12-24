#include "net/coop_upnp.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <SDL3/SDL_main.h>

#include "coop_paths.h"
#include "crash_handler.h"

#ifdef SDL_PLATFORM_WINDOWS
#include <direct.h>
#else
#include <unistd.h>
#endif

#include <tig/tig.h>

#include "game/ai.h"
#include "game/coop_lite.h"
#include "game/coop_manifest.h"
#include "game/coop_middle.h" /* Coop Middle M7 autosave */
#include "game/coop_menu.h"
#include "game/anim.h"
#include "game/combat.h"
#include "game/critter.h"
#include "game/descriptions.h"
#include "game/dialog.h"
#include "game/gamelib.h"
#include "game/gmovie.h"
#include "game/gsound.h"
#include "game/highres_config.h"
#include "net/tig_net.h"
#include "game/hrp.h"
#include "game/item.h"
#include "game/level.h"
#include "game/light_scheme.h"
#include "game/location.h"
#include "game/magictech.h"
#include "game/map.h"
#include "game/multiplayer.h"
#include "game/name.h"
#include "game/obj.h"
#include "game/object.h"
#include "game/path.h"
#include "game/player.h"
#include "game/proto.h"
#include "game/roof.h"
#include "game/script.h"
#include "game/scroll.h"
#include "game/spell.h"
#include "game/stat.h"
#include "game/tech.h"
#include "game/wallcheck.h"
#include "ui/charedit_ui.h"
#include "ui/dialog_ui.h"
#include "ui/gameuilib.h"
#include "ui/intgame.h"
#include "ui/iso.h"
#include "ui/logbook_ui.h"
#include "ui/mainmenu_ui.h"
#include "ui/textedit_ui.h"
#include "ui/wmap_rnd.h"
#include "ui/wmap_ui.h"

static void main_loop(void);
static void handle_mouse_scroll(void);
static void handle_keyboard_scroll(void);
static void build_cmd_line(char* dst, size_t size, int argc, char** argv);

/* 0 = no coop mode, 1 = -host, 2 = -join (window title). */
static int coop_cli_mode;

/* Exact argv token "name" (value = next token unless it is another switch)
   or "name=value". */
static bool coop_arg_find(int argc, char** argv, const char* name, const char** value)
{
    size_t len = strlen(name);
    int i;

    for (i = 1; i < argc; i++) {
        if (SDL_strncasecmp(argv[i], name, len) != 0) {
            continue;
        }
        if (argv[i][len] == '\0') {
            if (value != NULL) {
                *value = (i + 1 < argc && argv[i + 1][0] != '-') ? argv[i + 1] : NULL;
            }
            return true;
        }
        if (argv[i][len] == '=') {
            if (value != NULL) {
                *value = argv[i][len + 1] != '\0' ? argv[i] + len + 1 : NULL;
            }
            return true;
        }
    }
    return false;
}

/* PT77q: keep the window alive during a blocking connect, and let Esc
   abort the current attempt immediately (the menu then cancels wait). */
static bool coop_connect_wait_pump(void)
{
    const bool* keys;

    SDL_PumpEvents();
    keys = SDL_GetKeyboardState(NULL);
    return keys != NULL && keys[SDL_SCANCODE_ESCAPE];
}

// 0x59A040
static float gamma = 1.0f;

// 0x5CFF00
static int dword_5CFF00;

// 0x401000
int main(int argc, char** argv)
{
    TigInitInfo init_info;
    TigVideoScreenshotSettings screenshotter;
    GameInitInfo game_init_info;
    const HighResConfig* highres_config;
    char* pch;
    int value;
    tig_art_id_t cursor_art_id;
    int64_t pc_starting_location;
    char msg[80];

#if SDL_PLATFORM_MACOS
    chdir(SDL_GetBasePath());
#elif SDL_PLATFORM_IOS
    chdir(SDL_GetUserFolder(SDL_FOLDER_DOCUMENTS));
#elif SDL_PLATFORM_ANDROID
    chdir(SDL_GetPrefPath("com.alexbatalov", "arcanumce"));
#endif

    // Convert args array to WinMain-like lpCmdLine.
    char lpCmdLine[260];
    build_cmd_line(lpCmdLine, sizeof(lpCmdLine), argc, argv);

    /* PT68: a coop host / client writes its saves, settings, log and crash
       files under coop\host\ or coop\client\ of this one game folder. */
    coop_paths_set_role(coop_paths_role_from_args(argc, argv));

    /* PT23: -log <path> mirrors every debug line into a file (from argv:
       lpCmdLine is lowercased and length-capped). */
    {
        bool log_set = false;

        for (int i = 1; i + 1 < argc; i++) {
            if (SDL_strcasecmp(argv[i], "-log") == 0) {
                tig_debug_set_log_file(argv[i + 1]);
                log_set = true;
                break;
            }
        }
        if (!log_set && getenv("ARCANUM_LOG_FILE") == NULL && coop_paths_role() != COOP_PATHS_ROLE_NONE) {
            static char coop_log[128];

            /* PT70: the role folder first; without it keep the old log. */
            if (!coop_paths_ensure_dir()) {
                coop_paths_set_role(COOP_PATHS_ROLE_NONE);
                tig_debug_set_log_file(coop_paths_role_from_args(argc, argv) == COOP_PATHS_ROLE_HOST ? "coop_host.log" : "coop_client.log");
            } else if (coop_paths_join(coop_log, sizeof(coop_log),
                    coop_paths_role() == COOP_PATHS_ROLE_HOST ? "coop_host.log" : "coop_client.log")) {
                tig_debug_set_log_file(coop_log);
            }
        }
    }

#ifndef COOP_BUILD_SHA
#define COOP_BUILD_SHA "unknown"
#endif
#define COOP_VERSION "1.1" /* Arcanum CO-OP release version */
    /* PT28: which build is this (first log line, window title). */
    tig_debug_printf("Arcanum COOP build %s\n", COOP_BUILD_SHA);
    tig_debug_printf("Arcanum CO-OP version %s\n", COOP_VERSION);
    { /* PT70: where we run (the Arcanum data must be in this folder) */
        char* cwd = SDL_GetCurrentDirectory();

        tig_debug_printf("Working folder: %s\n", cwd != NULL ? cwd : "?");
        SDL_free(cwd);
    }
    crash_handler_install(COOP_BUILD_SHA); /* PT56a */
    if (coop_paths_role() != COOP_PATHS_ROLE_NONE) {
        crash_handler_set_subdir(coop_paths_dir()); /* PT68 */
        tig_debug_printf("Coop: role folder %s\\ (saves, settings, log, crash files)\n", coop_paths_dir());
    }
    /* PT56a: ARCANUM_CRASH_TEST=1 crashes on purpose (checks the report). */
    if (getenv("ARCANUM_CRASH_TEST") != NULL && getenv("ARCANUM_CRASH_TEST")[0] == '1') {
        tig_debug_printf("ARCANUM_CRASH_TEST: crashing on purpose\n");
        *(volatile int*)(uintptr_t)0x10 = 1;
    } else if (getenv("ARCANUM_CRASH_TEST") != NULL && getenv("ARCANUM_CRASH_TEST")[0] == '2') {
        tig_debug_printf("ARCANUM_CRASH_TEST: abort on purpose\n");
        abort();
    }

    highres_config_load();
    highres_config = highres_config_get();

    init_info.texture_width = 1024;
    init_info.texture_height = 1024;
    init_info.flags = 0;

    if (highres_config->show_fps) {
        init_info.flags |= TIG_INITIALIZE_FPS;
    }

    pch = lpCmdLine;
    while (*pch != '\0') {
        *pch = (char)(unsigned char)SDL_tolower(*(unsigned char*)pch);
        pch++;
    }

    if (strstr(lpCmdLine, "-fps") != NULL) {
        init_info.flags |= TIG_INITIALIZE_FPS;
    }

    if (strstr(lpCmdLine, "-nosound") != NULL) {
        init_info.flags |= TIG_INITIALIZE_NO_SOUND;
    }

    pch = strstr(lpCmdLine, "-vidfreed");
    if (pch != NULL) {
        value = atoi(pch + 8);
        if (value > 0) {
            tig_art_cache_set_video_memory_fullness(value);
        }
    }

    if (strstr(lpCmdLine, "-animcatchup") != NULL) {
        anim_catch_up_enable();
    }

    if (strstr(lpCmdLine, "-animdebug") != NULL) {
        anim_debug_enable();
    }

    if (strstr(lpCmdLine, "-norandom") != NULL) {
        wmap_rnd_disable();
    }

    sub_549A70();

    // NOTE: These were original switches to set cheat level. They were removed
    // from Arcanum release version.
    if (strstr(lpCmdLine, "-2680") != NULL) {
        gamelib_cheat_level_set(1);
    }

    if (strstr(lpCmdLine, "-0897") != NULL) {
        gamelib_cheat_level_set(2);
    }

    if (strstr(lpCmdLine, "-4637") != NULL) {
        gamelib_cheat_level_set(3);
    }

    /* Coop Lite: inactive unless -coop. Optional -host [port] / -join host[:port].
       Review PT24: whole argv tokens, not substrings of lpCmdLine (a -log
       path like D:\\my-coop-host\\x.log must not switch modes). */
    coop_cli_mode = 0;
    coop_menu_set_args(argc, argv); /* PT33: the main menu relaunches with -host / -join */
    if (coop_arg_find(argc, argv, "-coop", NULL)) {
        const char* val = NULL;

        tig_net_set_coop_enabled(true);
        {
            const char* dc = NULL;
            const char* env = getenv("ARCANUM_COOP_DATACHECK");

            coop_manifest_install(coop_manifest_mode_parse(
                coop_arg_find(argc, argv, "-datacheck", &dc) && dc != NULL ? dc : env, COOP_DATACHECK_WARN));
        }
        tig_net_set_connect_wait(coop_connect_wait_pump);
        if (coop_arg_find(argc, argv, "-host", &val)) {
            int port = TIG_NET_DEFAULT_PORT;

            if (val != NULL && *val >= '0' && *val <= '9') {
                port = atoi(val);
            }
            tig_net_configure_host(port);
            coop_cli_mode = 1;
            tig_debug_printf("Coop: will host on port %d\n", port);
        } else if (coop_arg_find(argc, argv, "-join", &val)) {
            char hostbuf[256] = { 0 };
            int port = TIG_NET_DEFAULT_PORT;
            char* colon;

            if (val == NULL || sscanf(val, "%255s", hostbuf) != 1 || hostbuf[0] == '\0') {
                tig_debug_printf("Coop: -join needs host[:port] - not joining\n");
            } else {
                /* IPv4 / hostname only: ENet here has no IPv6. */
                colon = strchr(hostbuf, ':');
                if (colon != NULL) {
                    *colon = '\0';
                    port = atoi(colon + 1);
                }
                tig_net_configure_join(hostbuf, port);
                coop_menu_remember_address(val); /* PT33: the menu's Join reuses it */
                coop_cli_mode = 2;
                tig_debug_printf("Coop: will join %s:%d\n", hostbuf, port);
            }
        }
    }

    pch = strstr(lpCmdLine, "-pathlimit");
    if (pch != NULL) {
        value = atoi(pch + 10);
        if (value > 0) {
            path_set_limit(value);
        }
    }

    pch = strstr(lpCmdLine, "-pathtimelimit");
    if (pch != NULL) {
        value = atoi(pch + 14); // FIX: Length was wrong (10).
        if (value > 0) {
            path_set_time_limit(value);
        }
    }

    if (strstr(lpCmdLine, "-fullscreen") != NULL) {
        intgame_set_fullscreen();
        intgame_toggle_interface();
    }

    pch = strstr(lpCmdLine, "-patchlvl");
    if (pch != NULL) {
        gamelib_patch_lvl_set(pch + 9);
    }

    init_info.width = highres_config->width;
    init_info.height = highres_config->height;
    init_info.bpp = 32;
    init_info.art_file_path_resolver = name_resolve_path;
    init_info.art_id_reset_func = name_normalize_aid;
    init_info.sound_file_path_resolver = gsound_resolve_path;

    if (highres_config->windowed) {
        init_info.flags |= TIG_INITIALIZE_WINDOWED;
    }

    // NOTE: The `window` switch is borrowed from ToEE.
    if (strstr(lpCmdLine, "-window") != NULL) {
        init_info.flags |= TIG_INITIALIZE_WINDOWED;
    }

    // NOTE: The `geometry` switch is also borrowed from ToEE, but the
    // implementation is different (original implementaion is wrong).
    pch = strstr(lpCmdLine, "-geometry");
    if (pch != NULL) {
        int width;
        int height;

        if (sscanf(pch + 10, "%dx%d", &width, &height) == 2) {
            init_info.width = width;
            init_info.height = height;
        }
    }

    // Specify window name.
    init_info.flags |= TIG_INITIALIZE_SET_WINDOW_NAME;
    init_info.window_name = "Arcanum: Of Steamworks & Magick Obscura - Community Edition";
    /* Coop: say which side this window is (PT18 GUI: a desktop tester
       drove the host window believing it was the client's). */
    if (coop_cli_mode == 1) {
        init_info.window_name = "Arcanum CE - CO-OP HOST [" COOP_BUILD_SHA "]";
    } else if (coop_cli_mode == 2) {
        init_info.window_name = "Arcanum CE - CO-OP CLIENT [" COOP_BUILD_SHA "]";
    }

    /* PT56a: crash_handler_install (top of main) replaces PT31 crash_log. */

    if (tig_init(&init_info) != TIG_OK) {
        /* PT70: say why and exit non-zero, so the launcher reports it. */
        tig_debug_printf("Startup failed: TIG init (is the Arcanum data - tig.dat, arcanum1.dat, modules\\ - in the working folder?)\n");
        return EXIT_FAILURE;
    }

    if (!coop_paths_mount()) { /* PT68 */
        tig_debug_printf("Coop: could not mount %s - saves go to the shared folder\n", coop_paths_dir());
    }

    screenshotter.key = SDL_SCANCODE_F12;
    screenshotter.field_4 = 0;
    tig_video_screenshot_set_settings(&screenshotter);

    intgame_set_iso_window_width(init_info.width);
    intgame_set_iso_window_height(init_info.height);
    if (!intgame_create_iso_window(&(game_init_info.iso_window_handle))) {
        coop_upnp_stop(); /* PT52g: before SDL quits; atexit stays as guard */
        tig_exit();
        return EXIT_SUCCESS; // FIXME: Should be `EXIT_FAILURE`.
    }

    tig_mouse_hide();

    game_init_info.editor = false;
    game_init_info.invalidate_rect_func = iso_invalidate_rect;
    game_init_info.draw_func = iso_redraw;

    if (!gamelib_init(&game_init_info)) {
        tig_window_destroy(game_init_info.iso_window_handle);
        coop_upnp_stop(); /* PT52g: before SDL quits; atexit stays as guard */
        tig_exit();
        return EXIT_SUCCESS; // FIXME: Should be `EXIT_FAILURE`.
    }

    if (strstr(lpCmdLine, "-dialogcheck") != NULL) {
        dialog_check();
    }

    if (strstr(lpCmdLine, "-dialognumber") != NULL) {
        dialog_enable_numbers();
    }

    if (strstr(lpCmdLine, "-gendercheck") != NULL) {
        map_enable_gender_check();
    }

    pch = strstr(lpCmdLine, "-scrollfps:");
    if (pch != NULL) {
        value = atoi(pch + 11);
        scroll_fps_set(value);
    } else {
        scroll_fps_set(highres_config->scroll_fps);
    }

    pch = strstr(lpCmdLine, "-scrolldist:");
    if (pch != NULL) {
        value = atoi(pch + 12);
        scroll_distance_set(value);
    } else {
        scroll_distance_set(highres_config->scroll_dist);
    }

    pch = strstr(lpCmdLine, "-mod:");
    if (pch != NULL) {
        gamelib_default_module_name_set(pch + 5);
    }

    tig_art_interface_id_create(0, 0, 0, 0, &cursor_art_id);
    tig_mouse_cursor_set_art_id(cursor_art_id);

    if (!gameuilib_init(&game_init_info)) {
        gameuilib_exit();
        tig_window_destroy(game_init_info.iso_window_handle);
        coop_upnp_stop(); /* PT52g: before SDL quits; atexit stays as guard */
        tig_exit();
        return EXIT_SUCCESS; // FIXME: Should be `EXIT_FAILURE`.
    }

    if (tig_net_is_coop_enabled()) {
        if (!multiplayer_start()) {
            tig_debug_printf("Coop: multiplayer_start failed\n");
        }
    }

    if (!gamelib_mod_load(gamelib_default_module_name_get())) {
        tig_debug_printf("Error loading default module %s\n",
            gamelib_default_module_name_get());
        // FIXME: Missing graceful shutdown sequence.
        return EXIT_SUCCESS; // FIXME: Should be `EXIT_FAILURE`.
    }

    if (!gameuilib_mod_load()) {
        tig_debug_printf("Error loading UI module data\n");
        // FIXME: Missing graceful shutdown sequence.
        return EXIT_SUCCESS; // FIXME: Should be `EXIT_FAILURE`.
    }

    if (highres_config->intro) {
        gmovie_play(8, GAME_MOVIE_NO_FINAL_FLIP, 0);
    }

    if (!mainmenu_ui_handle()) {
        gameuilib_exit();
        gamelib_exit();
        coop_upnp_stop(); /* PT52g: before SDL quits; atexit stays as guard */
        tig_exit();
        tig_memory_print_stats(TIG_MEMORY_STATS_PRINT_ALL_BLOCKS);
        return EXIT_SUCCESS; // FIXME: Should be `EXIT_FAILURE`.
    }

    if (strstr(lpCmdLine, "-logcheck") != NULL) {
        logbook_ui_check();
    }

    tig_debug_printf("[Beginning Game]\n");

    pc_starting_location = obj_field_int64_get(player_get_local_pc_obj(), OBJ_F_LOCATION);
    snprintf(msg, sizeof(msg),
        "Player Start Position: x: %d, y: %d",
        (int)LOCATION_GET_X(pc_starting_location),
        (int)LOCATION_GET_Y(pc_starting_location));
    tig_debug_printf("%s\n", msg);

    crash_handler_exit_guard(true); /* PT80: exit() in play = fatal */
    main_loop();
    crash_handler_exit_guard(false);

    gameuilib_mod_unload();
    gamelib_mod_unload();
    gameuilib_exit();
    gamelib_exit();
    tig_exit();
    tig_memory_print_stats(TIG_MEMORY_STATS_PRINT_ALL_BLOCKS);

    return EXIT_SUCCESS;
}

// 0x401560
void main_loop(void)
{
    int64_t location;
    int64_t pc_obj;
    tig_art_id_t art_id;
    bool enable_profiler = false;
    bool disable_profiler = false;
    bool output_profile_data = false;
    TigMessage message;
    int index;
    TigMouseState mouse_state;
    int64_t mouse_loc;
    char version_str[80];
    char mouse_state_str[20];
    char story_state_str[80];

    // TODO: Figure out if this is really needed.
#if 0
    if (!location_at(400, 200, &location)) {
        return;
    }
#endif

    pc_obj = player_get_local_pc_obj();
    location = obj_field_int64_get(pc_obj, OBJ_F_LOCATION);
    sub_43E770(pc_obj, location, 0, 0);
    location_origin_set(location);

    art_id = obj_field_int32_get(pc_obj, OBJ_F_CURRENT_AID);
    art_id = tig_art_id_frame_set(art_id, 0);
    art_id = tig_art_id_anim_set(art_id, 0);
    object_set_current_aid(pc_obj, art_id);

    object_flags_unset(pc_obj, OF_OFF);
    sub_430460();
    iso_interface_refresh();
    intgame_draw_bar(INTGAME_BAR_HEALTH);
    intgame_draw_bar(INTGAME_BAR_FATIGUE);

    while (1) {
        if (enable_profiler) {
            intgame_message_window_display_str(-1, "Enabling profiler...\n");
            enable_profiler = false;
        }

        if (disable_profiler) {
            intgame_message_window_display_str(-1, "Disabling profiler...\n");
            disable_profiler = false;
        }

        if (output_profile_data) {
            intgame_message_window_display_str(-1, "Outputing profile data...\n");
            output_profile_data = false;
        }

        tig_ping();
        gamelib_ping();

        /* Coop Lite: party-wipe reload / dev save, outside gamelib_ping. */
        {
            char coop_save[TIG_MAX_PATH];

            if (coop_lite_take_reload_request(coop_save, sizeof(coop_save))) {
                if (!mainmenu_ui_coop_reload_save(coop_save)) {
                    coop_lite_reload_failed();
                }
                continue;
            }
            {
                char sreq_slot[16];
                char sreq_desc[64];

                if (coop_lite_take_client_save_request(sreq_slot, sizeof(sreq_slot), sreq_desc, sizeof(sreq_desc))) {
                    /* PT61: a client's F7, saved on the host in that player's own slot */
                    coop_lite_client_save_done(gamelib_save(sreq_slot, sreq_desc));
                }
            }
            {
                char as_slot[16];
                char as_desc[48];

                /* Coop Middle M7: host autosave at the same safe point. */
                if (coop_middle_take_autosave(as_slot, sizeof(as_slot), as_desc, sizeof(as_desc))) {
                    coop_middle_autosave_done(gamelib_save(as_slot, as_desc));
                }
            }
            if (coop_lite_take_dev_save_request()) {
                coop_lite_export_local_character();
                tig_debug_printf("CoopLite: dev save Slot9990: %s\n",
                    gamelib_save("Slot9990", "Coop dev save") ? "ok" : "FAILED");
            }
        }

        iso_redraw();
        tig_window_display();

        pc_obj = player_get_local_pc_obj();

        while (tig_message_dequeue(&message) == TIG_OK) {
            if (message.type == TIG_MESSAGE_QUIT
                && mainmenu_ui_confirm_quit() == TIG_WINDOW_MODAL_DIALOG_CHOICE_OK) {
                mainmenu_ui_reset();
                return;
            }

            if (message.type == TIG_MESSAGE_REDRAW) {
                gamelib_redraw();
            }

            intgame_process_event(&message);

            if (gameuilib_wants_mainmenu()) {
                mainmenu_ui_start(MM_TYPE_DEFAULT);
                if (!mainmenu_ui_handle()) {
                    return;
                }
            }

            if (intgame_mode_supports_scrolling(intgame_mode_get())) {
                handle_keyboard_scroll();
            }

            if (message.type == TIG_MESSAGE_KEYBOARD) {
                // CE: Toggle highlight mode when Left Alt is pressed.
                if (message.data.keyboard.scancode == SDL_SCANCODE_LALT) {
                    object_highlight_mode_set(message.data.keyboard.pressed);
                }

                if (!message.data.keyboard.pressed) {
                    switch (message.data.keyboard.scancode) {
                    case SDL_SCANCODE_ESCAPE: {
                        IntgameMode esc_mode = intgame_mode_get();
                        if (esc_mode != INTGAME_MODE_MAIN
                            && esc_mode != INTGAME_MODE_DIALOG
                            && esc_mode != INTGAME_MODE_BARTER) {
                            intgame_mode_set(INTGAME_MODE_MAIN);
                            break;
                        }
                        if (tig_net_is_coop_enabled()) {
                            tig_debug_printf("Main: Esc menu: dialog=%d wmap=%d tb=%d mode=%d\n",
                                dialog_ui_is_local_pc_in_dialog() ? 1 : 0,
                                wmap_ui_is_created() ? 1 : 0,
                                combat_turn_based_is_active() ? 1 : 0,
                                (int)esc_mode);
                        }
                        if (dialog_ui_is_local_pc_in_dialog()
                            || wmap_ui_is_created()
                            || (combat_turn_based_is_active()
                                && player_get_local_pc_obj() != combat_turn_based_whos_turn_get())) {
                            mainmenu_ui_start(MM_TYPE_IN_PLAY_LOCKED);
                        } else {
                            mainmenu_ui_start(MM_TYPE_IN_PLAY);
                        }
                        if (!mainmenu_ui_handle()) {
                            return;
                        }
                        break;
                    }
                    case SDL_SCANCODE_F10:
                        intgame_toggle_interface();
                        tig_debug_printf("iso_redraw...");
                        iso_redraw();
                        tig_debug_printf("tig_window_display...");
                        tig_window_display();
                        tig_debug_printf("completed.\n");
                        break;
                    case SDL_SCANCODE_O:
                        if (!textedit_ui_is_focused()) {
                            mainmenu_ui_start(MM_TYPE_OPTIONS);
                            if (!mainmenu_ui_handle()) {
                                return;
                            }
                        }
                        break;
                    case SDL_SCANCODE_F7:
                        if (coop_lite_client_request_save()) {
                            break; /* PT61: a coop client saves on the host */
                        }
                        if (!critter_is_dead(player_get_local_pc_obj())) {
                            if (wmap_ui_is_created()) {
                                wmap_ui_close();
                                tig_ping();
                                gamelib_ping();
                                iso_redraw();
                                tig_window_display();
                            }

                            if (!combat_turn_based_is_active() || player_get_local_pc_obj() == combat_turn_based_whos_turn_get()) {
                                intgame_mode_set(INTGAME_MODE_MAIN);
                                intgame_mode_set(INTGAME_MODE_MAIN);
                                mainmenu_ui_feedback_saving();
                                gamelib_save("SlotAuto", "Auto-Save");
                                mainmenu_ui_feedback_saving_completed();
                            } else {
                                mainmenu_ui_feedback_cannot_save_in_tb();
                            }
                        }
                        break;
                    case SDL_SCANCODE_F8:
                        if (coop_lite_client_request_load()) {
                            break; /* PT61: a coop client never loads itself; the host is asked */
                        }
                        mainmenu_ui_feedback_loading();
                        sub_543220();
                        mainmenu_ui_feedback_loading_completed();
                        break;
                    case SDL_SCANCODE_F11:
                        if (gamelib_cheat_level_get() >= 3) {
                            for (index = 0; index < SPELL_COUNT; index++) {
                                spell_add(pc_obj, index, true);
                            }

                            stat_base_set(pc_obj, STAT_INTELLIGENCE, 20);
                            stat_base_set(pc_obj, STAT_WILLPOWER, 20);

                            for (index = 0; index < SPELL_COUNT; index++) {
                                spell_add(pc_obj, index, true);
                            }

                            magictech_cheat_mode_on();

                            critter_fatigue_damage_set(pc_obj, 0);
                            iso_interface_refresh();
                            intgame_draw_bar(INTGAME_BAR_HEALTH);
                            intgame_draw_bar(INTGAME_BAR_FATIGUE);
                        }
                        break;
                    default:
                        break;
                    }

                    if (!textedit_ui_is_focused()) {
                        if (gamelib_cheat_level_get() >= 3) {
                            switch (message.data.keyboard.scancode) {
                            case SDL_SCANCODE_H:
                                timeevent_inc_milliseconds(3600000);
                                break;
                            case SDL_SCANCODE_N:
                                object_hp_damage_set(pc_obj, 0);
                                critter_fatigue_damage_set(pc_obj, 0);
                                object_flags_unset(pc_obj, OF_NO_BLOCK | OF_FLAT);
                                critter_decay_timeevent_cancel(pc_obj);
                                break;
                            case SDL_SCANCODE_GRAVE:
                                stat_base_set(pc_obj, STAT_INTELLIGENCE, 20);
                                for (index = 0; index < 8; index++) {
                                    tech_degree_inc(pc_obj, index);
                                }
                                charedit_refresh();
                                break;
                            case SDL_SCANCODE_P:
                                ai_npc_fighting_toggle();
                                break;
                            default:
                                break;
                            }
                        }

                        if (gamelib_cheat_level_get() >= 2) {
                            switch (message.data.keyboard.scancode) {
                            case SDL_SCANCODE_D:
                                if (light_scheme_get() == LIGHT_SCHEME_DEFAULT_LIGHTING) {
                                    light_scheme_set(dword_5CFF00, light_scheme_get_hour());
                                } else {
                                    dword_5CFF00 = light_scheme_get();
                                    light_scheme_set(LIGHT_SCHEME_DEFAULT_LIGHTING, light_scheme_get_hour());
                                }
                                break;
                            case SDL_SCANCODE_Y:
                                critter_give_xp(pc_obj, level_experience_points_to_next_level(pc_obj));
                                break;
                            case SDL_SCANCODE_4:
                                if (tig_kb_get_modifier(SDL_KMOD_SHIFT)) {
                                    UiMessage ui_message;

                                    ui_message.type = UI_MSG_TYPE_FEEDBACK;
                                    ui_message.str = "Cheater! Here's $1000!";
                                    ui_display_msg(&ui_message);

                                    int64_t gold_obj;
                                    object_create(sub_4685A0(BP_GOLD),
                                        obj_field_int64_get(pc_obj, OBJ_F_LOCATION),
                                        &gold_obj);
                                    obj_field_int32_set(gold_obj, OBJ_F_GOLD_QUANTITY, 1000);
                                    item_transfer(gold_obj, pc_obj);
                                    sub_4605D0();
                                }
                                break;
                            default:
                                break;
                            }
                        }

                        if (gamelib_cheat_level_get() >= 1) {
                            switch (message.data.keyboard.scancode) {
                            case SDL_SCANCODE_V:
                                gamelib_copy_version(version_str, NULL, NULL);
                                if (tig_video_3d_check_hardware() == TIG_OK) {
                                    strcat(version_str, " [hardware renderer");
                                } else {
                                    strcat(version_str, " [software renderer");
                                }

                                if (tig_video_check_gamma_control() == TIG_OK) {
                                    strcat(version_str, " with gamma support]");
                                } else {
                                    strcat(version_str, " without gamma support]");
                                }
                                intgame_message_window_display_str(-1, version_str);
                                break;
                            case SDL_SCANCODE_E:
                                critter_debug_obj(player_get_local_pc_obj());
                                timeevent_debug_lists();
                                magictech_debug_lists();
                                anim_stats();
                                break;
                            case SDL_SCANCODE_X:
                                tig_mouse_get_state(&mouse_state);
                                location_at(mouse_state.x, mouse_state.y, &mouse_loc);
                                snprintf(mouse_state_str, sizeof(mouse_state_str),
                                    "x: %d, y: %d",
                                    (int)LOCATION_GET_X(mouse_loc),
                                    (int)LOCATION_GET_Y(mouse_loc));
                                tig_debug_printf("%s\n", mouse_state_str);
                                intgame_message_window_display_str(-1, mouse_state_str);
                                break;
                            case SDL_SCANCODE_U:
                                snprintf(story_state_str, sizeof(story_state_str),
                                    "Current Story State: %d",
                                    script_story_state_get());
                                intgame_message_window_display_str(-1, story_state_str);
                                break;
                            case SDL_SCANCODE_LEFTBRACKET:
                                switch (object_blit_flags_get()) {
                                case 0:
                                    object_blit_flags_set(TIG_ART_BLT_BLEND_ALPHA_CONST);
                                    break;
                                case TIG_ART_BLT_BLEND_ALPHA_CONST:
                                    object_blit_flags_set(TIG_ART_BLT_BLEND_ALPHA_STIPPLE_S);
                                    break;
                                case TIG_ART_BLT_BLEND_ALPHA_STIPPLE_S:
                                    object_blit_flags_set(0);
                                    break;
                                }
                                break;
                            case SDL_SCANCODE_RIGHTBRACKET:
                                switch (roof_blit_flags_get()) {
                                case 0:
                                    roof_blit_flags_set(TIG_ART_BLT_BLEND_ALPHA_CONST);
                                    break;
                                case TIG_ART_BLT_BLEND_ALPHA_CONST:
                                    roof_blit_flags_set(TIG_ART_BLT_BLEND_ALPHA_STIPPLE_S);
                                    break;
                                case TIG_ART_BLT_BLEND_ALPHA_STIPPLE_S:
                                    roof_blit_flags_set(0);
                                    break;
                                }
                                break;
                            case SDL_SCANCODE_APOSTROPHE:
                                settings_set_value(&settings, SHADOWS_KEY, 1 - settings_get_value(&settings, SHADOWS_KEY));
                                break;
                            case SDL_SCANCODE_BACKSLASH:
                                wallcheck_set_enabled(!wallcheck_is_enabled());
                                break;
                            case SDL_SCANCODE_KP_7:
                                if (tig_kb_get_modifier(SDL_KMOD_CTRL)) {
                                    disable_profiler = true;
                                }
                                break;
                            case SDL_SCANCODE_KP_8:
                                if (tig_kb_get_modifier(SDL_KMOD_CTRL)) {
                                    enable_profiler = true;
                                }
                                break;
                            case SDL_SCANCODE_KP_9:
                                if (tig_kb_get_modifier(SDL_KMOD_CTRL)) {
                                    output_profile_data = true;
                                }
                                break;
                            case SDL_SCANCODE_G:
                                if (tig_kb_get_modifier(SDL_KMOD_CTRL)) {
                                    gamma = 1.0f;
                                    tig_video_set_gamma(gamma);
                                } else if (tig_kb_get_modifier(SDL_KMOD_SHIFT)) {
                                    if (gamma > 0.1f) {
                                        gamma -= 0.1f;
                                        tig_video_set_gamma(gamma);
                                    }
                                } else {
                                    if (gamma < 1.9f) {
                                        gamma += 0.1f;
                                        tig_video_set_gamma(gamma);
                                    }
                                }
                                break;
                            default:
                                break;
                            }
                        }
                    }
                }
            } else {
                if (mainmenu_ui_is_active()) {
                    if (!mainmenu_ui_handle()) {
                        return;
                    }
                }
            }
        }

        if (intgame_mode_supports_scrolling(intgame_mode_get())) {
            handle_mouse_scroll();
        }
    }
}

// 0x401F50
void handle_mouse_scroll(void)
{
    TigMouseState mouse_state;
    int width;
    int height;
    int tolerance;

    if (!tig_get_active()) {
        scroll_stop();
        return;
    }

    tig_mouse_get_state(&mouse_state);
    width = hrp_iso_window_width_get();
    height = hrp_iso_window_height_get();
    tolerance = 8;

    if (mouse_state.x < tolerance) {
        if (mouse_state.y < tolerance) {
            scroll_start(SCROLL_DIRECTION_UP_LEFT);
        } else if (mouse_state.y >= height - tolerance) {
            scroll_start(SCROLL_DIRECTION_DOWN_LEFT);
        } else {
            scroll_start(SCROLL_DIRECTION_LEFT);
        }
    } else if (mouse_state.x >= width - tolerance) {
        if (mouse_state.y < tolerance) {
            scroll_start(SCROLL_DIRECTION_UP_RIGHT);
        } else if (mouse_state.y >= height - tolerance) {
            scroll_start(SCROLL_DIRECTION_DOWN_RIGHT);
        } else {
            scroll_start(SCROLL_DIRECTION_RIGHT);
        }
    } else {
        if (mouse_state.y < tolerance) {
            scroll_start(SCROLL_DIRECTION_UP);
        } else if (mouse_state.y >= height - tolerance) {
            scroll_start(SCROLL_DIRECTION_DOWN);
        } else {
            scroll_stop();
        }
    }
}

// 0x402010
void handle_keyboard_scroll(void)
{
    if (tig_kb_is_key_pressed(SDL_SCANCODE_UP)) {
        if (tig_kb_is_key_pressed(SDL_SCANCODE_LEFT)) {
            scroll_start(SCROLL_DIRECTION_UP_LEFT);
        } else if (tig_kb_is_key_pressed(SDL_SCANCODE_RIGHT)) {
            scroll_start(SCROLL_DIRECTION_UP_RIGHT);
        } else {
            scroll_start(SCROLL_DIRECTION_UP);
        }
    } else if (tig_kb_is_key_pressed(SDL_SCANCODE_DOWN)) {
        if (tig_kb_is_key_pressed(SDL_SCANCODE_LEFT)) {
            scroll_start(SCROLL_DIRECTION_DOWN_LEFT);
        } else if (tig_kb_is_key_pressed(SDL_SCANCODE_RIGHT)) {
            scroll_start(SCROLL_DIRECTION_DOWN_RIGHT);
        } else {
            scroll_start(SCROLL_DIRECTION_DOWN);
        }
    } else if (tig_kb_is_key_pressed(SDL_SCANCODE_LEFT)) {
        scroll_start(SCROLL_DIRECTION_LEFT);
    } else if (tig_kb_is_key_pressed(SDL_SCANCODE_RIGHT)) {
        scroll_start(SCROLL_DIRECTION_RIGHT);
    }
}

void build_cmd_line(char* dst, size_t size, int argc, char** argv)
{
    int idx;
    char* src;

    for (idx = 1; idx < argc && size > 1; idx++) {
        if (idx != 1) {
            *dst++ = ' ';
            size--;
        }

        src = argv[idx];
        while (*src != '\0' && size > 1) {
            *dst++ = *src++;
            size--;
        }
    }

    *dst = '\0';
}
