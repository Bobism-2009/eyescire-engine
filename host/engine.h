// =============================================================================
// Eyescire Engine - public C ABI shared between editor.exe and script DLLs.
//
// The engine state (window, GDI back buffer, input, entity store, console,
// scripting context) lives in engine.dll. Editor.exe links engine.lib at
// build time; user scripts (scripts/<name>.nxa compiled to bin/<name>.dll
// via NexaC --dll) link the same engine.lib so they call the same API.
//
// All function names are stable C symbols; Nexa wrappers in engine/engine.nxa
// forward into them via extern "C" inline_cpp! declarations.
// =============================================================================

#pragma once

#if defined(_WIN32)
  #if defined(EYESCIRE_BUILDING)
    #define EYESCIRE_API __declspec(dllexport)
  #else
    #define EYESCIRE_API __declspec(dllimport)
  #endif
#else
  #if defined(EYESCIRE_BUILDING)
    #define EYESCIRE_API __attribute__((visibility("default")))
  #else
    #define EYESCIRE_API
  #endif
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* ======================================================================== */
/*  Lifecycle / window                                                      */
/* ======================================================================== */

EYESCIRE_API int  engine_init(int w, int h, const char* title);
EYESCIRE_API void engine_shutdown();
EYESCIRE_API void engine_quit();
EYESCIRE_API int  engine_pump();
EYESCIRE_API void engine_present();
EYESCIRE_API int  engine_vsync();          /* 1 = wait for the monitor */
EYESCIRE_API int  engine_aa();             /* 1 = smooth 3D edges */
EYESCIRE_API int  engine_window_w();
EYESCIRE_API int  engine_window_h();
EYESCIRE_API void engine_set_title(const char* title);
EYESCIRE_API int  engine_resize(int w, int h);
EYESCIRE_API void engine_set_fullscreen(int on);
EYESCIRE_API int  engine_fullscreen();
EYESCIRE_API void engine_set_letterbox(int on);   /* 0 = stretch fill, 1 = aspect-fit black bars */
EYESCIRE_API int  engine_letterbox();
EYESCIRE_API void engine_enable_letterbox();
EYESCIRE_API void engine_disable_letterbox();

/* ======================================================================== */
/*  Music (Windows MCI — WAV/MP3)                                           */
/* ======================================================================== */

EYESCIRE_API int  engine_music_play(const char* path, int loop);
EYESCIRE_API void engine_music_stop();
EYESCIRE_API int  engine_music_playing();
EYESCIRE_API void engine_music_set_volume(int percent); /* 0..100 */
EYESCIRE_API int  engine_music_volume();
EYESCIRE_API void engine_sfx_set_volume(int percent); /* 0..100 */
EYESCIRE_API int  engine_sfx_volume();
EYESCIRE_API int  engine_sfx_play(const char* path); /* one-shot, centered */
EYESCIRE_API int  engine_sfx_play_at(const char* path, float x, float y, float z);
EYESCIRE_API int  engine_sfx_preview(const char* path); /* editor listen: play, or stop if that file is already playing */
EYESCIRE_API int  engine_sfx_preview_on();             /* 1 while that preview is still audible */
EYESCIRE_API void engine_sfx_set_live(int on); /* 1 while a game is playing */
EYESCIRE_API void engine_set_autosave(int on);
EYESCIRE_API int  engine_autosave();

EYESCIRE_API int  engine_settings_load();
EYESCIRE_API void engine_settings_save(int res, int fullscreen, int music, int sfx,
                                       int parallax, int autosave, int uiscale);
EYESCIRE_API int  engine_settings_res();
EYESCIRE_API int  engine_settings_fullscreen();
EYESCIRE_API int  engine_settings_music();
EYESCIRE_API int  engine_settings_sfx();
EYESCIRE_API int  engine_settings_parallax();
EYESCIRE_API int  engine_settings_autosave();
EYESCIRE_API int  engine_settings_uiscale();

EYESCIRE_API void engine_worlds_refresh();
EYESCIRE_API int  engine_worlds_count();
EYESCIRE_API const char* engine_worlds_name(int i);
EYESCIRE_API const char* engine_worlds_path(int i);
EYESCIRE_API int  engine_worlds_create();
EYESCIRE_API int  engine_worlds_create_from_edit(int size_idx, int diff_idx, int evil_idx);
EYESCIRE_API int  engine_worlds_delete(int i);

/* Incremental world generation (Terraria-style creating screen). */
EYESCIRE_API void        engine_world_gen_begin(int size_idx, int theme_idx);
EYESCIRE_API int         engine_world_gen_step();          /* 0 = working, 1 = ready, -1 = fail */
EYESCIRE_API int         engine_world_gen_active();
EYESCIRE_API int         engine_world_gen_progress();      /* 0..100 */
EYESCIRE_API const char* engine_world_gen_stage();
EYESCIRE_API const char* engine_world_gen_tip();
EYESCIRE_API void        engine_world_gen_draw_preview(int x, int y, int w, int h);
EYESCIRE_API int         engine_worlds_finish_gen(int size_idx, int diff_idx, int theme_idx);
/* Re-declare the generator's tile palette. engine_tilemap_load restores
   cells and sky but not the tile table, so a game loading a saved world
   calls this instead of hardcoding the colours itself. */
EYESCIRE_API void        engine_world_tiles_define();

EYESCIRE_API void engine_players_refresh();
EYESCIRE_API int  engine_players_count();
EYESCIRE_API const char* engine_players_name(int i);
EYESCIRE_API const char* engine_players_path(int i);
EYESCIRE_API int  engine_players_create();
EYESCIRE_API int  engine_players_create_from_edit();
EYESCIRE_API int  engine_players_delete(int i);
EYESCIRE_API int  engine_players_look(int i, int slot);
EYESCIRE_API int  engine_players_look_rgb(int i, int slot);
EYESCIRE_API void engine_edit_set_look(int hair, int shirt, int pants, int hat, int acc);
EYESCIRE_API void engine_edit_set_look_rgb(int skin_rgb, int hair_rgb, int shirt_rgb, int pants_rgb, int hat_rgb, int acc_rgb, int undershirt_rgb, int shoes_rgb);

EYESCIRE_API void engine_edit_clear();
EYESCIRE_API void engine_edit_set(const char* s);
EYESCIRE_API const char* engine_edit_text();
EYESCIRE_API void engine_edit_clear_seed();
EYESCIRE_API const char* engine_edit_seed_text();
EYESCIRE_API void engine_edit_focus(int slot);
EYESCIRE_API void engine_edit_active(int on);
EYESCIRE_API void engine_edit_poll();
EYESCIRE_API int  engine_edit_text_width();

/* ======================================================================== */
/*  Drawing                                                                 */
/* ======================================================================== */

EYESCIRE_API void engine_clear(int r, int g, int b);
EYESCIRE_API void engine_fill_rect(int x, int y, int w, int h, int r, int g, int b);
EYESCIRE_API void engine_fill_rect_a(int x, int y, int w, int h, int r, int g, int b, int a);
EYESCIRE_API void engine_fill_round_a(int x, int y, int w, int h, int radius, int r, int g, int b, int a);
EYESCIRE_API void engine_outline_round_a(int x, int y, int w, int h, int radius, int thickness, int r, int g, int b, int a);
EYESCIRE_API void engine_bezier_aa(int x0, int y0, int cx0, int cy0, int cx1, int cy1, int x1, int y1, int thickness, int r, int g, int b, int a);
EYESCIRE_API void engine_fill_rect_rot(int x, int y, int w, int h, int r, int g, int b, int deg);
EYESCIRE_API void engine_fill_rect_rot_a(int x, int y, int w, int h, int r, int g, int b, int a, int deg);
EYESCIRE_API int  engine_rgb_hue(int r, int g, int b);
EYESCIRE_API int  engine_rgb_sat(int r, int g, int b);
EYESCIRE_API int  engine_rgb_val(int r, int g, int b);
EYESCIRE_API int  engine_hsv_r(int h, int s, int v);
EYESCIRE_API int  engine_hsv_g(int h, int s, int v);
EYESCIRE_API int  engine_hsv_b(int h, int s, int v);
EYESCIRE_API void engine_picker_sv(int x, int y, int w, int h, int hue);
EYESCIRE_API void engine_picker_hue(int x, int y, int w, int h);
EYESCIRE_API void engine_picker_alpha(int x, int y, int w, int h, int r, int g, int b);
EYESCIRE_API void engine_outline_rect(int x, int y, int w, int h, int thickness, int r, int g, int b);
EYESCIRE_API void engine_line(int x0, int y0, int x1, int y1, int r, int g, int b);
/* Smooth shapes from points (shapes.inl): begin, add points, then stroke or fill. */
EYESCIRE_API void engine_shape_begin();
EYESCIRE_API void engine_shape_point(double x, double y);
EYESCIRE_API void engine_shape_hull();      /* keeps only the outline around all points */
EYESCIRE_API void engine_shape_stroke(double width, int r, int g, int b, int a);
EYESCIRE_API void engine_shape_fill(int r, int g, int b, int a);

/* The X Y Z marker of a 3D view (view_marker.inl). Arms 1-3 are X Y Z, 4-6 the opposite ones. */
EYESCIRE_API void engine_view_marker(int cx, int cy, double yaw, double pitch, int lit);
EYESCIRE_API int  engine_view_marker_at(int x, int y);
EYESCIRE_API int  engine_view_marker_x(int arm);
EYESCIRE_API int  engine_view_marker_y(int arm);
EYESCIRE_API int  engine_view_marker_front(int arm);
EYESCIRE_API void engine_pixel(int x, int y, int r, int g, int b);
EYESCIRE_API void engine_text(int x, int y, const char* s, int r, int g, int b);
/* Current font, wrapped from the top-left of the rect. Callers clip. */
EYESCIRE_API void engine_text_box(int x, int y, int w, int h, const char* s, int r, int g, int b);
/* ha: 0 left, 1 center, 2 right. va: 0 top, 1 middle, 2 bottom. */
EYESCIRE_API void engine_text_box_align(int x, int y, int w, int h, const char* s, int r, int g, int b, int ha, int va);
/* 5x7 text, the same glyphs and spacing as std/gfx text (the 3D player's). */
EYESCIRE_API void engine_text_px(int x, int y, const char* s, int r, int g, int b, int scale);
EYESCIRE_API void engine_text_aa(int x, int y, const char* s, int r, int g, int b, int a);
EYESCIRE_API int  engine_text_width(const char* s);
EYESCIRE_API int  engine_text_height();
/* Height of the text wrapped into width w, as engine_text_box draws it. */
EYESCIRE_API int  engine_text_box_height(const char* s, int w);
EYESCIRE_API int  engine_text_baseline_y(int rect_y, int rect_h);
EYESCIRE_API void engine_set_font_size(int px);
EYESCIRE_API void engine_set_font(const char* face, int px);
EYESCIRE_API void engine_set_font_ui(const char* face, int px);
EYESCIRE_API void engine_set_font_bold(int on);
EYESCIRE_API void engine_text_file(int x, int y, const char* s, int r, int g, int b, int px, const char* path);
EYESCIRE_API int  engine_text_file_width(const char* s, int px, const char* path);
EYESCIRE_API void engine_set_clip(int x, int y, int w, int h);
EYESCIRE_API void engine_clip_push_rect(int x, int y, int w, int h);
EYESCIRE_API void engine_clip_pop();
EYESCIRE_API void engine_clear_clip();

EYESCIRE_API int  engine_image_load(const char* path);
EYESCIRE_API int  engine_image_load_cached(const char* path);
/* Downscaled dock preview (max_side clamped to 32..256). */
EYESCIRE_API int  engine_image_load_thumb(const char* path, int max_side);
EYESCIRE_API void engine_image_cache_clear();
EYESCIRE_API int  engine_image_w(int id);
EYESCIRE_API int  engine_image_h(int id);
EYESCIRE_API void engine_image_blit(int id, int x, int y);
EYESCIRE_API void engine_image_blit_scaled(int id, int x, int y, int w, int h);
EYESCIRE_API void engine_image_blit_scaled_tint(int id, int x, int y, int w, int h, int r, int g, int b);
EYESCIRE_API void engine_image_blit_scaled_nn(int id, int x, int y, int w, int h);
EYESCIRE_API void engine_image_blit_sub_nn(int id, int src_x, int src_y, int src_w, int src_h, int dst_x, int dst_y, int dst_w, int dst_h);
EYESCIRE_API void engine_image_blit_sub_nn_tint(int id, int src_x, int src_y, int src_w, int src_h, int dst_x, int dst_y, int dst_w, int dst_h, int r, int g, int b);
EYESCIRE_API void engine_image_blit_pan_nn(int id, double scroll_x, int view_w, int view_h);
EYESCIRE_API void engine_image_blit_scaled_rot(int id, int x, int y, int w, int h, int deg);
EYESCIRE_API void engine_image_blit_scaled_rot_a(int id, int x, int y, int w, int h, int deg, int a);
/* nearest 1 draws with point filtering so scaled pixels stay square. */
EYESCIRE_API void engine_image_blit_scaled_rot_px(int id, int x, int y, int w, int h, int deg, int a, int nearest);
EYESCIRE_API void engine_image_free(int id);

/* ======================================================================== */
/*  Input                                                                   */
/* ======================================================================== */

EYESCIRE_API int engine_mouse_x();
EYESCIRE_API int engine_mouse_y();
/* Canvas-to-window map, set whenever the UI layout runs. Scales are thousandths. */
EYESCIRE_API void engine_ui_set_map(int ox, int oy, int sx_milli, int sy_milli);
/* Game UI layout: anchors, panel layouts and scrolling (ui_layout.inl).
   set_view lays out every element for a view of pw x ph screen px and
   returns the canvas scale in thousandths. ui_rect: 0 x, 1 y, 2 w, 3 h on the
   screen canvas, 4..7 the clip rect, 8 placed by a layout, 9 clipped. */
EYESCIRE_API int   engine_ui_set_view(int pw, int ph);
EYESCIRE_API void  engine_ui_relayout(void);
EYESCIRE_API float engine_ui_view(int which);
EYESCIRE_API float engine_ui_rect(int slot, int which);
/* which: 0 anchor x (0 left, 1 center, 2 right, 3 stretch, -1 auto),
   1 anchor y (0 top, 1 middle, 2 bottom, 3 stretch, -1 auto), 2 layout
   (0 none, 1 row, 2 column, 3 grid), 3 gap, 4 padding, 5 align (0 start,
   1 center, 2 end), 6 grid columns, 7 fill, 8 scroll. */
EYESCIRE_API int   engine_entity_ui_layout(int slot, int which);
EYESCIRE_API void  engine_entity_set_ui_layout(int slot, int which, int v);
EYESCIRE_API float engine_ui_scroll(int slot, int axis);
EYESCIRE_API void  engine_ui_set_scroll(int slot, int axis, float v);
EYESCIRE_API float engine_ui_scroll_max(int slot, int axis);
EYESCIRE_API int   engine_ui_scroll_at(float x, float y, int notches);
/* host/ui_style.inl: themes, fonts and effects of game UI. */
EYESCIRE_API int engine_ui_theme_count();
EYESCIRE_API const char* engine_ui_theme_name(int i);
EYESCIRE_API int engine_ui_theme_find(const char* name);
EYESCIRE_API int engine_ui_theme_add(const char* name, int preset, int copy_of);
EYESCIRE_API int engine_ui_theme_rename(int i, const char* name);
EYESCIRE_API void engine_ui_theme_remove(int i);
EYESCIRE_API int engine_ui_theme_get(int i, int field);
EYESCIRE_API void engine_ui_theme_set(int i, int field, int v);
EYESCIRE_API const char* engine_ui_theme_font(int i);
EYESCIRE_API void engine_ui_theme_set_font(int i, const char* path);
EYESCIRE_API int engine_entity_ui_style(int slot, int which);
EYESCIRE_API void engine_entity_set_ui_style(int slot, int which, int v);
EYESCIRE_API const char* engine_entity_ui_theme(int slot);
EYESCIRE_API void engine_entity_set_ui_theme(int slot, const char* name);
EYESCIRE_API const char* engine_entity_ui_font(int slot);
EYESCIRE_API void engine_entity_set_ui_font(int slot, const char* path);
EYESCIRE_API int engine_ui_style(int slot, int which);
EYESCIRE_API const char* engine_ui_style_font(int slot);
EYESCIRE_API void engine_ui_font_use(const char* path);
EYESCIRE_API int engine_entity_sprite_size(int slot, int which);
EYESCIRE_API void engine_fill_round_grad(int x, int y, int w, int h, int radius, int c1, int c2, int a, int dir);
EYESCIRE_API void engine_glow_round(int x, int y, int w, int h, int radius, int size, int rgb, int a);
EYESCIRE_API int engine_entity_blit_nine(int slot, int x, int y, int w, int h, int scale1000);
EYESCIRE_API void engine_text_fx(int outline, int outline_rgb, int mode, int fx_rgb, int size, int alpha);
EYESCIRE_API void engine_text_fx_off();
EYESCIRE_API int engine_entity_blit_sprite_plain(int slot, int x, int y, int w, int h);
EYESCIRE_API const char* engine_ui_font_file(int i);
/* Game UI behavior (host/ui_behave.inl) and gamepads (host/gamepad.inl). */
EYESCIRE_API int engine_entity_ui_behave(int slot, int which);
EYESCIRE_API void engine_entity_set_ui_behave(int slot, int which, int v);
EYESCIRE_API const char* engine_entity_ui_behave_text(int slot, int which);
EYESCIRE_API void engine_entity_set_ui_behave_text(int slot, int which, const char* v);
EYESCIRE_API void engine_ui_layer_begin(int x, int y, int w, int h, int a);
EYESCIRE_API void engine_ui_layer_end();
EYESCIRE_API void engine_ui_play(int on);
EYESCIRE_API int engine_ui_playing();
EYESCIRE_API void engine_ui_behave_tick(float dt);
EYESCIRE_API void engine_ui_show(int slot, int on);
EYESCIRE_API int engine_ui_animating(int slot);
EYESCIRE_API void engine_ui_preview(int slot, int hide);
EYESCIRE_API void engine_ui_tween(int slot, const char* prop, float to, float secs, const char* ease);
EYESCIRE_API void engine_ui_tween_stop(int slot, const char* prop);
EYESCIRE_API int engine_ui_tweening(int slot);
EYESCIRE_API int engine_ui_open_screen(int slot);
EYESCIRE_API int engine_ui_open_screen_named(const char* name);
EYESCIRE_API int engine_ui_screen_back();
EYESCIRE_API int engine_ui_screen_top();
EYESCIRE_API int engine_ui_screen_depth();
EYESCIRE_API int engine_ui_show_named(const char* name, int on);
EYESCIRE_API int engine_ui_nav_focus();
EYESCIRE_API void engine_ui_nav_set(int slot);
EYESCIRE_API int engine_ui_nav_shown();
EYESCIRE_API void engine_ui_nav_set_shown(int on);
EYESCIRE_API int engine_ui_nav_move(int dir);
EYESCIRE_API int engine_ui_nav_first();
EYESCIRE_API int engine_ui_nav_scope();
/* Game UI widgets (host/ui_widgets.inl). which 0 dialog, 1 disabled;
   text which 0 options (one per line), 1 tooltip, 2 hover picture,
   3 pressed picture, 4 disabled picture, 5 icon. */
EYESCIRE_API int         engine_entity_ui_widget(int s, int which);
EYESCIRE_API void        engine_entity_set_ui_widget(int s, int which, int v);
EYESCIRE_API const char* engine_entity_ui_widget_text(int s, int which);
EYESCIRE_API void        engine_entity_set_ui_widget_text(int s, int which, const char* v);
EYESCIRE_API int         engine_ui_option_count(int s);
EYESCIRE_API const char* engine_ui_option(int s, int i);
EYESCIRE_API void        engine_ui_select(int s, int i);      /* dropdown choice / tab (shows its child) */
EYESCIRE_API void        engine_ui_tabs_apply(int s);
EYESCIRE_API int         engine_ui_dialog_top();             /* open dialog on top, -1 none */
EYESCIRE_API int         engine_entity_is_under(int s, int top);
EYESCIRE_API int         engine_ui_state_image_begin(int s, int state);   /* 1 hover, 2 pressed, 3 disabled */
EYESCIRE_API void        engine_ui_state_image_end();
EYESCIRE_API int         engine_rich_set(int on, float scale);
EYESCIRE_API void        engine_fill_ring_a(int cx, int cy, int r0, int r1, float a0, float a1, int r, int g, int b, int a);
EYESCIRE_API int         engine_ui_slot_move(int a, int b);
EYESCIRE_API int         engine_ui_slot_move_by_player(int a, int b);
EYESCIRE_API int         engine_ui_slot_give(int where, const char* item, const char* pic, const char* name, int n);
EYESCIRE_API int         engine_ui_slot_take(int where, const char* item, int n);
EYESCIRE_API int         engine_ui_slot_total(int where, const char* item);
EYESCIRE_API void        engine_ui_slot_set(int s, const char* item, const char* pic, const char* name, int n);
EYESCIRE_API void        engine_ui_radial_open(int s, int mode);
EYESCIRE_API void        engine_ui_radial_close();
EYESCIRE_API int         engine_ui_radial_open_slot();
EYESCIRE_API int         engine_ui_radial_mode();
EYESCIRE_API void        engine_ui_radial_pick(int s, int i);
EYESCIRE_API int         engine_ui_radial_take_pick(int s);
EYESCIRE_API const char* engine_rich_plain(const char* s);
EYESCIRE_API void        engine_ui_qdialog(const char* title, const char* text, const char* buttons);
EYESCIRE_API int         engine_ui_qdialog_open();
EYESCIRE_API const char* engine_ui_qdialog_text(int which);   /* 0 title, 1 text, 2 buttons */
EYESCIRE_API void        engine_ui_qdialog_close(const char* answer);
EYESCIRE_API const char* engine_ui_qdialog_answer();
EYESCIRE_API int engine_pad_connected(int pad);
EYESCIRE_API int engine_pad_down(int pad, int button);
EYESCIRE_API int engine_pad_pressed(int pad, int button);
EYESCIRE_API int engine_pad_released(int pad, int button);
EYESCIRE_API float engine_pad_axis(int pad, int axis);
EYESCIRE_API int engine_pad_nav_dir();
EYESCIRE_API int engine_ui_screen_x(int x);
EYESCIRE_API int engine_ui_screen_y(int y);
EYESCIRE_API int engine_ui_screen_w(int w);
EYESCIRE_API int engine_ui_screen_h(int h);
/* A picture on the 1280x720 canvas, over the 3D view. x/y/w/h are canvas pixels. */
EYESCIRE_API void engine_draw_sprite(int id, int x, int y, int w, int h, int deg, int a);
EYESCIRE_API int engine_ui_hover(int x, int y, int w, int h);
EYESCIRE_API int engine_mouse_down(int btn);
EYESCIRE_API int engine_mouse_pressed(int btn);
EYESCIRE_API void        engine_mouse_block(int on);   /* 1 hides clicks until 0 */
EYESCIRE_API int engine_mouse_released(int btn);
EYESCIRE_API int engine_mouse_wheel();
EYESCIRE_API int engine_key_down(int vk);
EYESCIRE_API int engine_key_pressed(int vk);
EYESCIRE_API int engine_key_released(int vk);
EYESCIRE_API int engine_typed_pop();

/* ======================================================================== */
/*  Time                                                                    */
/* ======================================================================== */

EYESCIRE_API int    engine_process_id();
EYESCIRE_API double engine_now_ms();
EYESCIRE_API void   engine_sleep_ms(int ms);
EYESCIRE_API double engine_dt_seconds();
EYESCIRE_API void   engine_set_dt_seconds(double dt);  /* called by editor each frame */

/* ======================================================================== */
/*  Entity store                                                            */
/* ======================================================================== */

EYESCIRE_API int  engine_entity_max();
EYESCIRE_API int  engine_entity_count();
EYESCIRE_API int  engine_entity_active(int slot);
EYESCIRE_API int  engine_entity_id(int slot);

EYESCIRE_API int  engine_entity_x(int slot);
EYESCIRE_API int  engine_entity_y(int slot);
EYESCIRE_API int  engine_entity_w(int slot);
EYESCIRE_API int  engine_entity_h(int slot);
EYESCIRE_API int  engine_entity_rot(int slot);
EYESCIRE_API int  engine_entity_rot_x(int slot);
EYESCIRE_API int  engine_entity_rot_y(int slot);
EYESCIRE_API void  engine_entity_set_look(int slot, float yaw, float pitch);
EYESCIRE_API float engine_entity_look_yaw(int slot);
EYESCIRE_API float engine_entity_look_pitch(int slot);
EYESCIRE_API int  engine_entity_is_camera(int slot);
EYESCIRE_API int  engine_find_main_camera();
EYESCIRE_API int  engine_entity_color_r(int slot);
EYESCIRE_API int  engine_entity_color_g(int slot);
EYESCIRE_API int  engine_entity_color_b(int slot);
EYESCIRE_API int  engine_entity_color_a(int slot);
EYESCIRE_API const char* engine_entity_name(int slot);
EYESCIRE_API const char* engine_entity_kind(int slot);
EYESCIRE_API int engine_entity_is_ui(int slot);
EYESCIRE_API const char* engine_entity_text(int slot);
EYESCIRE_API const char* engine_entity_sprite(int slot);
EYESCIRE_API const char* engine_entity_script(int slot);
EYESCIRE_API int  engine_entity_sprite_id(int slot);

EYESCIRE_API void engine_entity_set_x(int slot, int x);
EYESCIRE_API void engine_entity_set_y(int slot, int y);
EYESCIRE_API void engine_entity_set_w(int slot, int w);
EYESCIRE_API void engine_entity_set_h(int slot, int h);
/* Canvas font size for labels and UI captions. The box clips the words;
   changing the box does not change this. 0 means unset. */
EYESCIRE_API int  engine_entity_font_px(int slot);
EYESCIRE_API void engine_entity_set_font_px(int slot, int px);
/* Where the words sit relative to the box. Resizing the box changes the
   clip, not this, so the glyphs stay put. */
EYESCIRE_API int  engine_entity_font_ox(int slot);
EYESCIRE_API int  engine_entity_font_oy(int slot);
EYESCIRE_API void engine_entity_set_font_ox(int slot, int ox);
EYESCIRE_API void engine_entity_set_font_oy(int slot, int oy);
/* -1 keeps the built-in look. Radius and border are canvas pixels.
   Align is horizontal (0 left, 1 center, 2 right) plus vertical * 3
   (0 top, 1 middle, 2 bottom). Shadow is 0 auto, 1 off, 2 on.
   Text is -1 for the default caption color, otherwise 0xRRGGBB. */
EYESCIRE_API int  engine_entity_ui_radius(int slot);
EYESCIRE_API void engine_entity_set_ui_radius(int slot, int px);
EYESCIRE_API int  engine_entity_ui_border(int slot);
EYESCIRE_API void engine_entity_set_ui_border(int slot, int px);
EYESCIRE_API int  engine_entity_ui_align(int slot);
EYESCIRE_API void engine_entity_set_ui_align(int slot, int align);
EYESCIRE_API int  engine_entity_ui_shadow(int slot);
EYESCIRE_API void engine_entity_set_ui_shadow(int slot, int mode);
EYESCIRE_API int  engine_entity_ui_text(int slot);
EYESCIRE_API void engine_entity_set_ui_text(int slot, int rgb);
/* 0 smooth scale, 1 nearest-neighbor (pixel art). */
EYESCIRE_API int  engine_entity_pixel(int slot);
EYESCIRE_API void engine_entity_set_pixel(int slot, int on);
/* Sprite animation. fps 0 holds the first frame. Columns and rows cut the
   sprite into a sheet when there are no extra pictures. frames is a ';' list
   of pictures that play after the sprite. blit draws the current frame. */
EYESCIRE_API int  engine_entity_anim_fps(int slot);
EYESCIRE_API void engine_entity_set_anim_fps(int slot, int fps);
EYESCIRE_API int  engine_entity_anim_loop(int slot);
EYESCIRE_API void engine_entity_set_anim_loop(int slot, int on);
EYESCIRE_API int  engine_entity_anim_cols(int slot);
EYESCIRE_API void engine_entity_set_anim_cols(int slot, int cols);
EYESCIRE_API int  engine_entity_anim_rows(int slot);
EYESCIRE_API void engine_entity_set_anim_rows(int slot, int rows);
EYESCIRE_API const char* engine_entity_anim_frames(int slot);
EYESCIRE_API void engine_entity_set_anim_frames(int slot, const char* frames);
/* frame < 0 lets the animation run. Otherwise it stays on that frame. */
EYESCIRE_API void engine_entity_set_anim_hold(int slot, int frame);
EYESCIRE_API float engine_entity_anim_time(int slot);
EYESCIRE_API void engine_entity_set_anim_time(int slot, float t);
EYESCIRE_API void engine_entity_set_anim_paused(int slot, int paused);
EYESCIRE_API const char* engine_entity_anim_motion(int slot);
EYESCIRE_API void engine_entity_set_anim_motion(int slot, const char* motion);
EYESCIRE_API int  engine_entity_anim_span(int slot);
EYESCIRE_API int  engine_entity_anim_sample(int slot, int ms, int channel);
EYESCIRE_API void engine_anim_pose_begin(void);
EYESCIRE_API void engine_anim_pose_end(void);
/* Hover tilt, saved as "degrees,milliseconds". react is the live angle. */
EYESCIRE_API const char* engine_entity_anim_hover(int slot);
EYESCIRE_API void engine_entity_set_anim_hover(int slot, const char* hover);
EYESCIRE_API int  engine_entity_hover_turn(int slot);
EYESCIRE_API int  engine_entity_hover_ms(int slot);
EYESCIRE_API void engine_entity_set_hover(int slot, int deg, int ms);
EYESCIRE_API float engine_entity_react(int slot);
EYESCIRE_API void engine_entity_set_react(int slot, float deg);
/* Rotate later draws around cx, cy. Degrees 0 turns it off. */
EYESCIRE_API void engine_spin_set(int cx, int cy, float deg);
EYESCIRE_API int  engine_entity_anim_index(int slot);
EYESCIRE_API int  engine_entity_blit_sprite(int slot, int x, int y, int w, int h);
EYESCIRE_API void engine_entity_set_rot(int slot, int deg);
EYESCIRE_API void engine_entity_set_rot_x(int slot, int deg);
EYESCIRE_API void engine_entity_set_rot_y(int slot, int deg);
/* A 3D scale or rotate drag. begin, add each root, then scale or spin
   from those captured values. axis: 0 all, 1 x, 2 y, 3 z. */
EYESCIRE_API void engine_xform_grab_begin(void);
EYESCIRE_API void engine_xform_grab_add(int slot);
EYESCIRE_API void engine_xform_grab_scale(double factor, int axis);
EYESCIRE_API void engine_xform_grab_spin(int axis, int delta_deg);
/* local 1 turns around the object's own axis. local 0 turns around the scene axis. */
EYESCIRE_API void engine_xform_grab_spin_local(int axis, int delta_deg, int local);
/* The object's orientation applied to a vector. Read the result with engine_orient_x/y/z. */
EYESCIRE_API void engine_orient_vec(int slot, float x, float y, float z);
EYESCIRE_API float engine_orient_x();
EYESCIRE_API float engine_orient_y();
EYESCIRE_API float engine_orient_z();
EYESCIRE_API void engine_entity_set_camera(int slot, int on);
EYESCIRE_API void engine_entity_set_color(int slot, int r, int g, int b);
EYESCIRE_API void engine_entity_set_alpha(int slot, int a);
/* Button tints. which: 0 hover, 1 pressed, 2 toggled on, 3 toggled and hovered.
   channel: 0 r, 1 g, 2 b. custom 0 derives the tint from the base color. */
EYESCIRE_API int  engine_entity_button_color(int slot, int which, int channel);
EYESCIRE_API void engine_entity_set_button_color(int slot, int which, int r, int g, int b);
EYESCIRE_API int  engine_entity_button_custom(int slot, int which);
EYESCIRE_API void engine_entity_set_button_custom(int slot, int which, int on);
EYESCIRE_API int  engine_entity_button_resolved(int slot, int which, int channel);
EYESCIRE_API int  engine_entity_button_fill(int slot, int hovered, int held, int channel);
EYESCIRE_API int  engine_entity_button_toggle(int slot);
EYESCIRE_API void engine_entity_set_button_toggle(int slot, int on);
EYESCIRE_API int  engine_entity_button_toggled(int slot);
EYESCIRE_API void engine_entity_set_button_toggled(int slot, int on);
EYESCIRE_API const char* engine_entity_button_script(int slot);
EYESCIRE_API void engine_entity_set_button_script(int slot, const char* script);
EYESCIRE_API const char* engine_entity_button_fn(int slot);
EYESCIRE_API void engine_entity_set_button_fn(int slot, const char* fn);
EYESCIRE_API void engine_entity_copy_button(int dst, int src);
EYESCIRE_API void engine_entity_set_name(int slot, const char* name);
EYESCIRE_API void engine_entity_set_kind(int slot, const char* kind);
EYESCIRE_API void engine_entity_set_text(int slot, const char* text);
EYESCIRE_API void engine_entity_set_sprite(int slot, const char* path);
EYESCIRE_API void engine_entity_set_script(int slot, const char* script);

EYESCIRE_API int  engine_entity_create(const char* kind, const char* name,
                                        int x, int y, int w, int h,
                                        int r, int g, int b);
EYESCIRE_API void engine_entity_destroy(int slot);
EYESCIRE_API void engine_entity_clear_all();

EYESCIRE_API int engine_entity_find_by_name(const char* name);
EYESCIRE_API int engine_entity_find_by_id(int id);
EYESCIRE_API int engine_entity_iter_next(int from);  /* >= from active slot, or -1 */
EYESCIRE_API int engine_entity_next_by_depth(int after);  /* next in paint order, -1 starts and ends */

EYESCIRE_API int engine_entity_parent(int slot);
EYESCIRE_API int engine_entity_set_parent(int slot, int parent_slot);
EYESCIRE_API int engine_entity_child_count(int slot);
EYESCIRE_API int engine_entity_child(int slot, int index);
EYESCIRE_API int  engine_entity_hier_count();
EYESCIRE_API int  engine_entity_hier_slot(int row);
EYESCIRE_API int  engine_entity_hier_depth(int row);
EYESCIRE_API int  engine_entity_hier_expanded(int slot);
EYESCIRE_API void engine_entity_set_hier_expanded(int slot, int expanded);
EYESCIRE_API int  engine_entity_toggle_hier_expanded(int slot);
EYESCIRE_API void engine_entity_hier_collapse_all();
EYESCIRE_API void engine_entity_hier_expand_all();

/* ======================================================================== */
/*  Scripting context                                                       */
/* ======================================================================== */

EYESCIRE_API int  engine_self();
EYESCIRE_API void engine_set_self(int slot);

/* Public values on an object. The script writes pub_float("speed", 5) and
   that call returns the inspector value, or 5 when the object has none.
   0 = number, 1 = switch, 2 = text. */
EYESCIRE_API int         engine_pub_scan(int slot);
EYESCIRE_API const char* engine_pub_decl_name(int index);
EYESCIRE_API int         engine_pub_decl_type(int index);
EYESCIRE_API int         engine_pub_isset(int slot, int index);
EYESCIRE_API const char* engine_pub_text(int slot, int index);
/* 0 invalid, 1 valid and already stored, 2 valid and different. */
EYESCIRE_API int         engine_pub_text_ok(int slot, int index, const char* text);
EYESCIRE_API int         engine_pub_set_text(int slot, int index, const char* text);
EYESCIRE_API int         engine_pub_bool(int slot, int index);
EYESCIRE_API void        engine_pub_set_bool(int slot, int index, int v);
EYESCIRE_API void        engine_pub_unset(int slot, int index);
EYESCIRE_API void        engine_pub_copy(int dst, int src);
EYESCIRE_API float       engine_pub_float(const char* name, float fallback);
EYESCIRE_API int         engine_pub_switch(const char* name, int fallback);
EYESCIRE_API const char* engine_pub_string(const char* name, const char* fallback);

/* ======================================================================== */
/*  Spatial helpers                                                         */
/* ======================================================================== */

EYESCIRE_API int engine_aabb_overlap(int a, int b);
EYESCIRE_API int engine_first_overlap(int slot, const char* name_prefix);
EYESCIRE_API int engine_hit_at(int x, int y);  /* topmost slot at point or -1 */

/* ======================================================================== */
/*  Console / log                                                           */
/* ======================================================================== */

EYESCIRE_API void        engine_log(const char* msg);
EYESCIRE_API void        engine_alert(const char* title, const char* msg);
/* MCP bridge is off by default; only the editor turns it on. Shipped players
   never call this, so exported games don't open the localhost port. */
EYESCIRE_API void        engine_mcp_enable(int on);
/* One-way lock for exported players: any later enable closes the game. */
EYESCIRE_API void        engine_mcp_lockout();
EYESCIRE_API int         engine_mcp_take_play_cmd();
EYESCIRE_API void        engine_mcp_set_play_state(int playing, int paused);
EYESCIRE_API void        engine_mcp_set_build_state(int active, const char* last_error);
EYESCIRE_API void        engine_watch_set(const char* name, const char* value);
EYESCIRE_API const char* engine_mcp_edit_take();
EYESCIRE_API const char* engine_mcp_edit_arg(int i);
EYESCIRE_API void        engine_mcp_edit_done(int ok, const char* message);
EYESCIRE_API int         engine_log_count();
EYESCIRE_API const char* engine_log_get(int i);  /* i == 0 is oldest in window */
EYESCIRE_API void        engine_log_clear();
/* Compiler output as "player.nxa:12: error: ..." lines, and the file and line
   such a console line points to ("" and 0 when it does not). */
EYESCIRE_API const char* engine_build_errors(const char* output, const char* script);
EYESCIRE_API const char* engine_log_link(int i);
EYESCIRE_API int         engine_log_link_line(int i);
/* The same errors in the open script: a line's message ("" when it has none)
   and the columns to underline (what: 0 from, 1 to). */
EYESCIRE_API const char* engine_te_error(int line);
EYESCIRE_API int         engine_te_error_span(int line, int what);
/* Search in files: begin, then file for each one, then read the rows. A row
   is a file or a line in it; row's what: 0 line from 1 (0: a file), 1 column
   (a file: its matches), 2 where the match starts in the row's text. */
EYESCIRE_API void        engine_search_begin(const char* text, int match_case, int whole_word);
EYESCIRE_API void        engine_search_file(const char* path);
EYESCIRE_API int         engine_search_hits();
EYESCIRE_API int         engine_search_files();
EYESCIRE_API int         engine_search_rows();
EYESCIRE_API int         engine_search_row(int i, int what);
EYESCIRE_API const char* engine_search_row_path(int i);
EYESCIRE_API const char* engine_search_row_text(int i);

/* ======================================================================== */
/*  Physics (Box2D rigidbodies)                                             */
/* ======================================================================== */

/* Scene-wide gravity in pixels/s^2 (screen +y is down). */
EYESCIRE_API void  engine_physics_set_gravity(float gx, float gy);
EYESCIRE_API float engine_physics_gravity_x();
EYESCIRE_API float engine_physics_gravity_y();
EYESCIRE_API float engine_physics_ppm();
EYESCIRE_API void  engine_physics_set_ppm(float ppm);
EYESCIRE_API int   engine_physics_active();

/* Simulation lifecycle: build bodies from entities, step, tear down. */
EYESCIRE_API void engine_physics_begin();
EYESCIRE_API void engine_physics_step(double dt);
EYESCIRE_API void engine_physics_end();

/* Soft move/turn/fade. sec <= 0 snaps. Cleared when physics ends. */
EYESCIRE_API void engine_tween_pose(int slot, float x, float y, float z, float rot, float sec);
EYESCIRE_API void engine_tween_fade(int slot, float alpha, float sec);
EYESCIRE_API void engine_tween_clear();

/* Per-entity rigidbody component. */
EYESCIRE_API int   engine_entity_has_body(int slot);
EYESCIRE_API void  engine_entity_set_body(int slot, int on);
EYESCIRE_API int   engine_entity_body_type(int slot);          /* 0=static 1=dynamic 2=kinematic */
EYESCIRE_API void  engine_entity_set_body_type(int slot, int t);
EYESCIRE_API float engine_entity_density(int slot);
EYESCIRE_API void  engine_entity_set_density(int slot, float v);
/* In water (3D physics, dynamic bodies): buoyancy 0..200 (0 = ignores
   water, 100 = floats about half under; a higher Density sinks it) and
   water drag 0..100. water_depth: how far the centre is below the water
   surface in scene px (less than 0 above it), -1e9 with no water under it. */
EYESCIRE_API int  engine_entity_buoyancy(int slot);
EYESCIRE_API void engine_entity_set_buoyancy(int slot, int v);
EYESCIRE_API int  engine_entity_water_drag(int slot);
EYESCIRE_API void engine_entity_set_water_drag(int slot, int v);
EYESCIRE_API double engine_entity_water_depth(int slot);
/* Soft body (3D scenes): 1 makes the object squash and wobble like jelly, and
   gives it a dynamic body. Softness and wobble 0..100. */
EYESCIRE_API int  engine_entity_soft_body(int slot);
EYESCIRE_API void engine_entity_set_soft_body(int slot, int on);
EYESCIRE_API int  engine_entity_softness(int slot);
EYESCIRE_API void engine_entity_set_softness(int slot, int v);
EYESCIRE_API int  engine_entity_soft_wobble(int slot);
EYESCIRE_API void engine_entity_set_soft_wobble(int slot, int v);
/* Cloth (kind "cloth", 3D scenes). Pin: 0 top edge, 1 top corners, 2 left
   side, 3 all corners, 4 nothing. Weight and stiffness 0..100, wind 0..200 %,
   folds (more cloth than width) 0..100 %. */
EYESCIRE_API int  engine_entity_cloth_pin(int slot);
EYESCIRE_API void engine_entity_set_cloth_pin(int slot, int v);
EYESCIRE_API int  engine_entity_cloth_weight(int slot);
EYESCIRE_API void engine_entity_set_cloth_weight(int slot, int v);
EYESCIRE_API int  engine_entity_cloth_stiffness(int slot);
EYESCIRE_API void engine_entity_set_cloth_stiffness(int slot, int v);
EYESCIRE_API int  engine_entity_cloth_wind(int slot);
EYESCIRE_API void engine_entity_set_cloth_wind(int slot, int v);
EYESCIRE_API int  engine_entity_cloth_folds(int slot);
EYESCIRE_API void engine_entity_set_cloth_folds(int slot, int v);
/* A copy with all its settings, moved by dx, dy; its slot, or -1. */
EYESCIRE_API int  engine_entity_duplicate(int slot, int dx, int dy);
EYESCIRE_API float engine_entity_friction(int slot);
EYESCIRE_API void  engine_entity_set_friction(int slot, float v);
EYESCIRE_API float engine_entity_restitution(int slot);
EYESCIRE_API void  engine_entity_set_restitution(int slot, float v);
EYESCIRE_API float engine_entity_gravity_scale(int slot);
EYESCIRE_API void  engine_entity_set_gravity_scale(int slot, float v);
EYESCIRE_API int   engine_entity_fixed_rotation(int slot);
EYESCIRE_API void  engine_entity_set_fixed_rotation(int slot, int on);
EYESCIRE_API int   engine_entity_ccd(int slot);
EYESCIRE_API void  engine_entity_set_ccd(int slot, int on);
EYESCIRE_API int   engine_entity_ui_value(int slot);         /* 0..100, slider and progress bar */
EYESCIRE_API void  engine_entity_set_ui_value(int slot, int v);
EYESCIRE_API const char* engine_ascii_char(int code);
EYESCIRE_API int   engine_entity_hitbox(int slot);          /* 0 = box, 1..5 = mesh detail, 6 = upright capsule */
EYESCIRE_API void  engine_entity_set_hitbox(int slot, int level);
EYESCIRE_API int   engine_entity_hitbox_count(int slot);
EYESCIRE_API float engine_entity_hitbox_cx(int slot, int i); /* px from the entity center */
EYESCIRE_API float engine_entity_hitbox_cy(int slot, int i);
EYESCIRE_API float engine_entity_hitbox_hw(int slot, int i);
EYESCIRE_API float engine_entity_hitbox_hh(int slot, int i);

/* Script-facing controls (only affect a body while the sim is active).
   2D uses Box2D (X/Y). RENDER 3D uses Jolt (X/Y/Z); *3 / velocity_z apply on that path. */
EYESCIRE_API void  engine_entity_apply_force(int slot, float fx, float fy);
EYESCIRE_API void  engine_entity_apply_force3(int slot, float fx, float fy, float fz);
/* Impulse units: kg * px/s (divided by PPM into SI N*s, where mass = density * volume_m3).
   For mass-independent pixel/s kicks (same units as set_velocity), use add_velocity / add_velocity3. */
EYESCIRE_API void  engine_entity_apply_impulse(int slot, float ix, float iy);
EYESCIRE_API void  engine_entity_apply_impulse3(int slot, float ix, float iy, float iz);
EYESCIRE_API void  engine_entity_add_velocity(int slot, float dvx, float dvy);
EYESCIRE_API void  engine_entity_add_velocity3(int slot, float dvx, float dvy, float dvz);
EYESCIRE_API void  engine_entity_set_velocity(int slot, float vx, float vy);
EYESCIRE_API void  engine_entity_set_velocity3(int slot, float vx, float vy, float vz);
EYESCIRE_API float engine_entity_velocity_x(int slot);
EYESCIRE_API float engine_entity_velocity_y(int slot);
EYESCIRE_API float engine_entity_velocity_z(int slot);

/* Raycasts while playing (host/raycast.inl): 1 when the line from x, y, z
   along dx, dy, dz met something within distance (scene px). It passes
   through the object whose script asks and what is attached to it. In a 2D
   scene z does not count. engine_ray_hit_* describe the last raycast;
   which = 0..2 where, 3..5 the way the surface faces, 6 how far. */
EYESCIRE_API int   engine_raycast(float x, float y, float z, float dx, float dy, float dz, float distance);
EYESCIRE_API int   engine_raycast_from_camera(float distance);
EYESCIRE_API int   engine_ray_hit_object(void);   /* slot, -1 = nothing or a forest trunk */
EYESCIRE_API float engine_ray_hit_value(int which);

/* Animations on models (anim3d_api.inl). */
EYESCIRE_API int engine_am_ready(int s);
EYESCIRE_API double engine_am_front(int s);
EYESCIRE_API void engine_r3d_stage(int on);
EYESCIRE_API void engine_motion_edit_begin(int s, int ms);
EYESCIRE_API int engine_motion_edit_end(int s, int ms, int record);
EYESCIRE_API int engine_motion_count(int s);
EYESCIRE_API int engine_motion_key(int s, int i, int which);
EYESCIRE_API int engine_motion_change(int s, int what, int i, int v);
EYESCIRE_API double engine_motion_path(int s, int ms, int axis);
EYESCIRE_API int engine_entity_motion_wait(int s);
EYESCIRE_API void engine_entity_set_motion_wait(int s, int v);
EYESCIRE_API double engine_entity_exact(int s, int which);
EYESCIRE_API void   engine_entity_set_exact(int slot, float x, float y, float z);
EYESCIRE_API void engine_motion_play(int s, int way);
EYESCIRE_API void engine_motion_stop(int s);
EYESCIRE_API int engine_motion_playing(int s);
EYESCIRE_API void engine_am_draw(int s, int with_floor);
EYESCIRE_API int engine_am_count(int s, int what);
EYESCIRE_API const char* engine_am_text(int s, int what, int i, int which);
EYESCIRE_API void engine_am_set_text(int s, int what, int i, int which, const char* v);
EYESCIRE_API int engine_am_num(int s, int what, int i, int which);
EYESCIRE_API void engine_am_set_num(int s, int what, int i, int which, int v);
EYESCIRE_API int engine_am_add(int s, int what, int i, const char* text);
EYESCIRE_API void engine_am_remove(int s, int what, int i);
EYESCIRE_API void engine_am_flush(void);
EYESCIRE_API int engine_am_undo(int s, int redo);
EYESCIRE_API int engine_entity_anim3d(int s, int which);
EYESCIRE_API void engine_entity_set_anim3d(int s, int which, int v);
EYESCIRE_API const char* engine_entity_anim_clip(int s);
EYESCIRE_API void engine_entity_set_anim_clip(int s, const char* v);
EYESCIRE_API const char* engine_entity_anim_bone(int s);
EYESCIRE_API void engine_entity_set_anim_bone(int s, const char* v);
EYESCIRE_API int engine_entity_anim_holder(int s);
EYESCIRE_API int engine_entity_anim_snap(int s);
EYESCIRE_API void engine_entity_anim_default(int s);
EYESCIRE_API void engine_am_view(int s);
EYESCIRE_API int engine_model_view(const char* path);
EYESCIRE_API int engine_model_view_info(int what);
EYESCIRE_API int engine_model_view_picture(int which);
EYESCIRE_API void engine_model_view_draw(int with_floor, int plain, int wire);
/* lighter copies of heavy pictures and models (shrink.inl) */
EYESCIRE_API void engine_shrink_probe(const char* path);
EYESCIRE_API int engine_shrink_state();
EYESCIRE_API int engine_shrink_info(int what);
EYESCIRE_API int engine_shrink_open();
EYESCIRE_API void engine_shrink_make(int side, int tris, const char* name);
EYESCIRE_API const char* engine_shrink_text(int what);
EYESCIRE_API int engine_shrink_view(int w, int h, double x, double y, double zoom, int split);
EYESCIRE_API void engine_shrink_kept(const char* rel);
EYESCIRE_API int engine_shrink_swap(const char* from, const char* to, int look);
EYESCIRE_API void engine_shrink_end();
EYESCIRE_API void engine_am_view_on(int on);
EYESCIRE_API int engine_am_view_on_now(void);
EYESCIRE_API void engine_am_view_show(int clip, int fade_ms);
EYESCIRE_API void engine_am_view_step(double dt);
EYESCIRE_API int engine_am_view_time(void);
EYESCIRE_API void engine_am_view_seek(int ms);
EYESCIRE_API int engine_am_view_ended(void);
EYESCIRE_API int engine_am_view_state(int which);
EYESCIRE_API int engine_am_view_fade(void);
EYESCIRE_API void engine_am_view_value(const char* name, float v);
EYESCIRE_API float engine_am_view_value_now(const char* name);
EYESCIRE_API void engine_am_view_trigger(const char* name);
EYESCIRE_API const char* engine_am_view_fired(void);
EYESCIRE_API double engine_am_view_bone(int i, int axis);
EYESCIRE_API int engine_anim_play(int s, const char* name, int fade_ms, int again);
EYESCIRE_API int engine_anim_play_part(int s, const char* name, const char* bone);
EYESCIRE_API void engine_anim_stop(int s);
EYESCIRE_API void engine_anim_pause(int s, int on);
EYESCIRE_API void engine_anim_speed(int s, float v);
EYESCIRE_API const char* engine_anim_now(int s);
EYESCIRE_API const char* engine_anim_state_now(int s);
EYESCIRE_API int engine_anim_finished(int s);
EYESCIRE_API float engine_anim_time(int s, int which);
EYESCIRE_API void engine_anim_seek(int s, float t);
EYESCIRE_API void engine_anim_set_value(int s, const char* name, float v);
EYESCIRE_API float engine_anim_value(int s, const char* name);
EYESCIRE_API void engine_anim_trigger(int s, const char* name);
EYESCIRE_API int engine_anim_event(int s, const char* name);
EYESCIRE_API float engine_anim_bone(int s, const char* bone, int axis);


/* ======================================================================== */
/*  Scene serialization                                                     */
/* ======================================================================== */

EYESCIRE_API int engine_scene_save(const char* path);
EYESCIRE_API int engine_scene_load(const char* path);

/* ======================================================================== */
/*  File system helpers (used by editor for project/asset browsing)         */
/* ======================================================================== */

EYESCIRE_API int  engine_fs_make_dir(const char* path);
EYESCIRE_API int  engine_fs_exists(const char* path);
EYESCIRE_API int  engine_fs_is_dir(const char* path);
EYESCIRE_API long long engine_fs_mtime(const char* path);

/* engine_fs_list iterates a directory; call sequentially with i = 0, 1, 2...
 * until it returns NULL. Names are returned without path. */
EYESCIRE_API const char* engine_fs_list(const char* dir, int i);
EYESCIRE_API int engine_fs_copy_file(const char* src, const char* dst);
EYESCIRE_API int engine_fs_copy_tree(const char* src, const char* dst);
EYESCIRE_API int engine_fs_remove_tree(const char* path);
EYESCIRE_API double engine_fs_tree_size(const char* path);   /* bytes of every file in it */
EYESCIRE_API int engine_fs_remove_file(const char* path);
/* Copy src over dst with short retries (for replacing a just-unloaded DLL). */
EYESCIRE_API int engine_fs_replace_file(const char* src, const char* dst);

/* Shipped content encryption (AES-256-GCM). The random key is generated at export
   and embedded in the game .exe (no loose .key file). ship_* encrypts
   project.eye / scenes / prefabs / assets / script+extension DLLs when
   encrypt!=0 and a key is loaded; otherwise plain copy. */
EYESCIRE_API void engine_content_key_clear();
EYESCIRE_API int  engine_content_key_loaded();
EYESCIRE_API int  engine_content_key_load(const char* path);
EYESCIRE_API int  engine_content_key_generate();
EYESCIRE_API int  engine_content_key_create(const char* path); /* legacy file; prefer generate+embed */
EYESCIRE_API void engine_content_set_protect(int level); /* 0 off, 1 standard, 2 strong, 3 secure */
/* Folder that encrypted files' paths are bound to (export dist dir / game dir). */
EYESCIRE_API void engine_content_set_root(const char* dir);
EYESCIRE_API int  engine_content_embed_key(const char* exe_path);
EYESCIRE_API int  engine_content_embed_key_ex(const char* exe_path, const char* dll_path);
EYESCIRE_API int  engine_content_key_load_self();
EYESCIRE_API int  engine_content_should_encrypt(const char* path);
EYESCIRE_API int  engine_content_encrypt_file(const char* src, const char* dst);
EYESCIRE_API int  engine_content_ship_file(const char* src, const char* dst, int encrypt);
EYESCIRE_API int  engine_content_ship_tree(const char* src, const char* dst, int encrypt);
EYESCIRE_API int  engine_content_ship_extensions(const char* src, const char* dst, int encrypt);
/* Player-only prefs (no editor/export keys). Written as game.cfg. */
EYESCIRE_API int  engine_content_ship_game_cfg(const char* dst, int encrypt);

/* Secure: re-check a just-loaded game-code module for in-memory patching. */
EYESCIRE_API void engine_content_guard_watch(const void* module_base);
EYESCIRE_API void engine_content_guard_unwatch(const void* module_base);

/* Anti-cheat (opt-in, offline deterrents only; not DRM or a kernel anti-cheat). */
EYESCIRE_API int       engine_anticheat_debugger(); /* 1 if a debugger is attached now */
EYESCIRE_API int       engine_anticheat_tripped();  /* 1 once a debugger or edited guarded value was seen */
EYESCIRE_API int       engine_guard_int_new(long long value); /* -> handle */
EYESCIRE_API long long engine_guard_int_get(int handle);      /* flags a trip if edited externally */
EYESCIRE_API void      engine_guard_int_set(int handle, long long value);
EYESCIRE_API void      engine_guard_int_free(int handle);

/* ======================================================================== */
/*  Subprocess (used to invoke NexaC --dll for hot reload)                  */
/* ======================================================================== */

EYESCIRE_API int engine_run_command(const char* cmd_line);
EYESCIRE_API int engine_run_command_async(const char* cmd_line);
EYESCIRE_API int engine_command_poll(int job);
EYESCIRE_API const char* engine_last_command_output();
EYESCIRE_API const char* engine_exe_dir();          /* directory of the running .exe */
EYESCIRE_API const char* engine_engine_lib();       /* absolute path to engine.lib next to the .exe */
EYESCIRE_API const char* engine_engine_dll_path();  /* absolute path to engine.dll next to the .exe */
EYESCIRE_API const char* engine_player_dll_path();  /* absolute path to EyescirePlayer.dll next to the .exe */
EYESCIRE_API const char* engine_runtime_exe_path(); /* absolute path to EyescirePlayer.exe launcher next to the .exe */

/* ======================================================================== */
/*  Dynamic library load + dispatch                                         */
/* ======================================================================== */

/* Returns a non-zero handle on success, 0 on failure.
 * On reload, the previous handle for the same path is unloaded first. */
EYESCIRE_API int  engine_dll_load(const char* path);     /* idempotent: returns existing handle if loaded */
EYESCIRE_API int  engine_dll_reload(const char* path);   /* force unload + reload for hot-reload */
EYESCIRE_API void engine_dll_unload(int handle);
EYESCIRE_API void engine_dll_unload_all();               /* releases every loaded script DLL */
EYESCIRE_API int  engine_dll_unload_path(const char* path); /* unload one path if loaded; 1 if it was */
EYESCIRE_API int  engine_dll_call(int handle, const char* sym);  /* 1 if symbol called, 0 otherwise */
EYESCIRE_API int  engine_dll_call_sig(int handle, const char* sym, const char* sig);

/* Extension trust: mark a loaded DLL as an extension and set sandboxed (0) or full (1).
   While that DLL's entry points run, sandboxed callers are blocked from dangerous APIs.
   Game script DLLs are left unmarked and stay unrestricted. */
EYESCIRE_API void engine_ext_mark(int handle, int is_extension);
EYESCIRE_API void engine_ext_set_trust(int handle, int full_permission);
EYESCIRE_API int  engine_ext_get_trust(int handle);   /* 1 = full, 0 = sandboxed, -1 = not an extension */
EYESCIRE_API int  engine_ext_is_sandboxed();          /* 1 while a sandboxed extension entry is on the stack */

/* Project extensions/ registry (extensions/<id>/ + extensions.cfg). */
EYESCIRE_API void        engine_ext_rescan();
EYESCIRE_API int         engine_ext_count();
EYESCIRE_API const char* engine_ext_id(int i);
EYESCIRE_API const char* engine_ext_name(int i);
EYESCIRE_API const char* engine_ext_version(int i);
EYESCIRE_API const char* engine_ext_desc(int i);
EYESCIRE_API int         engine_ext_enabled(int i);
EYESCIRE_API int         engine_ext_full(int i);
EYESCIRE_API int         engine_ext_loaded(int i);     /* 1 if DLL currently loaded */
EYESCIRE_API void        engine_ext_set_enabled(int i, int enabled);
EYESCIRE_API void        engine_ext_set_full(int i, int full_permission);
EYESCIRE_API void        engine_ext_save_cfg();
EYESCIRE_API int         engine_ext_install_dll(const char* dll_path); /* copy into extensions/<id>/ */
EYESCIRE_API int         engine_ext_uninstall(int i);                 /* unload + delete extensions/<id>/ */
/* Scaffold extensions/<id>/ with extension.json + starter source.
   lang: 0 = Nexa (.nxa), 1 = native C++ (.cpp). full_permission: 1 = Full in extensions.cfg.
   Returns 1 on success, 0 if no project / bad id / folder already exists. */
EYESCIRE_API int         engine_ext_create(const char* id, const char* name, const char* version,
                                          const char* description, int lang, int full_permission);
EYESCIRE_API const char* engine_ext_folder(int i);   /* absolute path to extensions/<id>/ */
EYESCIRE_API const char* engine_ext_source(int i); /* absolute path to starter source, or "" */
EYESCIRE_API const char* engine_ext_blueprint(int i); /* absolute path to ext.ebp if present, or "" */
EYESCIRE_API int         engine_ext_lang(int i);     /* 0 = nexa, 1 = cpp, -1 unknown */
EYESCIRE_API void        engine_ext_load_enabled(int editor_host); /* 1 = also call ext_editor */
EYESCIRE_API void        engine_ext_update_all();
EYESCIRE_API void        engine_ext_unload_all();
/* Unload extensions + any handle for dll_path, then brief sleep so the file can be replaced. */
EYESCIRE_API void        engine_ext_prepare_rebuild(const char* dll_path);

/* ======================================================================== */
/*  Text editor (single-buffer, line oriented)                              */
/* ======================================================================== */

EYESCIRE_API int         engine_te_load(const char* path);
EYESCIRE_API int         engine_te_save();
EYESCIRE_API int         engine_te_save_as(const char* path);
EYESCIRE_API void        engine_te_clear();
EYESCIRE_API const char* engine_te_path();
EYESCIRE_API int         engine_te_dirty();
EYESCIRE_API int         engine_te_line_count();
EYESCIRE_API const char* engine_te_line(int i);
EYESCIRE_API int         engine_te_cursor_line();
EYESCIRE_API int         engine_te_cursor_col();
EYESCIRE_API void        engine_te_set_cursor(int line, int col);
EYESCIRE_API void        engine_te_move_cursor(int dl, int dc);
EYESCIRE_API void        engine_te_home();
EYESCIRE_API void        engine_te_end();
EYESCIRE_API void        engine_te_page(int dir);   /* dir = +/- visible_lines */
EYESCIRE_API void        engine_te_insert_char(int c);
EYESCIRE_API void        engine_te_insert_text(const char* s);
EYESCIRE_API void        engine_te_newline();
EYESCIRE_API void        engine_te_backspace();
EYESCIRE_API void        engine_te_delete();
EYESCIRE_API void        engine_te_word(int dir);   /* cursor to the previous (-1) or next (1) word */
/* Selection. sel_extend goes before a cursor move: 1 keeps or starts it, 0
   drops it. sel_collapse leaves the cursor at its start (-1) or end (1).
   sel_span: selected columns of a line, which 0 first, 1 past the last, -1 none. */
EYESCIRE_API void        engine_te_sel_extend(int on);
EYESCIRE_API int         engine_te_has_sel();
EYESCIRE_API int         engine_te_sel_collapse(int dir);
EYESCIRE_API int         engine_te_sel_span(int line, int which);
EYESCIRE_API void        engine_te_select_all();
EYESCIRE_API void        engine_te_select_word(int line, int col);
EYESCIRE_API void        engine_te_select_line(int line);
EYESCIRE_API int         engine_te_copy();
EYESCIRE_API int         engine_te_cut();
EYESCIRE_API int         engine_te_paste();
EYESCIRE_API int         engine_te_undo();
EYESCIRE_API int         engine_te_redo();
EYESCIRE_API int         engine_te_can_undo();
EYESCIRE_API int         engine_te_can_redo();
EYESCIRE_API void        engine_te_indent(int dir);   /* selected lines in (1) or out (-1) by 4 spaces */
EYESCIRE_API void        engine_te_toggle_comment();
/* Find works on the text given to find_set. find: 1 next, -1 previous, 0 from
   the selection's start; it selects the match and goes round at the end. */
EYESCIRE_API void        engine_te_find_set(const char* text, int match_case, int whole_word);
EYESCIRE_API int         engine_te_find(int dir);
EYESCIRE_API int         engine_te_find_count();
EYESCIRE_API int         engine_te_find_index();   /* the selected match, from 1; 0 none */
EYESCIRE_API int         engine_te_find_on_line(int line, int from);
EYESCIRE_API int         engine_te_replace(const char* with);
EYESCIRE_API int         engine_te_replace_all(const char* with);
/* The bracket at the cursor and its partner: 0 line, 1 column, 2 and 3 the
   partner's. -1 when there is none. */
EYESCIRE_API int         engine_te_bracket(int what);
/* Another program changed the open file: watch looks, and takes the new text
   over (1) unless there are unsaved changes too (2, conflict stays 1 until
   take_outside, keep_mine or a save). */
EYESCIRE_API int         engine_te_watch();
EYESCIRE_API int         engine_te_conflict();
EYESCIRE_API void        engine_te_take_outside();
EYESCIRE_API void        engine_te_keep_mine();
/* VS Code (app 0) and Cursor (1): whether it is installed, and opening a file
   there with its project folder. */
EYESCIRE_API int         engine_code_app(int app);
EYESCIRE_API int         engine_code_open(int app, const char* folder, const char* file, int line, int col);
EYESCIRE_API int         engine_te_text_width(const char* s);
EYESCIRE_API int         engine_te_col_at(int line, int px);
EYESCIRE_API int         engine_te_scroll_y();
EYESCIRE_API void        engine_te_set_scroll_y(int v);

/* ======================================================================== */
/*  Selection                                                               */
/* ======================================================================== */

EYESCIRE_API int  engine_entity_selected(int slot);
EYESCIRE_API void engine_entity_set_selected(int slot, int v);
EYESCIRE_API void engine_clear_selection();
EYESCIRE_API int  engine_selection_count();
EYESCIRE_API int  engine_selection_first();
EYESCIRE_API int  engine_selection_iter_next(int from);

/* ======================================================================== */
/*  Undo / redo                                                             */
/* ======================================================================== */

/* op codes for the undo stack:
 *   0 = entity snapshot   (modify in-place)
 *   1 = entity created    (undo destroys; redo recreates)
 *   2 = entity deleted    (undo restores; redo destroys)
 */

EYESCIRE_API void engine_undo_save_modify(int slot);
EYESCIRE_API void engine_undo_save_create(int slot);
EYESCIRE_API void engine_undo_save_delete(int slot);
/* Saves between begin and end undo and redo as one step. */
EYESCIRE_API void engine_undo_begin_group();
EYESCIRE_API void engine_undo_end_group();
EYESCIRE_API int  engine_undo();
EYESCIRE_API int  engine_redo();
EYESCIRE_API void engine_undo_clear();
EYESCIRE_API void engine_undo_trim(int keep);
EYESCIRE_API int  engine_undo_depth();
EYESCIRE_API int  engine_redo_depth();
/* Editor, every frame while editing: records a finished change to the scene settings as one undo step. idle = no mouse button held and no text field open. */
EYESCIRE_API void engine_undo_settings_poll(int idle);

/* ======================================================================== */
/*  Project state                                                           */
/* ======================================================================== */

EYESCIRE_API int         engine_project_loaded();
EYESCIRE_API const char* engine_project_root();
EYESCIRE_API const char* engine_project_name();
EYESCIRE_API void        engine_project_set_name(const char* name);
EYESCIRE_API const char* engine_project_start_scene();
EYESCIRE_API void        engine_project_set_start_scene(const char* rel);
EYESCIRE_API int         engine_pref_int(const char* key, int def);
EYESCIRE_API void        engine_pref_set_int(const char* key, int value);
EYESCIRE_API const char* engine_project_path_join(const char* a, const char* b);
EYESCIRE_API int         engine_project_open(const char* path);
EYESCIRE_API void        engine_project_close();
EYESCIRE_API int         engine_project_create(const char* path, const char* name, const char* template_id);
EYESCIRE_API void        engine_project_save_manifest();

EYESCIRE_API int         engine_project_scene_count();
EYESCIRE_API const char* engine_project_scene_rel(int i);    /* "scenes/main.scene" */
EYESCIRE_API const char* engine_project_scene_abs(int i);    /* full filesystem path */
EYESCIRE_API int         engine_project_active_scene();
EYESCIRE_API void        engine_project_set_active_scene(int i);
EYESCIRE_API int         engine_project_add_scene(const char* rel);
EYESCIRE_API int         engine_project_remove_scene(int i);
EYESCIRE_API int         engine_project_rename_scene(int i, const char* rel);
EYESCIRE_API void        engine_project_rescan_scenes(); /* add scene files found in subfolders */

EYESCIRE_API int         engine_project_script_count();
EYESCIRE_API const char* engine_project_script_name(int i);  /* "player.nxa" or "ui/hud.nxa" */
EYESCIRE_API const char* engine_project_script_path(int i);  /* full source path */
EYESCIRE_API const char* engine_project_script_dll(int i);   /* full bin/<name>.dll path */
EYESCIRE_API int         engine_project_script_generated(int i); /* 1 if a sibling .ebp owns it */
EYESCIRE_API void        engine_project_rescan_scripts();

/* Visual blueprints. The graph is a binary .ebp; Play and Build write the .nxa. */
EYESCIRE_API int         engine_project_blueprint_count();
EYESCIRE_API const char* engine_project_blueprint_name(int i);   /* "mover.ebp" */
EYESCIRE_API const char* engine_project_blueprint_path(int i);
EYESCIRE_API const char* engine_project_blueprint_script(int i); /* "mover.nxa" */

EYESCIRE_API int         engine_bp_create(const char* name);
EYESCIRE_API int         engine_bp_create_extension(const char* folder); /* writes folder/ext.ebp + generated ext.nxa */
EYESCIRE_API int         engine_bp_translate_file(const char* ebp_path, int force); /* 1 = overwrite even if .nxa was hand-edited */
EYESCIRE_API int         engine_bp_open(const char* path);
EYESCIRE_API int         engine_paths_same(const char* a, const char* b);
EYESCIRE_API int         engine_bp_retarget(const char* old_path, const char* new_path);
EYESCIRE_API void        engine_bp_close();
EYESCIRE_API int         engine_bp_is_open();
EYESCIRE_API const char* engine_bp_path();
EYESCIRE_API int         engine_bp_dirty();
EYESCIRE_API int         engine_bp_save();
EYESCIRE_API const char* engine_bp_request(const char* json); /* a bp_* call of the MCP bridge without the bridge; for test/check_blueprints.py */
EYESCIRE_API int         engine_bp_prepare_build(); /* save, translate every .ebp; returns failures */

EYESCIRE_API int         engine_bp_pan_x();
EYESCIRE_API int         engine_bp_pan_y();
EYESCIRE_API void        engine_bp_set_pan(int x, int y);

EYESCIRE_API int         engine_bp_node_count();
EYESCIRE_API int         engine_bp_node_kind(int i);
EYESCIRE_API const char* engine_bp_node_title(int i);
EYESCIRE_API int         engine_bp_node_x(int i);
EYESCIRE_API int         engine_bp_node_y(int i);
EYESCIRE_API void        engine_bp_node_set_pos(int i, int x, int y);
EYESCIRE_API int         engine_bp_node_op(int i);
EYESCIRE_API void        engine_bp_node_set_op(int i, int op);
EYESCIRE_API const char* engine_bp_node_text(int i);
EYESCIRE_API void        engine_bp_node_set_text(int i, const char* s);
EYESCIRE_API const char* engine_bp_node_name(int i);
EYESCIRE_API void        engine_bp_node_set_name(int i, const char* s);
EYESCIRE_API const char* engine_bp_a_text(int i);
EYESCIRE_API const char* engine_bp_b_text(int i);
EYESCIRE_API int         engine_bp_set_a_text(int i, const char* s);
EYESCIRE_API int         engine_bp_set_b_text(int i, const char* s);
EYESCIRE_API void        engine_bp_node_set_ab(int i, float a, float b);
EYESCIRE_API const char* engine_bp_key_label(int op);
EYESCIRE_API int         engine_bp_set_key_label(int i, const char* s);

EYESCIRE_API int         engine_bp_add_node(int kind, int x, int y); /* index, or -1 */
EYESCIRE_API void        engine_bp_remove_node(int i);
EYESCIRE_API int         engine_bp_link_count();
EYESCIRE_API int         engine_bp_link_from_node(int i);
EYESCIRE_API int         engine_bp_link_from_pin(int i);
EYESCIRE_API int         engine_bp_link_to_node(int i);
EYESCIRE_API int         engine_bp_link_to_pin(int i);
EYESCIRE_API int         engine_bp_add_link(int from_node, int from_pin, int to_node, int to_pin);
EYESCIRE_API void        engine_bp_clear_pin(int node, int pin);

EYESCIRE_API int         engine_bp_pin_count(int kind);
EYESCIRE_API int         engine_bp_pin_dir(int kind, int pin);  /* 0 in, 1 out */
EYESCIRE_API int         engine_bp_pin_type(int kind, int pin); /* 0 exec 1 bool 2 float 3 string 4 entity */
EYESCIRE_API const char* engine_bp_pin_name(int kind, int pin);
EYESCIRE_API const char* engine_bp_kind_name(int kind);
EYESCIRE_API int         engine_bp_node_pin_count(int node);
EYESCIRE_API int         engine_bp_node_pin_dir(int node, int pin);
EYESCIRE_API int         engine_bp_node_pin_type(int node, int pin);
EYESCIRE_API const char* engine_bp_node_pin_name(int node, int pin);
EYESCIRE_API int         engine_bp_fn_count();
EYESCIRE_API const char* engine_bp_fn_name(int i);
EYESCIRE_API int         engine_bp_fn_find(const char* name);
EYESCIRE_API int         engine_bp_editing();
EYESCIRE_API void        engine_bp_edit_fn(int i);
EYESCIRE_API int         engine_bp_add_fn();
EYESCIRE_API void        engine_bp_remove_fn(int i);
EYESCIRE_API int         engine_bp_fn_argc();
EYESCIRE_API void        engine_bp_fn_set_argc(int n);
EYESCIRE_API const char* engine_bp_fn_arg(int slot);
EYESCIRE_API void        engine_bp_fn_set_arg(int slot, const char* name);
EYESCIRE_API void        engine_bp_fn_set_name(const char* name);
EYESCIRE_API int         engine_bp_add_call(const char* name, int x, int y);
EYESCIRE_API void        engine_bp_call_set_fn(int node, int fnIndex);
EYESCIRE_API void        engine_bp_values_forget(int id);
EYESCIRE_API void        engine_bp_values_clear();
EYESCIRE_API float       engine_bp_value_get(int slot, int index, float fallback);
EYESCIRE_API void        engine_bp_value_set(int slot, int index, float v);
EYESCIRE_API int         engine_bp_value_get_bool(int slot, int index, int fallback);
EYESCIRE_API void        engine_bp_value_set_bool(int slot, int index, int v);
EYESCIRE_API const char* engine_bp_value_get_str(int slot, int index, const char* fallback);
EYESCIRE_API void        engine_bp_value_set_str(int slot, int index, const char* v);
/* Flow state, math and Play tracing used by generated blueprint scripts. */
EYESCIRE_API float       engine_bp_state_get(int slot, int key);
EYESCIRE_API void        engine_bp_state_set(int slot, int key, float v);
EYESCIRE_API float       engine_bp_clock_ms();
EYESCIRE_API float       engine_bp_rand(float lo, float hi);
EYESCIRE_API float       engine_bp_fn1(int op, float x);
EYESCIRE_API float       engine_bp_fn2(int op, float a, float b);
EYESCIRE_API const char* engine_bp_fmt(float v, int decimals);
EYESCIRE_API void        engine_bp_trace(int hash, int key);
EYESCIRE_API void        engine_bp_trace_value(int hash, int key, int pin, float v);
EYESCIRE_API void        engine_bp_debug(int on);
EYESCIRE_API int         engine_bp_hot(int node);
EYESCIRE_API const char* engine_bp_pin_value(int node, int pin);
/* Editor tools: undo, selection, clipboard, reroutes, comments, problems. */
EYESCIRE_API int         engine_bp_commit();
EYESCIRE_API int         engine_bp_undo();
EYESCIRE_API int         engine_bp_redo();
EYESCIRE_API int         engine_bp_can_undo();
EYESCIRE_API int         engine_bp_can_redo();
EYESCIRE_API void        engine_bp_sel_clear();
EYESCIRE_API void        engine_bp_sel_set(int node, int on);
EYESCIRE_API int         engine_bp_sel_get(int node);
EYESCIRE_API int         engine_bp_sel_count();
EYESCIRE_API int         engine_bp_sel_first();
EYESCIRE_API void        engine_bp_sel_grab();
EYESCIRE_API void        engine_bp_sel_drag(int dx, int dy);
EYESCIRE_API int         engine_bp_sel_delete();
EYESCIRE_API int         engine_bp_copy();
EYESCIRE_API int         engine_bp_clip_count();
EYESCIRE_API int         engine_bp_paste(int x, int y);
EYESCIRE_API int         engine_bp_duplicate();
EYESCIRE_API int         engine_bp_split_link(int link, int x, int y);
EYESCIRE_API int         engine_bp_wrap_comment(int x, int y, int w, int h);
EYESCIRE_API int         engine_bp_issue_level(int node);
EYESCIRE_API const char* engine_bp_issue_text(int node);
EYESCIRE_API int         engine_bp_issue_count(int level);
EYESCIRE_API int         engine_bp_pin_has_default(int node, int pin);
EYESCIRE_API const char* engine_bp_node_default(int node, int pin);
EYESCIRE_API int         engine_bp_node_set_default(int node, int pin, const char* s);
EYESCIRE_API const char* engine_bp_kind_help(int);
EYESCIRE_API int         engine_bp_kind_color(int);
EYESCIRE_API int         engine_bp_var_shown(int);
EYESCIRE_API void        engine_bp_var_set_shown(int, int);
EYESCIRE_API int         engine_bp_start_each();
EYESCIRE_API void        engine_bp_set_start_each(int);
EYESCIRE_API int         engine_bp_menu_build(const char*, int, int, int);
EYESCIRE_API int         engine_bp_menu_type(int);
EYESCIRE_API int         engine_bp_menu_cat(int);
EYESCIRE_API int         engine_bp_menu_count(int);
EYESCIRE_API const char* engine_bp_menu_label(int);
EYESCIRE_API const char* engine_bp_menu_help(int);
EYESCIRE_API const char* engine_bp_cat_name(int);
EYESCIRE_API int         engine_bp_cat_color(int);
EYESCIRE_API int         engine_bp_menu_pick(int, int, int);
EYESCIRE_API int         engine_bp_collapse(const char*);
EYESCIRE_API int         engine_bp_is_own_node();
EYESCIRE_API const char* engine_bp_own_file(const char*);
EYESCIRE_API int         engine_bp_own_uses(const char*);
EYESCIRE_API const char* engine_bp_own_rename(const char*, const char*);
EYESCIRE_API int         engine_bp_own_delete(const char*);
EYESCIRE_API int         engine_bp_own_pin_add(int, int);
EYESCIRE_API void        engine_bp_own_pin_remove(int, int);
EYESCIRE_API void        engine_bp_own_pin_set(int, int, int, const char*);
EYESCIRE_API const char* engine_bp_own_pin_def(int, int);
EYESCIRE_API int         engine_bp_events_find();
EYESCIRE_API const char* engine_bp_event_at(int);
EYESCIRE_API int         engine_bp_remote_count(int);
EYESCIRE_API const char* engine_bp_remote_name(int, int);
EYESCIRE_API void        engine_bp_callon_set(int, const char*, const char*);
EYESCIRE_API void        engine_bp_calls_renamed(const char*, const char*);
EYESCIRE_API int         engine_bp_tidy();
EYESCIRE_API int         engine_bp_example_count();
EYESCIRE_API const char* engine_bp_example_name(int);
EYESCIRE_API const char* engine_bp_example_help(int);
EYESCIRE_API int         engine_bp_create_example(const char*, int);
EYESCIRE_API int         engine_talk_send(int, const char*, double);
EYESCIRE_API int         engine_talk_send_all(const char*, double);
EYESCIRE_API int         engine_talk_event_is(const char*);
EYESCIRE_API const char* engine_talk_event_name();
EYESCIRE_API double      engine_talk_event_value();
EYESCIRE_API int         engine_talk_event_from();
/* Saved games (save.inl), trigger zones (zones.inl), input actions (actions.inl). */
EYESCIRE_API void engine_bp_values_forget_slot(int);
EYESCIRE_API void engine_save_value(int, const char*, double);
EYESCIRE_API void engine_save_value_text(int, const char*, const char*);
EYESCIRE_API double engine_saved_value(int, const char*, double);
EYESCIRE_API const char* engine_saved_value_text(int, const char*, const char*);
EYESCIRE_API int engine_save_has(const char*);
EYESCIRE_API void engine_save_remove(const char*);
EYESCIRE_API void engine_save_clear();
EYESCIRE_API int engine_save_game(int);
EYESCIRE_API int engine_load_game(int);
EYESCIRE_API int engine_save_exists(int);
EYESCIRE_API void engine_save_delete(int);
EYESCIRE_API const char* engine_save_info(int, int);
EYESCIRE_API const char* engine_save_folder();
EYESCIRE_API int engine_save_delete_all();
EYESCIRE_API int engine_entity_keep_saved(int);
EYESCIRE_API void engine_entity_set_keep_saved(int, int);
EYESCIRE_API int engine_zone_event(int, int);
EYESCIRE_API int engine_zone_count(int);
EYESCIRE_API int engine_zone_object(int, int);
EYESCIRE_API int engine_zone_has(int, int);
EYESCIRE_API const char* engine_entity_zone(int, int);
EYESCIRE_API void engine_entity_set_zone(int, int, const char*);
EYESCIRE_API int engine_entity_zone_once(int);
EYESCIRE_API void engine_entity_set_zone_once(int, int);

/* host/players.inl: players and split screen. p is 1 to 4. */
EYESCIRE_API int engine_split_count();
EYESCIRE_API int engine_split_player(int i);
EYESCIRE_API int engine_split_rect(int i, int which, int w, int h);
EYESCIRE_API void engine_r3d_split(int n, int x, int y, int w, int h);
EYESCIRE_API int engine_entity_player(int s);
EYESCIRE_API void engine_entity_set_player(int s, int p);
EYESCIRE_API int engine_entity_player_of(int s);
EYESCIRE_API int engine_player_setting(int which);   /* 0 join by a button, 1 one above the other, 2 share the keyboard */
EYESCIRE_API void engine_player_set_setting(int which, int v);
EYESCIRE_API int engine_player_in(int p);
EYESCIRE_API int engine_player_now(int p);
EYESCIRE_API int engine_player_count();
EYESCIRE_API int engine_player_max();
EYESCIRE_API int engine_player_add();

/* Looks (looks.inl). s: a Look Zone, or -1 for the scene. */
EYESCIRE_API int engine_look_count();
EYESCIRE_API const char* engine_look_name(int i);
EYESCIRE_API const char* engine_look_get(int s);
EYESCIRE_API void engine_look_set(int s, const char* name);
EYESCIRE_API int engine_look_strength(int s);
EYESCIRE_API void engine_look_set_strength(int s, int v);
EYESCIRE_API int engine_look_value(int s, int k, int which);   /* which: 0 value, 1 lowest, 2 highest, 3 the preset's */
EYESCIRE_API void engine_look_set_value(int s, int k, int v);
EYESCIRE_API int engine_look_changed(int s);
EYESCIRE_API int engine_entity_look_fade(int s);               /* tenths of a second */
EYESCIRE_API void engine_entity_set_look_fade(int s, int v);
EYESCIRE_API void engine_look_play(const char* name, int strength, float secs);
EYESCIRE_API const char* engine_look_current();
EYESCIRE_API int engine_look_swatch(int i, int which);         /* 0xRRGGBB */
EYESCIRE_API int engine_player_remove(int p);
EYESCIRE_API int engine_player_device(int p);
EYESCIRE_API int engine_player_set_device(int p, int dev);
EYESCIRE_API int engine_player_camera(int p);
EYESCIRE_API int engine_action_state(const char* name, int p, int which);
EYESCIRE_API float engine_player_action_strength(const char* name, int p);

/* host/fx.inl: particle effects */
EYESCIRE_API const char* engine_entity_fx(int s);
EYESCIRE_API void engine_entity_set_fx(int s, const char* t);
EYESCIRE_API int engine_entity_fx_auto(int s);
EYESCIRE_API void engine_entity_set_fx_auto(int s, int v);
EYESCIRE_API int engine_entity_fx_amount(int s);
EYESCIRE_API void engine_entity_set_fx_amount(int s, int v);
EYESCIRE_API int engine_entity_fx_scale(int s);
EYESCIRE_API void engine_entity_set_fx_scale(int s, int v);
EYESCIRE_API int engine_fx_preset_count();
EYESCIRE_API const char* engine_fx_preset_name(int i);
EYESCIRE_API int engine_fx_preset_group(int i);
EYESCIRE_API int engine_entity_fx_use(int s, const char* name);
EYESCIRE_API int engine_fx_layers(int s);
EYESCIRE_API int engine_fx_layer_do(int s, int i, int which);
EYESCIRE_API int engine_fx_get(int s, int i, const char* key);
EYESCIRE_API void engine_fx_set(int s, int i, const char* key, int v);
EYESCIRE_API int engine_fx_limit(const char* key, int which);
EYESCIRE_API const char* engine_fx_word(int s, int i, int which);
EYESCIRE_API void engine_fx_set_word(int s, int i, int which, const char* t);
EYESCIRE_API int engine_fx_points(int s, int i, int c);
EYESCIRE_API int engine_fx_point_x(int s, int i, int c, int k);
EYESCIRE_API int engine_fx_point_v(int s, int i, int c, int k);
EYESCIRE_API void engine_fx_point_set(int s, int i, int c, int k, int x, int v);
EYESCIRE_API int engine_fx_point_add(int s, int i, int c, int x, int v);
EYESCIRE_API void engine_fx_point_remove(int s, int i, int c, int k);
EYESCIRE_API int engine_fx_curve_at(int s, int i, int c, int x);
EYESCIRE_API void engine_fx_curve_reset(int s, int i, int c);
EYESCIRE_API void engine_particles_start(int s);
EYESCIRE_API void engine_particles_stop(int s);
EYESCIRE_API int engine_particles_on(int s);
EYESCIRE_API int engine_play_effect(const char* name, float x, float y, float z, int percent);
EYESCIRE_API void engine_effect_stop(int id);
EYESCIRE_API int engine_play_effect_on(int s, const char* name, int percent);
EYESCIRE_API int engine_action_down(const char*);
EYESCIRE_API int engine_action_pressed(const char*);
EYESCIRE_API int engine_action_released(const char*);
EYESCIRE_API float engine_action_strength(const char*);
EYESCIRE_API const char* engine_action_text(const char*, int);
EYESCIRE_API int engine_action_rebind(const char*, int);
EYESCIRE_API int engine_action_rebinding();
EYESCIRE_API void engine_action_listen_cancel();
EYESCIRE_API void engine_action_reset_player();
EYESCIRE_API int engine_action_count();
EYESCIRE_API const char* engine_action_name(int);
EYESCIRE_API int engine_action_add(const char*);
EYESCIRE_API int engine_action_rename(int, const char*);
EYESCIRE_API void engine_action_remove(int);
EYESCIRE_API void engine_action_restore();
EYESCIRE_API int engine_action_bind_count(int);
EYESCIRE_API const char* engine_action_bind_name(int, int);
EYESCIRE_API void engine_action_bind_remove(int, int);
EYESCIRE_API void engine_action_listen(int);
EYESCIRE_API int engine_action_listening();
EYESCIRE_API int engine_action_set_binds(int, const char*);
EYESCIRE_API double      engine_talk_call(int, const char*, double, double, double, double);
EYESCIRE_API int         engine_talk_call_is(const char*);
EYESCIRE_API double      engine_talk_call_value(int);
EYESCIRE_API void        engine_talk_call_answer(double);
EYESCIRE_API void        engine_move_by(int, double, double, double);
EYESCIRE_API int         engine_move_toward(int, double, double, double, double);
EYESCIRE_API int         engine_bp_var_count();
EYESCIRE_API const char* engine_bp_var_name(int i);
EYESCIRE_API int         engine_bp_var_type(int i);
EYESCIRE_API const char* engine_bp_var_num(int i);
EYESCIRE_API const char* engine_bp_var_text(int i);
EYESCIRE_API int         engine_bp_var_bool(int i);
EYESCIRE_API int         engine_bp_var_find(const char* name);
EYESCIRE_API int         engine_bp_add_var(int type);
EYESCIRE_API void        engine_bp_remove_var(int i);
EYESCIRE_API void        engine_bp_var_set_name(int i, const char* name);
EYESCIRE_API void        engine_bp_var_set_type(int i, int type);
EYESCIRE_API int         engine_bp_var_set_num(int i, const char* s);
EYESCIRE_API void        engine_bp_var_set_text(int i, const char* s);
EYESCIRE_API void        engine_bp_var_set_bool(int i, int v);
EYESCIRE_API int         engine_bp_add_get(int varIndex, int x, int y);
EYESCIRE_API int         engine_bp_add_set(int varIndex, int x, int y);

EYESCIRE_API int         engine_project_prefab_count();
EYESCIRE_API const char* engine_project_prefab_name(int i);
EYESCIRE_API const char* engine_project_prefab_path(int i);
EYESCIRE_API void        engine_project_rescan_prefabs();
EYESCIRE_API int         engine_project_save_prefab(const char* name, int slot);
EYESCIRE_API int         engine_project_spawn_prefab(int i, int x, int y);

/* assets (any png/jpg/bmp/gif inside <project>/assets) */
EYESCIRE_API int         engine_project_asset_count();
EYESCIRE_API const char* engine_project_asset_name(int i);   /* "player.png" */
EYESCIRE_API const char* engine_project_asset_path(int i);   /* full filesystem path */
EYESCIRE_API const char* engine_project_asset_rel(int i);    /* "assets/player.png" */
EYESCIRE_API void        engine_project_rescan_assets();
EYESCIRE_API void engine_project_poll(int which);
EYESCIRE_API int         engine_project_import_asset(const char* src_path);
/* into_rel is under assets/ ("" = assets root). Folders are copied recursively. */
EYESCIRE_API int         engine_project_import_asset_into(const char* src_path, const char* into_rel);
EYESCIRE_API const char* engine_project_last_import(); /* assets/... after the last successful import */

/* Explorer -> window file drops. eng_drop_clear after handling. */
EYESCIRE_API int         engine_drop_count();
EYESCIRE_API int         engine_drop_x();
EYESCIRE_API int         engine_drop_y();
EYESCIRE_API const char* engine_drop_path(int i);
EYESCIRE_API void        engine_drop_clear();

/* Files the running game reaches from the launch scene. engine_export_used_count
   rebuilds the list: the start scene, scenes a script opens, scripts on those
   scenes, and any project file whose path is written in those scripts. */
EYESCIRE_API int         engine_export_used_count();
EYESCIRE_API const char* engine_export_used_rel(int i); /* "scenes/main.scene" */
EYESCIRE_API int         engine_export_used_has(const char* rel);
EYESCIRE_API int         engine_export_start_index(); /* scene index the build opens */

/* Splash list lives in the project's splash.cfg. The brand screen is the
   built-in "Made with Eyescire Engine" card. engine_splash_run plays the
   brand screen (unless turned off) and then each image: fade in, hold, fade
   out. With skip on, a click or a key advances to the next screen.
   Returns 0 if the window was closed. */
EYESCIRE_API int         engine_splash_brand();
EYESCIRE_API void        engine_splash_set_brand(int on);
EYESCIRE_API int         engine_splash_keys();          /* 1: a click or a key skips to the next screen */
EYESCIRE_API void        engine_splash_set_keys(int on);
EYESCIRE_API int         engine_splash_count();
EYESCIRE_API const char* engine_splash_image(int i);
EYESCIRE_API const char* engine_splash_hold_text(int i);
EYESCIRE_API const char* engine_splash_fade_text(int i);
EYESCIRE_API void        engine_splash_set_hold_text(int i, const char* text);
EYESCIRE_API void        engine_splash_set_fade_text(int i, const char* text);
EYESCIRE_API int         engine_splash_add(const char* image, int hold_ms, int fade_ms);
EYESCIRE_API void        engine_splash_remove(int i);
EYESCIRE_API int         engine_splash_run();

/* ----- 3D (scene v7) and hosts with their own window (EyescirePlayer3D) ----- */
EYESCIRE_API int  engine_entity_z(int slot);          /* px into the screen */
EYESCIRE_API void engine_entity_set_z(int slot, int v);   /* moves children too */
/* First-person walk: yaw in degrees, forward/strafe in -1..1, jump nonzero.
   Slides on static solids and returns 1 when the feet are on a floor. */
EYESCIRE_API int engine_fps_move(int slot, float yaw_deg, float forward, float strafe,
                                int jump, float speed, float jump_speed);
EYESCIRE_API int  engine_entity_depth(int slot);      /* px; 0 = kind default */
EYESCIRE_API void engine_entity_set_depth(int slot, int v);
/* lights: kinds light_directional / light_point / light_spot / light_ambient */
EYESCIRE_API int  engine_entity_light_intensity(int slot);   /* percent */
EYESCIRE_API int  engine_entity_light_range(int slot);       /* px (point, spot) */
EYESCIRE_API int  engine_entity_light_angle(int slot);       /* spot cone, degrees */
EYESCIRE_API int  engine_entity_light_tilt(int slot);        /* degrees into the screen */
EYESCIRE_API void engine_entity_set_light_intensity(int slot, int v);
EYESCIRE_API void engine_entity_set_light_range(int slot, int v);
EYESCIRE_API void engine_entity_set_light_angle(int slot, int v);
EYESCIRE_API void engine_entity_set_light_tilt(int slot, int v);
EYESCIRE_API int  engine_entity_visible(int slot);   /* this object's own flag */
EYESCIRE_API void engine_entity_set_visible(int slot, int on);
EYESCIRE_API int  engine_entity_shown(int slot);     /* 0 if this or a parent is hidden */
EYESCIRE_API const char* engine_entity_model(int slot);       /* .obj, as stored */
EYESCIRE_API const char* engine_entity_model_path(int slot);  /* resolved */
EYESCIRE_API void engine_entity_set_model(int slot, const char* path);
/* Optional PBR maps (relative paths). Empty = use model MTL / none. */
EYESCIRE_API const char* engine_entity_tex_albedo(int slot);
EYESCIRE_API void engine_entity_set_tex_albedo(int slot, const char* path);
EYESCIRE_API const char* engine_entity_tex_normal(int slot);
EYESCIRE_API void engine_entity_set_tex_normal(int slot, const char* path);
EYESCIRE_API const char* engine_entity_tex_rough(int slot);
EYESCIRE_API void engine_entity_set_tex_rough(int slot, const char* path);
EYESCIRE_API const char* engine_entity_tex_metal(int slot);
EYESCIRE_API void engine_entity_set_tex_metal(int slot, const char* path);
EYESCIRE_API const char* engine_entity_tex_height(int slot);
EYESCIRE_API void engine_entity_set_tex_height(int slot, const char* path);
EYESCIRE_API const char* engine_entity_tex_ao(int slot);
EYESCIRE_API void engine_entity_set_tex_ao(int slot, const char* path);
EYESCIRE_API int  engine_entity_mat_rough(int slot);
EYESCIRE_API void engine_entity_set_mat_rough(int slot, int v);
EYESCIRE_API int  engine_entity_mat_metal(int slot);
EYESCIRE_API void engine_entity_set_mat_metal(int slot, int v);
/* Emission (Filament): glow color 0..255, strength in hundredths (0 off,
   100 = 1x, 1000 = 10x), optional point light, optional map of what glows. */
EYESCIRE_API int  engine_entity_emis_r(int slot);
EYESCIRE_API int  engine_entity_emis_g(int slot);
EYESCIRE_API int  engine_entity_emis_b(int slot);
EYESCIRE_API void engine_entity_set_emis_color(int slot, int r, int g, int b);
EYESCIRE_API int  engine_entity_emis_strength(int slot);
EYESCIRE_API void engine_entity_set_emis_strength(int slot, int v);
EYESCIRE_API int  engine_entity_emis_light(int slot);
EYESCIRE_API void engine_entity_set_emis_light(int slot, int on);
EYESCIRE_API const char* engine_entity_tex_emissive(int slot);
EYESCIRE_API void engine_entity_set_tex_emissive(int slot, const char* path);
/* Recapture the scene's reflection probe (Filament view). */
EYESCIRE_API void engine_refl_probe_bake(void);
EYESCIRE_API void engine_gi_bake(void);
EYESCIRE_API int engine_entity_gi_progress(int slot);
EYESCIRE_API void engine_r3d_gi_marker(int slot);
EYESCIRE_API int  engine_entity_gi(int slot, int which);
EYESCIRE_API void engine_entity_set_gi(int slot, int which, int v);
/* Water (kind "water"): which = 0 clarity, 1 wave strength, 2 wave speed,
   4 flow speed (all 0..100), 3 flow direction in degrees (0..359),
   5..7 deep color r, g, b (0..255), 8 visibility in meters (1..100),
   9 caustics, 10 bend, 11 foam, 12 foam width (0..100 = 0..2 m),
   13 wet shore (0/1), 14 ocean waves (0/1), 15 wind direction in degrees
   (0..359), 16 wave size (0..100 = about 4 m to 120 m between crests),
   17 splashes, 18 ripples (0..100). splash makes a splash at scene x, z on
   whatever water is there (strength 0..100; 0 when there is none).
   height_at gives the moving surface's scene y under scene x, z, the same
   waves the renderer draws (-1e9 off the water). */
EYESCIRE_API int  engine_entity_water(int slot, int which);
EYESCIRE_API void engine_entity_set_water(int slot, int which, int v);
EYESCIRE_API double engine_water_height_at(int slot, double x, double z);
EYESCIRE_API int engine_water_splash(double x, double z, int strength);
/* Scatter on a cube or cylinder top (Filament): which = 0 on (0/1),
   1 grass density, 2 grass height, 3 flowers, 4 dry grass, 5 rock density,
   6 rock size (all 0..100). */
EYESCIRE_API int  engine_entity_scatter(int slot, int which);
EYESCIRE_API void engine_entity_set_scatter(int slot, int which, int v);
EYESCIRE_API int  engine_entity_scatter_painted(int slot);
/* Whole layer (0 grass, 1 rocks, 2 grass and rocks, 3 trees, 4 bushes)
   set to value 0..255. */
EYESCIRE_API void engine_entity_scatter_fill(int slot, int layer, int value);
/* Scatter which = 7 tree density, 8 bush and fern density, 9 forest size
   (50 = natural), 10 forest kind (0 mixed, 1 broadleaf, 2 pine, 3 birch).
   1 when trees or bushes have been painted. */
EYESCIRE_API int  engine_entity_forest_painted(int slot);
/* Tree object (kind "tree", Filament): which = 0 species (0 oak, 1 pine,
   2 birch, 3 bush, 4 fern; a new species takes its natural width), 1 look
   (0..3), 2 leaves (0..100). */
EYESCIRE_API int  engine_entity_tree(int slot, int which);
EYESCIRE_API void engine_entity_set_tree(int slot, int which, int v);
/* Fog Volume (kind "fog_volume", Filament): which = 0 density (0..100),
   1 edge softness (0..100). Its color is the entity's color. */
EYESCIRE_API int  engine_entity_fog(int slot, int which);
EYESCIRE_API void engine_entity_set_fog(int slot, int which, int v);
/* Light shadows (Filament): which = 0 cast (-1 auto: the sun casts, lamps do
   not; 0 off; 1 on), 1 softness (0..400, 100 = natural). Lamp shadows are
   kept for the few shadowed lamps nearest the camera. */
EYESCIRE_API int  engine_entity_light_shadow(int slot, int which);
EYESCIRE_API void engine_entity_set_light_shadow(int slot, int which, int v);
/* Trail 3D (kind "trail3d", Filament): a ribbon or tube left behind as the
   object moves (parent it to a moving object), or a straight beam. The
   entity color is the head color. which = 0 shape (0 ribbon facing the
   camera, 1 flat across the object's up axis, 2 tube), 1 beam (0/1), 2 life
   ms (50..10000), 3 width px (1..512), 4 end width % (0..400), 5..8 end color
   r, g, b, a, 9 glow (0..400), 10 lit by the scene (0/1), 11 min speed px/s
   (0..4000; slower lays no trail), 12 soft edges (0..100), 13 beam length px
   (8..20000) when there is no target. The beam goes to the entity named by
   the target, else along the object's +X. clear wipes the trail. preset:
   0 sword slash, 1 rocket smoke, 2 laser, 3 magic, 4 tire marks (sets the
   color too). */
EYESCIRE_API int  engine_entity_trail(int slot, int which);
EYESCIRE_API void engine_entity_set_trail(int slot, int which, int v);
EYESCIRE_API const char* engine_entity_trail_target(int slot);
EYESCIRE_API void engine_entity_set_trail_target(int slot, const char* name);
EYESCIRE_API void engine_entity_trail_clear(int slot);
EYESCIRE_API void engine_entity_trail_preset(int slot, int preset);
/* Navigation (host/nav.inl). A Nav Area (kind "nav_area") bakes where agents
   can walk inside its box from what is solid there (static and kinematic
   rigidbodies, terrains, tree trunks, glass). Any object can be an agent.
   which = 0 cell cm (5..200), 1 agent radius cm (5..500), 2 agent height cm
   (20..1000), 3 step cm (0..300), 4 steepest slope deg (0..85), 5 show the
   walkable area in the editor (0/1), 6 rebake while playing (0/1) - these
   seven on the area - then on an agent: 7 is an agent (0/1), 8 speed cm/s
   (10..5000), 9 turn deg/s (30..3000), 10 stop distance cm (0..2000),
   11 steer round others (0/1), 12 face where it walks (0/1), 13 route mode
   (0 loop, 1 back and forth, 2 once), 14 wait at each waypoint ms
   (0..60000), 15 start on Play (0/1: follow navFollow, else the route).
   The route is waypoint names, comma separated. */
EYESCIRE_API int  engine_entity_nav(int slot, int which);
EYESCIRE_API void engine_entity_set_nav(int slot, int which, int v);
EYESCIRE_API const char* engine_entity_nav_route(int slot);
EYESCIRE_API void engine_entity_set_nav_route(int slot, const char* names);
EYESCIRE_API const char* engine_entity_nav_follow(int slot);
EYESCIRE_API void engine_entity_set_nav_follow(int slot, const char* name);
/* While playing. Positions are scene px; in 3D y is where to stand (the
   ground under it is found), in 2D (top-down) the plane is x, y. */
EYESCIRE_API int   engine_nav_move_to(int slot, float x, float y, float z);
EYESCIRE_API int   engine_nav_follow(int slot, int target);
EYESCIRE_API int   engine_nav_patrol(int slot);
EYESCIRE_API void  engine_nav_stop(int slot);
/* 0 idle, 1 moving, 2 arrived, 3 got as near as it can, 4 no way there */
EYESCIRE_API int   engine_nav_status(int slot);
/* 1 arrived (or reached a waypoint), 2 could not get there; read once */
EYESCIRE_API int   engine_nav_take_event(int slot);
EYESCIRE_API float engine_nav_remaining(int slot);
EYESCIRE_API int   engine_nav_route_index(int slot);
/* Queries (also in the editor). find_path returns the point count. */
EYESCIRE_API int   engine_nav_find_path(float x0, float y0, float z0, float x1, float y1, float z1);
EYESCIRE_API float engine_nav_path_point(int i, int axis);
EYESCIRE_API int   engine_nav_nearest_point(float x, float y, float z);
EYESCIRE_API int   engine_nav_random_point(float x, float y, float z, float radius);
EYESCIRE_API float engine_nav_point(int axis);
EYESCIRE_API void  engine_nav_rebuild(void);
/* which: 0 walkable cells, 1 islands, 2 columns across, 3 deep, 4 cell px,
   5 bake count, 6 1 while a change waits to bake */
EYESCIRE_API int   engine_nav_area_info(int slot, int which);
/* Editor drawing: 3D overlay (Filament), 2D walkable runs, agent paths. */
EYESCIRE_API void  engine_nav_draw(int playing);
EYESCIRE_API int   engine_nav2d_runs(int slot);
EYESCIRE_API int   engine_nav2d_run(int i, int which);
EYESCIRE_API float engine_nav_agent_path(int slot, int i, int which);
/* Senses (sight and hearing). which: 0 on, 1 view angle deg, 2 sight range cm,
   3 hearing %, 4 reaction (0 events only, 1 chase, 2 flee), 5 notice ms,
   6 search seconds. Watch: names, comma separated (a name also matches names
   starting with it). */
EYESCIRE_API int   engine_entity_sense(int slot, int which);
EYESCIRE_API void  engine_entity_set_sense(int slot, int which, int v);
EYESCIRE_API const char* engine_entity_sense_watch(int slot);
EYESCIRE_API void  engine_entity_set_sense_watch(int slot, const char* names);
/* While playing: state 0 calm, 1 suspicious, 2 alert, 3 searching. */
EYESCIRE_API int   engine_sense_state(int slot);
EYESCIRE_API int   engine_sense_sees(int slot);
EYESCIRE_API int   engine_sense_awareness(int slot);
EYESCIRE_API int   engine_sense_target(int slot);
EYESCIRE_API float engine_sense_last(int slot, int axis);
/* 1 seen, 2 lost, 3 heard; 0 when nothing new. */
EYESCIRE_API int   engine_sense_take_event(int slot);
EYESCIRE_API void  engine_make_noise(float x, float y, float z, float radius_m);
EYESCIRE_API void  engine_sense_draw(void);
/* Size a Nav Area to hold everything solid; the solid point under a pixel of
   the 3D view (read with engine_nav_point). */
EYESCIRE_API int   engine_nav_fit(int slot);
EYESCIRE_API int   engine_nav_screen_point(int x, int y);
/* Walk to a random reachable spot within radius_m meters. */
EYESCIRE_API int   engine_nav_wander(int slot, float radius_m);
/* Terrain (Filament): a height grid over its box (width x depth, height =
   the tallest hill), saved with the scene. which: 0 detail (0..3 = 65, 129,
   257, 513 points a side; resamples), 1 seed, 2 style (0 hills, 1 mountains,
   2 plateaus, 3 valleys, 4 island, 5 flat), 3 roughness, 4 feature size,
   5 erosion (0..100; these four are used by generate), 6 rock above this
   slope (degrees), 7 sand below this height %, 8 snow above this height %
   (100 = none), 9 dirt patches, 10 layer picture size in meters. Layers:
   0 grass, 1 dirt, 2 rock, 3 sand, 4 snow; a texture path replaces the
   built-in look of a layer ("" = built in). generate makes new hills and
   clears the paint. load_heightmap makes them from a picture (white high,
   black low; PNG, 16-bit too, JPG, BMP, TGA or a square .raw / .r16): full 1
   stretches it over the whole height of the box, smooth 0..20 rounds the
   ground; 1 when it worked. height_at gives the ground's scene y under scene x, z
   (-1e9 off the terrain); find gives the first terrain there. brush_at is
   one dab at scene x, z (radius px, strength 0..100), tool 0 raise, 1 lower,
   2 smooth, 3 flatten, 4 noise, 5 erode, 6 path, 10..14 paint a layer,
   15 paint back to the rules; call stroke first so flatten and path pick
   their height anew. fill paints one layer everywhere (-1 = clear paint).
   hit / brush: the same under a pixel of the editor view (radius meters). */
EYESCIRE_API int  engine_entity_terrain(int slot, int which);
EYESCIRE_API void engine_entity_set_terrain(int slot, int which, int v);
EYESCIRE_API const char* engine_entity_terrain_tex(int slot, int layer);
EYESCIRE_API void engine_entity_set_terrain_tex(int slot, int layer, const char* path);
EYESCIRE_API void engine_terrain_generate(int slot);
EYESCIRE_API int  engine_terrain_load_heightmap(int slot, const char* path, int full, int smooth);
EYESCIRE_API double engine_terrain_height_at(int slot, double x, double z);
EYESCIRE_API int  engine_terrain_find(double x, double z, double* y);
EYESCIRE_API void engine_terrain_stroke(int slot);
EYESCIRE_API int  engine_terrain_brush_at(int slot, int tool, double x, double z, double radius, int strength);
EYESCIRE_API void engine_terrain_fill(int slot, int layer);
EYESCIRE_API void engine_entity_terrain_copy(int dst, int src);
EYESCIRE_API int  engine_terrain_hit(int slot, int x, int y);
EYESCIRE_API int  engine_terrain_brush(int slot, int x, int y, int tool, double radius_m, int strength);
/* Scene shadows (Filament): which = 0 softness (0..400, 100 = natural),
   1 distance in meters (10..2000; shadows fade out before it), 2 contact
   shadows (0/1), 3 contact reach in cm (5..300). Saved with the scene. */
EYESCIRE_API int  engine_shadow_get(int which);
EYESCIRE_API void engine_shadow_set(int which, int v);
/* Vertex lighting of a 3D scene (Filament), the look of older games: which =
   0 on, 1 the widest gap between lit corners on boxes and cylinders in cm
   (25..1000). Saved with the scene. */
EYESCIRE_API int  engine_vertex_light_get(int which);
EYESCIRE_API void engine_vertex_light_set(int which, int v);
/* Bounce light for the whole scene (Filament): 0 on, 1 strength in %. */
EYESCIRE_API int  engine_bounce_get(int which);
EYESCIRE_API void engine_bounce_set(int which, int v);
/* Live sky clouds (sky 5, Filament): which = 0 cover (0..100), 1 density
   (0..100), 2 cloud base height in meters (200..6000), 3 drift speed (0..300
   % of the wind), 4..6 tint red/green/blue, 7 quality (0 flat, 1 medium,
   2 high), 8 cover changes by itself (0..100), 9 cloud shadows on the ground
   (0..100), 10 moon phase (-1 by the days, else 0..100, 50 full). Saved
   with the scene. Rain and snow bring overcast on top of these. */
EYESCIRE_API int  engine_cloud_get(int which);
EYESCIRE_API void engine_cloud_set(int which, int v);
/* Editor brush: 1 when pixel (x, y) is over the slot's top face; the hit is
   in engine_r3d_hx / hy / hz. paint adds (add 1) or removes (add 0) grass
   (layer 0), rocks (1), trees (3) or bushes (4) in a soft circle; radius in world units,
   strength 0..100 per dab. */
EYESCIRE_API int  engine_scatter_hit(int slot, int x, int y);
EYESCIRE_API int  engine_scatter_paint(int slot, int x, int y, int layer, int add, double radius, int strength);
EYESCIRE_API int  engine_entity_mat_bump(int slot);
EYESCIRE_API void engine_entity_set_mat_bump(int slot, int v);
EYESCIRE_API int  engine_entity_mat_tile(int slot);
EYESCIRE_API void engine_entity_set_mat_tile(int slot, int v);
/* Built-in surfaces (Filament): generated color, bumps, shine, AO and
   height. engine_surface_name(0) is "none"; the others are brick, stone,
   cobblestone, concrete, plaster, wood, tiles, metal, rusty_metal, rock,
   fabric and gravel. engine_surface_id gives -1 for an unknown name.
   Per object: which 0 surface id, 1 depth (parallax of any height map,
   0..100), 2 wear (dirt, chips and variation, 0..100), 3 tint (how much
   the object's color recolors it, 0..100). */
EYESCIRE_API int         engine_surface_count(void);
EYESCIRE_API const char* engine_surface_name(int id);
EYESCIRE_API int         engine_surface_id(const char* name);
EYESCIRE_API int  engine_entity_surface(int slot, int which);
EYESCIRE_API void engine_entity_set_surface(int slot, int which, int v);
/* Glass (Filament). which: 0 on (0/1), 1 frost 0..100, 2 bend 0..100,
   3 tint 0..100 (how much the color tints it), 4 breakable (0/1, cubes),
   5 strength 0..100, 6 shards 0..100 (how many pieces), 7 seconds the
   pieces stay (2..120, 120 = forever). While playing: engine_glass_hit
   hits breakable glass at scene point x, y, z with power in percent of
   what it takes (100+ shatters it, 20..99 cracks it; cracks add up), from
   the camera's side; engine_glass_break shatters it; engine_glass_repair
   makes it whole; engine_glass_damage is 0..100 (100 = broken). */
EYESCIRE_API int  engine_entity_glass(int slot, int which);
EYESCIRE_API void engine_entity_set_glass(int slot, int which, int v);
EYESCIRE_API int  engine_glass_hit(int slot, float x, float y, float z, float power);
EYESCIRE_API int  engine_glass_break(int slot);
EYESCIRE_API void engine_glass_repair(int slot);
EYESCIRE_API int  engine_glass_broken(int slot);
EYESCIRE_API int  engine_glass_damage(int slot);
EYESCIRE_API int  engine_glass_shard_count(void);
EYESCIRE_API const char* engine_entity_sound(int slot);
EYESCIRE_API void engine_entity_set_sound(int slot, const char* path);
EYESCIRE_API int  engine_entity_sound_loop(int slot);
EYESCIRE_API void engine_entity_set_sound_loop(int slot, int on);
EYESCIRE_API int  engine_entity_sound_range(int slot);
EYESCIRE_API void engine_entity_set_sound_range(int slot, int px);
EYESCIRE_API int  engine_entity_emit_rate(int slot);
EYESCIRE_API void engine_entity_set_emit_rate(int slot, int v);
EYESCIRE_API int  engine_entity_emit_life(int slot);
EYESCIRE_API void engine_entity_set_emit_life(int slot, int v);
EYESCIRE_API int  engine_entity_emit_speed(int slot);
EYESCIRE_API void engine_entity_set_emit_speed(int slot, int v);
EYESCIRE_API int  engine_entity_emit_spread(int slot);
EYESCIRE_API void engine_entity_set_emit_spread(int slot, int v);
EYESCIRE_API int  engine_entity_emit_size(int slot);
EYESCIRE_API void engine_entity_set_emit_size(int slot, int v);
EYESCIRE_API int  engine_entity_emit_hd(int slot);
EYESCIRE_API void engine_entity_set_emit_hd(int slot, int on);
EYESCIRE_API int  engine_entity_aa(int slot);          /* -1 project, 0 off, 1 on */
EYESCIRE_API void engine_entity_set_aa(int slot, int mode);
EYESCIRE_API int  engine_emit_burst(const char* path, float x, float y, float z, int r, int g, int b, int hd);
EYESCIRE_API void engine_particles_draw_2d();
EYESCIRE_API int  engine_scene_render3d();            /* 1 = play in 3D */
EYESCIRE_API void engine_scene_set_render3d(int on);
EYESCIRE_API int  engine_scene_clear_r();
EYESCIRE_API int  engine_scene_clear_g();
EYESCIRE_API int  engine_scene_clear_b();
EYESCIRE_API void engine_scene_set_clear(int r, int g, int b);
EYESCIRE_API float engine_scene_fov();
EYESCIRE_API void engine_scene_set_fov(float deg);
EYESCIRE_API int  engine_scene_sky();                 /* 0 day, 1 sunset, 2 night, 3 custom, 4 solid, 5 live */
EYESCIRE_API void engine_scene_set_sky(int mode);
EYESCIRE_API const char* engine_scene_sky_face(int face); /* 0..5: right left up down front back */
EYESCIRE_API void engine_scene_set_sky_face(int face, const char* path);

/* Day/night cycle (drives the first directional + ambient light + clear color). */
EYESCIRE_API int   engine_day_cycle();
EYESCIRE_API void  engine_set_day_cycle(int on);
EYESCIRE_API float engine_day_time();                 /* 0..1 */
EYESCIRE_API void  engine_set_day_time(float t);
EYESCIRE_API void  engine_set_fog_clear(int units);         /* how far round the camera the even haze stays thin; 0 when Play stops */
EYESCIRE_API void  engine_set_sky_haze(int percent);         /* thin high haze in the live sky: less blue; 0 when Play stops */
EYESCIRE_API void  engine_set_day_light(int sun, int sky);   /* percent of the cycle's own light, 0..400; 100 when Play stops */
EYESCIRE_API float engine_day_length();               /* seconds per full loop */
EYESCIRE_API void  engine_set_day_length(float sec);
EYESCIRE_API int   engine_day_paused();
EYESCIRE_API void  engine_set_day_paused(int on);
EYESCIRE_API void  engine_day_apply();

/* Weather: 0 none, 1 rain, 2 snow. Wetness/snow cover are 0..1 render tints. */
EYESCIRE_API int   engine_weather();
EYESCIRE_API void  engine_set_weather(int mode);
EYESCIRE_API int   engine_weather_intensity();        /* 0..100 */
/* Weather settings (index: 0 puddles, 1 snow max, 2 speed, 3 storms, 4 gusts,
   5 cycle on, 6 cycle seconds, 7 shelter, 8 haze, 9 sounds) */
EYESCIRE_API int   engine_wx_get(int which);
EYESCIRE_API void  engine_wx_set(int which, int v);
EYESCIRE_API void  engine_weather_lightning(void);
EYESCIRE_API int   engine_weather_now(void);            /* 0 clear, 1 rain, 2 snow */
EYESCIRE_API int   engine_weather_now_intensity(void);  /* 0..100 */
EYESCIRE_API int   engine_puddles_now(void);            /* 0..100 */
EYESCIRE_API void  engine_set_weather_intensity(int v);
EYESCIRE_API float engine_wetness();
EYESCIRE_API float engine_snow_cover();
EYESCIRE_API void  engine_set_wetness(float v);
EYESCIRE_API void  engine_set_snow_cover(float v);

/* Wind for grass (Filament): strength 0..100, direction in degrees
   (0 = +x, 90 = into the scene). Saved with the scene. */
EYESCIRE_API int   engine_wind_strength();
EYESCIRE_API void  engine_set_wind_strength(int v);
EYESCIRE_API int   engine_wind_dir();
EYESCIRE_API void  engine_set_wind_dir(int deg);
/* Season for trees (Filament): 0..100 round the year, 0 spring, 25 summer,
   50 autumn, 75 winter. Saved with the scene. */
EYESCIRE_API int   engine_season();
EYESCIRE_API void  engine_set_season(int v);
/* Volumetric fog and light beams (Filament), saved with the scene. which:
   0 on (0/1), 1 haze (0..100), 2 ground fog (0..100), 3 ground fog height
   (0..100), 4 floor offset (-100..100 units from the top of the biggest
   ground object), 5..7 color (0..255), 8 light it scatters (0..300 %),
   9 sun beams (0..100), 10 patchiness (0..100), 11 reach (20..1000 units). */
EYESCIRE_API int   engine_vfog(int which);
EYESCIRE_API void  engine_set_vfog(int which, int v);

EYESCIRE_API void  engine_env_set_focus(float sx, float sy, float sz);
EYESCIRE_API int  engine_init_headless(int w, int h); /* no window; see engine.cpp */
EYESCIRE_API void engine_input_begin_frame();
EYESCIRE_API void engine_input_key(int vk, int down);
EYESCIRE_API void engine_input_mouse(int x, int y);
EYESCIRE_API void engine_input_button(int button, int down);
EYESCIRE_API void engine_input_wheel(int notches);
EYESCIRE_API int  engine_launch(const char* cmd_line, const char* cwd); /* no wait */
/* software 3D view (host/render3d.inl): world units = scene px / 32, y up, z out of screen */
EYESCIRE_API void engine_r3d_begin(int x, int y, int w, int h, double ex, double ey, double ez,
                                   double tx, double ty, double tz, double fov_deg, int br, int bg, int bb);
EYESCIRE_API void engine_r3d_entity(int slot);
/* While on, a first-person camera does not draw the possessed body. */
EYESCIRE_API void engine_r3d_hide_pawn(int on);
/* This slot is a held prop for the current frame: drawn in front of the walls. */
EYESCIRE_API void engine_r3d_view_hold(int slot);
EYESCIRE_API void engine_r3d_hitbox(int slot);
EYESCIRE_API void engine_r3d_cone(double bx, double by, double bz, double tx, double ty, double tz,
                                  double radius, int r, int g, int b);
EYESCIRE_API void engine_r3d_screen_rect(int x, int y, int w, int h, int r, int g, int b, int a);
/* Translucent wedge in a gizmo ring. axis 1 = X, 2 = Y, 3 = Z.
   ang0 and sweep are degrees in that ring's circle. Drawn in front of the scene. */
EYESCIRE_API void engine_r3d_sector(double cx, double cy, double cz, int axis,
                                    double ang0, double sweep, double radius,
                                    int r, int g, int b, int a);
EYESCIRE_API void engine_r3d_line(double x1, double y1, double z1, double x2, double y2, double z2,
                                  int r, int g, int b, int a);
/* Like engine_r3d_line but always on top (no depth test). Move-gizmo shafts use this. */
EYESCIRE_API void engine_r3d_line_over(double x1, double y1, double z1, double x2, double y2, double z2,
                                       int r, int g, int b, int a);
EYESCIRE_API void engine_r3d_end(int outline_r, int outline_g, int outline_b); /* r < 0: no outline */
/* This present shows the back buffer, not the 3D child window. */
EYESCIRE_API void engine_r3d_dismiss();
EYESCIRE_API int  engine_r3d_pick(int x, int y);
EYESCIRE_API int  engine_r3d_project(double wx, double wy, double wz);
EYESCIRE_API double engine_r3d_px();
EYESCIRE_API double engine_r3d_py();
EYESCIRE_API int  engine_r3d_plane_hit(int x, int y, double scene_z);
EYESCIRE_API int  engine_r3d_surface(int x, int y, int skip, double floor_y, double reach);
EYESCIRE_API double engine_r3d_surface_n(int axis);
EYESCIRE_API double engine_r3d_model_size(int s, int axis);
/* Degrees of the mouse around a world axis through (wx, wy, wz).
   axis 1 = X, 2 = Y, 3 = Z. 100000 when the ray misses the plane. */
EYESCIRE_API int  engine_r3d_axis_angle(int x, int y, int axis, double wx, double wy, double wz);
/* Angle of the cursor in a plane. n is the plane normal. u is angle 0, v is angle 90. */
EYESCIRE_API int  engine_r3d_basis_angle(int x, int y, double cx, double cy, double cz,
                                         double nx, double ny, double nz,
                                         double ux, double uy, double uz,
                                         double vx, double vy, double vz);
EYESCIRE_API int  engine_r3d_ray_point(int x, int y, double dist); /* result: hx / hy / hz, scene px */
/* Make a rect of the HUD drawn over the 3D view see-through this frame (alpha 0..255), e.g. to fade a popup with its text. */
EYESCIRE_API void engine_r3d_overlay_fade(int x, int y, int w, int h, int alpha);
EYESCIRE_API double engine_r3d_hz();
EYESCIRE_API double engine_r3d_hx();
EYESCIRE_API double engine_r3d_hy();
EYESCIRE_API int  engine_r3d_backend();   /* 0 none yet, 1 software, 2 OpenGL, 3 Vulkan 1.4, 4 Filament */
EYESCIRE_API int  engine_r3d_renderer(const char* name); /* "OpenGL 1.1", "OpenGL 3.3", "Vulkan" */
EYESCIRE_API const char* engine_r3d_backend_name(); /* what the last frame drew with */
/* Arm the next present to keep a top-down RGBA copy of the picture on screen. */
EYESCIRE_API void engine_r3d_capture_arm();
EYESCIRE_API int  engine_r3d_frame_wh(int* w, int* h);
EYESCIRE_API int  engine_r3d_frame_copy(unsigned char* dst, int bytes);
/* hidden, held cursor with relative motion (look-around cameras) */
EYESCIRE_API void engine_set_paused(int on);
EYESCIRE_API int  engine_paused();
EYESCIRE_API void engine_request_leave_play();
EYESCIRE_API int  engine_take_leave_play();
EYESCIRE_API void engine_mouse_lock(int on);
EYESCIRE_API int  engine_mouse_locked();
EYESCIRE_API void engine_mouse_lock_poll();   /* once a frame while locked */
EYESCIRE_API int  engine_mouse_lock_dx();     /* screen px since the last poll */
EYESCIRE_API int  engine_mouse_lock_dy();
EYESCIRE_API int  engine_font_add(const char* path);
EYESCIRE_API void engine_window_own_caption(int on);
EYESCIRE_API void engine_window_drag_area(int x, int y, int w, int h);
EYESCIRE_API int  engine_window_maximized();
EYESCIRE_API void engine_window_command(int what);
EYESCIRE_API void engine_cursor(int kind);
EYESCIRE_API int  engine_client_w();
EYESCIRE_API int  engine_client_h();
EYESCIRE_API int  engine_fit_buffer(int w, int h); /* resize the back buffer, not the window */

/* native folder picker; returns "" if cancelled */
EYESCIRE_API const char* engine_open_folder_dialog(const char* title, const char* initial_dir);
/* first line of clipboard text, trimmed and unquoted ("" if none) */
EYESCIRE_API const char* engine_clipboard_line();
EYESCIRE_API void engine_clipboard_set(const char* text);

/* native open-file dialog (used by the editor's Import Asset flow) */
EYESCIRE_API const char* engine_open_file_dialog(const char* title,
                                                 const char* filter,
                                                 const char* initial_dir);

EYESCIRE_API int         engine_project_recent_count();
EYESCIRE_API const char* engine_project_recent(int i);
EYESCIRE_API void        engine_project_recent_set_file(const char* path);
EYESCIRE_API void        engine_project_recent_load();
EYESCIRE_API void        engine_project_recent_save();
EYESCIRE_API void        engine_project_recent_push(const char* path);
EYESCIRE_API void        engine_project_recent_remove(const char* path);
EYESCIRE_API void        engine_project_recent_clear();

/* ======================================================================== */
/*  Camera view (shared by editor, runtime, and scripts)                    */
/* ======================================================================== */

/* World origin of the top-left of the current view, plus zoom and the
 * on-screen rectangle the world is drawn into. Scripts use this for
 * mouse-to-world and HUD placement; the tilemap renderer uses it too. */
EYESCIRE_API void  engine_view_set(float cam_x, float cam_y, float zoom,
                                   int view_x, int view_y, int view_w, int view_h);
EYESCIRE_API float engine_view_cam_x();
EYESCIRE_API float engine_view_cam_y();
EYESCIRE_API float engine_view_zoom();
EYESCIRE_API int   engine_view_x();
EYESCIRE_API int   engine_view_y();
EYESCIRE_API int   engine_view_w();
EYESCIRE_API int   engine_view_h();
EYESCIRE_API int   engine_screen_to_world_x(int sx);
EYESCIRE_API int   engine_screen_to_world_y(int sy);
EYESCIRE_API int   engine_world_to_screen_x(int wx);
EYESCIRE_API int   engine_world_to_screen_y(int wy);
EYESCIRE_API int   engine_world_to_screen_len(int wl);

/* ======================================================================== */
/*  Tilemap (2D sandbox worlds)                                             */
/* ======================================================================== */

/* Create or replace the active tilemap. tile_size is world pixels per cell. */
EYESCIRE_API int  engine_tilemap_create(int w, int h, int tile_size);
EYESCIRE_API void engine_tilemap_destroy();
EYESCIRE_API int  engine_tilemap_active();
EYESCIRE_API int  engine_tilemap_width();
EYESCIRE_API int  engine_tilemap_height();
EYESCIRE_API int  engine_tilemap_tile_size();

EYESCIRE_API int  engine_tilemap_get(int tx, int ty);
EYESCIRE_API void engine_tilemap_set(int tx, int ty, int id);
EYESCIRE_API void engine_tilemap_fill(int tx, int ty, int tw, int th, int id);
EYESCIRE_API void engine_tilemap_fill_column(int tx, int y0, int y1, int id);

/* Tile type 0 is air (empty, not solid). ids 1..255 are user-defined. */
EYESCIRE_API void engine_tilemap_define(int id, int r, int g, int b, int solid, const char* sprite);
/* Extra sprites for one tile id, chosen per cell at draw time so a textured
   tile does not repeat into an obvious grid. Call after define. */
EYESCIRE_API void engine_tilemap_add_variant(int id, const char* sprite);
/* One atlas for a tile id. cell is the source square, stride is the grid
   step (cell plus gap). Then add cells with engine_tilemap_sheet_cell, or
   2x2 blocks with engine_tilemap_sheet_block so 16px autotile pieces match
   a 32px world tile. */
EYESCIRE_API void engine_tilemap_sheet(int id, const char* path, int cell, int stride);
EYESCIRE_API void engine_tilemap_sheet_cell(int id, int col, int row);
EYESCIRE_API void engine_tilemap_sheet_block(int id, int col, int row);
/* Terraria-format autotile sheet: a grid of `cell`-pixel frames on a `stride`
   pitch, each frame a whole tile drawn for one arrangement of neighbours. The
   arrangement is read off the art (exposed sides are outlined and rounded), so
   no frame table is needed and a replacement sheet works as-is. */
EYESCIRE_API void engine_tilemap_sheet_autotile(int id, const char* path, int cell, int stride,
                                                int use_cols, int use_rows);
/* Pin one frame to one neighbour arrangement (mask bits: 1 up, 2 down, 4 left,
   8 right = that side is open). First call for a mask replaces the derived
   frames; later calls add variants. */
EYESCIRE_API void engine_tilemap_autotile_frame(int id, int mask, int col, int row);

/* Parallax backdrop drawn behind the tiles. par is per-mille of camera
   movement (0 pins to the screen, 1000 moves with the world); fill_view
   stretches the layer over the view in screen space, otherwise its bottom
   sits on world Y anchor_y at scale per-mille of native size. Max 8 layers. */
EYESCIRE_API void engine_tilemap_backdrop_clear();
EYESCIRE_API void engine_tilemap_backdrop_add(int image_id, int par, int anchor_y,
                                              int scale, int fill_view);
EYESCIRE_API int  engine_tilemap_solid(int tx, int ty);
EYESCIRE_API int  engine_tilemap_solid_at(int px, int py);
EYESCIRE_API int  engine_tilemap_collide_rect(int x, int y, int w, int h);

/* Move an AABB through solid tiles. Results are read via the last_* getters. */
EYESCIRE_API void engine_tilemap_move(int x, int y, int w, int h, int dx, int dy);
EYESCIRE_API int  engine_tilemap_last_x();
EYESCIRE_API int  engine_tilemap_last_y();
EYESCIRE_API int  engine_tilemap_last_hit_x();
EYESCIRE_API int  engine_tilemap_last_hit_y();
EYESCIRE_API int  engine_tilemap_last_grounded();
EYESCIRE_API void engine_tilemap_move_entity(int slot, int dx, int dy);

EYESCIRE_API int  engine_tilemap_world_to_tile_x(int px);
EYESCIRE_API int  engine_tilemap_world_to_tile_y(int py);
EYESCIRE_API int  engine_tilemap_tile_to_world_x(int tx);
EYESCIRE_API int  engine_tilemap_tile_to_world_y(int ty);
EYESCIRE_API int  engine_tilemap_surface_y(int tx); /* first solid from the top, or height */

EYESCIRE_API void engine_tilemap_set_sky(int r, int g, int b);
EYESCIRE_API void engine_tilemap_set_cursor(int tx, int ty); /* -1 clears */
EYESCIRE_API void engine_tilemap_draw(int fill_sky);

/* Deterministic value noise, 0..1023. 1D is interpolated for rolling hills. */
EYESCIRE_API int  engine_noise1(int x, int seed);
EYESCIRE_API int  engine_noise2(int x, int y, int seed);

/* Replace `from_id` with `to_id` in [y0, y1) where noise2 > threshold. */
EYESCIRE_API void engine_tilemap_noise_replace(int from_id, int to_id,
                                               int y0, int y1,
                                               int threshold, int seed, int freq);

EYESCIRE_API int  engine_tilemap_save(const char* path);
EYESCIRE_API int  engine_tilemap_load(const char* path);

/* what builds scripts (build_tools.inl) */
EYESCIRE_API const char* engine_build_tools_missing();
EYESCIRE_API int engine_open_web(const char* url);

/* web exports (web_export.inl) */
EYESCIRE_API const char* engine_web_compiler();
EYESCIRE_API int engine_web_pack(const char* from, const char* web_dir, const char* title, const char* player);

/* crash recovery and closing with unsaved work (recover.inl); for the editor */
EYESCIRE_API void engine_recover_start(const char* data);
EYESCIRE_API void engine_recover_tick(int scene, int now);
EYESCIRE_API void engine_recover_clear();
EYESCIRE_API int engine_recover_find(const char* root);
EYESCIRE_API const char* engine_recover_root();
EYESCIRE_API const char* engine_recover_project();
EYESCIRE_API const char* engine_recover_kind(int which);
EYESCIRE_API const char* engine_recover_path(int which);
EYESCIRE_API const char* engine_recover_time(int which);
EYESCIRE_API const char* engine_recover_file_time(int which);
EYESCIRE_API int engine_recover_file_newer(int which);
EYESCIRE_API int engine_recover_take(int which);
EYESCIRE_API void engine_recover_done(int keep);
EYESCIRE_API void engine_close_hold(int on);
EYESCIRE_API int engine_close_asked();
EYESCIRE_API void engine_input_hold(int on);

#ifdef __cplusplus
}
#endif
