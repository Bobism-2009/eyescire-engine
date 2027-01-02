/* C API for filament_bridge.dll. The engine is built with llvm-mingw, and
   Filament is an MSVC C++ library, so the two only meet through this DLL.
   On Linux it is libfilament_bridge.so: Filament there uses libc++. */
#pragma once
#include "look_math.h"

#ifndef _WIN32
#define FB_API __attribute__((visibility("default")))
#elif defined(FILAMENT_BRIDGE_EXPORTS)
#define FB_API __declspec(dllexport)
#else
#define FB_API __declspec(dllimport)
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* 1 when the view is ready. hwnd is the child window Filament presents into
   (an X11 window id on Linux).
   The window must not already have a pixel format. */
FB_API int fb_init(void* hwnd);
FB_API int fb_bake(const char* dir);   /* the shaders of web games, see export/web/build.py */
FB_API void fb_shutdown(void);
FB_API void fb_sprite_add(float add, float gain);
FB_API void fb_sprite_batch(const void* key, const unsigned char* rgba, int tw, int th,
                            const float* pos, const unsigned char* col, int n, float add, float gain);
FB_API void fb_weather(const float* p, int n, const unsigned char* occ, int occN, unsigned rev);
FB_API int fb_ok(void);
FB_API const char* fb_last_error(void);

/* Camera is world space, +Y up. up is the camera's up. fov is vertical degrees.
   fog_dist is world units from the camera to full fog; 0 leaves the view clear. */
FB_API void fb_begin(float ex, float ey, float ez,
                     float tx, float ty, float tz,
                     float ux, float uy, float uz,
                     float fov_deg, float aspect,
                     int w, int h,
                     int br, int bg, int bb,
                     int aa, int shadows,
                     int fog, int fog_r, int fog_g, int fog_b, float fog_dist);

/* Split screen: the next fb_begin draws part i (0..3) of n, x y from the top
   left of a window of W by H. Submit the scene for each part: fb_part_done()
   after every one but the last, then fb_draw(). */
FB_API void fb_view(int i, int n, int x, int y, int W, int H);
FB_API void fb_part_done(void);

/* dir is the direction the light travels. color is linear 0..1. */
FB_API void fb_sun(float dx, float dy, float dz, float r, float g, float b, float lux, int shadows);
/* Shadows for the next fb_sun / fb_point / fb_spot: cast -1 default (the
   sun's shadows flag; lamps none), 0 off, 1 on; soft scales the edge blur
   (1 = natural). */
FB_API void fb_light_shadow(int cast, float soft);
/* Scene shadows, once a frame before the lights: v[0] quality (0 low: hard
   PCF, 1 medium, 2 high: PCSS soft edges that widen away from the object),
   v[1] softness (1 = natural), v[2] distance in meters (shadows fade out
   before it), v[3] contact shadows 0/1, v[4] contact reach in meters. */
FB_API void fb_shadows(const float* v, int n);
/* Vertex lighting: light at the corners of triangles, as in older games.
   cell: the widest gap between corners on boxes and cylinders, in meters. */
FB_API void fb_vertex(int on, float cell);
FB_API void fb_point(float x, float y, float z, float r, float g, float b, float candela, float radius);
FB_API void fb_spot(float x, float y, float z, float dx, float dy, float dz,
                    float r, float g, float b, float candela, float radius,
                    float inner_rad, float outer_rad);
/* Linear irradiance-like color. Replaces the previous ambient. */
FB_API void fb_ambient(float r, float g, float b);

/* Six RGB faces, row 0 at the bottom, order +X -X +Y -Y +Z -Z. stamp skips a repeat upload. */
FB_API void fb_sky(const unsigned char* const faces[6], const int wh[12], const char* stamp);

/* kind: 1 box, 2 sphere, 3 cylinder. xform is column-major. color is sRGB 0..255.
   mode: 0 lit, 1 unlit depth-tested, 2 unlit drawn in front. */
FB_API void fb_prim(int kind, const float xform[16], int r, int g, int b, int a,
                    int cast_shadow, int mode);

/* Roughness/metallic in 0..1, bump strength (1 = normal). Call before mapped draws. */
FB_API void fb_mat_params(float roughness, float metallic, float bump, float tile, float triplanar);
/* The next mapped draw (fb_prim_maps / fb_model): depth of its height map
   in texture repeats (0 = flat, up to 0.2; parallax, so grooves sink and
   bumps hide what is behind them), how much the bumps shadow themselves
   from the sun (0..1), and an AO map (RGB, red used) that darkens only
   the light from the sky and the room. Cleared after that draw. */
FB_API void fb_mat_surface(float depth, float shadow, const unsigned char* ao, int aw, int ah);

/* Same as fb_prim, but with optional PBR maps (null skips). Maps are sampled
   with the mesh UVs into Filament's standard lit inputs. Height is vertex
   displacement done before this call, not a shader input. */
FB_API void fb_prim_maps(int kind, const float xform[16], int r, int g, int b, int a,
                         int cast_shadow, int mode,
                         const unsigned char* albedo, int aw, int ah,
                         const unsigned char* normal, int nw, int nh,
                         const unsigned char* metal, int mw, int mh,
                         const unsigned char* rough, int rw, int rh,
                         const unsigned char* height, int hw, int hh);

/* Unindexed triangle list. pos/nrm are tightly packed float3, count is vertices.
   uv may be null. albedo and the maps are RGB, row 0 at the bottom; null skips that map. */
FB_API void fb_model(const void* key,
                     const float* pos, const float* nrm, const float* uv, int count,
                     const float xform[16], int r, int g, int b, int a, int cast_shadow,
                     const unsigned char* albedo, int aw, int ah,
                     const unsigned char* normal, int nw, int nh,
                     const unsigned char* metal, int mw, int mh,
                     const unsigned char* rough, int rw, int rh,
                     const unsigned char* height, int hw, int hh);

/* A sheet that bends (cloth), seen from both sides: cols x rows places in the
   world, the top row first, uploaded again whenever they change. A picture
   covers it once, times the tile of fb_mat_params. fb_model_forget drops it. */
FB_API void fb_sheet(const void* key, const float* pos, int cols, int rows,
                     int r, int g, int b, int a, int cast_shadow,
                     const unsigned char* albedo, int aw, int ah,
                     const unsigned char* normal, int nw, int nh,
                     const unsigned char* metal, int mw, int mh,
                     const unsigned char* rough, int rw, int rh,
                     const unsigned char* height, int hw, int hh);

/* The next fb_model is held by bones: four joints and weights per point, and
   n (at most 255) matrices from the mesh's space to the posed one. A mesh
   keeps the joints and weights it was first drawn with. Cleared after that draw. */
FB_API void fb_skin(const unsigned short* joints, const float* weights, const float* matrices, int n);

/* Unindexed triangles, one flat color. lit=0 skips tangents. */
FB_API void fb_tris(const float* pos, const float* nrm, int count, const float xform[16],
                    int r, int g, int b, int a,
                    int lit, int depth_test, int depth_write, int cast_shadow);

FB_API void fb_line(float x1, float y1, float z1, float x2, float y2, float z2,
                    int r, int g, int b, int a, int depth_test);

/* One camera-facing quad. pos is 4 xyz, uv is 4 pairs. rgba is top-first. */
FB_API void fb_sprite(const void* key, const unsigned char* rgba, int tw, int th,
                      const float pos[12], const float uv[8],
                      int r, int g, int b, int a);

/* Device-space quad. x0,y0,x1,y1 are clip coordinates, y = +1 at the top. */
FB_API void fb_screen(float x0, float y0, float x1, float y1, int r, int g, int b, int a);

/* World point -> viewport pixels (y down, origin top-left of the view).
   Returns 1 when the point is in front of the camera. */
FB_API int fb_project(float wx, float wy, float wz, float* sx, float* sy);

/* Top-down BGRA, or null when the HUD is empty. Kept until the next call. */
FB_API void fb_overlay(const void* bgra, int w, int h);

/* Presents the frame. capture=1 also reads it back. Returns 1 if a frame was shown. */
FB_API int fb_draw(int capture);
/* 1: wait for the monitor before each frame is shown (the default). */
FB_API void fb_vsync(int on);
/* Frames the renderer's own thread has not finished yet. programs: how many
   shader programs it has started so far; ms: how long it is on this frame. */
FB_API int fb_prepare(int* programs, int* ms);
/* fn is called before each material that is built from source, also in fb_init. */
FB_API void fb_build_note(void (*fn)(void));
/* Call before the window given to fb_init gets another size. */
FB_API void fb_resizing(void);
/* Copies the last capture as top-down RGBA. Returns 1 on success. */
FB_API int fb_take_capture(unsigned char* dst, int bytes, int* w, int* h);

/* Post-processing for the 3D view. Call after fb_begin, every frame.
   v holds n floats, indexed by FB_POST_*. Entries past n keep their defaults,
   so an older engine can pass fewer values. The 2D overlay is drawn in its own
   view and is never post-processed. */
enum {
    FB_POST_BLOOM = 0,        /* 0/1 */
    FB_POST_BLOOM_STRENGTH,   /* 0..1 */
    FB_POST_AO,               /* 0/1 */
    FB_POST_AO_RADIUS,        /* world units */
    FB_POST_AO_INTENSITY,     /* 0..3 */
    FB_POST_TONE,             /* 0 default (ACES legacy), 1 ACES, 2 Filmic, 3 AgX, 4 PBR Neutral, 5 Linear */
    FB_POST_EXPOSURE,         /* EV, -3..3 */
    FB_POST_CONTRAST,         /* 0..2, 1 = unchanged */
    FB_POST_SATURATION,       /* 0..2, 1 = unchanged */
    FB_POST_VIGNETTE,         /* 0..1, 0 = off */
    FB_POST_AA_MODE,          /* 0 MSAA, 1 FXAA, 2 TAA. Only used when fb_begin's aa is on. */
    FB_POST_REFL_SKY,         /* 0/1: shiny surfaces reflect the sky (or the clear color) */
    FB_POST_SSR,              /* 0/1: screen-space reflections */
    FB_POST_SSR_DIST,         /* world units an SSR ray travels */
    FB_POST_LOOK,             /* from here: the LOOK_* of look_math.h */
    FB_POST_COUNT = FB_POST_LOOK + LOOK_COUNT
};
FB_API void fb_post(const float* v, int n);

/* Glow for the next lit draw only (fb_prim, fb_prim_maps, fb_model or a lit
   fb_tris); every one of those calls clears it. rgb is linear and already
   multiplied by strength, so values past 1 feed bloom. map is an optional RGB
   picture (row 0 at the bottom, like the other maps) multiplied by rgb; null
   glows everywhere. A map needs UVs, so fb_tris ignores it. */
FB_API void fb_emissive(float r, float g, float b, const unsigned char* map, int mw, int mh);

/* The scene's reflection probe, every frame after fb_begin and before fb_ambient.
   on = 0 drops it. A few frames after serial changes, the probe first appears
   or the sky changes, the scene (layer 1 only) is rendered from (x, y, z) into
   a cubemap. Shiny surfaces then reflect that instead of the sky. */
FB_API void fb_probe(int on, float x, float y, float z, int serial);

/* A flat mirror for this frame. xform maps the square -1..1 in local x and y
   (z = 0) onto the glass, and local +z is the side that reflects. rgb tints it,
   sRGB 0..255. The four nearest mirrors that face the camera show a true
   reflection of layer 1; any others reflect the sky or probe. */
FB_API void fb_mirror(const float xform[16], int r, int g, int b);

/* Layer for the lit draws that follow: 1 is the scene (default; seen by
   mirrors and the probe), 2 is editor-only. fb_begin resets it to 1. Unlit
   gizmos, lines and hulls are always layer 2. */
FB_API void fb_layer(int layer);

/* A water surface for this frame. xform maps the square -1..1 in local x and
   y (z = 0) onto the still surface, and local +z is up. rgb is the water
   color (sRGB 0..255). clarity 0..1 (murky to clear), wave 0..1 (calm to
   choppy), speed 0..1, flow_deg the direction ripples drift (0 = local +x,
   90 = local +y) and flow 0..1 how fast. Water shares the four live
   reflection slots with mirrors; without one it reflects a flat sky. */
FB_API void fb_water(const float xform[16], int r, int g, int b,
                     float clarity, float wave, float speed, float flow_deg, float flow);

/* How the last water from fb_water looks inside, from n of these floats:
   deep color r, g, b (sRGB 0..255), visibility in meters (how far you can
   see through it), caustics 0..1, bend 0..1, depth of the pool in world
   units (below the surface), foam 0..1, foam width (m from the shore),
   wet shore (0/1). Call right after fb_water. */
FB_API void fb_water_look(const float* v, int n);

/* The last water's waves, from the engine (which runs the same sums for
   its height queries). hdr: time (s, the clock the waves run on), ocean
   (0/1), longest wave (m), crest sharpness. For an ocean, waves holds nw
   wave trains of 8 floats (dir x, dir y along the surface's local axes,
   wavenumber, angular speed, height, sharpness, length, 0) and shore an
   sn x sn RGBA8 map over the surface: r = sqrt(depth / 64 m), g = how far
   behind the open sea the swell runs / (4 x longest wave). rev names the
   map's contents (same rev, same bytes). Call right after fb_water_look. */
/* The last water's rings: n of 8 floats each (x, y along the surface's
   local axes in m, start time on the fb_water_waves clock, strength about
   0..2, size in m, kind 0 = splash (with foam) or 1 = wake ring, 0, 0), at
   most 24; info = (n, rain 0..1, ripples 0..1, splashes 0..1). */
FB_API void fb_water_ripples(const float* v, int n, const float* info, int ni);

FB_API void fb_water_waves(const float* hdr, int nh, const float* waves, int nw,
                           const unsigned char* shore, int sn, unsigned rev);

/* Wind for grass this frame: strength 0..1 and a world direction (x, z). */
FB_API void fb_wind(float strength, float dir_x, float dir_z);

/* Up to 8 things that push grass aside this frame: x, y, z of the point
   where they touch the ground and a radius, all world units. */
FB_API void fb_benders(const float* xyzr, int count);

/* Grass and rocks on a surface this frame. id is stable per surface (the
   entity id). xform maps the square -1..1 in local x and y (z = 0) onto the
   surface, local +z up. mask is mw x mh pairs (grass, rock) 0..255, rows
   along local y, or null for "everywhere"; bump rev when it changes.
   p: 0 grass density 0..1, 1 grass height (units), 2 flowers 0..1, 3 dry
   0..1, 4 rock density 0..1, 5 rock size (units), 6 round surface (1 =
   ellipse inside the square), 7 unused. Grass is seen only by the main
   view; rocks cast shadows and show in reflections. */
FB_API void fb_scatter(int id, const float xform[16], const unsigned char* mask,
                       int mw, int mh, int rev, const float p[8]);

/* A generated tree, bush or fern this frame. id is stable per entity. xform
   maps the box x -0.5..0.5, y 0..1 (ground to top), z -0.5..0.5 to world.
   p: 0 species (0 oak, 1 pine, 2 birch, 3 bush, 4 fern), 1 look (0..3),
   2 leaves 0..1 (1 = full), 3..7 unused. */
FB_API void fb_tree(int id, const float xform[16], const float p[8]);

/* Trees, bushes and ferns over a surface this frame. xform as for
   fb_scatter. inst: n entries of 6 floats (a, b, scale, yaw radians,
   species, look), a and b in world units from the centre along local x and
   y. Bump rev when the list changes. */
FB_API void fb_forest(int id, const float xform[16], const float* inst, int n, int rev);

/* Season for trees: 0 spring, 0.25 summer, 0.5 autumn, 0.75 winter (wraps);
   snow 0..1 settles on what faces up. */
FB_API void fb_season(float season, float snow);

/* Volumetric fog and light beams for this frame (call after fb_begin; not
   calling it leaves the fog off). p (14 floats, world units):
     0 haze density everywhere, 1 fog floor height (world y), 2 ground fog
     density at the floor, 3 how fast ground fog thins with height (units),
     4..6 color (linear 0..1), 7 how much light it scatters (1 = normal),
     8 sun beams (forward glow towards the sun, 0..1), 9 patchiness (0..1),
     10 sky light in the fog (1 = normal), 11 haze added by weather,
     12 reach (units from the camera), 13 quality 0 low, 1 medium, 2 high. */
FB_API void fb_vfog(const float* p, int n);
/* A box of fog for this frame (up to 8): xform maps the -1..1 box to world;
   color linear 0..1; density per unit; edge 0..0.5 how soft its sides are. */
FB_API void fb_fog_volume(const float xform[16], float r, float g, float b, float density, float edge);
/* Trail 3D: count world-space vertices (triangles, unindexed) with normals
   and sRGB colors (rgba 0..1, alpha straight). lit 1 shades it with the
   scene's lights; glow 0..4 brightens it (colors past 1 bloom); additive
   0..1 how much it adds onto what is behind instead of covering it. */
FB_API void fb_trail(const float* pos, const float* nrm, const float* rgba, int count,
                     int lit, float glow, float additive);

/* One layer of a particle effect, moved by the graphics card. id is steady
   from frame to frame (its low 4 bits order the layers of one effect), count
   how many particles (at most 262144), p its numbers in rows of 4 (listed in
   filament_fx.inl), data 128 x 12 RGBA floats, sent again when rev differs.
   key/rgba: the picture, for layers that use one. */
FB_API void fb_particles(unsigned long long id, int count, const float* p, int np, const float* data, int rev,
                         const void* key, const unsigned char* rgba, int tw, int th);

/* A terrain, once a frame. xform places its corner (i = 0, j = 0) at the
   base; heights: n * n metres above the base, row j along -z; n - 1 must be
   a multiple of 32. rev / splat_rev change when heights / weights do.
   splat: n * n * 8 bytes, layer weights grass, dirt, rock, sand, snow.
   p: width, depth, height (metres), tile (metres per layer picture).
   layer_rgb / layer_wh: 5 optional RGB pictures (row 0 at the bottom). */
FB_API void fb_terrain(int id, const float xform[16], const float* heights, int n, int rev,
                       const unsigned char* splat, int splat_rev, const float p[8],
                       const unsigned char* const* layer_rgb, const int* layer_wh);
/* The relief of the next fb_terrain's layer pictures: 5 normal maps, then 5
   roughness maps, RGB, nullptr for none. */
FB_API void fb_terrain_maps(const unsigned char* const* px, const int* wh);
/* Plants from a .plants file (filament_plants.inl). key names the file's
   contents; returns 0 until its bytes have been given once. p: world units a
   metre, amount of grass 0..1, grass reach 0..1, tree reach 0..1. */
FB_API int fb_plants(unsigned long long key, const unsigned char* bytes, size_t n, const float p[4]);
/* fb_forest with a 7th float per tree: its ground height along local +z. */
FB_API void fb_forest2(int id, const float xform[16], const float* inst, int n, int rev);
/* Live sky (sky mode 5), every frame after fb_sky; p null turns it off.
   p: 0..2 toward the sun, 3 sun disc on, 4..6 moon direction, 7 moon phase
   (0.5 full), 8 cloud quality (0 flat, 1 medium, 2 high), 9 cover 0..1,
   10 density 0..1, 11 cloud base height (m), 12 overcast 0..1, 13 storm dark
   0..1, 14..16 cloud tint (0..1), 17 star turn (rad), 18..19 cloud drift
   (x, z in m/s), 20 cloud shadow strength 0..1, 21 how fast shapes change.
   Lit materials take the clouds' shadows from it. */
FB_API void fb_sky_live(const float* p, int n);

/* Bounce light (Light Probe Volumes): once a frame fb_gi_begin2(scene serial,
   bake serial), then fb_gi_volume2 per volume (xform maps -1..1 to world;
   p = strength, live, detail 1..3, unused; key = what is in the volume, a new
   one re-bakes). fb_gi_load hands in a saved bake, fb_gi_export reads a
   finished one (kGiFloats = 24 floats a probe), fb_gi_progress is 0..100.
   fb_gi_show(id) draws its probes (editor). fb_gi_follow is a live grid that
   stays around the camera. */
FB_API void fb_gi_begin2(int serial, int bakeSerial);
FB_API void fb_gi_volume2(int id, const float xform[16], const float p[4], unsigned long long key);
FB_API void fb_gi_load(int id, unsigned long long key, const int n[3], const float* data, int floats);
FB_API int fb_gi_export(int id, unsigned long long* key, int n[3], float* out, int cap);
FB_API int fb_gi_progress(int id);
FB_API void fb_gi_dirty(int id, const float lo[3], const float hi[3], float reach);
FB_API void fb_gi_follow(int id, const int n[3], const float p[6]);
FB_API void fb_gi_show(int id);

/* Glass for this frame. kind 1..3 draws the unit box, sphere or cylinder
   with xform; 5 a model's triangles (pos/nrm, cached by the pos pointer);
   0 world triangles given here (shards). rgb tints it (sRGB 0..255).
   p (21 floats): 0 frost 0..1, 1 bend 0..1, 2 tint amount 0..1,
   3 thickness (m), 4..19 a column-major matrix taking world points to the
   crack map (x, y 0..1 across the pane, z along its normal; all zero for
   a shape that is not a pane), 20 crack map on (0/1). crack: cn x cn RGB
   (r crack lines, g crushed patch, b facet angle), sent again when rev
   changes; id names the object it belongs to. Glass casts no shadow. */
FB_API void fb_glass(int id, int kind, const float* pos, const float* nrm, int count, const float xform[16],
                     int r, int g, int b, const float* p, int np,
                     const unsigned char* crack, int cn, unsigned rev);

#ifdef __cplusplus
}
#endif
