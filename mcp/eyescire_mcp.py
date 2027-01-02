#!/usr/bin/env python3
"""
Eyescire Engine MCP Server (Model Context Protocol, JSON-RPC 2.0 over stdio).

Bridges AI coding agents (Cursor, Claude Desktop, etc.) directly to a live
running Eyescire Editor instance over localhost TCP (127.0.0.1:47621 or
$EYESCIRE_MCP_PORT). Zero external Python dependencies (stdlib only).
"""

import base64
import json
import os
import pathlib
import re
import shutil
import socket
import subprocess
import sys
import tempfile
import time
from typing import Any, Dict, List, Optional

HOST = os.environ.get("EYESCIRE_MCP_HOST", "127.0.0.1")
PORT = int(os.environ.get("EYESCIRE_MCP_PORT", "47621"))
SERVER_NAME = "eyescire-mcp"
SERVER_VERSION = "0.1.0"
PROTOCOL_VERSION = "2024-11-05"


def engine_rpc(payload: Dict[str, Any], timeout: float = 5.0) -> Dict[str, Any]:
    """Send one newline-delimited JSON command to the running Eyescire Engine."""
    raw = (json.dumps(payload, separators=(",", ":")) + "\n").encode("utf-8")
    try:
        with socket.create_connection((HOST, PORT), timeout=timeout) as sock:
            sock.settimeout(timeout)
            sock.sendall(raw)
            buf = bytearray()
            while True:
                chunk = sock.recv(65536)
                if not chunk:
                    break
                buf.extend(chunk)
                nl = buf.find(b"\n")
                if nl != -1:
                    line = buf[:nl].decode("utf-8", errors="replace").strip()
                    try:
                        return json.loads(line)
                    except json.JSONDecodeError as exc:
                        return {"ok": False, "error": f"Malformed reply from Eyescire Engine: {exc}", "raw": line[:500]}
    except (ConnectionRefusedError, TimeoutError, OSError) as exc:
        return {
            "ok": False,
            "error": (
                f"Could not connect to Eyescire Engine at {HOST}:{PORT} ({exc}). "
                "Make sure Eyescire Editor is running."
            ),
        }
    return {"ok": False, "error": "Empty response from Eyescire Engine."}


_ENTITY_EXTRA_PROPS: Dict[str, Any] = {
    "rot": {"type": "integer", "description": "Clockwise roll around Z in degrees (+rot slopes a horizontal ramp down-right)"},
    "rot_x": {"type": "integer", "description": "Pitch around X in degrees (3D)"},
    "rot_y": {"type": "integer", "description": "Yaw around Y in degrees (3D)"},
    "visible": {"type": "integer", "description": "0=hidden, 1=visible"},
    "text": {"type": "string"},
    "script": {"type": "string"},
    "sprite": {"type": "string"},
    "model": {"type": "string"},
    "anim_play": {"type": "integer", "description": "Models with bones: 0=nothing, 1=plays anim_clip, 2=runs the model's state graph"},
    "anim_clip": {"type": "string", "description": "Name of the clip to play; get_entity lists them as 'animations'"},
    "anim_rate": {"type": "integer", "description": "Animation speed in percent, 100=normal"},
    "anim_bone": {"type": "string", "description": "Child of an animated model: name of the bone that holds it"},
    "anim_bone_snap": {"type": "integer", "description": "1=move it onto that bone"},
    "keyframes": {"type": "string", "description": "3D motion: 'ms,dx,dy,dw,dh,rot,alpha,ease,dz,rot_x,rot_y,ddepth;...' as offsets from where the object stands, ordered by ms. ease: 0 even, 1 smooth, 2 slow end, 3 slow start, 4 jump, 5 overshoot"},
    "keyframes_loop": {"type": "integer", "description": "1=over and over, 0=once"},
    "keyframes_wait": {"type": "integer", "description": "1=waits for a script (play_motion / play_motion_backward)"},
    "has_body": {"type": "integer", "description": "0 or 1"},
    "body_type": {"type": "integer", "description": "0=static, 1=dynamic, 2=kinematic"},
    "density": {"type": "number"},
    "friction": {"type": "number"},
    "restitution": {"type": "number"},
    "gravity_scale": {"type": "number"},
    "fixed_rotation": {"type": "integer", "description": "0 or 1"},
    "ccd": {"type": "integer", "description": "Continuous Collision Detection for dynamic bodies (1=LinearCast default, 0=discrete)"},
    "hitbox": {"type": "integer", "description": "0=box/circle, 1..5=mesh outline detail, 6=upright capsule (3D characters: does not catch on sills and corners)"},
    "buoyancy": {"type": "integer", "description": "3D physics, dynamic bodies over water: 0..200 (0 = ignores water, 100 = floats about half under like wood, 200 = very floaty); a higher density makes it sink. get_entity also reports water_depth (scene px the centre is below the surface, negative above) when over water"},
    "water_drag": {"type": "integer", "description": "3D physics: 0..100, how much water slows a body and how gently it sinks and settles"},
    "soft_body": {"type": "integer", "description": "3D scenes: 1 makes a cube, sphere, cylinder, capsule or model squash and wobble like jelly in Play (also gives it a dynamic body), 0 solid"},
    "softness": {"type": "integer", "description": "Soft body: 0 (firm rubber) .. 100 (barely set jelly), 50 default"},
    "soft_wobble": {"type": "integer", "description": "Soft body: 0..100, how long it keeps shaking, 50 default"},
    "cloth_pin": {"type": "integer", "description": "Kind cloth: what holds it. 0 top edge (curtain, banner), 1 top corners, 2 left side (flag), 3 all four corners, 4 nothing (it falls)"},
    "cloth_weight": {"type": "integer", "description": "Kind cloth: 0 (silk) .. 100 (heavy canvas), 50 default"},
    "cloth_stiffness": {"type": "integer", "description": "Kind cloth: 0 (soft folds) .. 100 (stiff), 25 default"},
    "cloth_wind": {"type": "integer", "description": "Kind cloth: 0..200 percent of the world's wind it feels, 100 default, 0 indoors"},
    "cloth_folds": {"type": "integer", "description": "Kind cloth, not for pin 2: 0..100 percent more cloth than width, gathered in folds like a curtain, 0 default"},
    "keep_in_save": {"type": "integer", "description": "1 = saved games keep this object: its place, look, movement, blueprint values, and whether it is gone"},
    "zone_who": {"type": "string", "description": "Kinds trigger_zone and look_zone: whose names it watches for, starts of names with commas between them; empty = anything that moves (look_zone: the camera) (dynamic or kinematic bodies, walking agents, Player)"},
    "zone_to": {"type": "string", "description": "Kind trigger_zone: name of the object that gets the events below"},
    "zone_enter": {"type": "string", "description": "Kind trigger_zone: event sent when the first one comes in, 'open' default"},
    "zone_leave": {"type": "string", "description": "Kind trigger_zone: event sent when the last one has left, 'close' default"},
    "zone_once": {"type": "integer", "description": "Kind trigger_zone: 1 = works a single time"},
    "look": {"type": "string", "description": "Kind look_zone: colors of the whole 3D picture: Film, Blockbuster, Black and White, Old Film, Horror, Night, Gritty, Noir, Dream, Golden Hour, Vivid, Pastel, Cold Winter, Desert Heat, Toxic, Neon, or empty for none (Filament). Setting it resets the look_ sliders"},
    "look_strength": {"type": "integer", "description": "How much of the look, 0..100"},
    "look_brightness": {"type": "integer", "description": "Fine-tunes the look: -200..200"},
    "look_contrast": {"type": "integer", "description": "Fine-tunes the look: -100..100"},
    "look_color": {"type": "integer", "description": "Fine-tunes the look: saturation, -100 grey .. 100"},
    "look_warmth": {"type": "integer", "description": "Fine-tunes the look: -100 blue .. 100 orange"},
    "look_tint": {"type": "integer", "description": "Fine-tunes the look: -100 green .. 100 pink"},
    "look_dark_hue": {"type": "integer", "description": "Fine-tunes the look: hue of the dark parts, 0..360"},
    "look_dark_tint": {"type": "integer", "description": "Fine-tunes the look: how much of that hue, 0..100"},
    "look_light_hue": {"type": "integer", "description": "Fine-tunes the look: hue of the light parts, 0..360"},
    "look_light_tint": {"type": "integer", "description": "Fine-tunes the look: how much of that hue, 0..100"},
    "look_faded": {"type": "integer", "description": "Fine-tunes the look: black turns grey, 0..100"},
    "look_edges": {"type": "integer", "description": "Fine-tunes the look: dark edges, 0..100"},
    "look_grain": {"type": "integer", "description": "Fine-tunes the look: film grain, 0..100"},
    "look_glow": {"type": "integer", "description": "Fine-tunes the look: soft glow, 0..100"},
    "look_fade": {"type": "integer", "description": "Kind look_zone: tenths of a second it takes to fade in and out, 10 default"},
    "vx": {"type": "number", "description": "Linear velocity X"},
    "vy": {"type": "number", "description": "Linear velocity Y"},
    "vz": {"type": "number", "description": "Linear velocity Z (3D)"},
    "is_camera": {"type": "integer", "description": "1 sets as main scene camera"},
    "parent": {"type": "integer", "description": "Parent slot (-1 for root)"},
    "selected": {"type": "integer"},
    "light_intensity": {"type": "integer", "description": "Light intensity percent"},
    "light_range": {"type": "integer", "description": "Light range in px (point/spot)"},
    "light_angle": {"type": "integer", "description": "Spot cone angle in degrees"},
    "light_tilt": {"type": "integer", "description": "Light tilt into screen in degrees"},
    "tex_albedo": {"type": "string", "description": "PBR albedo texture path"},
    "tex_normal": {"type": "string", "description": "PBR normal map path"},
    "tex_rough": {"type": "string", "description": "PBR roughness map path"},
    "tex_metal": {"type": "string", "description": "PBR metallic map path"},
    "tex_height": {"type": "string", "description": "PBR height/displacement map path"},
    "tex_ao": {"type": "string", "description": "PBR ambient occlusion map path"},
    "mat_rough": {"type": "integer", "description": "Scalar PBR roughness 0..100"},
    "mat_metal": {"type": "integer", "description": "Scalar PBR metallic 0..100"},
    "mat_bump": {"type": "integer", "description": "Normal map strength 0..100+"},
    "mat_tile": {"type": "integer", "description": "UV tiling factor"},
    "surface": {"type": "string", "description": "Built-in surface (Filament): none, brick, stone, cobblestone, concrete, plaster, wood, tiles, metal, rusty_metal, rock, fabric, gravel. The engine generates its color, bumps, shine, AO and depth; mat_tile sets how many times it repeats"},
    "surface_depth": {"type": "integer", "description": "0..100, how deep a height map looks (parallax and small self-shadows), built-in surface or tex_height"},
    "surface_wear": {"type": "integer", "description": "0..100, dirt, chips and color variation of a built-in surface"},
    "surface_tint": {"type": "integer", "description": "0..100, how much the object's color recolors a built-in surface (0 = its natural colors)"},
    "glass": {"type": "integer", "description": "1 = glass (Filament): see-through, bends what is behind it, reflects at low angles; the object's color tints it"},
    "glass_frost": {"type": "integer", "description": "0..100, clear to frosted glass"},
    "glass_bend": {"type": "integer", "description": "0..100, how much glass bends what is seen through it"},
    "glass_tint": {"type": "integer", "description": "0..100, how strongly the object's color tints the glass"},
    "glass_breakable": {"type": "integer", "description": "1 = a cube of glass cracks and shatters into physics shards while playing (its thinnest side is its thickness)"},
    "glass_strength": {"type": "integer", "description": "0..100, how hard a hit breakable glass takes (50: a thrown 1 kg ball at about 11 m/s shatters it, slower ones crack it)"},
    "glass_shards": {"type": "integer", "description": "0..100, how many pieces breakable glass breaks into"},
    "glass_stay": {"type": "integer", "description": "2..120, seconds the pieces stay before shrinking away (120 = forever)"},
    "glass_hit": {"type": "number", "description": "While playing: hit breakable glass at hit_x/hit_y/hit_z (scene px, default its middle), power in percent of what it takes (100+ shatters, 20..99 cracks; cracks add up)"},
    "hit_x": {"type": "number", "description": "Where glass_hit lands (scene px)"},
    "hit_y": {"type": "number", "description": "Where glass_hit lands (scene px)"},
    "hit_z": {"type": "number", "description": "Where glass_hit lands (scene px)"},
    "glass_break": {"type": "integer", "description": "1 = shatter breakable glass now (while playing)"},
    "glass_repair": {"type": "integer", "description": "1 = make broken or cracked glass whole again"},
    "emis_r": {"type": "integer", "description": "Glow color red 0..255 (Filament)"},
    "emis_g": {"type": "integer", "description": "Glow color green 0..255"},
    "emis_b": {"type": "integer", "description": "Glow color blue 0..255"},
    "emis_strength": {"type": "integer", "description": "Glow strength in hundredths: 0=off, 100=1x, 1000=10x (above 100 feeds bloom)"},
    "emis_light": {"type": "integer", "description": "1 = glowing object also casts a point light in its glow color"},
    "water_clarity": {"type": "integer", "description": "Water only: 0 murky .. 100 clear (Filament)"},
    "water_waves": {"type": "integer", "description": "Water only: wave strength 0 calm .. 100 choppy"},
    "water_speed": {"type": "integer", "description": "Water only: wave speed 0..100"},
    "water_flow_dir": {"type": "integer", "description": "Water only: degrees the ripples drift; 0 = +X, 90 = into the scene"},
    "water_flow": {"type": "integer", "description": "Water only: flow speed 0 still .. 100 fast river"},
    "water_deep_r": {"type": "integer", "description": "Water only: deep color red 0..255; deep water fades to this color"},
    "water_deep_g": {"type": "integer", "description": "Water only: deep color green 0..255"},
    "water_deep_b": {"type": "integer", "description": "Water only: deep color blue 0..255"},
    "water_visibility": {"type": "integer", "description": "Water only: how far you can see through it, meters 1..100 (murk)"},
    "water_caustics": {"type": "integer", "description": "Water only: strength of the moving light patterns on the bottom, on things under the water and (faintly) on walls just above it, 0..100"},
    "water_bend": {"type": "integer", "description": "Water only: how strongly the waves bend the view of the bottom, 0..100"},
    "water_foam": {"type": "integer", "description": "Water only: foam amount 0..100 (along shores and round objects, on choppy wave crests, trailing downstream in a flow)"},
    "water_foam_width": {"type": "integer", "description": "Water only: how far the shore foam reaches, 0..100 = 0..2 m"},
    "water_wet_shore": {"type": "integer", "description": "Water only: 1 = ground and walls just above the water look wet (darker, glossy), 0 = off"},
    "water_ocean": {"type": "integer", "description": "Water only: 1 = ocean waves (sharp peaked sea swells that fade into the distance and calm in the shallows), 0 = gentle pond swells"},
    "water_wind": {"type": "integer", "description": "Water only, ocean waves: the direction they travel, degrees 0..359 (same way round as water_flow_dir)"},
    "water_splashes": {"type": "integer", "description": "Water only: 0..100, spray and foam where things hit the water (0 = none)"},
    "water_clear": {"type": "integer", "description": "Water only: 1 = Clear water, drawn as clear as it goes (full clarity, 100 m visibility, light deep color) without changing the other water settings; 0 = use them again"},
    "nav_cell": {"type": "integer", "description": "nav_area only: grid size cm, 5..200 (smaller fits tighter gaps, bigger bakes quicker; default 25)"},
    "nav_radius": {"type": "integer", "description": "nav_area only: how far agents keep from walls and edges, cm (default 35)"},
    "nav_height": {"type": "integer", "description": "nav_area only: headroom an agent needs, cm (default 180)"},
    "nav_step": {"type": "integer", "description": "nav_area only: highest step agents climb, cm (default 40)"},
    "nav_slope": {"type": "integer", "description": "nav_area only, 3D: steepest walkable slope, degrees 0..85 (default 45)"},
    "nav_show": {"type": "integer", "description": "nav_area only: 1 = draw the walkable area in green in the editor"},
    "nav_live": {"type": "integer", "description": "nav_area only: 1 = bake again while playing when solid things move (kinematic platforms, doors)"},
    "nav_fit": {"type": "integer", "description": "nav_area only: 1 = resize the box now to hold everything solid in the scene"},
    "nav_agent": {"type": "integer", "description": "Any object: 1 = a nav agent that walks paths inside Nav Areas (see eyescire_navigation)"},
    "nav_speed": {"type": "integer", "description": "Nav agent: walking speed cm/s (default 350)"},
    "nav_turn": {"type": "integer", "description": "Nav agent: turn speed deg/s (default 540)"},
    "nav_stop": {"type": "integer", "description": "Nav agent: how near counts as arrived, cm (default 40); also how far behind it stays when following"},
    "nav_avoid": {"type": "integer", "description": "Nav agent: 1 = steer round other agents and moving rigidbodies"},
    "nav_face": {"type": "integer", "description": "Nav agent: 1 = turn to face where it walks (3D: yaw; 2D: rotation)"},
    "nav_route": {"type": "string", "description": "Nav agent: waypoint names, comma separated, walked on patrol (kind 'waypoint' entities, or any entity names)"},
    "nav_route_mode": {"type": "integer", "description": "Nav agent: 0 loop the route, 1 back and forth, 2 once"},
    "nav_wait": {"type": "integer", "description": "Nav agent: ms to wait at each waypoint"},
    "nav_follow": {"type": "string", "description": "Nav agent: name of an object to follow when Play starts ('' = none; else the route is walked)"},
    "nav_auto": {"type": "integer", "description": "Nav agent: 1 = start following nav_follow, else the route, when Play starts"},
    "sense_on": {"type": "integer", "description": "Senses: 1 = this object sees and hears while playing (see eyescire_navigation action senses)"},
    "sense_watch": {"type": "string", "description": "Senses: names of objects it watches for, comma separated; a name also matches names starting with it ('Player' matches 'Player 2')"},
    "sense_view": {"type": "integer", "description": "Senses: view cone width in degrees (10..360)"},
    "sense_range": {"type": "integer", "description": "Senses: how far it sees, in cm"},
    "sense_hearing": {"type": "integer", "description": "Senses: hearing in % (100 normal, 0 deaf, up to 400)"},
    "sense_reaction": {"type": "integer", "description": "Senses: 0 only raise events (On Sense), 1 chase what it sees and search where it lost it or heard something, 2 flee; it walks as a nav agent and goes back to its route afterwards"},
    "sense_notice": {"type": "integer", "description": "Senses: ms it takes to be sure it sees something at mid range (quicker up close)"},
    "sense_search": {"type": "integer", "description": "Senses: seconds it searches after losing its target or hearing a noise"},
    "water_ripples": {"type": "integer", "description": "Water only: 0..100, rings from hits, wakes behind moving or bobbing things, and rain rings when the scene weather is rain (0 = none)"},
    "water_splash_at": {"type": "string", "description": "Make splashes now (in Play, the spray needs 3D): 'x,z,strength;...' in scene px, strength 0..100; lands on whatever water is at x, z (any entity name works)"},
    "water_wave_size": {"type": "integer", "description": "Water only, ocean waves: how long the swells are, 0..100 = about 4 m to 120 m between crests (water_waves sets how high)"},
    "scatter": {"type": "integer", "description": "Cube/cylinder: 1 = grass and rocks on the top face (Filament)"},
    "grass_density": {"type": "integer", "description": "Scatter: grass density 0..100"},
    "grass_height": {"type": "integer", "description": "Scatter: grass height 0..100 (about 0.2..4 world units)"},
    "grass_flowers": {"type": "integer", "description": "Scatter: share of flowers 0..100"},
    "grass_dry": {"type": "integer", "description": "Scatter: share of dry straw-coloured blades 0..100"},
    "rock_density": {"type": "integer", "description": "Scatter: rock density 0..100"},
    "rock_size": {"type": "integer", "description": "Scatter: largest rock size 0..100 (about 0.2..6 world units)"},
    "forest_trees": {"type": "integer", "description": "Scatter: tree density 0..100 over the top face (Filament)"},
    "forest_bushes": {"type": "integer", "description": "Scatter: bush and fern density 0..100"},
    "forest_size": {"type": "integer", "description": "Scatter: tree and bush size 0..100, 50 = natural"},
    "forest_kind": {"type": "integer", "description": "Scatter: trees 0 mixed, 1 broadleaf (oak), 2 pine, 3 birch"},
    "tree_species": {"type": "integer", "description": "tree only: 0 oak, 1 pine, 2 birch, 3 bush, 4 fern (a new kind takes its natural width)"},
    "tree_look": {"type": "integer", "description": "tree only: which of four shapes, 0..3"},
    "tree_leaves": {"type": "integer", "description": "tree only: 0 bare .. 100 full leaves"},
    "fog_density": {"type": "integer", "description": "fog_volume only: how thick the fog inside is, 0..100"},
    "fog_edge": {"type": "integer", "description": "fog_volume only: how softly the fog fades at the box's sides, 0 sharp .. 100 soft"},
    "light_shadow": {"type": "integer", "description": "Lights only (Filament): -1 auto (the sun casts shadows, lamps do not), 0 off, 1 on. Only the few shadowed lamps nearest the camera keep shadows"},
    "light_soft": {"type": "integer", "description": "Lights only (Filament): shadow edge softness 0..400, 100 = natural"},
    "trail_preset": {"type": "integer", "description": "trail3d only: ready-made look 0 sword slash, 1 rocket smoke, 2 laser (beam), 3 magic, 4 tire marks. Applied before the other trail fields; sets the head color too unless r/g/b/a are sent with it"},
    "trail_shape": {"type": "integer", "description": "trail3d only: 0 ribbon facing the camera, 1 flat ribbon across the object's up axis (tire marks, slashes), 2 round tube"},
    "trail_beam": {"type": "integer", "description": "trail3d only: 1 = a straight beam (laser) from the object to trail_target, or trail_length px along the object's +X; 0 = a trail laid as it moves"},
    "trail_life": {"type": "integer", "description": "trail3d only: how long the trail lasts behind the object, ms 50..10000"},
    "trail_width": {"type": "integer", "description": "trail3d only: width at the head in px (32 px = 1 m), 1..512"},
    "trail_end_width": {"type": "integer", "description": "trail3d only: width at the tail as % of the head, 0..400 (over 100 widens, like smoke)"},
    "trail_end_r": {"type": "integer", "description": "trail3d only: tail color red 0..255 (r/g/b/a is the head color)"},
    "trail_end_g": {"type": "integer", "description": "trail3d only: tail color green 0..255"},
    "trail_end_b": {"type": "integer", "description": "trail3d only: tail color blue 0..255"},
    "trail_end_a": {"type": "integer", "description": "trail3d only: tail opacity 0..255 (0 fades out)"},
    "trail_glow": {"type": "integer", "description": "trail3d only: glow 0..400 %; adds light onto what is behind and feeds bloom (0 = plain see-through color)"},
    "trail_lit": {"type": "integer", "description": "trail3d only: 1 = shaded by the scene's lights (smoke, marks), 0 = unlit"},
    "trail_min_speed": {"type": "integer", "description": "trail3d only: px/s the object must move for the trail to grow, 0..4000 (0 = always)"},
    "trail_soft": {"type": "integer", "description": "trail3d only: how softly ribbon edges fade, 0..100"},
    "trail_length": {"type": "integer", "description": "trail3d only: beam length in px when it has no target, 8..20000"},
    "trail_target": {"type": "string", "description": "trail3d only: name of the entity the beam ends at (empty = along +X)"},
    "trail_clear": {"type": "integer", "description": "trail3d only: 1 = wipe the trail laid so far"},
    "terrain_style": {"type": "integer", "description": "terrain only: generator style 0 hills, 1 mountains, 2 plateaus, 3 valleys, 4 island, 5 flat (used by terrain_generate)"},
    "terrain_seed": {"type": "integer", "description": "terrain only: generator seed 0..999999"},
    "terrain_rough": {"type": "integer", "description": "terrain only: generator roughness 0..100"},
    "terrain_scale": {"type": "integer", "description": "terrain only: generator feature size 0..100 (bigger = wider hills)"},
    "terrain_erode": {"type": "integer", "description": "terrain only: generator erosion 0..100 (water-cut gullies)"},
    "terrain_generate": {"type": "integer", "description": "terrain only: 1 = make new hills from the terrain_* generator settings (clears painted layers). Sent after the settings in the same call"},
    "terrain_heightmap": {"type": "string", "description": "terrain only: make the hills from a height map picture (white high, black low; PNG incl. 16-bit, JPG, BMP, TGA or a square .raw / .r16; asset path or full path). The height of the box is the tallest point. Clears painted layers; get_logs says what happened"},
    "terrain_heightmap_full": {"type": "integer", "description": "with terrain_heightmap: 1 (default) = stretch the picture over the whole height, 0 = keep its own grays"},
    "terrain_heightmap_smooth": {"type": "integer", "description": "with terrain_heightmap: round the ground, 0 (default) .. 20"},
    "terrain_detail": {"type": "integer", "description": "terrain only: grid detail 0..3 = 65, 129, 257, 513 points a side (resamples the current hills)"},
    "terrain_rock_slope": {"type": "integer", "description": "terrain only: ground steeper than this many degrees turns to rock, 5..85"},
    "terrain_sand": {"type": "integer", "description": "terrain only: sand below this height, % of the terrain height (0 = none)"},
    "terrain_snow": {"type": "integer", "description": "terrain only: snow above this height % (100 = none)"},
    "terrain_dirt": {"type": "integer", "description": "terrain only: amount of dirt patches in the grass, 0..100"},
    "terrain_tile": {"type": "integer", "description": "terrain only: size in meters of one repeat of a layer picture, 1..200"},
    "terrain_vary": {"type": "integer", "description": "terrain only: 0..100, breaks up the repeats of layer pictures so no grid shows from afar (0 = off, for paving and other regular pictures)"},
    "terrain_tex0": {"type": "string", "description": "terrain only: picture for the grass layer (asset path; empty = built-in look). terrain_tex1 dirt, terrain_tex2 rock, terrain_tex3 sand, terrain_tex4 snow work the same"},
    "terrain_tex1": {"type": "string", "description": "terrain only: picture for the dirt layer"},
    "terrain_tex2": {"type": "string", "description": "terrain only: picture for the rock layer"},
    "terrain_tex3": {"type": "string", "description": "terrain only: picture for the sand layer"},
    "terrain_tex4": {"type": "string", "description": "terrain only: picture for the snow layer"},
    "terrain_fill": {"type": "integer", "description": "terrain only: paint one layer everywhere (0 grass, 1 dirt, 2 rock, 3 sand, 4 snow); -1 clears all paint back to the slope/height rules"},
    "terrain_brush": {"type": "string", "description": "terrain only: one sculpt/paint stroke as dabs 'tool,x,z,radius,strength;...' (x, z, radius in scene px, strength 0..100). tool 0 raise, 1 lower, 2 smooth, 3 flatten, 4 noise, 5 erode, 6 path (a smoothed track that follows the dabs), 10..14 paint grass/dirt/rock/sand/snow, 15 paint back to the rules"},
    "gi_strength": {"type": "integer", "description": "light_probe_volume only: bounce light strength 0..300 (%), 100 = natural"},
    "gi_live": {"type": "integer", "description": "light_probe_volume only: 1 = keeps updating while running (moving lights, doors), 0 = baked"},
    "gi_detail": {"type": "integer", "description": "light_probe_volume only: probe spacing 1 coarse (4 units) .. 3 fine (1.5 units)"},
    "gi_show": {"type": "integer", "description": "light_probe_volume only: 1 = draw its probes as small balls in the editor"},
    "tex_emissive": {"type": "string", "description": "Glow map path; white parts glow, black parts do not"},
    "sound": {"type": "string", "description": "Attached audio asset path"},
    "sound_loop": {"type": "integer", "description": "0 or 1"},
    "sound_range": {"type": "integer", "description": "3D/2D falloff range in px"},
    "emit_rate": {"type": "integer", "description": "Particles per second"},
    "emit_life": {"type": "integer", "description": "Particle lifetime in ms"},
    "emit_speed": {"type": "integer", "description": "Particle speed in px/s"},
    "emit_spread": {"type": "integer", "description": "Particle spread in degrees"},
    "emit_size": {"type": "integer", "description": "Particle size in px"},
    "emit_hd": {"type": "integer", "description": "0=2D, 1=HD 3D particle cloud"},
    "effect": {"type": "string", "description": "Kind emitter, 3D scenes: a ready-made effect, one of Campfire, Torch, Big Fire, Chimney Smoke, Steam, Welding Sparks, Explosion, Muzzle Flash, Fireworks, Magic Swirl, Healing Aura, Portal Ring, Pickup Sparkle, Dust Puff, Falling Leaves, Fireflies, Floating Dust, Bubbles"},
    "effect_layers": {"type": "string", "description": "Kind emitter, 3D scenes: the effect's layers as text (host/fx.inl lists the keys): name=Smoke;shape=smoke;rate=10;life=4000;color=0:ffffff,1:808080 with ~ between layers. Empty = the plain picture spray of emit_*"},
    "effect_auto": {"type": "integer", "description": "Kind emitter: 1 = plays when the game starts, 0 = waits for start_particles"},
    "player": {"type": "integer", "description": "Whose object it is, 1..4 (0 everyone): a camera becomes that player's part of a split screen, a script hears only that player's controls, an interface element shows in their part"},
    "effect_amount": {"type": "integer", "description": "Kind emitter: how many particles, percent 0..1000"},
    "effect_size": {"type": "integer", "description": "Kind emitter: size of the whole effect, percent 5..2000"},
    "pixel": {"type": "integer", "description": "0=smooth, 1=nearest-neighbor pixel art"},
    "aa": {"type": "integer", "description": "-1=project default, 0=off, 1=on"},
    "anim_fps": {"type": "integer"},
    "anim_loop": {"type": "integer", "description": "0 or 1"},
    "anim_cols": {"type": "integer"},
    "anim_rows": {"type": "integer"},
    "anim_frames": {"type": "string"},
    "anim_motion": {"type": "string"},
    "anim_hover": {"type": "string"},
    "font_px": {"type": "integer"},
    "ui_value": {"type": "integer", "description": "0..100 for sliders/bars"},
    "ui_radius": {"type": "integer"},
    "ui_border": {"type": "integer"},
    "ui_align": {"type": "integer"},
    "ui_anchor_x": {"type": "integer", "description": "UI: where it is pinned across on screens that are not 16:9, relative to its UI parent (or the screen): 0 left, 1 center, 2 right, 3 stretch (grows with the parent). The design canvas is 1280x720; the screen canvas scales evenly and grows on one side. ui_rect is where it ends up."},
    "ui_anchor_y": {"type": "integer", "description": "UI: 0 top, 1 middle, 2 bottom, 3 stretch"},
    "ui_layout": {"type": "integer", "description": "UI panel: how it places its UI children: 0 free (where they are), 1 row, 2 column, 3 grid (in depth order, z). Their own x/y are then ignored."},
    "ui_gap": {"type": "integer", "description": "UI panel layout: spacing between children (canvas px)"},
    "ui_pad": {"type": "integer", "description": "UI panel layout: padding inside the panel's edges (canvas px)"},
    "ui_layout_align": {"type": "integer", "description": "UI panel layout: 0 start, 1 center, 2 end"},
    "ui_columns": {"type": "integer", "description": "UI panel grid layout: columns"},
    "ui_fill": {"type": "integer", "description": "UI panel layout: 1 = children stretch across (full width in a column, full height in a row, full cell in a grid)"},
    "ui_scroll": {"type": "integer", "description": "UI panel: 1 = clips its children to itself and scrolls them with the mouse wheel"},
    "ui_scroll_y": {"type": "number", "description": "UI scroll panel: how far it is scrolled down (canvas px; not saved)"},
    "ui_theme": {"type": "string", "description": "UI look: theme name (see eyescire_ui_theme). '' = the parent's theme, '-' = none. Children inherit it"},
    "ui_font": {"type": "string", "description": "UI font: a .ttf/.otf path in the project's assets ('' = the theme's font, '-' = built-in)"},
    "ui_nine": {"type": "integer", "description": "UI panel/button with a sprite: 1 = nine-slice (corners keep their size, edges stretch); slice sizes ui_nine_left/right/top/bottom in picture px"},
    "ui_nine_left": {"type": "integer"}, "ui_nine_right": {"type": "integer"}, "ui_nine_top": {"type": "integer"}, "ui_nine_bottom": {"type": "integer"},
    "ui_gradient": {"type": "integer", "description": "UI fill gradient: -1 theme, 0 none, 1 top to bottom, 2 left to right, 3 diagonal"},
    "ui_gradient_color": {"type": ["integer", "string"], "description": "UI gradient end color. Integer 0xRRGGBB or a '#rrggbb' string; -1 = a darker shade of the fill"},
    "ui_text_outline": {"type": "integer", "description": "UI text outline thickness (canvas px); -1 theme, 0 none"},
    "ui_text_outline_color": {"type": ["integer", "string"], "description": "Integer 0xRRGGBB or a '#rrggbb' string; -1 theme"},
    "ui_text_effect": {"type": "integer", "description": "UI text effect: -1 theme, 0 none, 1 drop shadow, 2 glow"},
    "ui_text_effect_color": {"type": ["integer", "string"], "description": "Integer 0xRRGGBB or a '#rrggbb' string; -1 theme"},
    "ui_text_effect_size": {"type": "integer", "description": "UI text shadow / glow size (canvas px); -1 theme"},
    "ui_glow": {"type": "integer", "description": "UI box glow size around the element (canvas px); -1 theme, 0 none"},
    "ui_glow_color": {"type": ["integer", "string"], "description": "Integer 0xRRGGBB or a '#rrggbb' string; -1 = the theme's / the fill"},
    "ui_own_fill": {"type": "integer", "description": "1 = the element's r/g/b wins over its theme's color; 0 = the theme colors it"},
    "ui_shadow": {"type": "integer"},
    "btn_toggle": {"type": "integer"},
    "btn_toggled": {"type": "integer"},
    "btn_script": {"type": "string"},
    "btn_fn": {"type": "string"},
}

TOOLS: List[Dict[str, Any]] = [
    {
        "name": "eyescire_get_state",
        "description": "Get live Eyescire Editor state: project name/root, active scene, window size, entity count, 3D backend, physics state, viewport camera, compile_active, and last_build_error.",
        "inputSchema": {"type": "object", "properties": {}, "additionalProperties": False},
    },
    {
        "name": "eyescire_list_entities",
        "description": "List all active entities in the current Eyescire scene with their slot, id, name, kind, transform, color, physics, parent, script, sprite, model, and active components.",
        "inputSchema": {"type": "object", "properties": {}, "additionalProperties": False},
    },
    {
        "name": "eyescire_get_entity",
        "description": "Inspect a single entity by slot, name, or id (returns full transform, physics, materials/PBR, light, audio, emitter, animation, and UI properties).",
        "inputSchema": {
            "type": "object",
            "properties": {
                "slot": {"type": "integer", "description": "Entity slot index"},
                "name": {"type": "string", "description": "Entity name"},
                "id": {"type": "integer", "description": "Entity numeric ID"},
                "probe_x": {"type": "integer", "description": "terrain only, with probe_z: also return ground_y, the terrain's surface y (scene px) under this scene x (-1e9 off the terrain); water only: also return water_y, the moving surface's scene y there, waves included (-1e9 off the water)"},
                "probe_z": {"type": "integer", "description": "terrain only: scene z for probe_x"},
            },
        },
    },
    {
        "name": "eyescire_create_entity",
        "description": "Spawn a new entity in the live scene (e.g. rect, cube, sphere, cylinder, capsule, model, camera, light_point, light_directional, light_spot, light_ambient, emitter, label, panel, button, sprite2d, empty, mirror, reflection_probe, water, light_probe_volume, fog_volume, tree, trail3d, nav_area, waypoint, cloth, trigger_zone, look_zone). A look_zone is an invisible 3D box with its own look (colors of the whole picture, see the look_ fields): by default it shows while the camera is inside, with zone_who set while such an object is. A trigger_zone is an invisible box, 2D or 3D, that tells an object when something comes in or goes out (see the zone_ fields); its own blueprint can use the on_zone node, a script zone_entered(eng_self()). A cloth is a sheet w x h (flag, cape, curtain) that hangs and blows in the wind in Play (3D scenes); see the cloth_ fields. A nav_area is a box agents find paths in (see eyescire_navigation; set nav_fit 1 to size it to the scene); a waypoint is a point (w=h=0) agents walk to, named in an agent's nav_route. A terrain is a 3D terrain (Filament): hills over its box (w x depth; h is the tallest hill), made by a generator (terrain_style, terrain_seed, terrain_generate), sculpted and painted with terrain_brush; ground is grass, dirt, rock on slopes, sand low and snow high by rules, with grass, rocks and trees (scatter) growing on it; it is solid for physics and walkable. A trail3d is a Trail 3D (Filament): parent it to a moving object (set parent) and it leaves a ribbon or tube behind as it moves, fading from its r/g/b/a color to trail_end_*; or set trail_beam 1 for a straight laser beam; trail_preset picks a ready-made look. A fog_volume is a box of volumetric fog with soft edges, colored by r/g/b (set fog_density, fog_edge); it shows whether or not scene volumetric fog is on, and is invisible in Play apart from its fog. A tree is a generated tree, bush or fern that fills its box from the ground up (set tree_species); trunks of trees are solid. A light_probe_volume is a box (fit it around a room) that gives what is inside bounce light and blocks sky light; it is invisible in Play. Water is a surface on the top face of its box, colored by r/g/b; you see into it (water_visibility meters), deep water fades to water_deep_r/g/b, and caustics play on what is under it. A mirror reflects from its front (+Z toward the default camera) face; a reflection_probe is the point the scene is captured from for reflections. Coordinates x, y, z are the min-corner (left, top, front) rather than center; +Y is down, +Z is into screen, and depth=0 falls back to w (to center on Z=0, pass z = -depth/2 or -w/2).",
        "inputSchema": {
            "type": "object",
            "properties": {
                "kind": {"type": "string", "default": "rect"},
                "name": {"type": "string", "default": "Entity"},
                "x": {"type": "integer", "default": 0, "description": "Left edge X in scene px"},
                "y": {"type": "integer", "default": 0, "description": "Top edge Y in scene px (+Y is down)"},
                "z": {"type": "integer", "default": 0, "description": "Front/min-Z edge in scene px (to center on Z=0, set z = -depth/2, or -w/2 when depth=0)"},
                "w": {"type": "integer", "default": 64},
                "h": {"type": "integer", "default": 64},
                "depth": {"type": "integer", "default": 0, "description": "3D Z extent in px (0 uses w)"},
                "r": {"type": "integer", "default": 120},
                "g": {"type": "integer", "default": 180},
                "b": {"type": "integer", "default": 240},
                "a": {"type": "integer", "default": 255},
                **_ENTITY_EXTRA_PROPS,
            },
        },
    },
    {
        "name": "eyescire_update_entity",
        "description": "Modify properties of an existing entity (identified by slot, name, or id) in real time. Coordinates x, y, z are min-corner (left, top, front) and depth=0 falls back to w (center on Z=0 with z = -depth/2 or -w/2).",
        "inputSchema": {
            "type": "object",
            "properties": {
                "slot": {"type": "integer"},
                "name": {"type": "string", "description": "Current entity name (for lookup)"},
                "id": {"type": "integer"},
                "new_name": {"type": "string", "description": "Rename entity"},
                "kind": {"type": "string"},
                "x": {"type": "integer", "description": "Left edge X in scene px"},
                "y": {"type": "integer", "description": "Top edge Y in scene px (+Y is down)"},
                "z": {"type": "integer", "description": "Front/min-Z edge in scene px (center on Z=0 with z = -depth/2, or -w/2 when depth=0)"},
                "w": {"type": "integer"},
                "h": {"type": "integer"},
                "depth": {"type": "integer", "description": "3D Z extent in px (0 uses w)"},
                "r": {"type": "integer"},
                "g": {"type": "integer"},
                "b": {"type": "integer"},
                "a": {"type": "integer"},
                **_ENTITY_EXTRA_PROPS,
            },
        },
    },
    {
        "name": "eyescire_delete_entity",
        "description": "Delete an entity (and its children) by slot, name, or id.",
        "inputSchema": {
            "type": "object",
            "properties": {
                "slot": {"type": "integer"},
                "name": {"type": "string"},
                "id": {"type": "integer"},
            },
        },
    },
    {
        "name": "eyescire_select_entity",
        "description": "Select an entity in the live editor viewport/hierarchy.",
        "inputSchema": {
            "type": "object",
            "properties": {
                "slot": {"type": "integer"},
                "name": {"type": "string"},
                "id": {"type": "integer"},
                "clear_others": {"type": "integer", "default": 1},
            },
        },
    },
    {
        "name": "eyescire_clear_scene",
        "description": "Clear all entities from the current scene.",
        "inputSchema": {"type": "object", "properties": {}, "additionalProperties": False},
    },
    {
        "name": "eyescire_list_scenes",
        "description": "List all scenes in the open Eyescire project and which one is active.",
        "inputSchema": {"type": "object", "properties": {}, "additionalProperties": False},
    },
    {
        "name": "eyescire_switch_scene",
        "description": "Switch the live editor to another scene by index or filename/relative path.",
        "inputSchema": {
            "type": "object",
            "properties": {
                "index": {"type": "integer"},
                "scene": {"type": "string"},
            },
        },
    },
    {
        "name": "eyescire_save_scene",
        "description": "Save the current scene to disk (defaults to the active scene path).",
        "inputSchema": {
            "type": "object",
            "properties": {"path": {"type": "string"}},
        },
    },
    {
        "name": "eyescire_load_scene",
        "description": "Load a .scene file into the live editor.",
        "inputSchema": {
            "type": "object",
            "properties": {"path": {"type": "string"}},
            "required": ["path"],
        },
    },
    {
        "name": "eyescire_physics_control",
        "description": "Start, stop, or step physics simulation, or update gravity.",
        "inputSchema": {
            "type": "object",
            "properties": {
                "action": {"type": "string", "enum": ["start", "stop", "step"]},
                "gx": {"type": "number"},
                "gy": {"type": "number"},
                "dt": {"type": "number", "default": 0.0166667},
            },
        },
    },
    {
        "name": "eyescire_get_logs",
        "description": "Read recent console log lines from the Eyescire Editor.",
        "inputSchema": {
            "type": "object",
            "properties": {"limit": {"type": "integer", "default": 50}},
        },
    },
    {
        "name": "eyescire_log_message",
        "description": "Write a message to the Eyescire Editor console log.",
        "inputSchema": {
            "type": "object",
            "properties": {"message": {"type": "string"}},
            "required": ["message"],
        },
    },
    {
        "name": "eyescire_bake_reflection_probe",
        "description": "Recapture the scene's reflection probe (kind reflection_probe; the first one in the scene is used) from where it stands now. Scene loads capture it on their own. Filament only.",
        "inputSchema": {"type": "object", "properties": {}, "additionalProperties": False},
    },
    {
        "name": "eyescire_input_actions",
        "description": "The project's input actions (Project Settings, Controls): names such as Jump with the keys, mouse buttons, gamepad buttons and sticks that do them. Scripts use action_pressed(\"Jump\"), action_down, action_axis(\"Left\", \"Right\"); blueprints the on_action, action and action_axis nodes. With no name: only lists them. With a name: adds it if it is new, and sets controls if given.",
        "inputSchema": {
            "type": "object",
            "properties": {
                "name": {"type": "string"},
                "controls": {"type": "string", "description": "All its controls, commas between: key names (A, Space, Left, Shift, F1...), Left Mouse, Right Mouse, Pad A / B / X / Y, Left Bumper, D-pad Up, Start, Left Stick Left, Right Trigger..."},
                "rename": {"type": "string", "description": "A new name for it"},
                "remove": {"type": "integer", "description": "1 = remove it"},
            },
        },
    },
    {
        "name": "eyescire_navigation",
        "description": "Pathfinding. A Nav Area (create_entity kind 'nav_area', a box; nav_fit 1 sizes it to the scene) works out where agents can walk inside it from what is solid there: static and kinematic rigidbodies, terrains, tree trunks, glass. Agents (any object with nav_agent 1) walk round walls, climb steps and slopes, and steer round each other. Waypoints are kind 'waypoint' points named in an agent's nav_route. Actions: info (every area's walkable cells and islands, every agent's status), rebuild (bake all areas again), fit (name: resize a nav_area to the scene), path (x,y,z -> to_x,to_y,to_z: the path points and length, also outside Play), nearest / random (a walkable point near x,y,z / a reachable one within radius px). While playing, for an agent (name): move_to (to_x,to_y,to_z), follow (target: name), patrol (its nav_route), wander (radius in meters), stop, status. Senses: senses (name: its state calm/suspicious/alert/searching, can_see, awareness 0..100, target, last known x/y/z), noise (a noise at x,y,z heard within radius meters, while playing). Status: 0 idle, 1 moving, 2 arrived, 3 got as near as it can, 4 no way there. Positions are scene px; in 3D y is where to stand (feet) and the ground under it is found; in 2D the plane is x, y.",
        "inputSchema": {
            "type": "object",
            "properties": {
                "action": {"type": "string", "enum": ["info", "rebuild", "fit", "path", "nearest", "random", "move_to", "follow", "patrol", "wander", "stop", "status", "senses", "noise"]},
                "name": {"type": "string", "description": "Agent or nav_area name (or pass id)"},
                "id": {"type": "integer"},
                "target": {"type": "string", "description": "follow: name of the object to follow"},
                "x": {"type": "number"}, "y": {"type": "number"}, "z": {"type": "number"},
                "to_x": {"type": "number"}, "to_y": {"type": "number"}, "to_z": {"type": "number"},
                "radius": {"type": "number", "description": "random: px; wander and noise: meters"},
            },
            "required": ["action"],
        },
    },
    {
        "name": "eyescire_ui_theme",
        "description": "Game UI themes: named looks saved in the project (ui_themes.cfg). An element uses the theme in its ui_theme field, or its parent's. A theme colors panels, buttons, accents (bars, sliders, checks, toggles, fields), tracks and text, and sets corners, border, gradient, font and effects; values set on an element win. Actions: list; add (name, preset 0 dark / 1 light / 2 fantasy / 3 sci-fi, or copy = another theme's name, plus any fields); set (name + fields); rename (name, to); remove (name). Colors are 0xRRGGBB integers or '#rrggbb'. Every action returns all themes.",
        "inputSchema": {
            "type": "object",
            "properties": {
                "action": {"type": "string", "enum": ["list", "add", "set", "rename", "remove"]},
                "name": {"type": "string"}, "to": {"type": "string"}, "copy": {"type": "string"},
                "preset": {"type": "integer"},
                "panel": {"type": ["integer", "string"]}, "button": {"type": ["integer", "string"]},
                "accent": {"type": ["integer", "string"]}, "track": {"type": ["integer", "string"]},
                "text": {"type": ["integer", "string"]},
                "radius": {"type": "integer", "description": "corner radius canvas px, -1 auto"},
                "border": {"type": "integer", "description": "border px, -1 auto"},
                "border_color": {"type": ["integer", "string"], "description": "-1 auto"},
                "gradient": {"type": "integer", "description": "0 none, 1 down, 2 across, 3 diagonal"},
                "gradient_shade": {"type": "integer", "description": "-100..100: how much darker (-) or lighter (+) the gradient's end is"},
                "text_outline": {"type": "integer"}, "text_outline_color": {"type": ["integer", "string"]},
                "text_effect": {"type": "integer", "description": "0 none, 1 shadow, 2 glow"},
                "text_effect_color": {"type": ["integer", "string"]}, "text_effect_size": {"type": "integer"},
                "glow": {"type": "integer", "description": "box glow px"}, "glow_color": {"type": ["integer", "string"]},
                "font": {"type": "string", "description": ".ttf/.otf path in assets, '' = built-in"},
            },
            "required": ["action"],
        },
    },
    {
        "name": "eyescire_bake_light_probes",
        "description": "Bake every Light Probe Volume (kind light_probe_volume) again from the scene as it is now: bounce light and how open each spot is to the sky. A finished bake is saved with the scene (<scene>.light) and loads with it; the editor re-bakes on its own when a room changes, and live volumes keep updating. Watch gi_progress (0-100) on the entity to see when a bake is done. Filament only.",
        "inputSchema": {"type": "object", "properties": {}, "additionalProperties": False},
    },
    {
        "name": "eyescire_clear_logs",
        "description": "Clear the Eyescire Editor console log.",
        "inputSchema": {"type": "object", "properties": {}, "additionalProperties": False},
    },
    {
        "name": "eyescire_read_script",
        "description": "Read a .nxa script from the open project's scripts/ directory.",
        "inputSchema": {
            "type": "object",
            "properties": {"name": {"type": "string", "description": "Script filename or relative path (e.g. player.nxa)"}},
            "required": ["name"],
        },
    },
    {
        "name": "eyescire_write_script",
        "description": "Write/update a .nxa script in the open project's scripts/ directory (editor hot-reloads it automatically). By default also compiles with NexaC and returns `compile.ok` and `compile.errors`. Tip: string variables and concatenations like `\"x=\" + n` work in --dll scripts (just avoid concatenating two raw string literals like `\"a\" + \"b\"` directly in a call arg). For pixel/s velocity kicks use ent_add_velocity3(slot, dvx, dvy, dvz).",
        "inputSchema": {
            "type": "object",
            "properties": {
                "name": {"type": "string", "description": "Script filename or relative path (e.g. player.nxa)"},
                "content": {"type": "string", "description": "Full Nexa (.nxa) source code"},
                "check": {"type": "boolean", "default": True, "description": "Compile the script after writing and return diagnostics"},
            },
            "required": ["name", "content"],
        },
    },
    {
        "name": "eyescire_check_script",
        "description": "Compile a project script with NexaC (same command the editor uses for Play/Build) without running it, and return compile errors. Returns ok=true when the script builds cleanly.",
        "inputSchema": {
            "type": "object",
            "properties": {"name": {"type": "string", "description": "Script filename or relative path (e.g. player.nxa)"}},
            "required": ["name"],
        },
    },
    {
        "name": "eyescire_open_project",
        "description": "Open an existing Eyescire project in the editor (same as Open Project in the welcome screen). Saves the current scene first. Fails while Play is running. Returns once the editor has loaded it.",
        "inputSchema": {
            "type": "object",
            "properties": {"path": {"type": "string", "description": "Absolute path to the project folder (must contain project.eye)"}},
            "required": ["path"],
        },
    },
    {
        "name": "eyescire_create_project",
        "description": "Create a new project folder from a template and open it in the editor. Refuses to overwrite a folder that already has project.eye.",
        "inputSchema": {
            "type": "object",
            "properties": {
                "path": {"type": "string", "description": "Absolute path to the new project folder"},
                "name": {"type": "string", "description": "Display name (defaults to the folder name)"},
                "template": {"type": "string", "enum": ["empty", "empty3d", "third-person", "topdown", "3d"], "default": "empty", "description": "empty = blank 2D scene, empty3d = blank 3D scene (camera, sun, sky, floor), third-person = an animated 3D character that runs and jumps, with a follow camera, topdown = 2D sample game, 3d = 3D platformer sample"},
            },
            "required": ["path"],
        },
    },
    {
        "name": "eyescire_create_scene",
        "description": "Create a new .scene file in the open project's scenes/ folder and add it to the project. Optionally switch the editor to it.",
        "inputSchema": {
            "type": "object",
            "properties": {
                "name": {"type": "string", "description": "Scene name without folder (letters, digits, spaces, - and _)"},
                "switch": {"type": "boolean", "default": True, "description": "Make it the active scene"},
            },
            "required": ["name"],
        },
    },
    {
        "name": "eyescire_delete_scene",
        "description": "Remove a scene from the open project and delete its .scene file. Destructive: requires confirm=true. The last remaining scene cannot be deleted.",
        "inputSchema": {
            "type": "object",
            "properties": {
                "scene": {"type": "string", "description": "Project-relative path, e.g. scenes/level_2.scene (use eyescire_list_scenes)"},
                "index": {"type": "integer", "description": "Scene index instead of path"},
                "confirm": {"type": "boolean", "description": "Must be true"},
            },
            "required": ["confirm"],
        },
    },
    {
        "name": "eyescire_list_assets",
        "description": "Rescan and list all files under the open project's assets/ folder (returned as project-relative paths like assets/player.png for sprite/model/sound/texture fields).",
        "inputSchema": {"type": "object", "properties": {}, "additionalProperties": False},
    },
    {
        "name": "eyescire_list_scripts",
        "description": "Rescan and list all .nxa scripts under the open project's scripts/ folder.",
        "inputSchema": {"type": "object", "properties": {}, "additionalProperties": False},
    },
    {
        "name": "eyescire_list_prefabs",
        "description": "Rescan and list all .prefab files under the open project's prefabs/ folder.",
        "inputSchema": {"type": "object", "properties": {}, "additionalProperties": False},
    },
    {
        "name": "eyescire_create_prefab",
        "description": "Save an existing scene entity (by slot, name, or id) as a reusable .prefab file in the open project's prefabs/ folder.",
        "inputSchema": {
            "type": "object",
            "properties": {
                "prefab": {"type": "string", "description": "Prefab name or relative path under prefabs/ (e.g. coin or items/coin.prefab)"},
                "slot": {"type": "integer", "description": "Entity slot index"},
                "name": {"type": "string", "description": "Entity name"},
                "id": {"type": "integer", "description": "Entity numeric ID"},
            },
            "required": ["prefab"],
        },
    },
    {
        "name": "eyescire_spawn_prefab",
        "description": "Instantiate a .prefab from the open project's prefabs/ folder into the active scene.",
        "inputSchema": {
            "type": "object",
            "properties": {
                "prefab": {"type": "string", "description": "Prefab name (e.g. coin or coin.prefab; use eyescire_list_prefabs)"},
                "index": {"type": "integer", "description": "Prefab index instead of name"},
                "x": {"type": "integer", "default": 0},
                "y": {"type": "integer", "default": 0},
                "z": {"type": "integer"},
                "name": {"type": "string", "description": "Optional override name for the spawned entity"},
            },
        },
    },
    {
        "name": "eyescire_import_asset",
        "description": "Copy a local file or folder (image, audio, 3D model, font, etc.) into the open project's assets/ folder, rescan assets, and return the project-relative asset path (e.g. assets/hero.png).",
        "inputSchema": {
            "type": "object",
            "properties": {
                "path": {"type": "string", "description": "Absolute path to the source file or folder to import"},
                "subdir": {"type": "string", "description": "Optional subfolder inside assets/ (e.g. sprites or audio/sfx)"},
            },
            "required": ["path"],
        },
    },
    {
        "name": "eyescire_undo",
        "description": "Undo the last scene entity edit (create, modify, or delete) and return remaining undo/redo stack depths.",
        "inputSchema": {"type": "object", "properties": {}, "additionalProperties": False},
    },
    {
        "name": "eyescire_redo",
        "description": "Redo the last undone scene entity edit and return remaining undo/redo stack depths.",
        "inputSchema": {"type": "object", "properties": {}, "additionalProperties": False},
    },
    {
        "name": "eyescire_get_project_settings",
        "description": "Read open project settings: project name, root, start_scene, and all project preferences (play_w, play_h, renderer, music, sfx, fog_*, aa_mode, pp_* post-processing, grid, show_grid, snap, autosave, export_*).",
        "inputSchema": {"type": "object", "properties": {}, "additionalProperties": False},
    },
    {
        "name": "eyescire_update_project_settings",
        "description": "Update open project settings (project name, start_scene, or any integer preference key returned by eyescire_get_project_settings such as play_w, play_h, renderer, music, sfx, fog_r/g/b/dist, aa_mode, pp_* post-processing (Filament only), grid, show_grid, snap, autosave, export_protect, export_used, export_console).",
        "inputSchema": {
            "type": "object",
            "properties": {
                "name": {"type": "string", "description": "Project display name in project.eye"},
                "start_scene": {"type": "string", "description": "Project-relative start scene path (e.g. scenes/main.scene)"},
                "play_w": {"type": "integer"},
                "play_h": {"type": "integer"},
                "renderer": {"type": "integer", "description": "33=OpenGL 3.3, 14=Vulkan 1.4, 11=OpenGL 1.1"},
                "music": {"type": "integer", "description": "Music volume 0..100"},
                "sfx": {"type": "integer", "description": "SFX volume 0..100"},
                "fog_r": {"type": "integer"},
                "fog_g": {"type": "integer"},
                "fog_b": {"type": "integer"},
                "fog_dist": {"type": "integer"},
                "aa_mode": {"type": "integer", "description": "Filament anti-aliasing when aa is on: 0=MSAA, 1=FXAA, 2=TAA"},
                "pp_bloom": {"type": "integer", "description": "Filament bloom 0 or 1"},
                "pp_bloom_str": {"type": "integer", "description": "Bloom strength percent 0..100"},
                "pp_ao": {"type": "integer", "description": "Filament ambient occlusion 0 or 1"},
                "pp_ao_radius": {"type": "integer", "description": "AO radius in hundredths of a world unit (32 px), 5..500"},
                "pp_ao_str": {"type": "integer", "description": "AO intensity percent 0..300"},
                "pp_grade": {"type": "integer", "description": "Color grading 0 or 1 (enables pp_tone, pp_exposure, pp_contrast, pp_saturation, pp_vignette)"},
                "pp_tone": {"type": "integer", "description": "Tone mapper: 0=default, 1=ACES, 2=Filmic, 3=AgX, 4=PBR Neutral, 5=Linear"},
                "pp_exposure": {"type": "integer", "description": "Exposure in tenths of an EV, -30..30"},
                "pp_contrast": {"type": "integer", "description": "Contrast percent 0..200 (100 = unchanged)"},
                "pp_saturation": {"type": "integer", "description": "Saturation percent 0..200 (100 = unchanged)"},
                "pp_vignette": {"type": "integer", "description": "Vignette strength percent 0..100"},
                "refl_sky": {"type": "integer", "description": "Filament sky reflections 0 or 1: shiny surfaces reflect the sky (or the background color)"},
                "refl_ssr": {"type": "integer", "description": "Filament screen-space reflections 0 or 1"},
                "refl_ssr_dist": {"type": "integer", "description": "SSR ray length in world units (32 px), 1..50"},
                "fog_quality": {"type": "integer", "description": "Filament volumetric fog slices: 0 low, 1 medium, 2 high"},
                "shadow_quality": {"type": "integer", "description": "Filament shadows: 0 low (hard edges, 1 lamp shadow), 1 medium (soft edges, 3 lamps), 2 high (sharper maps, 6 lamps)"},
                "grid": {"type": "integer", "description": "Grid step in px"},
                "show_grid": {"type": "integer", "description": "0 or 1"},
                "snap": {"type": "integer", "description": "0 or 1"},
                "autosave": {"type": "integer", "description": "0 or 1"},
                "export_protect": {"type": "integer", "description": "0=off, 1=std, 2=strong, 3=secure"},
                "export_used": {"type": "integer", "description": "0 or 1"},
                "export_console": {"type": "integer", "description": "0 or 1"},
            },
            "additionalProperties": True,
        },
    },
    {
        "name": "eyescire_get_scene_settings",
        "description": "Get scene-wide render, environment, and physics settings: render3d, clear color (RGB), camera FOV, sky mode/faces, gravity, physics_ppm, and 3D backend.",
        "inputSchema": {"type": "object", "properties": {}, "additionalProperties": False},
    },
    {
        "name": "eyescire_update_scene_settings",
        "description": "Update scene-wide render, environment, or physics settings (render3d, clear_r/g/b, fov, sky 0..5, sky_right/left/up/down/front/back, gravity_x/y, physics_ppm, day/night, weather with puddles, snow, storms, gusts and the weather cycle, wind, live sky clouds, fog, shadows). The reply also has weather_now, weather_now_intensity, puddles_now, wetness_now and snow_now, what the weather is doing this moment.",
        "inputSchema": {
            "type": "object",
            "properties": {
                "render3d": {"type": "integer", "description": "0=2D, 1=3D"},
                "clear_r": {"type": "integer", "description": "Background red 0..255"},
                "clear_g": {"type": "integer", "description": "Background green 0..255"},
                "clear_b": {"type": "integer", "description": "Background blue 0..255"},
                "fov": {"type": "number", "description": "3D camera FOV in degrees (20..120)"},
                "sky": {"type": "integer", "description": "0=day, 1=sunset, 2=night, 3=custom cubemap, 4=solid, 5=live (colour from the sun's height, clouds, sun, moon and stars; Filament draws the clouds)"},
                "sky_right": {"type": "string"},
                "sky_left": {"type": "string"},
                "sky_up": {"type": "string"},
                "sky_down": {"type": "string"},
                "sky_front": {"type": "string"},
                "sky_back": {"type": "string"},
                "gravity_x": {"type": "number"},
                "gravity_y": {"type": "number"},
                "physics_ppm": {"type": "number", "description": "Pixels per meter"},
                "wind_strength": {"type": "integer", "description": "Wind for grass 0..100 (Filament)"},
                "wind_dir": {"type": "integer", "description": "Wind direction in degrees; 0 = +X, 90 = into the scene"},
                "season": {"type": "integer", "description": "Season for trees 0..100 round the year: 0 spring, 25 summer, 50 autumn, 75 winter (Filament)"},
                "vfog_on": {"type": "integer", "description": "Volumetric fog and light beams on (1) or off (0) (Filament)"},
                "vfog_haze": {"type": "integer", "description": "Volumetric fog: even haze everywhere 0..100"},
                "vfog_ground": {"type": "integer", "description": "Volumetric fog: ground fog density at the floor 0..100"},
                "vfog_height": {"type": "integer", "description": "Volumetric fog: how high ground fog reaches 0..100"},
                "vfog_floor": {"type": "integer", "description": "Volumetric fog: floor offset in units (-100..100) from the top of the biggest ground object"},
                "vfog_r": {"type": "integer", "description": "Volumetric fog color red 0..255"},
                "vfog_g": {"type": "integer", "description": "Volumetric fog color green 0..255"},
                "vfog_b": {"type": "integer", "description": "Volumetric fog color blue 0..255"},
                "vfog_light": {"type": "integer", "description": "Volumetric fog: how much light it scatters 0..300 (%)"},
                "vfog_beams": {"type": "integer", "description": "Volumetric fog: sun beam strength 0..100"},
                "vfog_patchy": {"type": "integer", "description": "Volumetric fog: patchiness (drifting with the wind) 0..100"},
                "vfog_reach": {"type": "integer", "description": "Volumetric fog: how far from the camera it is drawn, 20..1000 units"},
                "shadow_soft": {"type": "integer", "description": "Shadows (Filament): edge softness 0..400 (%), 100 = natural; soft edges need shadow_quality 1 or 2"},
                "shadow_dist": {"type": "integer", "description": "Shadows (Filament): how far from the camera shadows reach, 10..2000 meters (32 px = 1 m); they fade out before it"},
                "shadow_contact": {"type": "integer", "description": "Shadows (Filament): contact shadows where objects touch, 0 or 1"},
                "look": {"type": "string", "description": "The scene's colors of the whole 3D picture: Film, Blockbuster, Black and White, Old Film, Horror, Night, Gritty, Noir, Dream, Golden Hour, Vivid, Pastel, Cold Winter, Desert Heat, Toxic, Neon, or empty for none (Filament). Setting it resets the look_ sliders"},
                "look_strength": {"type": "integer", "description": "How much of the look, 0..100"},
                "look_brightness": {"type": "integer", "description": "Fine-tunes the look: -200..200"},
                "look_contrast": {"type": "integer", "description": "Fine-tunes the look: -100..100"},
                "look_color": {"type": "integer", "description": "Fine-tunes the look: saturation, -100 grey .. 100"},
                "look_warmth": {"type": "integer", "description": "Fine-tunes the look: -100 blue .. 100 orange"},
                "look_tint": {"type": "integer", "description": "Fine-tunes the look: -100 green .. 100 pink"},
                "look_dark_hue": {"type": "integer", "description": "Fine-tunes the look: hue of the dark parts, 0..360"},
                "look_dark_tint": {"type": "integer", "description": "Fine-tunes the look: how much of that hue, 0..100"},
                "look_light_hue": {"type": "integer", "description": "Fine-tunes the look: hue of the light parts, 0..360"},
                "look_light_tint": {"type": "integer", "description": "Fine-tunes the look: how much of that hue, 0..100"},
                "look_faded": {"type": "integer", "description": "Fine-tunes the look: black turns grey, 0..100"},
                "look_edges": {"type": "integer", "description": "Fine-tunes the look: dark edges, 0..100"},
                "look_grain": {"type": "integer", "description": "Fine-tunes the look: film grain, 0..100"},
                "look_glow": {"type": "integer", "description": "Fine-tunes the look: soft glow, 0..100"},
                "players_join": {"type": "integer", "description": "Split screen: 0 every player is there from the start, 1 they join by pressing a button"},
                "players_stacked": {"type": "integer", "description": "Split screen with two players: 0 side by side, 1 one above the other"},
                "players_share_keyboard": {"type": "integer", "description": "Split screen: 1 lets a second player join on the right side of the keyboard with Enter"},
                "bounce_light": {"type": "integer", "description": "Bounce light for the whole scene (Filament), 0 or 1: light picks up the color of what it hits and lights things nearby"},
                "bounce_strength": {"type": "integer", "description": "Strength of the scene's bounce light, 0..300 percent (100 = natural)"},
                "shadow_contact_reach": {"type": "integer", "description": "Shadows (Filament): contact shadow length 5..300 cm"},
                "cloud_cover": {"type": "integer", "description": "Live sky: how much of the sky the clouds cover 0..100"},
                "cloud_density": {"type": "integer", "description": "Live sky: how thick and solid the clouds are 0..100"},
                "cloud_height": {"type": "integer", "description": "Live sky: cloud base height in meters 200..6000"},
                "cloud_speed": {"type": "integer", "description": "Live sky: how fast clouds drift with the wind, 0..300 (%)"},
                "cloud_r": {"type": "integer", "description": "Live sky: cloud tint red 0..255"},
                "cloud_g": {"type": "integer", "description": "Live sky: cloud tint green 0..255"},
                "cloud_b": {"type": "integer", "description": "Live sky: cloud tint blue 0..255"},
                "cloud_quality": {"type": "integer", "description": "Live sky: 0 flat cloud layer (fastest), 1 medium 3D clouds, 2 high 3D clouds"},
                "cloud_change": {"type": "integer", "description": "Live sky: how much the cover forms and breaks up by itself over time 0..100"},
                "cloud_shadows": {"type": "integer", "description": "Live sky: strength of cloud shadows on the ground 0..100"},
                "moon_phase": {"type": "integer", "description": "Live sky: moon phase 0..100 (0 new, 50 full), or -1 to follow the days"},
                "day_cycle": {"type": "integer", "description": "Day/night cycle on (1) or off (0)"},
                "day_time": {"type": "number", "description": "Time of day 0..1 (0 midnight, 0.25 sunrise, 0.5 noon, 0.75 sunset); moves the sun when the cycle is on"},
                "day_length": {"type": "number", "description": "Seconds for a full day/night loop (5..86400)"},
                "day_paused": {"type": "integer", "description": "Day/night cycle paused (1) or running (0)"},
                "weather": {"type": "integer", "description": "0 clear, 1 rain, 2 snow; rain and snow also bring overcast to the live sky"},
                "weather_intensity": {"type": "integer", "description": "Rain/snow intensity 0..100"},
                "weather_puddles": {"type": "integer", "description": "Puddles 0..100: how much standing water rain leaves on upward faces (50 default)"},
                "weather_snow": {"type": "integer", "description": "Most snow can build up to, 0..100 (70 default)"},
                "weather_speed": {"type": "integer", "description": "How fast surfaces get wet, puddle, gather snow, dry and melt, 0..100 (50 default; 100 is 4x, 0 is 1/4)"},
                "weather_storms": {"type": "integer", "description": "Storms 0..100 in rain: lightning, thunder and a darker sky (0 none)"},
                "weather_gusts": {"type": "integer", "description": "Wind gusts 0..100 that slant the rain and snow and shake the plants"},
                "weather_cycle": {"type": "integer", "description": "1 lets the weather change by itself (clear, rain, storms; snow in winter), 0 keeps what is set"},
                "weather_cycle_seconds": {"type": "integer", "description": "Average seconds between weather changes with the cycle on (20..900)"},
                "weather_shelter": {"type": "integer", "description": "1: roofs and overhangs keep the rain and snow off what is under them; 0: off"},
                "weather_haze": {"type": "integer", "description": "Haze from rain and snow, 0..100 (50 default)"},
                "weather_sounds": {"type": "integer", "description": "Volume of the rain, wind and thunder sounds, 0..100 (0 silent)"},
                "lightning": {"type": "integer", "description": "1 strikes lightning now (flash, bolt, thunder after); not saved"},
            },
        },
    },
    {
        "name": "eyescire_export_project",
        "description": "Export the open project to a standalone Windows desktop build, Linux desktop build, or HTML5 web build. Compiles scripts if needed and bundles runtime + scenes + assets. Fails while Play is running.",
        "inputSchema": {
            "type": "object",
            "properties": {
                "preset": {"type": "string", "enum": ["desktop", "web", "linux"], "default": "desktop", "description": "Target preset: desktop (Windows standalone .exe), linux (Linux standalone x86_64 ELF), or web (HTML)"},
                "dest": {"type": "string", "description": "Optional absolute output folder (defaults to <project>/dist/<name>)"},
            },
        },
    },
    {
        "name": "eyescire_get_watches",
        "description": "Read runtime values that scripts publish with eng_watch(name, value) / eng_watch_int(name, value) (e.g. player_hp, score, state). Each entry includes the value and the engine frame it was last set on. Optional exact `name` filter.",
        "inputSchema": {
            "type": "object",
            "properties": {"name": {"type": "string", "description": "Only return this watch"}},
        },
    },
    {
        "name": "eyescire_clear_watches",
        "description": "Remove one script watch (by name) or all of them.",
        "inputSchema": {
            "type": "object",
            "properties": {"name": {"type": "string", "description": "Watch to remove; omit to clear all"}},
        },
    },
    {
        "name": "eyescire_play_control",
        "description": "Control the live Eyescire Editor Play Mode: start, stop, pause, resume, step one frame, or query status. By default (wait=true), waits until the state transition (including script compilation on start) completes and returns the post-transition state.",
        "inputSchema": {
            "type": "object",
            "properties": {
                "action": {
                    "type": "string",
                    "enum": ["start", "stop", "pause", "resume", "step", "status"],
                    "default": "status",
                },
                "wait": {
                    "type": "boolean",
                    "default": True,
                    "description": "Wait for start/stop/pause/resume transition to finish before returning (false returns immediately with pending=true)",
                },
            },
        },
    },
    {
        "name": "eyescire_input_key",
        "description": "Inject virtual keyboard input into the running game (e.g. W, A, S, D, Space, Enter, Escape, Left, Right, Up, Down, Shift, Ctrl, F1-F12, or numeric vk).",
        "inputSchema": {
            "type": "object",
            "properties": {
                "key": {"type": "string", "description": "Key name such as W, Space, Left, Escape"},
                "vk": {"type": "integer", "description": "Optional Win32 VK code (overrides key)"},
                "action": {"type": "string", "enum": ["tap", "down", "up"], "default": "tap"},
                "hold_frames": {"type": "integer", "default": 6, "description": "Frames to hold for tap/down (0 = hold until up)"},
            },
        },
    },
    {
        "name": "eyescire_input_mouse",
        "description": "Inject virtual mouse input (move, down, up, click, wheel) in window coordinates.",
        "inputSchema": {
            "type": "object",
            "properties": {
                "action": {"type": "string", "enum": ["move", "down", "up", "click", "wheel"], "default": "click"},
                "x": {"type": "integer"},
                "y": {"type": "integer"},
                "button": {"type": "integer", "default": 0, "description": "0=left, 1=right, 2=middle"},
                "delta": {"type": "integer", "default": 0, "description": "Scroll wheel delta"},
            },
        },
    },
    {
        "name": "eyescire_wait_frames",
        "description": "Wait for N rendered frames (or ms milliseconds) to elapse in the live engine before continuing a playtest.",
        "inputSchema": {
            "type": "object",
            "properties": {
                "frames": {"type": "integer", "default": 15, "description": "Number of frames to wait"},
                "ms": {"type": "integer", "description": "Optional wall-clock milliseconds to wait instead of frames"},
            },
        },
    },
    {
        "name": "eyescire_capture_screenshot",
        "description": "Capture a PNG screenshot of the live Eyescire Editor window and return it as an image.",
        "inputSchema": {
            "type": "object",
            "properties": {"path": {"type": "string", "description": "Optional output PNG path"}},
        },
    },
    # ---- Blueprints (visual scripts, scripts/<name>.ebp) ----
    {
        "name": "eyescire_bp_list",
        "description": "List the project's blueprints (visual scripts): path, the script each one builds, whether it is open in the editor, and node/function/value counts.",
        "inputSchema": {"type": "object", "properties": {}, "additionalProperties": False},
    },
    {
        "name": "eyescire_bp_node_types",
        "description": "Describe every blueprint node type: its type name, category, what it does, which fields it reads (op/a/b/text/name and named choices such as compare or operation), and its pins (id, in/out, exec/bool/float/text/entity, name). Read this before building a graph.",
        "inputSchema": {"type": "object", "properties": {}, "additionalProperties": False},
    },
    {
        "name": "eyescire_bp_create",
        "description": "Create a new blueprint in scripts/, empty (On Start and Every Frame nodes: types init and update) or as a copy of a ready-made example. A name of nodes/<name> makes one of the project's own reusable nodes instead. It does not open it in the editor. Fill it with eyescire_bp_set or the small edit tools.",
        "inputSchema": {
            "type": "object",
            "properties": {"name": {"type": "string", "description": "Blueprint name, optionally in a subfolder (e.g. \"player\" or \"enemies/bat\")"},
                           "example": {"type": "string", "enum": ["empty", "door", "pickup", "enemy", "moving_platform", "player"], "description": "Start from this working example"}},
            "required": ["name"],
        },
    },
    {
        "name": "eyescire_bp_delete",
        "description": "Delete a blueprint and the script generated from it. Refused while it is open in the editor. Needs confirm: true.",
        "inputSchema": {
            "type": "object",
            "properties": {
                "path": {"type": "string", "description": "Blueprint, e.g. \"player\" or \"scripts/player.ebp\""},
                "confirm": {"type": "boolean"},
            },
            "required": ["path", "confirm"],
        },
    },
    {
        "name": "eyescire_bp_get",
        "description": "Read a whole blueprint as JSON: the event graph, each function (name, args, nodes, links) and the values (variables). Nodes carry id, type, x, y, fields, typed input defaults and pins; links are {from, from_pin, to, to_pin} by node id and pin name. Node ids are positions in their graph's node list.",
        "inputSchema": {
            "type": "object",
            "properties": {
                "path": {"type": "string", "description": "Blueprint, e.g. \"player\" or \"scripts/player.ebp\""},
                "compact": {"type": "boolean", "description": "Leave out each node's pin list"},
            },
            "required": ["path"],
        },
    },
    {
        "name": "eyescire_bp_set",
        "description": "Replace a blueprint with a whole graph in one call. Give any of event {nodes, links}, functions [{name, args:[names], nodes, links}] and variables [{name, type: float|bool|text, value, inspector: true to let each object set it in the Inspector}]; parts left out are kept. A node is {id, type, x?, y?, ...fields}; nodes without x/y are laid out for you. Fields: op, a, b, text, name, title (comment), key / negative_key (key name), compare / operation / button / carries (named choices), function (call), variable (get/set value), decimals, seconds, event (name, for on_event / send_event / send_event_to_all), blueprint + function (call_on_object), node (my_node: a node of the project's own), around: [ids] (a comment drawn round those nodes), and defaults {input_pin_name: value} for unwired inputs. Links: {from: id, from_pin: name, to: id, to_pin: name} or the short text \"id.pin > id.pin\"; unnamed exec inputs are \"exec\", and a pin may be left out when the node has one exec pin that way. Init/Update/function entry are reused, not duplicated. start_runs: \"each\" (On Start runs for every object) or \"once\" (one time in all). path nodes/<name> edits one of the project's own nodes; its inputs and outputs nodes hold ports [{name, type, default}]. If the blueprint is open in the editor the change shows at once and can be undone there.",
        "inputSchema": {
            "type": "object",
            "properties": {
                "path": {"type": "string"},
                "event": {"type": "object", "description": "{nodes: [...], links: [...]}"},
                "functions": {"type": "array", "items": {"type": "object"}},
                "variables": {"type": "array", "items": {"type": "object"}},
                "start_runs": {"type": "string", "enum": ["each", "once"]},
            },
            "required": ["path"],
        },
    },
    {
        "name": "eyescire_bp_add_node",
        "description": "Add one node to a blueprint graph and return it with its id and pins. Same node fields as eyescire_bp_set. graph: \"event\" (default) or a function name.",
        "inputSchema": {
            "type": "object",
            "properties": {
                "path": {"type": "string"},
                "graph": {"type": "string", "description": "\"event\" or a function name"},
                "type": {"type": "string", "description": "Node type, e.g. key_event, for_loop, log, compare (see eyescire_bp_node_types)"},
                "x": {"type": "integer"},
                "y": {"type": "integer"},
                "node": {"type": "object", "description": "Optional: all node fields as one object instead of top-level fields"},
            },
            "required": ["path"],
        },
    },
    {
        "name": "eyescire_bp_set_node",
        "description": "Change fields of one node (position, op, text, key, compare, function, variable, defaults {pin: value}...).",
        "inputSchema": {
            "type": "object",
            "properties": {
                "path": {"type": "string"},
                "graph": {"type": "string"},
                "id": {"type": "integer"},
                "fields": {"type": "object", "description": "Fields to set, as in eyescire_bp_set"},
            },
            "required": ["path", "id"],
        },
    },
    {
        "name": "eyescire_bp_remove_node",
        "description": "Remove a node and its wires. Ids of later nodes move down by one. Init, Update and function entry nodes stay.",
        "inputSchema": {
            "type": "object",
            "properties": {"path": {"type": "string"}, "graph": {"type": "string"}, "id": {"type": "integer"}},
            "required": ["path", "id"],
        },
    },
    {
        "name": "eyescire_bp_connect",
        "description": "Wire an output pin to an input pin. Pins by name or id; an exec pin can be left out when the node has only one that way. An input takes one wire and an exec output leads to one place, so an old wire there is replaced.",
        "inputSchema": {
            "type": "object",
            "properties": {
                "path": {"type": "string"},
                "graph": {"type": "string"},
                "from": {"type": "integer"},
                "from_pin": {"type": ["string", "integer"]},
                "to": {"type": "integer"},
                "to_pin": {"type": ["string", "integer"]},
            },
            "required": ["path", "from", "to"],
        },
    },
    {
        "name": "eyescire_bp_disconnect",
        "description": "Remove wires: every wire on one pin (node + pin), or the wire between from/from_pin and to/to_pin.",
        "inputSchema": {
            "type": "object",
            "properties": {
                "path": {"type": "string"},
                "graph": {"type": "string"},
                "node": {"type": "integer"},
                "pin": {"type": ["string", "integer"]},
                "from": {"type": "integer"},
                "from_pin": {"type": ["string", "integer"]},
                "to": {"type": "integer"},
                "to_pin": {"type": ["string", "integer"]},
            },
            "required": ["path"],
        },
    },
    {
        "name": "eyescire_bp_set_variable",
        "description": "Create or change a blueprint value (variable): type float, bool or text, its starting value, or a new name (rename). Each entity running the blueprint keeps its own copy.",
        "inputSchema": {
            "type": "object",
            "properties": {
                "path": {"type": "string"},
                "name": {"type": "string"},
                "type": {"type": "string", "enum": ["float", "bool", "text"]},
                "value": {},
                "inspector": {"type": "boolean", "description": "Show it in the Inspector, so each object can start with its own"},
                "rename": {"type": "string"},
            },
            "required": ["path", "name"],
        },
    },
    {
        "name": "eyescire_bp_remove_variable",
        "description": "Remove a blueprint value and every node that reads or writes it.",
        "inputSchema": {
            "type": "object",
            "properties": {"path": {"type": "string"}, "name": {"type": "string"}},
            "required": ["path", "name"],
        },
    },
    {
        "name": "eyescire_bp_set_function",
        "description": "Create or change a blueprint function: up to 4 float arguments (args: names), a new name (rename), and optionally its whole graph (nodes, links, as in eyescire_bp_set). A function returns a float through a return node.",
        "inputSchema": {
            "type": "object",
            "properties": {
                "path": {"type": "string"},
                "name": {"type": "string"},
                "args": {"type": "array", "items": {"type": "string"}, "maxItems": 4},
                "rename": {"type": "string"},
                "nodes": {"type": "array", "items": {"type": "object"}},
                "links": {"type": "array", "items": {"type": "object"}},
            },
            "required": ["path", "name"],
        },
    },
    {
        "name": "eyescire_bp_remove_function",
        "description": "Remove a blueprint function and every call to it.",
        "inputSchema": {
            "type": "object",
            "properties": {"path": {"type": "string"}, "name": {"type": "string"}},
            "required": ["path", "name"],
        },
    },
    {
        "name": "eyescire_bp_tidy",
        "description": "Line up and space out every node of a blueprint graph, left to right. Comment boxes keep their nodes.",
        "inputSchema": {
            "type": "object",
            "properties": {"path": {"type": "string"}, "graph": {"type": "string", "description": "\"event\" (default) or a function name"}},
            "required": ["path"],
        },
    },
    {
        "name": "eyescire_bp_collapse",
        "description": "Turn several nodes into one reusable node of the project's own (saved as nodes/<name>), wired in where they were. Other blueprints use it as type my_node with node: <name>. Node ids change afterwards.",
        "inputSchema": {
            "type": "object",
            "properties": {
                "path": {"type": "string"},
                "graph": {"type": "string"},
                "ids": {"type": "array", "items": {"type": "integer"}, "description": "The nodes to collapse"},
                "name": {"type": "string", "description": "Name of the new node"},
            },
            "required": ["path", "ids", "name"],
        },
    },
    {
        "name": "eyescire_bp_validate",
        "description": "Check a blueprint without playing: missing functions or values, nodes that never run, Delay or events inside functions, wire loops, unused results. Returns issues per graph and node with level error or warning.",
        "inputSchema": {
            "type": "object",
            "properties": {"path": {"type": "string"}},
            "required": ["path"],
        },
    },
    {
        "name": "eyescire_bp_build",
        "description": "Translate a blueprint to its Nexa script (scripts/<name>.nxa) and compile it with NexaC, without Play. Returns the blueprint's own issues plus compile errors.",
        "inputSchema": {
            "type": "object",
            "properties": {
                "path": {"type": "string"},
                "check": {"type": "boolean", "default": True, "description": "Compile the script after writing it"},
            },
            "required": ["path"],
        },
    },
    {
        "name": "eyescire_bp_attach",
        "description": "Give an entity a blueprint as its script (sets its script to the blueprint's .nxa). Undoable in the editor.",
        "inputSchema": {
            "type": "object",
            "properties": {
                "path": {"type": "string", "description": "Blueprint"},
                "id": {"type": "integer", "description": "Entity id"},
                "name": {"type": "string", "description": "Entity name (if no id)"},
            },
            "required": ["path"],
        },
    },
]


def _write_text_safe(p: pathlib.Path, text: str) -> None:
    """Write a temp file, then swap it in, so a failure keeps the old file."""
    p = p.resolve()
    tmp = p.with_name(p.name + ".tmp")
    try:
        with open(tmp, "w", encoding="utf-8") as f:
            f.write(text)
            f.flush()
            os.fsync(f.fileno())
        for attempt in range(10):
            try:
                os.replace(tmp, p)
                return
            except PermissionError:  # a scanner or sync tool can hold it briefly
                if attempt == 9:
                    raise
                time.sleep(0.02)
    except BaseException:
        tmp.unlink(missing_ok=True)
        raise


def _resolve_script_path(script_name: str) -> Optional[pathlib.Path]:
    st = engine_rpc({"cmd": "get_state"})
    if not st.get("ok") or not st.get("project_root"):
        return None
    root = pathlib.Path(st["project_root"]).resolve()
    p = pathlib.Path(script_name)
    cand = (root / "scripts" / p) if not p.is_absolute() and p.parts[:1] != ("scripts",) else (root / p)
    cand = cand.resolve()
    if not str(cand).startswith(str(root)):
        return None
    return cand


def _engine_lib_path() -> pathlib.Path:
    """Engine import library the editor links scripts against (build/engine.lib)."""
    env = os.environ.get("EYESCIRE_ENGINE_LIB")
    if env:
        return pathlib.Path(env)
    repo = pathlib.Path(__file__).resolve().parent.parent
    return repo / "build" / ("engine.lib" if os.name == "nt" else "libengine.so")


def _nexac_argv(extra: List[str]) -> List[str]:
    # NexaC is a .cmd shim on Windows, so it has to go through cmd /c.
    if os.name == "nt":
        return ["cmd", "/c", "NexaC", *extra]
    return ["NexaC", *extra]


def check_script_file(p: pathlib.Path, timeout: float = 180.0) -> Dict[str, Any]:
    """Compile one script to a throwaway DLL, mirroring the editor's build step."""
    lib = _engine_lib_path()
    if not lib.is_file():
        return {"ok": False, "skipped": True,
                "errors": [f"Engine library not found at {lib}. Build the engine or set EYESCIRE_ENGINE_LIB."]}
    tmpdir = pathlib.Path(tempfile.mkdtemp(prefix="eyescire_check_"))
    try:
        out_dll = tmpdir / (p.stem + (".dll" if os.name == "nt" else ".so"))
        cmd = _nexac_argv([str(p), "--dll", "--export-own", "--link", str(lib), "-p", "-o", str(out_dll)])
        try:
            proc = subprocess.run(cmd, capture_output=True, text=True, encoding="utf-8",
                                  errors="replace", timeout=timeout, cwd=str(p.parent))
        except FileNotFoundError:
            return {"ok": False, "skipped": True, "errors": ["NexaC was not found on PATH."]}
        except subprocess.TimeoutExpired:
            return {"ok": False, "errors": [f"NexaC did not finish within {int(timeout)}s."]}
        lines = [ln.rstrip() for ln in ((proc.stdout or "") + (proc.stderr or "")).splitlines() if ln.strip()]
        ok = proc.returncode == 0 and out_dll.is_file()
        if ok:
            return {"ok": True, "errors": []}
        errs = [ln for ln in lines if re.search(r"error|not recognized|failed", ln, re.IGNORECASE)]
        if not errs:
            errs = lines[-20:]
        return {"ok": False, "errors": errs[:40]}
    finally:
        shutil.rmtree(tmpdir, ignore_errors=True)


EDIT_OPS = {
    "eyescire_open_project": "open_project",
    "eyescire_create_project": "create_project",
    "eyescire_create_scene": "create_scene",
    "eyescire_delete_scene": "delete_scene",
    "eyescire_export_project": "export_project",
}
# The editor answers these on its next frame; allow for a slow scene save or load.
EDIT_TIMEOUT = 40.0
EXPORT_TIMEOUT = 120.0


def _tool_error(msg: str) -> Dict[str, Any]:
    return {"content": [{"type": "text", "text": json.dumps({"ok": False, "error": msg})}], "isError": True}


def call_edit_tool(name: str, args: Dict[str, Any]) -> Dict[str, Any]:
    """Project and scene lifecycle: validated here, executed by the editor's main thread."""
    cmd = EDIT_OPS[name]
    payload: Dict[str, Any] = {"cmd": cmd}
    if cmd == "open_project":
        p = str(args.get("path", ""))
        if not p or not pathlib.Path(p).is_absolute():
            return _tool_error("path must be an absolute folder path")
        payload["path"] = p
    elif cmd == "create_project":
        p = str(args.get("path", ""))
        if not p or not pathlib.Path(p).is_absolute():
            return _tool_error("path must be an absolute folder path")
        if (pathlib.Path(p) / "project.eye").exists():
            return _tool_error("a project already exists in that folder; use eyescire_open_project")
        payload["path"] = p
        payload["name"] = str(args.get("name") or pathlib.Path(p).name)
        payload["template"] = str(args.get("template", "empty"))
    elif cmd == "create_scene":
        base = str(args.get("name", "")).strip()
        if base.lower().endswith(".scene"):
            base = base[:-6]
        if not re.fullmatch(r"[A-Za-z0-9 _-]{1,64}", base):
            return _tool_error("scene name may only use letters, digits, spaces, '-' and '_'")
        payload["name"] = base + ".scene"
        payload["switch"] = 1 if args.get("switch", True) else 0
    elif cmd == "delete_scene":
        if args.get("confirm") is not True:
            return _tool_error("deleting a scene removes its file; pass confirm: true to continue")
        if args.get("index") is not None:
            payload["index"] = int(args["index"])
        elif args.get("scene"):
            rel = str(args["scene"]).replace("\\", "/")
            if not rel.startswith("scenes/"):
                rel = "scenes/" + rel
            payload["scene"] = rel
        else:
            return _tool_error("give either scene (project-relative path) or index")
    elif cmd == "export_project":
        preset = str(args.get("preset", "desktop")).strip().lower()
        if preset not in ("desktop", "web", "linux"):
            return _tool_error("preset must be 'desktop', 'web', or 'linux'")
        payload["preset"] = preset
        if args.get("dest"):
            dest = str(args["dest"])
            if not pathlib.Path(dest).is_absolute():
                return _tool_error("dest must be an absolute folder path")
            payload["dest"] = dest
    timeout = EXPORT_TIMEOUT if cmd == "export_project" else EDIT_TIMEOUT
    res = engine_rpc(payload, timeout=timeout)
    return {"content": [{"type": "text", "text": json.dumps(res, indent=2)}], "isError": not res.get("ok", False)}


def call_tool(name: str, args: Dict[str, Any]) -> Dict[str, Any]:
    if name in EDIT_OPS:
        return call_edit_tool(name, args)

    if name == "eyescire_check_script":
        p = _resolve_script_path(args.get("name", ""))
        if not p or not p.is_file():
            return {"content": [{"type": "text", "text": json.dumps({"ok": False, "error": "Script not found or no project open"})}], "isError": True}
        res = check_script_file(p)
        res["script"] = str(p)
        return {"content": [{"type": "text", "text": json.dumps(res, indent=2)}], "isError": not res["ok"]}

    if name == "eyescire_read_script":
        p = _resolve_script_path(args.get("name", ""))
        if not p or not p.is_file():
            return {"content": [{"type": "text", "text": json.dumps({"ok": False, "error": "Script not found or no project open"})}], "isError": True}
        return {"content": [{"type": "text", "text": p.read_text(encoding="utf-8", errors="replace")}]}

    if name == "eyescire_write_script":
        p = _resolve_script_path(args.get("name", ""))
        if not p:
            return {"content": [{"type": "text", "text": json.dumps({"ok": False, "error": "No project open or invalid script path"})}], "isError": True}
        p.parent.mkdir(parents=True, exist_ok=True)
        _write_text_safe(p, args.get("content", ""))
        out: Dict[str, Any] = {"ok": True, "path": str(p)}
        if args.get("check", True):
            out["compile"] = check_script_file(p)
            out["compiled"] = out["compile"]["ok"]
        return {"content": [{"type": "text", "text": json.dumps(out, indent=2)}]}

    if name == "eyescire_play_control":
        action = str(args.get("action", "status"))
        wait = bool(args.get("wait", True))
        res = engine_rpc({"cmd": "play_control", "action": action})
        if not res.get("ok"):
            return {"content": [{"type": "text", "text": json.dumps(res, indent=2)}], "isError": True}
        if wait and res.get("editor_loop") and action in ("start", "stop", "pause", "resume"):
            timeout_s = 45.0 if action == "start" else 5.0
            deadline = time.monotonic() + timeout_s
            # Give the editor at least one frame to pick up g_playCmd.
            saw_compile = False
            while time.monotonic() < deadline:
                time.sleep(0.05)
                st = engine_rpc({"cmd": "get_state"})
                if not st.get("ok"):
                    break
                playing = bool(st.get("playing"))
                paused = bool(st.get("paused"))
                compiling = bool(st.get("compile_active"))
                if compiling:
                    saw_compile = True
                err = str(st.get("last_build_error") or "")
                done = False
                failed = False
                if action == "start":
                    if playing:
                        done = True
                    elif not compiling and err and (saw_compile or time.monotonic() > deadline - timeout_s + 0.4):
                        done = True
                        failed = True
                elif action == "stop" and not playing:
                    done = True
                elif action == "pause" and (paused or not playing):
                    done = True
                elif action == "resume" and (not paused or not playing):
                    done = True
                if done:
                    out = {
                        "ok": not failed,
                        "action": action,
                        "playing": playing,
                        "paused": paused,
                        "pending": False,
                        "compile_active": compiling,
                        "last_build_error": err,
                        "frame": st.get("frame", 0),
                    }
                    if failed:
                        out["error"] = "script build failed: " + err
                    return {"content": [{"type": "text", "text": json.dumps(out, indent=2)}], "isError": failed}
        return {"content": [{"type": "text", "text": json.dumps(res, indent=2)}], "isError": False}

    if name == "eyescire_wait_frames":
        if args.get("ms") is not None:
            ms = max(0, min(30000, int(args["ms"])))
            time.sleep(ms / 1000.0)
            st = engine_rpc({"cmd": "get_state"})
            return {"content": [{"type": "text", "text": json.dumps({"ok": True, "waited_ms": ms, "frame": st.get("frame", 0)})}]}
        target_delta = max(1, min(1800, int(args.get("frames", 15))))
        st0 = engine_rpc({"cmd": "get_state"})
        if not st0.get("ok"):
            return {"content": [{"type": "text", "text": json.dumps(st0)}], "isError": True}
        f0 = int(st0.get("frame", 0))
        deadline = time.monotonic() + 15.0
        f_cur = f0
        while f_cur < f0 + target_delta and time.monotonic() < deadline:
            time.sleep(0.015)
            st = engine_rpc({"cmd": "get_state"})
            if not st.get("ok"):
                break
            f_cur = int(st.get("frame", f_cur))
        return {"content": [{"type": "text", "text": json.dumps({"ok": True, "start_frame": f0, "end_frame": f_cur, "elapsed_frames": f_cur - f0})}]}

    if name == "eyescire_bp_delete" and args.get("confirm") is not True:
        return _tool_error("deleting a blueprint removes its file; pass confirm: true to continue")

    if name == "eyescire_bp_build":
        res = engine_rpc({"cmd": "bp_build", "path": args.get("path") or args.get("blueprint", "")}, timeout=15.0)
        if res.get("ok") and args.get("check", True) and res.get("script_path"):
            comp = check_script_file(pathlib.Path(res["script_path"]))
            res["compile"] = comp
            res["compiled"] = comp.get("ok", False)
            if not comp.get("ok", False) and not comp.get("skipped"):
                res["ok"] = False
        return {"content": [{"type": "text", "text": json.dumps(res, indent=2)}], "isError": not res.get("ok", False)}

    if name == "eyescire_capture_screenshot":
        payload = {"cmd": "capture_screenshot"}
        if args.get("path"):
            payload["path"] = args["path"]
        res = engine_rpc(payload)
        if not res.get("ok"):
            return {"content": [{"type": "text", "text": json.dumps(res)}], "isError": True}
        out_path = pathlib.Path(res["path"])
        content: List[Dict[str, Any]] = [{"type": "text", "text": json.dumps(res)}]
        if out_path.is_file():
            b64 = base64.b64encode(out_path.read_bytes()).decode("ascii")
            content.append({"type": "image", "data": b64, "mimeType": "image/png"})
        return {"content": content}

    if not name.startswith("eyescire_"):
        return {"content": [{"type": "text", "text": json.dumps({"ok": False, "error": f"Unknown tool: {name}"})}], "isError": True}

    cmd = name[len("eyescire_"):]
    payload = dict(args or {})
    payload["cmd"] = cmd
    res = engine_rpc(payload)
    return {
        "content": [{"type": "text", "text": json.dumps(res, indent=2)}],
        "isError": not bool(res.get("ok", False)),
    }


def write_msg(msg: Dict[str, Any]) -> None:
    sys.stdout.write(json.dumps(msg, separators=(",", ":")) + "\n")
    sys.stdout.flush()


def main() -> None:
    for raw in sys.stdin:
        raw = raw.strip()
        if not raw:
            continue
        try:
            req = json.loads(raw)
        except json.JSONDecodeError:
            continue

        req_id = req.get("id")
        method = req.get("method", "")
        params = req.get("params") or {}

        # Notifications have no id -> no response required
        if req_id is None:
            continue

        if method == "initialize":
            write_msg({
                "jsonrpc": "2.0",
                "id": req_id,
                "result": {
                    "protocolVersion": PROTOCOL_VERSION,
                    "capabilities": {"tools": {}},
                    "serverInfo": {"name": SERVER_NAME, "version": SERVER_VERSION},
                },
            })
        elif method == "ping":
            write_msg({"jsonrpc": "2.0", "id": req_id, "result": {}})
        elif method == "tools/list":
            write_msg({"jsonrpc": "2.0", "id": req_id, "result": {"tools": TOOLS}})
        elif method == "tools/call":
            try:
                result = call_tool(params.get("name", ""), params.get("arguments") or {})
            except Exception as exc:  # one bad tool call must not take the whole server down
                result = {"content": [{"type": "text", "text": json.dumps({"ok": False, "error": f"Tool failed: {exc}"})}], "isError": True}
            write_msg({"jsonrpc": "2.0", "id": req_id, "result": result})
        else:
            write_msg({
                "jsonrpc": "2.0",
                "id": req_id,
                "error": {"code": -32601, "message": f"Method not found: {method}"},
            })


if __name__ == "__main__":
    main()
