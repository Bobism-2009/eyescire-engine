// =============================================================================
// Blueprint tools: undo history, multi-select, clipboard, reroutes, comments,
// the problem checker, and the blueprint commands of the MCP bridge.
//
// MCP edits run through the same engine_bp_* calls the editor uses. A
// blueprint that is not open in the editor is swapped into g_bp for the call
// and swapped back out afterwards, so both paths share one set of rules.
// =============================================================================

extern "C" int engine_bp_commit();

namespace {

/* ---------- a small JSON reader ---------- */

struct JV {
    enum T { NUL, BOOL, NUM, STR, ARR, OBJ };
    T t = NUL;
    bool b = false;
    double n = 0.0;
    std::string s;
    std::vector<JV> a;
    std::vector<std::pair<std::string, JV>> o;
    const JV* get(const char* k) const {
        if (t != OBJ) return nullptr;
        for (const auto& p : o)
            if (p.first == k) return &p.second;
        return nullptr;
    }
};

struct JReader {
    const char* p = nullptr;
    const char* e = nullptr;
    bool ok = true;
    void ws() {
        while (p < e && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')) ++p;
    }
    bool lit(const char* w) {
        size_t L = std::strlen(w);
        if ((size_t)(e - p) >= L && std::memcmp(p, w, L) == 0) {
            p += L;
            return true;
        }
        return false;
    }
    static void utf8(std::string& out, unsigned cp) {
        if (cp < 0x80) out += (char)cp;
        else if (cp < 0x800) {
            out += (char)(0xC0 | (cp >> 6));
            out += (char)(0x80 | (cp & 0x3F));
        } else if (cp < 0x10000) {
            out += (char)(0xE0 | (cp >> 12));
            out += (char)(0x80 | ((cp >> 6) & 0x3F));
            out += (char)(0x80 | (cp & 0x3F));
        } else {
            out += (char)(0xF0 | (cp >> 18));
            out += (char)(0x80 | ((cp >> 12) & 0x3F));
            out += (char)(0x80 | ((cp >> 6) & 0x3F));
            out += (char)(0x80 | (cp & 0x3F));
        }
    }
    unsigned hex4() {
        if (e - p < 4) {
            ok = false;
            return 0;
        }
        unsigned v = 0;
        for (int i = 0; i < 4; ++i) {
            char c = p[i];
            v <<= 4;
            if (c >= '0' && c <= '9') v |= (unsigned)(c - '0');
            else if (c >= 'a' && c <= 'f') v |= (unsigned)(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') v |= (unsigned)(c - 'A' + 10);
            else ok = false;
        }
        p += 4;
        return v;
    }
    std::string str() {
        std::string out;
        ++p;
        while (p < e && *p != '"') {
            char c = *p++;
            if (c != '\\') {
                out += c;
                continue;
            }
            if (p >= e) break;
            char x = *p++;
            switch (x) {
            case 'n': out += '\n'; break;
            case 't': out += '\t'; break;
            case 'r': out += '\r'; break;
            case 'b': out += '\b'; break;
            case 'f': out += '\f'; break;
            case 'u': {
                unsigned cp = hex4();
                if (cp >= 0xD800 && cp <= 0xDBFF && e - p >= 6 && p[0] == '\\' && p[1] == 'u') {
                    p += 2;
                    unsigned lo = hex4();
                    cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                }
                utf8(out, cp);
                break;
            }
            default: out += x; break;
            }
        }
        if (p >= e) {
            ok = false;
            return out;
        }
        ++p;
        return out;
    }
    JV val(int depth) {
        JV v;
        ws();
        if (!ok || p >= e || depth > 64) {
            ok = false;
            return v;
        }
        char c = *p;
        if (c == '{') {
            v.t = JV::OBJ;
            ++p;
            ws();
            if (p < e && *p == '}') {
                ++p;
                return v;
            }
            while (ok) {
                ws();
                if (p >= e || *p != '"') {
                    ok = false;
                    break;
                }
                std::string k = str();
                ws();
                if (p >= e || *p != ':') {
                    ok = false;
                    break;
                }
                ++p;
                JV child = val(depth + 1);
                v.o.emplace_back(std::move(k), std::move(child));
                ws();
                if (p < e && *p == ',') {
                    ++p;
                    continue;
                }
                if (p < e && *p == '}') {
                    ++p;
                    break;
                }
                ok = false;
            }
        } else if (c == '[') {
            v.t = JV::ARR;
            ++p;
            ws();
            if (p < e && *p == ']') {
                ++p;
                return v;
            }
            while (ok) {
                v.a.push_back(val(depth + 1));
                ws();
                if (p < e && *p == ',') {
                    ++p;
                    continue;
                }
                if (p < e && *p == ']') {
                    ++p;
                    break;
                }
                ok = false;
            }
        } else if (c == '"') {
            v.t = JV::STR;
            v.s = str();
        } else if (lit("true")) {
            v.t = JV::BOOL;
            v.b = true;
        } else if (lit("false")) {
            v.t = JV::BOOL;
        } else if (lit("null")) {
            v.t = JV::NUL;
        } else {
            char* endp = nullptr;
            std::string num(p, (size_t)std::min<ptrdiff_t>(e - p, 64));
            double d = std::strtod(num.c_str(), &endp);
            if (endp == num.c_str()) {
                ok = false;
                return v;
            }
            p += (endp - num.c_str());
            v.t = JV::NUM;
            v.n = d;
        }
        return v;
    }
};

bool json_parse(const std::string& s, JV& out) {
    JReader r;
    r.p = s.data();
    r.e = s.data() + s.size();
    out = r.val(0);
    r.ws();
    return r.ok;
}

std::string jq(const std::string& s) {
    std::string o = "\"";
    for (unsigned char c : s) {
        switch (c) {
        case '"': o += "\\\""; break;
        case '\\': o += "\\\\"; break;
        case '\n': o += "\\n"; break;
        case '\r': o += "\\r"; break;
        case '\t': o += "\\t"; break;
        default:
            if (c < 0x20) {
                char buf[8];
                std::snprintf(buf, sizeof buf, "\\u%04x", c);
                o += buf;
            } else o += (char)c;
        }
    }
    return o + "\"";
}

std::string jnum(double v) {
    if (!std::isfinite(v)) v = 0.0;
    char buf[48];
    std::snprintf(buf, sizeof buf, "%.6g", v);
    return buf;
}

std::string jerr(const std::string& msg) { return "{\"ok\":false,\"error\":" + jq(msg) + "}"; }

bool jv_str(const JV* v, std::string& out) {
    if (!v) return false;
    if (v->t == JV::STR) {
        out = v->s;
        return true;
    }
    if (v->t == JV::NUM) {
        out = jnum(v->n);
        return true;
    }
    if (v->t == JV::BOOL) {
        out = v->b ? "true" : "false";
        return true;
    }
    return false;
}

bool jv_num(const JV* v, double& out) {
    if (!v) return false;
    if (v->t == JV::NUM) {
        out = v->n;
        return true;
    }
    if (v->t == JV::BOOL) {
        out = v->b ? 1.0 : 0.0;
        return true;
    }
    if (v->t == JV::STR) {
        float f = 0.f;
        if (parse_f(v->s.c_str(), &f)) {
            out = f;
            return true;
        }
    }
    return false;
}

/* ---------- node types ---------- */

struct BpTypeInfo {
    int kind;
    const char* slug;
    const char* cat;
    const char* doc;
};

const BpTypeInfo kBpTypes[] = {
    { BP_INIT, "init", "events", "Runs once for each object with this blueprint, when it starts (older blueprints: once before the game, see start_runs). One per blueprint, event graph only." },
    { BP_UPDATE, "update", "events", "Runs every frame. One per blueprint, event graph only." },
    { BP_KEYEVENT, "key_event", "events", "key: key name (Space, W, Left, F1...). Runs 'pressed' once, 'released' once, 'held' every frame." },
    { BP_EVERY, "every", "events", "Runs 'tick' every a seconds (a: interval, default 1)." },
    { BP_ARRIVED, "on_arrived", "events", "Runs 'arrived' when this entity (a nav agent) gets where it was walking, or reaches a waypoint of its route; 'failed' when it cannot get there." },
    { BP_COLLIDE, "on_collision", "events", "Runs 'start' when this entity starts touching another, 'end' when it stops. text: only names starting with this (empty: any). Output 'other'." },
    { BP_BRANCH, "branch", "flow", "Runs 'true' when the bool input is true, else 'false'." },
    { BP_IF, "if", "flow", "Compares value with another. compare: equal, not_equal, greater, less, at_least, at_most." },
    { BP_SEQUENCE, "sequence", "flow", "Runs 'first', then 'second'." },
    { BP_FOR, "for_loop", "flow", "Runs 'body' for index = first..last (inclusive), then 'done'." },
    { BP_DELAY, "delay", "flow", "Waits sec seconds, then runs 'then'. Event graph only. Ignored while already waiting." },
    { BP_ONCE, "do_once", "flow", "Runs 'then' only the first time. Run 'reset' to allow it again." },
    { BP_FLIPFLOP, "flip_flop", "flow", "Runs 'a' and 'b' in turn. 'is a' tells which ran last." },
    { BP_LOG, "log", "flow", "Writes text to the log." },
    { BP_MATH, "math", "math", "operation: add, subtract, multiply, divide." },
    { BP_RANDOM, "random", "math", "Random number between min and max." },
    { BP_FUNC1, "math_function", "math", "operation: abs, sqrt, round, floor, ceil, sin, cos, tan (degrees), negate." },
    { BP_FUNC2, "min_max_power", "math", "operation: min, max, power, modulo, atan2 (degrees)." },
    { BP_CLAMP, "clamp", "math", "Keeps value between min and max." },
    { BP_LERP, "lerp", "math", "a + (b - a) * t." },
    { BP_DT, "delta_time", "math", "Seconds since the last frame." },
    { BP_COMPARE, "compare", "logic", "Bool from comparing a and b. compare: equal, not_equal, greater, less, at_least, at_most." },
    { BP_LOGIC, "and_or", "logic", "operation: and, or, xor." },
    { BP_NOT, "not", "logic", "Flips a bool." },
    { BP_KEY, "key", "input", "Bool, true while a key is held. key: key name." },
    { BP_MOUSE, "mouse", "input", "Bool, true while a mouse button is held. button: left, right, middle." },
    { BP_AXIS, "axis", "input", "-1, 0 or 1 from two keys. key: positive key, negative_key: negative key." },
    { BP_LOOK, "mouse_look", "input", "Locks the mouse and gives look deltas each frame." },
    { BP_JOIN, "join_text", "text", "Joins two texts." },
    { BP_TOTEXT, "number_to_text", "text", "Writes a number as text. decimals: 0 to 4." },
    { BP_SELF, "self", "entity", "This entity." },
    { BP_FIND, "find_entity", "entity", "Finds an entity by name. 'entity' is -1 and 'found' false when there is none." },
    { BP_OBJECT, "object", "entity", "A scene object picked by name (name) or id (op). Sets its pose; outputs its position, rotation and entity. text: 'z rot [tween_seconds]'." },
    { BP_DISTANCE, "distance", "entity", "Distance between two entities." },
    { BP_ENTPOS, "entity_position", "entity", "Position of an entity (unwired: this one)." },
    { BP_SETENTPOS, "set_entity_position", "entity", "Moves an entity (unwired: this one) to x, y, z." },
    { BP_GETROT, "get_rotation", "entity", "Rotation, yaw and pitch of an entity." },
    { BP_SETROT, "set_rotation", "entity", "Sets an entity's rotation in degrees." },
    { BP_GETSIZE, "get_size", "entity", "Width and height of an entity." },
    { BP_GET, "get_position", "entity", "Position of this entity." },
    { BP_SET, "set_position", "entity", "Moves this entity to x, y." },
    { BP_SPAWN, "spawn", "entity", "Creates a 2D entity. text: kind (rect, circle...), name: its name." },
    { BP_SPAWN3, "spawn_actor", "entity", "Creates a 3D actor. text: 'shape|script.nxa' (sphere, cube...), name: its name, op: size." },
    { BP_DESTROY, "destroy", "entity", "Destroys an entity (unwired: this one)." },
    { BP_HIT, "overlap", "entity", "Checks for an overlapping entity whose name starts with text." },
    { BP_VISIBLE, "set_visible", "entity", "Shows or hides this entity." },
    { BP_COLOR, "set_color", "entity", "Sets this entity's color (0-255)." },
    { BP_SIZE, "set_size", "entity", "Sets this entity's width and height." },
    { BP_SETTEXT, "set_text", "entity", "Sets this entity's text." },
    { BP_TWEEN, "tween_pose", "entity", "Animates this entity to x, y, z, rot over sec." },
    { BP_FADE, "tween_fade", "entity", "Fades this entity's alpha over sec." },
    { BP_YAW, "set_yaw", "3d", "Turns this entity (degrees)." },
    { BP_GETYAW, "get_yaw", "3d", "This entity's yaw in degrees." },
    { BP_PITCH, "set_pitch", "3d", "Tilts this entity (degrees, -85..85)." },
    { BP_GETPITCH, "get_pitch", "3d", "This entity's pitch in degrees." },
    { BP_VIEW, "view_offset", "3d", "Turns forward/right/down distances into x, y, z for a yaw and pitch." },
    { BP_WALK, "walk", "3d", "First-person walking and jumping. a: speed (500), b: jump speed (900)." },
    { BP_NUDGE, "move_by", "3d", "Moves this entity by x, y, z (times speed * delta time when a > 0)." },
    { BP_VEL, "set_velocity", "physics", "Sets this entity's velocity." },
    { BP_GETVEL, "get_velocity", "physics", "This entity's velocity." },
    { BP_FORCE, "apply_force", "physics", "Pushes this entity's body." },
    { BP_IMPULSE, "apply_impulse", "physics", "Kicks this entity's body." },
    { BP_SFX, "play_sound", "audio", "Plays a sound. text: path such as sfx/click.wav." },
    { BP_MUSIC, "play_music", "audio", "Plays music. text: path, op: 1 to loop." },
    { BP_MUSIC_STOP, "stop_music", "audio", "Stops the music." },
    { BP_SCENE, "load_scene", "scene", "Loads a scene (project-relative path)." },
    { BP_GETVAR, "get_value", "values", "Reads a blueprint value. variable: its name." },
    { BP_SETVAR, "set_value", "values", "Writes a blueprint value. variable: its name." },
    { BP_CALL, "call", "functions", "Calls a blueprint function. function: its name. Inputs are its arguments." },
    { BP_RETURN, "return", "functions", "Ends a function with 'result'. Function graphs only." },
    { BP_ENTRY, "function_entry", "functions", "Start of a function graph. Made for you; give it in bp_set only to place it." },
    { BP_COMMENT, "comment", "layout", "A titled box behind nodes. text: title, a/b: width/height, or around: [node ids] to draw it round those nodes. No pins." },
    { BP_REROUTE, "reroute", "layout", "A bend in a wire. carries: exec, bool, float, text or entity." },
    { BP_MOVETO, "move_to", "navigation", "Walks an entity (unwired: this one) to x, y, z along a path round walls, inside a Nav Area. In 3D y is where to stand." },
    { BP_FOLLOW, "follow", "navigation", "Makes an entity (unwired: this one) keep walking after target, stopping at its stop distance." },
    { BP_PATROL, "patrol", "navigation", "Walks an entity's route of waypoints (set in its Navigation settings) from the first one." },
    { BP_NAVSTOP, "stop_moving", "navigation", "Stops an entity walking." },
    { BP_WANDER, "wander", "navigation", "Walks an entity to a random reachable spot within 'radius m' meters of where it stands." },
    { BP_NAVSTATUS, "nav_status", "navigation", "Whether an entity is walking or has arrived, and how far it still has to go (scene px)." },
    { BP_SENSEEV, "on_sense", "events", "Runs 'seen' when this entity (with Senses on) becomes sure it sees what it watches for, 'lost' when it loses sight of it, 'heard' when it hears a noise; 'who' is what it noticed." },
    { BP_SENSES, "senses", "navigation", "What an entity's senses report: can see, state (0 calm, 1 suspicious, 2 alert, 3 searching), target, awareness (0..1)." },
    { BP_NOISE, "make_noise", "navigation", "Makes a noise at x, y, z that objects with Senses hear within 'radius m' meters (less through walls)." },
    { BP_ANIMPLAY, "play_animation", "animation", "Plays a clip or graph state of a model, fading from what it was doing." },
    { BP_ANIMVALUE, "set_animation_value", "animation", "Sets a value the model's state graph looks at, such as speed." },
    { BP_ANIMTRIGGER, "trigger_animation", "animation", "Fires a trigger of the model's state graph once, such as jump." },
    { BP_ONEVENT, "on_event", "events", "Runs 'then' when an event of this name is sent to this object. event: its name. Outputs 'value' (number sent along) and 'from' (who sent it)." },
    { BP_SEND, "send_event", "messages", "Sends an event to one object ('to', unwired: this one). event: its name. Every on_event of that name in the object's blueprint, or script_event() of its script, runs right away." },
    { BP_SENDALL, "send_event_to_all", "messages", "Sends an event to every object in the scene. event: its name." },
    { BP_CALLON, "call_on_object", "messages", "Runs a function of another object's blueprint and gives its result. blueprint: e.g. 'door', function: its name, 'entity': the object. Inputs are the function's arguments." },
    { BP_TOWARD, "move_toward", "entity", "Moves an entity (unwired: this one) in a straight line toward x, y, z at speed pixels a second. Run it every frame. 'there' is true once it has arrived." },
    { BP_ACTIONEV, "on_action", "events", "Runs 'pressed' once, 'released' once, 'held' every frame for an input action. action: its name (input_actions lists them)." },
    { BP_ZONEEV, "on_zone", "events", "On a trigger_zone: runs 'entered' for each object that comes in, 'left' for each that goes out. 'object': which one." },
    { BP_JOINEV, "on_player_joined", "events", "Split screen: runs when another player joins. 'player': their number, 1..4." },
    { BP_ACTIONHELD, "action", "input", "Bool 'held' while an input action is held; 'strength' 0..1. action: its name." },
    { BP_ACTIONAXIS, "action_axis", "input", "-1..1 from two input actions. negative_action, action: their names." },
    { BP_ACTIONKEY, "action_text", "input", "What to press for an action, as text. action: its name." },
    { BP_REBIND, "change_control", "input", "The next press becomes the control for an action. action: its name, device: keyboard or gamepad." },
    { BP_RESETCTL, "reset_controls", "input", "Undoes every control the player changed." },
    { BP_PLAYERS, "players", "input", "Split screen: how many are playing, and the most the scene has cameras for." },
    { BP_PLAYERIN, "player_in_game", "input", "Split screen: whether player 1..4 is playing." },
    { BP_ADDPLAYER, "add_player", "input", "Split screen: lets the next player in." },
    { BP_DROPPLAYER, "remove_player", "input", "Split screen: takes a player out; the last one stays." },
    { BP_SETPLAYER, "set_player", "input", "Gives an entity (unwired: this one) to player 1..4, or 0 for everyone." },
    { BP_PLAYEROF, "player_of", "input", "The player an entity (unwired: this one) belongs to, or 0." },
    { BP_INZONE, "zone_info", "physics", "Count of objects in a trigger_zone ('zone', unwired: this one), whether 'object' is inside, and the first one." },
    { BP_PLAYFX, "play_effect", "look", "Plays a particle effect once at an entity (unwired: this one), 3D only. effect: a ready-made one (Explosion, Dust Puff...) or the name of an emitter. size: 1 = as made." },
    { BP_SETLOOK, "set_look", "look", "Fades the whole 3D picture to a look (Film, Horror, Dream, Noir, Neon...; empty: plain colors). strength 0..100, seconds to fade. Look Zones still win." },
    { BP_LOOKNOW, "look_now", "look", "Name of the look on the screen, or empty." },
    { BP_FXSTART, "start_particles", "look", "Starts an emitter from its beginning (unwired: this entity)." },
    { BP_FXSTOP, "stop_particles", "look", "Stops an emitter; particles in the air finish." },
    { BP_SAVEGAME, "save_game", "saving", "Writes numbered save 'slot': scene, saved values, and objects with keep_in_save." },
    { BP_LOADGAME, "load_game", "saving", "Loads numbered save 'slot'. Runs 'no save' when there is none." },
    { BP_SAVENUM, "save_number", "saving", "Remembers a number under 'name'. kept_in: saved_game or settings." },
    { BP_SAVEDNUM, "saved_number", "saving", "Reads a remembered number; 'if none' when there is none. kept_in: saved_game or settings." },
    { BP_SAVETEXT, "save_text", "saving", "Remembers text under 'name'. kept_in: saved_game or settings." },
    { BP_SAVEDTEXT, "saved_text", "saving", "Reads remembered text. kept_in: saved_game or settings." },
    { BP_SAVEINFO, "save_info", "saving", "Whether save 'slot' exists and when it was made." },
    { BP_DELSAVE, "delete_save", "saving", "Removes save 'slot'." },
    { BP_FORGET, "forget_saved", "saving", "Empties the saved values in memory, for a new game." },
    { BP_USE, "my_node", "nodes", "One of the project's own reusable nodes. node: its name (bp_list lists them). Pins follow its inputs and outputs." },
    { BP_NODEIN, "inputs", "nodes", "Start of an own node's graph (path nodes/<name>). ports: [{name, type, default}] are the pins on the left of the finished node." },
    { BP_NODEOUT, "outputs", "nodes", "End of an own node's graph. ports: [{name, type}] are the pins on the right of the finished node." },
    { BP_MOTION, "play_keyframes", "animation", "Plays an object's keyframes; backward runs them back to the start." },
};
const int kBpTypeCount = (int)(sizeof(kBpTypes) / sizeof(kBpTypes[0]));

const BpTypeInfo* type_info(int kind) {
    for (const BpTypeInfo& t : kBpTypes)
        if (t.kind == kind) return &t;
    return nullptr;
}

std::string slug_of_text(const std::string& s) {
    std::string o;
    for (unsigned char c : s) {
        if (isalnum(c)) o += (char)tolower(c);
        else if (!o.empty() && o.back() != '_') o += '_';
    }
    while (!o.empty() && o.back() == '_') o.pop_back();
    return o;
}

int kind_from_json(const JV* v) {
    if (!v) return 0;
    if (v->t == JV::NUM) {
        int k = (int)v->n;
        return type_info(k) ? k : 0;
    }
    if (v->t != JV::STR) return 0;
    std::string want = slug_of_text(v->s);
    for (const BpTypeInfo& t : kBpTypes) if (want == t.slug) return t.kind;
    for (const BpTypeInfo& t : kBpTypes) if (want == slug_of_text(kind_name_of(t.kind))) return t.kind;
    if (want == "key_pressed") return BP_KEY;
    if (want == "for") return BP_FOR;
    if (want == "and" || want == "or" || want == "xor") return BP_LOGIC;
    if (want == "collision") return BP_COLLIDE;
    if (want == "entry") return BP_ENTRY;
    return 0;
}

const char* type_name_of(int t) {
    switch (t) {
    case BP_EXEC: return "exec";
    case BP_BOOL: return "bool";
    case BP_FLOAT: return "float";
    case BP_STRING: return "text";
    case BP_ENTITY: return "entity";
    default: return "?";
    }
}

/* Named choices stored in op. */
const char* const kCompareNames[] = { "equal", "not_equal", "greater", "less", "at_least", "at_most" };
const char* const kMathNames[] = { "add", "subtract", "multiply", "divide" };
const char* const kLogicNames[] = { "and", "or", "xor" };
const char* const kFn1Names[] = { "abs", "sqrt", "round", "floor", "ceil", "sin", "cos", "tan", "negate" };
const char* const kFn2Names[] = { "min", "max", "power", "modulo", "atan2" };
const char* const kMouseNames[] = { "left", "right", "middle" };
const char* const kKeptNames[] = { "saved_game", "settings" };
const char* const kDeviceNames[] = { "keyboard", "gamepad" };
const char* const kTypeNames[] = { "exec", "bool", "float", "text", "entity" };

struct OpChoice {
    const char* field;
    const char* const* names;
    int count;
};

OpChoice op_choice(int kind) {
    switch (kind) {
    case BP_IF:
    case BP_COMPARE: return { "compare", kCompareNames, 6 };
    case BP_MATH: return { "operation", kMathNames, 4 };
    case BP_LOGIC: return { "operation", kLogicNames, 3 };
    case BP_FUNC1: return { "operation", kFn1Names, 9 };
    case BP_FUNC2: return { "operation", kFn2Names, 5 };
    case BP_MOUSE: return { "button", kMouseNames, 3 };
    case BP_REROUTE: return { "carries", kTypeNames, 5 };
    case BP_REBIND: return { "device", kDeviceNames, 2 };
    default:
        if (bp_two_ways(kind)) return { "kept_in", kKeptNames, 2 };
        return { nullptr, nullptr, 0 };
    }
}

int choice_index(const OpChoice& c, const std::string& raw) {
    std::string s = slug_of_text(raw);
    static const char* sym[] = { "==", "!=", ">", "<", ">=", "<=" };
    for (int i = 0; i < c.count; ++i)
        if (s == c.names[i]) return i;
    if (c.names == kCompareNames)
        for (int i = 0; i < 6; ++i)
            if (raw == sym[i]) return i;
    if (c.names == kMathNames) {
        if (raw == "+") return 0;
        if (raw == "-") return 1;
        if (raw == "*") return 2;
        if (raw == "/") return 3;
    }
    if (c.names == kTypeNames && (s == "string" || s == "number")) return s == "string" ? BP_STRING : BP_FLOAT;
    if (c.names == kFn1Names && s == "square_root") return 1;
    return -1;
}

/* Pin label for JSON: unnamed exec pins are "exec", arguments use their names. */
std::string pin_label(const BpDoc& d, int node, int pin) {
    if (node < 0 || node >= (int)d.nodes.size()) return "";
    const BpNode& n = d.nodes[node];
    PinInfo p = pin_info(n, pin);
    if (!p.ok) return "";
    if (n.kind == BP_REROUTE) return pin == 0 ? "in" : "out";
    if (n.kind == BP_ENTRY && pin >= 1) return arg_name_of(d, n, pin - 1);
    if (n.kind == BP_CALL && pin >= 1 && pin <= clamp_argc(n.op)) return arg_name_of(d, n, pin - 1);
    if (n.kind == BP_CALLON && pin >= 2 && pin <= clamp_argc(n.op) + 1) return arg_name_of(d, n, pin - 2);
    std::string s = p.name;
    if (s.empty() && p.type == BP_EXEC) return "exec";
    return s;
}

/* Find a pin by name or number among inputs (dir 0) or outputs (dir 1). */
int pin_from_json(const BpDoc& d, int node, const JV* v, int dir) {
    if (node < 0 || node >= (int)d.nodes.size()) return -1;
    int count = pin_count_of(d.nodes[node]);
    if (!v || v->t == JV::NUL) {
        /* No pin given: the only exec pin that way. */
        int found = -1;
        for (int i = 0; i < count; ++i) {
            PinInfo p = pin_info(d.nodes[node], i);
            if (p.ok && p.dir == dir && p.type == BP_EXEC) {
                if (found >= 0) {
                    /* Two exec inputs (Do Once): the unnamed one is the main way in. */
                    if (dir == 0) {
                        PinInfo first = pin_info(d.nodes[node], found);
                        if (first.name.empty()) break;
                    }
                    return -1;
                }
                found = i;
            }
        }
        if (found < 0) {
            for (int i = 0; i < count; ++i) {
                PinInfo p = pin_info(d.nodes[node], i);
                if (p.ok && p.dir == dir) {
                    if (found >= 0) return -1;
                    found = i;
                }
            }
        }
        return found;
    }
    if (v->t == JV::NUM) {
        int i = (int)v->n;
        PinInfo p = pin_info(d.nodes[node], i);
        return (p.ok && p.dir == dir) ? i : -1;
    }
    if (v->t != JV::STR) return -1;
    std::string want = slug_of_text(v->s);
    for (int i = 0; i < count; ++i) {
        PinInfo p = pin_info(d.nodes[node], i);
        if (!p.ok || p.dir != dir) continue;
        if (slug_of_text(pin_label(d, node, i)) == want) return i;
    }
    if (want == "exec" || want == "in" || want == "then" || want == "out") {
        for (int i = 0; i < count; ++i) {
            PinInfo p = pin_info(d.nodes[node], i);
            if (p.ok && p.dir == dir && p.type == BP_EXEC) return i;
        }
    }
    return -1;
}

/* ---------- input defaults ---------- */

/* Where an older kind keeps an input's default:
   1 a, 2 b, 3 op, 4 whole text, 10+k text token k, 20 Set Value. -1 none. */
int old_default_slot(const BpNode& n, int pin) {
    switch (n.kind) {
    case BP_IF: return pin == 1 ? 1 : pin == 2 ? 2 : -1;
    case BP_VISIBLE: return pin == 1 ? 3 : -1;
    case BP_LOG: case BP_SFX: case BP_MUSIC: case BP_SETTEXT: case BP_SCENE: return pin == 1 ? 4 : -1;
    case BP_CALL:
        if (pin > clamp_argc(n.op)) return -1;
        return pin == 1 ? 1 : pin == 2 ? 2 : pin == 3 ? 10 : pin == 4 ? 11 : -1;
    case BP_OBJECT: return pin == 1 ? 1 : pin == 2 ? 2 : pin == 3 ? 10 : pin == 4 ? 11 : -1;
    case BP_MATH: return pin == 0 ? 1 : pin == 1 ? 2 : -1;
    case BP_SET: case BP_SPAWN: case BP_FORCE: case BP_IMPULSE: case BP_SIZE:
    case BP_FADE: case BP_VEL: case BP_SPAWN3:
        return pin == 1 ? 1 : pin == 2 ? 2 : -1;
    case BP_COLOR: return pin == 1 ? 1 : pin == 2 ? 2 : pin == 3 ? 3 : -1;
    case BP_TWEEN: return pin == 1 ? 1 : pin == 2 ? 2 : pin >= 3 && pin <= 5 ? 10 + pin - 3 : -1;
    case BP_YAW: case BP_PITCH: case BP_RETURN: return pin == 1 ? 1 : -1;
    case BP_VIEW: return pin == 2 ? 1 : pin == 3 ? 2 : pin == 4 ? 3 : -1;
    case BP_SETVAR: return pin == 1 ? 20 : -1;
    default: return -1;
    }
}

std::string text_token(const std::string& t, int k, const char* fallback) {
    std::istringstream in(t);
    std::string tok;
    for (int i = 0; i <= k; ++i) {
        if (!(in >> tok)) return fallback;
    }
    return tok;
}

std::string set_text_token(const std::string& t, int k, const std::string& v, const char* pad) {
    std::istringstream in(t);
    std::vector<std::string> toks;
    std::string tok;
    while (in >> tok) toks.push_back(tok);
    while ((int)toks.size() <= k) toks.push_back(pad);
    toks[k] = v;
    std::string out;
    for (size_t i = 0; i < toks.size(); ++i) {
        if (i) out += ' ';
        out += toks[i];
    }
    return out;
}

std::string short_float(float v) {
    char buf[48];
    std::snprintf(buf, sizeof buf, "%g", (double)v);
    return buf;
}

bool has_default(const BpNode& n, int pin) {
    if (bp_own_pins(n.kind)) {
        PinInfo p = pin_info(n, pin);
        return p.ok && p.dir == 0 && p.type != BP_EXEC && p.type != BP_ENTITY;
    }
    if (bp_line_defaults(n.kind)) return default_line_of(n, pin) >= 0;
    return old_default_slot(n, pin) >= 0;
}

std::string get_default(const BpDoc& d, const BpNode& n, int pin) {
    if (bp_own_pins(n.kind)) {
        std::vector<OwnPin> own = own_pins(n.text);
        if (pin < 0 || pin >= (int)own.size()) return "";
        return own[pin].def.empty() && own[pin].type != BP_STRING ? "0" : own[pin].def;
    }
    if (bp_line_defaults(n.kind)) {
        int line = default_line_of(n, pin);
        if (line < 0) return "";
        return text_line(n.text, line);
    }
    int slot = old_default_slot(n, pin);
    switch (slot) {
    case 1: return short_float(n.a);
    case 2: return short_float(n.b);
    case 3: return std::to_string(n.op);
    case 4: return n.text;
    case 20: {
        int vi = find_var_index(d, n.name);
        int ty = vi >= 0 ? d.vars[vi].type : clamp_vtype(n.op);
        if (ty == BP_BOOL) return n.a != 0.f ? "true" : "false";
        if (ty == BP_STRING) return n.text;
        return short_float(n.a);
    }
    default:
        if (slot >= 10 && slot < 20) {
            const char* pad = (n.kind == BP_TWEEN && slot == 12) ? "0.5" : "0";
            return text_token(n.text, slot - 10, pad);
        }
        return "";
    }
}

bool parse_bool_text(const std::string& s) {
    std::string t = trim_copy(s);
    return t == "1" || eq_i(t, "true") || eq_i(t, "yes") || eq_i(t, "on");
}

/* Stores an input default. Returns false when the pin keeps none. */
bool set_default(const BpDoc& d, BpNode& n, int pin, const std::string& raw) {
    if (bp_own_pins(n.kind)) {
        if (!has_default(n, pin)) return false;
        std::vector<OwnPin> own = own_pins(n.text);
        float f = 0.f;
        if (own[pin].type == BP_FLOAT && !parse_f(trim_copy(raw).c_str(), &f)) return false;
        own[pin].def = own[pin].type == BP_FLOAT ? short_float(f) : own[pin].type == BP_BOOL ? (parse_bool_text(raw) ? "1" : "0") : raw;
        n.text = own_text(own);
        return true;
    }
    if (bp_line_defaults(n.kind)) {
        int line = default_line_of(n, pin);
        if (line < 0) return false;
        PinInfo p = pin_info(n, pin);
        std::string v = raw;
        if (p.type == BP_FLOAT) {
            float f = 0.f;
            if (!parse_f(trim_copy(raw).c_str(), &f)) return false;
            v = short_float(f);
        } else if (p.type == BP_BOOL) {
            v = parse_bool_text(raw) ? "1" : "0";
        }
        n.text = set_text_line(n.text, line, v);
        return true;
    }
    int slot = old_default_slot(n, pin);
    if (slot < 0) return false;
    float f = 0.f;
    bool isnum = parse_f(trim_copy(raw).c_str(), &f);
    switch (slot) {
    case 1: if (!isnum) return false; n.a = f; return true;
    case 2: if (!isnum) return false; n.b = f; return true;
    case 3:
        if (n.kind == BP_VISIBLE) {
            n.op = (isnum ? f != 0.f : parse_bool_text(raw)) ? 1 : 0;
            return true;
        }
        if (!isnum) return false;
        n.op = (int)f;
        return true;
    case 4: n.text = raw; return true;
    case 20: {
        int vi = find_var_index(d, n.name);
        int ty = vi >= 0 ? d.vars[vi].type : clamp_vtype(n.op);
        if (ty == BP_BOOL) n.a = (isnum ? f != 0.f : parse_bool_text(raw)) ? 1.f : 0.f;
        else if (ty == BP_STRING) n.text = raw.size() > 200 ? raw.substr(0, 200) : raw;
        else {
            if (!isnum) return false;
            n.a = f;
        }
        n.b = 1.f;
        return true;
    }
    default:
        if (!isnum) return false;
        n.text = set_text_token(n.text, slot - 10, short_float(f), "0");
        return true;
    }
}

/* ---------- node and graph JSON ---------- */

std::string node_json(const BpDoc& d, int i, bool pins) {
    const BpNode& n = d.nodes[i];
    const BpTypeInfo* ti = type_info(n.kind);
    std::string o = "{\"id\":" + std::to_string(i);
    o += ",\"type\":" + jq(ti ? ti->slug : "unknown");
    o += ",\"kind\":" + std::to_string(n.kind);
    o += ",\"title\":" + jq(node_title_s(n));
    o += ",\"x\":" + std::to_string(n.x) + ",\"y\":" + std::to_string(n.y);
    o += ",\"op\":" + std::to_string(n.op);
    o += ",\"a\":" + jnum(n.a) + ",\"b\":" + jnum(n.b);
    o += ",\"text\":" + jq(n.text) + ",\"name\":" + jq(n.name);
    OpChoice c = op_choice(n.kind);
    if (c.field && n.op >= 0 && n.op < c.count) o += ",\"" + std::string(c.field) + "\":" + jq(c.names[n.op]);
    if (n.kind == BP_KEY || n.kind == BP_KEYEVENT || n.kind == BP_AXIS) o += ",\"key\":" + jq(key_label_s(n.op));
    if (n.kind == BP_AXIS) o += ",\"negative_key\":" + jq(key_label_s((int)n.a));
    if (n.kind == BP_CALL) o += ",\"function\":" + jq(n.name);
    if (n.kind == BP_GETVAR || n.kind == BP_SETVAR) o += ",\"variable\":" + jq(n.name);
    if (n.kind == BP_ONEVENT || n.kind == BP_SEND || n.kind == BP_SENDALL) o += ",\"event\":" + jq(n.name);
    if (n.kind == BP_USE) o += ",\"node\":" + jq(n.name);
    if (bp_is_action(n.kind)) {
        const size_t bar = n.name.find('|');
        o += ",\"action\":" + jq(bar == std::string::npos ? n.name : n.name.substr(bar + 1));
        if (n.kind == BP_ACTIONAXIS) o += ",\"negative_action\":" + jq(bar == std::string::npos ? "" : n.name.substr(0, bar));
    }
    if (n.kind == BP_CALLON) {
        size_t bar = n.name.find('|');
        if (bar != std::string::npos) o += ",\"blueprint\":" + jq(n.name.substr(0, bar)) + ",\"function\":" + jq(n.name.substr(bar + 1));
    }
    if (n.kind == BP_NODEIN || n.kind == BP_NODEOUT) {
        o += ",\"ports\":[";
        bool first = true;
        for (const OwnPin& p : own_pins(n.text)) {
            o += std::string(first ? "" : ",") + "{\"name\":" + jq(p.name) + ",\"type\":\"" + type_name_of(p.type) + "\",\"default\":" + jq(p.def) + "}";
            first = false;
        }
        o += "]";
    }
    if (n.kind == BP_TOTEXT) o += ",\"decimals\":" + std::to_string(n.op);
    if (n.kind == BP_EVERY) o += ",\"seconds\":" + jnum(n.a > 0.01f ? n.a : 1.f);
    int count = pin_count_of(n);
    std::string defs;
    for (int p = 0; p < count; ++p) {
        PinInfo pi = pin_info(n, p);
        if (!pi.ok || pi.dir != 0 || pi.type == BP_EXEC || !has_default(n, p)) continue;
        if (!defs.empty()) defs += ",";
        std::string v = get_default(d, n, p);
        float f = 0.f;
        bool numeric = pi.type == BP_FLOAT && parse_f(v.c_str(), &f);
        defs += jq(pin_label(d, i, p)) + ":";
        if (numeric) defs += jnum(f);
        else if (pi.type == BP_BOOL) defs += parse_bool_text(v) ? "true" : "false";
        else defs += jq(v);
    }
    if (!defs.empty()) o += ",\"defaults\":{" + defs + "}";
    if (pins) {
        o += ",\"pins\":[";
        for (int p = 0; p < count; ++p) {
            PinInfo pi = pin_info(n, p);
            if (p) o += ",";
            o += "{\"id\":" + std::to_string(p) + ",\"dir\":\"" + (pi.dir == 0 ? "in" : "out") + "\",\"type\":\""
               + type_name_of(pi.type) + "\",\"name\":" + jq(pin_label(d, i, p)) + "}";
        }
        o += "]";
    }
    return o + "}";
}

std::string links_json(const BpDoc& d) {
    std::string o = "[";
    for (size_t i = 0; i < d.links.size(); ++i) {
        const BpLink& L = d.links[i];
        if (i) o += ",";
        o += "{\"from\":" + std::to_string(L.from_node) + ",\"from_pin\":" + jq(pin_label(d, L.from_node, L.from_pin))
           + ",\"to\":" + std::to_string(L.to_node) + ",\"to_pin\":" + jq(pin_label(d, L.to_node, L.to_pin))
           + ",\"from_pin_id\":" + std::to_string(L.from_pin) + ",\"to_pin_id\":" + std::to_string(L.to_pin) + "}";
    }
    return o + "]";
}

/* The active graph of g_bp as {"nodes":[...],"links":[...]}. */
std::string active_graph_json(bool pins) {
    std::string o = "{\"nodes\":[";
    for (int i = 0; i < (int)g_bp.nodes.size(); ++i) {
        if (i) o += ",";
        o += node_json(g_bp, i, pins);
    }
    o += "],\"links\":" + links_json(g_bp) + "}";
    return o;
}

/* Applies the fields of a JSON node to node idx of g_bp (the active graph). */
void node_apply_json(int idx, const JV& j, std::vector<std::string>& warn) {
    BpNode& n = g_bp.nodes[idx];
    std::string label = "node " + std::to_string(idx);
    double num = 0.0;
    std::string s;
    if (jv_num(j.get("x"), num)) n.x = (int)num;
    if (jv_num(j.get("y"), num)) n.y = (int)num;
    if (n.kind != BP_ENTRY && n.kind != BP_CALL && n.kind != BP_GETVAR && n.kind != BP_SETVAR) {
        if (jv_num(j.get("op"), num)) engine_bp_node_set_op(idx, (int)num);
    }
    if (jv_num(j.get("a"), num)) g_bp.nodes[idx].a = (float)num;
    if (jv_num(j.get("b"), num)) g_bp.nodes[idx].b = (float)num;
    if (j.get("text") && jv_str(j.get("text"), s)) g_bp.nodes[idx].text = s;
    if (n.kind != BP_ENTRY && j.get("name") && jv_str(j.get("name"), s)) g_bp.nodes[idx].name = s;
    BpNode& m = g_bp.nodes[idx];
    if (m.kind == BP_COMMENT && jv_str(j.get("title"), s)) m.text = s;
    OpChoice c = op_choice(m.kind);
    if (c.field) {
        const JV* v = j.get(c.field);
        if (!v && m.kind != BP_MOUSE && m.kind != BP_REROUTE) v = c.field == std::string("compare") ? j.get("operation") : j.get("compare");
        if (v && v->t == JV::STR) {
            int k = choice_index(c, v->s);
            if (k < 0) warn.push_back(label + ": unknown " + c.field + " '" + v->s + "'");
            else engine_bp_node_set_op(idx, k);
        }
    }
    if ((m.kind == BP_KEY || m.kind == BP_KEYEVENT || m.kind == BP_AXIS) && jv_str(j.get("key"), s)) {
        int vk = parse_key(s.c_str());
        if (vk < 0) warn.push_back(label + ": unknown key '" + s + "'");
        else g_bp.nodes[idx].op = vk;
    }
    if (m.kind == BP_AXIS && jv_str(j.get("negative_key"), s)) {
        int vk = parse_key(s.c_str());
        if (vk < 0) warn.push_back(label + ": unknown key '" + s + "'");
        else g_bp.nodes[idx].a = (float)vk;
    }
    if (m.kind == BP_TOTEXT && jv_num(j.get("decimals"), num)) engine_bp_node_set_op(idx, (int)num);
    if (m.kind == BP_EVERY && jv_num(j.get("seconds"), num)) g_bp.nodes[idx].a = (float)num;
    if (m.kind == BP_MUSIC && j.get("loop")) g_bp.nodes[idx].op = (jv_num(j.get("loop"), num) && num != 0.0) ? 1 : 0;
    if (m.kind == BP_CALL) {
        std::string fname;
        if (jv_str(j.get("function"), fname) || jv_str(j.get("name"), fname)) {
            int fi = find_fn_index(g_bp, fname);
            if (fi < 0) {
                g_bp.nodes[idx].name = fname;
                warn.push_back(label + ": no function named '" + fname + "' yet");
            } else engine_bp_call_set_fn(idx, fi);
        }
    }
    if (m.kind == BP_GETVAR || m.kind == BP_SETVAR) {
        std::string vname;
        if (jv_str(j.get("variable"), vname) || jv_str(j.get("name"), vname)) {
            int vi = find_var_index(g_bp, vname);
            if (vi < 0) {
                g_bp.nodes[idx].name = vname;
                warn.push_back(label + ": no value named '" + vname + "' yet");
            } else {
                g_bp.nodes[idx].name = g_bp.vars[vi].name;
                g_bp.nodes[idx].op = g_bp.vars[vi].type;
                if (m.kind == BP_SETVAR) g_bp.nodes[idx].b = 1.f;
                prune_bad_links(g_bp.nodes, g_bp.links);
            }
        }
    }
    if ((m.kind == BP_ONEVENT || m.kind == BP_SEND || m.kind == BP_SENDALL) && jv_str(j.get("event"), s)) g_bp.nodes[idx].name = trim_copy(s);
    if (bp_is_action(m.kind)) {
        std::string pos = g_bp.nodes[idx].name, neg;
        const size_t bar = pos.find('|');
        if (bar != std::string::npos) { neg = pos.substr(0, bar); pos = pos.substr(bar + 1); }
        if (jv_str(j.get("action"), s)) pos = trim_copy(s);
        if (jv_str(j.get("negative_action"), s)) neg = trim_copy(s);
        g_bp.nodes[idx].name = m.kind == BP_ACTIONAXIS ? neg + "|" + pos : pos;
    }
    if (m.kind == BP_USE && (jv_str(j.get("node"), s) || jv_str(j.get("name"), s))) {
        std::vector<OwnPin> pins;
        g_bp.nodes[idx].name = s;
        if (own_node_pins(s, pins)) set_own_pins(g_bp.nodes, g_bp.links, idx, pins);
        else warn.push_back(label + ": there is no nodes/" + s + ".ebp");
    }
    if (m.kind == BP_CALLON) {
        std::string file, fname;
        size_t bar = m.name.find('|');
        if (bar != std::string::npos) { file = m.name.substr(0, bar); fname = m.name.substr(bar + 1); }
        bool given = jv_str(j.get("blueprint"), file);
        given = jv_str(j.get("function"), fname) || given;
        if (given) {
            for (char& c : file) if (c == '\\') c = '/';
            if (file.size() > 8 && eq_i(file.substr(0, 8), "scripts/")) file = file.substr(8);
            file = rel_with_ext(file, ".ebp");
            g_bp.nodes[idx].name = file + "|" + fname;
            if (!remote_fn(g_bp.nodes[idx])) warn.push_back(label + ": " + file + " has no function '" + fname + "' yet");
            sync_outside_nodes(g_bp.nodes, g_bp.links);
        }
    }
    const JV* ports = j.get("ports");
    if ((m.kind == BP_NODEIN || m.kind == BP_NODEOUT) && ports && ports->t == JV::ARR) {
        std::vector<OwnPin> old = own_pins(g_bp.nodes[idx].text), now;
        int top = 0;
        for (const OwnPin& p : old) top = std::max(top, p.id);
        for (const JV& pj : ports->a) {
            OwnPin p;
            std::string ty;
            jv_str(pj.get("name"), p.name);
            jv_str(pj.get("default"), p.def);
            jv_str(pj.get("type"), ty);
            for (int t = 0; t < 5; ++t) if (slug_of_text(ty) == kTypeNames[t]) p.type = t;
            if (slug_of_text(ty) == "object") p.type = BP_ENTITY;
            p.dir = m.kind == BP_NODEIN ? 0 : 1;
            for (const OwnPin& o : old) if (eq_i(o.name, p.name) && o.type == p.type) p.id = o.id;
            if (!p.id) p.id = ++top;
            now.push_back(p);
        }
        set_own_pins(g_bp.nodes, g_bp.links, idx, now);
    }
    const JV* defs = j.get("defaults");
    if (defs && defs->t == JV::OBJ) {
        for (const auto& kv : defs->o) {
            JV key;
            key.t = JV::STR;
            key.s = kv.first;
            int pin = pin_from_json(g_bp, idx, &key, 0);
            std::string v;
            if (pin < 0) {
                warn.push_back(label + ": no input named '" + kv.first + "'");
                continue;
            }
            if (!jv_str(&kv.second, v) || !set_default(g_bp, g_bp.nodes[idx], pin, v))
                warn.push_back(label + ": input '" + kv.first + "' keeps no typed value; wire it instead");
        }
    }
    touch();
}

/* ---------- undo history ---------- */

struct BpSnap {
    BpGraph event;
    std::vector<BpFn> fns;
    std::vector<BpVar> vars;
    bool start_each = false;
    std::string bytes;
};

std::vector<BpSnap> g_bpUndo;
std::vector<BpSnap> g_bpRedo;
BpSnap g_bpBase;
std::string g_bpHistPath;
bool g_bpHistValid = false;

void bytes_graph(std::ostream& o, const std::vector<BpNode>& nodes, const std::vector<BpLink>& links) {
    write_nodes(o, nodes);
    write_links(o, links);
}

/* Everything undo cares about, without pans, selection or the graph on show. */
std::string doc_bytes(const BpDoc& d) {
    std::ostringstream o(std::ios::binary);
    bool fnActive = d.edit_fn >= 0 && d.edit_fn < (int)d.fns.size();
    if (fnActive) bytes_graph(o, d.event.nodes, d.event.links);
    else bytes_graph(o, d.nodes, d.links);
    w_u32(o, (uint32_t)d.fns.size());
    for (int i = 0; i < (int)d.fns.size(); ++i) {
        const BpFn& f = d.fns[i];
        w_str(o, f.name);
        w_i32(o, f.argc);
        for (int a = 0; a < 4; ++a) w_str(o, f.argn[a]);
        if (fnActive && i == d.edit_fn) bytes_graph(o, d.nodes, d.links);
        else bytes_graph(o, f.g.nodes, f.g.links);
    }
    w_u32(o, (uint32_t)d.vars.size());
    for (const BpVar& v : d.vars) {
        w_str(o, v.name);
        w_i32(o, v.type);
        w_f32(o, v.num);
        w_str(o, v.text);
        w_u32(o, v.shown ? 1u : 0u);
    }
    w_u32(o, d.start_each ? 1u : 0u);
    return o.str();
}

BpSnap take_snap() {
    BpDoc c = g_bp;
    flush_active(c);
    BpSnap s;
    s.event = c.event;
    s.fns = c.fns;
    s.vars = c.vars;
    s.start_each = c.start_each;
    s.bytes = doc_bytes(g_bp);
    return s;
}

void restore_snap(const BpSnap& s) {
    int keep = g_bp.edit_fn;
    int px = g_bp.pan_x, py = g_bp.pan_y;
    g_bp.event = s.event;
    g_bp.fns = s.fns;
    g_bp.vars = s.vars;
    g_bp.start_each = s.start_each;
    g_bp.edit_fn = (keep >= 0 && keep < (int)g_bp.fns.size()) ? keep : -1;
    bool same_graph = g_bp.edit_fn == keep;
    reload_active(g_bp);
    if (same_graph) {
        g_bp.pan_x = px;
        g_bp.pan_y = py;
    }
    for (BpNode& n : g_bp.nodes) n.sel = false;
    g_bp.dirty = true;
}

void history_reset() {
    g_bpUndo.clear();
    g_bpRedo.clear();
    g_bpHistValid = g_bp.open;
    g_bpHistPath = g_bp.open ? g_bp.path : "";
    if (g_bp.open) g_bpBase = take_snap();
    else g_bpBase = BpSnap{};
}

/* ---------- problem checker ---------- */

struct BpIssue {
    int graph = -1;
    int node = -1;
    int level = 1; /* 1 warning, 2 error */
    std::string msg;
};

bool is_event_kind(int k) { return k == BP_KEYEVENT || k == BP_EVERY || k == BP_COLLIDE || k == BP_ARRIVED || k == BP_SENSEEV || k == BP_ONEVENT || k == BP_ACTIONEV || k == BP_ZONEEV || k == BP_JOINEV; }

bool has_exec_in(const BpNode& n) {
    PinInfo p = pin_info(n, 0);
    return p.ok && p.dir == 0 && p.type == BP_EXEC && n.kind != BP_REROUTE;
}

bool has_exec_any(const BpNode& n) {
    int c = pin_count_of(n);
    for (int i = 0; i < c; ++i) {
        PinInfo p = pin_info(n, i);
        if (p.ok && p.type == BP_EXEC) return true;
    }
    return false;
}

void check_graph(const BpDoc& full, const std::vector<BpNode>& nodes, const std::vector<BpLink>& links,
                 int gid, std::vector<BpIssue>& out) {
    BpDoc view;
    view.nodes = nodes;
    view.links = links;
    view.fns = full.fns;
    view.vars = full.vars;
    int N = (int)nodes.size();
    bool own = path_is_own_node(full.path);
    auto add = [&](int node, int level, const std::string& msg) {
        BpIssue is;
        is.graph = gid;
        is.node = node;
        is.level = level;
        is.msg = msg;
        out.push_back(is);
    };
    auto in_linked = [&](int node, int pin) {
        for (const BpLink& L : links)
            if (L.to_node == node && L.to_pin == pin) return true;
        return false;
    };
    auto any_out = [&](int node) {
        for (const BpLink& L : links)
            if (L.from_node == node) return true;
        return false;
    };
    for (int i = 0; i < N; ++i) {
        const BpNode& n = nodes[i];
        if (gid >= 0 && (is_event_kind(n.kind) || n.kind == BP_DELAY))
            add(i, 2, std::string(kind_name_of(n.kind)) + " does not work inside a function. Put it in the main graph");
        if (n.kind == BP_CALL && find_fn_index(full, n.name) < 0)
            add(i, 2, n.name.empty() ? "Pick a function to call" : "There is no function named '" + n.name + "'");
        if ((n.kind == BP_GETVAR || n.kind == BP_SETVAR) && find_var_index(full, n.name) < 0)
            add(i, 2, n.name.empty() ? "Pick a value" : "There is no value named '" + n.name + "'");
        if ((n.kind == BP_ONEVENT || n.kind == BP_SEND || n.kind == BP_SENDALL) && trim_copy(n.name).empty())
            add(i, 2, "Give the event a name");
        if (bp_is_action(n.kind)) {
            const size_t bar = n.name.find('|');
            const std::string a[2] = { n.name.substr(0, bar), bar == std::string::npos ? "" : n.name.substr(bar + 1) };
            for (int k = 0; k < (n.kind == BP_ACTIONAXIS ? 2 : 1); ++k) {
                if (trim_copy(a[k]).empty()) add(i, 2, "Pick an action");
                else if (!action_known(a[k])) add(i, 1, "There is no action named '" + a[k] + "' in Project Settings, Controls");
            }
        }
        if (n.kind == BP_CALLON) {
            size_t bar = n.name.find('|');
            if (bar == std::string::npos) add(i, 2, "Pick a blueprint and one of its functions");
            else if (!remote_fn(n)) add(i, 2, stem_of(n.name.substr(0, bar)) + " has no function named '" + n.name.substr(bar + 1) + "'");
        }
        if (n.kind == BP_USE) {
            std::vector<OwnPin> pins;
            if (own && eq_i(n.name, stem_of(full.path))) add(i, 2, "A node cannot be used inside itself");
            else if (!own_node_pins(n.name, pins)) add(i, 2, "The node '" + n.name + "' is not in this project any more");
        }
        if (n.kind == BP_OBJECT && n.op <= 0 && (n.name.empty() || n.name == "(unnamed)"))
            add(i, 1, "No scene object picked");
        if (n.kind == BP_OBJECT && n.op > 0 && engine_entity_find_by_id(n.op) < 0 && n.name.empty())
            add(i, 1, "Its object is not in the open scene");
        if (has_exec_in(n) && !in_linked(i, 0) && (own || !runs_on_its_own(n.kind)) && n.kind != BP_NODEOUT
            && !(n.kind == BP_ONCE && in_linked(i, 1)))
            add(i, 1, "Never runs: nothing is wired into it");
        if (n.kind == BP_REROUTE && !in_linked(i, 0)) add(i, 1, "Nothing goes into this wire bend");
        if (is_event_kind(n.kind) && gid < 0 && !any_out(i)) add(i, 1, "Nothing is connected to this event");
        if (n.kind == BP_FIND && !in_linked(i, 0) && trim_copy(n.text).empty()) add(i, 1, "Needs a name to look for");
        if (n.kind == BP_RETURN && gid < 0) add(i, 2, "Return only works inside a function");
        if (n.kind != BP_COMMENT && n.kind != BP_REROUTE && n.kind != BP_NODEIN && n.kind != BP_NODEOUT && !has_exec_any(n) && pin_count_of(n) > 0 && !any_out(i))
            add(i, 1, "Its result is not used");
    }
    /* Loops: exec wires that come back round never end; data wires that do have no value. */
    for (int pass = 0; pass < 2; ++pass) {
        bool exec = pass == 0;
        std::vector<std::vector<int>> next(N);
        for (const BpLink& L : links) {
            if (L.from_node < 0 || L.from_node >= N || L.to_node < 0 || L.to_node >= N) continue;
            PinInfo p = pin_info(nodes[L.from_node], L.from_pin);
            if (!p.ok) continue;
            if (nodes[L.from_node].kind == BP_REROUTE || nodes[L.to_node].kind == BP_REROUTE) {
                if ((p.type == BP_EXEC) != exec) continue;
            } else if ((p.type == BP_EXEC) != exec) continue;
            /* Data flows from the output node into the reader; walk reader -> source for data. */
            if (exec) next[L.from_node].push_back(L.to_node);
            else next[L.to_node].push_back(L.from_node);
        }
        std::vector<int> color(N, 0);
        std::vector<char> flagged(N, 0);
        for (int s = 0; s < N; ++s) {
            if (color[s]) continue;
            std::vector<std::pair<int, size_t>> st;
            st.push_back({ s, 0 });
            color[s] = 1;
            while (!st.empty()) {
                int v = st.back().first;
                size_t& k = st.back().second;
                if (k < next[v].size()) {
                    int w = next[v][k++];
                    if (color[w] == 1) {
                        if (!flagged[w]) {
                            flagged[w] = 1;
                            add(w, 2, exec ? "The wires loop back to here, so this would never finish"
                                           : "Wires loop back here, so the value can't be worked out");
                        }
                    } else if (color[w] == 0) {
                        color[w] = 1;
                        st.push_back({ w, 0 });
                    }
                } else {
                    color[v] = 2;
                    st.pop_back();
                }
            }
        }
    }
}

std::vector<BpIssue> check_doc(const BpDoc& src) {
    BpDoc d = src;
    flush_active(d);
    std::vector<BpIssue> out;
    check_graph(d, d.event.nodes, d.event.links, -1, out);
    for (int i = 0; i < (int)d.fns.size(); ++i) check_graph(d, d.fns[i].g.nodes, d.fns[i].g.links, i, out);
    return out;
}

/* Problems of the graph on show in the editor, refreshed on commit. */
std::vector<BpIssue> g_bpIssues;
std::string g_bpIssuesKey;

void refresh_issues(const std::string& bytes) {
    std::string key = g_bp.path + "|" + std::to_string(g_bp.edit_fn) + "|" + bytes;
    if (key == g_bpIssuesKey) return;
    g_bpIssuesKey = key;
    g_bpIssues.clear();
    if (!g_bp.open) return;
    BpDoc d = g_bp;
    flush_active(d);
    check_graph(d, g_bp.nodes, g_bp.links, g_bp.edit_fn, g_bpIssues);
}

/* ---------- clipboard ---------- */

std::string g_bpClip;

bool kind_pasteable(int k) { return !kind_stays(k); }

std::string selection_json() {
    std::vector<int> pick;
    for (int i = 0; i < (int)g_bp.nodes.size(); ++i)
        if (g_bp.nodes[i].sel && kind_pasteable(g_bp.nodes[i].kind)) pick.push_back(i);
    if (pick.empty()) return "";
    int minx = 1 << 30, miny = 1 << 30;
    for (int i : pick) {
        minx = std::min(minx, g_bp.nodes[i].x);
        miny = std::min(miny, g_bp.nodes[i].y);
    }
    std::vector<int> remap(g_bp.nodes.size(), -1);
    std::string o = "{\"eyescire_blueprint_clip\":1,\"nodes\":[";
    for (size_t k = 0; k < pick.size(); ++k) {
        const BpNode& n = g_bp.nodes[pick[k]];
        remap[pick[k]] = (int)k;
        if (k) o += ",";
        o += "{\"kind\":" + std::to_string(n.kind) + ",\"x\":" + std::to_string(n.x - minx)
           + ",\"y\":" + std::to_string(n.y - miny) + ",\"op\":" + std::to_string(n.op)
           + ",\"a\":" + jnum(n.a) + ",\"b\":" + jnum(n.b) + ",\"text\":" + jq(n.text)
           + ",\"name\":" + jq(n.name) + "}";
    }
    o += "],\"links\":[";
    bool first = true;
    for (const BpLink& L : g_bp.links) {
        int a = L.from_node < (int)remap.size() ? remap[L.from_node] : -1;
        int b = L.to_node < (int)remap.size() ? remap[L.to_node] : -1;
        if (a < 0 || b < 0) continue;
        if (!first) o += ",";
        first = false;
        o += "[" + std::to_string(a) + "," + std::to_string(L.from_pin) + "," + std::to_string(b) + ","
           + std::to_string(L.to_pin) + "]";
    }
    return o + "]}";
}

/* Pastes clip JSON with its top-left at (x, y). The pasted nodes end up selected. */
int paste_json(const std::string& text, int x, int y) {
    JV root;
    if (!json_parse(text, root) || root.t != JV::OBJ) return 0;
    const JV* nodes = root.get("nodes");
    if (!nodes || nodes->t != JV::ARR) return 0;
    for (BpNode& n : g_bp.nodes) n.sel = false;
    std::vector<int> made(nodes->a.size(), -1);
    int count = 0;
    for (size_t k = 0; k < nodes->a.size(); ++k) {
        const JV& j = nodes->a[k];
        double num = 0.0;
        int kind = jv_num(j.get("kind"), num) ? (int)num : 0;
        if (!kind_pasteable(kind)) continue;
        double nx = 0, ny = 0;
        jv_num(j.get("x"), nx);
        jv_num(j.get("y"), ny);
        int idx = engine_bp_add_node(kind, x + (int)nx, y + (int)ny);
        if (idx < 0) continue;
        BpNode& n = g_bp.nodes[idx];
        if (jv_num(j.get("op"), num)) n.op = (int)num;
        if (jv_num(j.get("a"), num)) n.a = (float)num;
        if (jv_num(j.get("b"), num)) n.b = (float)num;
        std::string s;
        if (jv_str(j.get("text"), s)) n.text = s;
        if (jv_str(j.get("name"), s)) n.name = s;
        if (n.kind == BP_CALL) {
            int fi = find_fn_index(g_bp, n.name);
            n.op = fi >= 0 ? g_bp.fns[fi].argc : clamp_argc(n.op);
        }
        if (n.kind == BP_GETVAR || n.kind == BP_SETVAR) {
            int vi = find_var_index(g_bp, n.name);
            if (vi >= 0) n.op = g_bp.vars[vi].type;
        }
        n.sel = true;
        made[k] = idx;
        ++count;
    }
    const JV* links = root.get("links");
    if (links && links->t == JV::ARR) {
        for (const JV& L : links->a) {
            if (L.t != JV::ARR || L.a.size() < 4) continue;
            int a = (int)L.a[0].n, ap = (int)L.a[1].n, b = (int)L.a[2].n, bp = (int)L.a[3].n;
            if (a < 0 || b < 0 || a >= (int)made.size() || b >= (int)made.size()) continue;
            if (made[a] < 0 || made[b] < 0) continue;
            engine_bp_add_link(made[a], ap, made[b], bp);
        }
    }
    if (count) touch();
    return count;
}

/* ---------- MCP helpers ---------- */

/* "player", "player.ebp", "scripts/ai/player.ebp" -> rel "ai/player.ebp" under scripts/. */
bool bp_resolve(const std::string& in, std::string& rel, std::string& full, std::string& err) {
    if (!g.projLoaded) {
        err = "no project is open";
        return false;
    }
    std::string s = trim_copy(in);
    for (char& c : s) if (c == '\\') c = '/';
    if (s.empty()) {
        err = "missing path (a blueprint name such as \"player\" or \"scripts/player.ebp\")";
        return false;
    }
    std::string root = g.projRoot;
    for (char& c : root) if (c == '\\') c = '/';
    if (s.size() > root.size() && eq_i(s.substr(0, root.size()), root)) {
        s = s.substr(root.size());
        while (!s.empty() && s.front() == '/') s.erase(s.begin());
    }
    if (s.size() > 6 && eq_i(s.substr(0, 6), "nodes/")) {
        std::string name = clean_fn_name(rel_with_ext(s.substr(6), ""));
        if (name.empty()) {
            err = "bad node name";
            return false;
        }
        rel = "nodes/" + name + ".ebp";
        full = own_node_path(name);
        return true;
    }
    if (s.size() > 8 && eq_i(s.substr(0, 8), "scripts/")) s = s.substr(8);
    if (ends_with_i(s, ".nxa")) s = s.substr(0, s.size() - 4);
    if (!ends_with_i(s, ".ebp")) s += ".ebp";
    if (s.find("..") != std::string::npos) {
        err = "path must stay inside the project's scripts folder";
        return false;
    }
    rel = s;
    full = proj_join(proj_join(g.projRoot, "scripts"), s);
    return true;
}

/* A blueprint's path in the project, for answers. */
std::string bp_shown_path(const std::string& rel, const std::string& full) { return path_is_own_node(full) ? rel : "scripts/" + rel; }

/* Puts the target blueprint in g_bp for the length of one MCP call. */
struct BpScope {
    bool live = false;
    bool active = false;
    int keep_fn = -1;
    BpDoc saved;
    std::string rel, full, err;

    bool open(const std::string& path) {
        if (!bp_resolve(path, rel, full, err)) return false;
        std::error_code ec;
        if (g_bp.open && same_path(g_bp.path, full)) {
            live = true;
            keep_fn = g_bp.edit_fn;
            flush_active(g_bp);
            active = true;
            return true;
        }
        if (!fs::exists(full, ec)) {
            err = "no blueprint at " + bp_shown_path(rel, full) + " (use bp_create first)";
            return false;
        }
        BpDoc tmp;
        if (!load_into(tmp, full)) {
            err = "could not read scripts/" + rel;
            return false;
        }
        saved = std::move(g_bp);
        g_bp = std::move(tmp);
        active = true;
        return true;
    }
    /* Shows a graph: "" or "event" for the event graph, else a function name. */
    bool graph(const std::string& name) {
        if (name.empty() || eq_i(name, "event") || eq_i(name, "events")) {
            show_edit(g_bp, -1);
            return true;
        }
        int fi = find_fn_index(g_bp, name);
        if (fi < 0) {
            err = "no function named '" + name + "' (use bp_set_function to make one)";
            return false;
        }
        show_edit(g_bp, fi);
        return true;
    }
    int gid() const { return g_bp.edit_fn; }
    void finish(bool changed) {
        if (!active) return;
        if (changed) {
            g_bp.dirty = true;
            if (!save_doc(g_bp)) engine_log("[blueprint] MCP edit could not save the blueprint");
        }
        if (live) {
            int want = (keep_fn >= 0 && keep_fn < (int)g_bp.fns.size()) ? keep_fn : -1;
            show_edit(g_bp, want);
            if (changed) engine_bp_commit();
        } else {
            g_bp = std::move(saved);
        }
        active = false;
    }
    ~BpScope() { finish(false); }
};

std::string issues_json(const std::vector<BpIssue>& issues, const BpDoc& d) {
    std::string o = "[";
    for (size_t i = 0; i < issues.size(); ++i) {
        const BpIssue& is = issues[i];
        if (i) o += ",";
        std::string gname = is.graph < 0 ? "event" : (is.graph < (int)d.fns.size() ? d.fns[is.graph].name : "?");
        o += "{\"graph\":" + jq(gname) + ",\"node\":" + std::to_string(is.node) + ",\"level\":\""
           + (is.level >= 2 ? "error" : "warning") + "\",\"message\":" + jq(is.msg) + "}";
    }
    return o + "]";
}

std::string doc_json(bool pins) {
    std::string o = "\"event\":";
    show_edit(g_bp, -1);
    o += active_graph_json(pins);
    o += ",\"functions\":[";
    for (int i = 0; i < (int)g_bp.fns.size(); ++i) {
        show_edit(g_bp, i);
        const BpFn& f = g_bp.fns[i];
        if (i) o += ",";
        o += "{\"name\":" + jq(f.name) + ",\"args\":[";
        for (int a = 0; a < f.argc; ++a) {
            if (a) o += ",";
            o += jq(f.argn[a].empty() ? kArgFallback[a] : f.argn[a]);
        }
        o += "]," + active_graph_json(pins).substr(1);
    }
    show_edit(g_bp, -1);
    o += "],\"variables\":[";
    for (int i = 0; i < (int)g_bp.vars.size(); ++i) {
        const BpVar& v = g_bp.vars[i];
        if (i) o += ",";
        o += "{\"name\":" + jq(v.name) + ",\"type\":\"" + type_name_of(v.type) + "\",\"value\":";
        if (v.type == BP_BOOL) o += v.num != 0.f ? "true" : "false";
        else if (v.type == BP_STRING) o += jq(v.text);
        else o += jnum(v.num);
        o += std::string(",\"inspector\":") + (v.shown ? "true" : "false") + "}";
    }
    return o + "],\"start_runs\":\"" + (g_bp.start_each ? "each_object" : "once") + "\"";
}

int vtype_from_text(const std::string& s) {
    std::string t = slug_of_text(s);
    if (t == "bool" || t == "boolean") return BP_BOOL;
    if (t == "text" || t == "string" || t == "str") return BP_STRING;
    if (t == "float" || t == "number" || t == "num" || t == "int") return BP_FLOAT;
    return -1;
}

/* Creates or updates a value. */
bool set_variable(const JV& req, std::string& err) {
    std::string name, s;
    if (!jv_str(req.get("name"), name) || trim_copy(name).empty()) {
        err = "missing name";
        return false;
    }
    int vi = find_var_index(g_bp, name);
    if (vi < 0) {
        int t = BP_FLOAT;
        if (jv_str(req.get("type"), s)) {
            t = vtype_from_text(s);
            if (t < 0) {
                err = "type must be float, bool or text";
                return false;
            }
        }
        vi = engine_bp_add_var(t);
        if (vi < 0) {
            err = "a blueprint holds at most 32 values";
            return false;
        }
        engine_bp_var_set_name(vi, name.c_str());
    } else if (jv_str(req.get("type"), s)) {
        int t = vtype_from_text(s);
        if (t < 0) {
            err = "type must be float, bool or text";
            return false;
        }
        engine_bp_var_set_type(vi, t);
    }
    std::string rename;
    if (jv_str(req.get("rename"), rename) && !trim_copy(rename).empty()) engine_bp_var_set_name(vi, rename.c_str());
    const JV* v = req.get("value");
    if (v) {
        int t = g_bp.vars[vi].type;
        double num = 0.0;
        if (t == BP_BOOL) engine_bp_var_set_bool(vi, (jv_num(v, num) && num != 0.0) || (v->t == JV::STR && parse_bool_text(v->s)));
        else if (t == BP_STRING) {
            jv_str(v, s);
            engine_bp_var_set_text(vi, s.c_str());
        } else if (jv_num(v, num)) {
            std::string t2 = jnum(num);
            engine_bp_var_set_num(vi, t2.c_str());
        } else {
            err = "value must be a number";
            return false;
        }
    }
    double show = 0.0;
    if (jv_num(req.get("inspector"), show)) engine_bp_var_set_shown(vi, show != 0.0);
    return true;
}

/* Creates or updates a function: name, optional args ([names]) and rename. */
bool set_function(const JV& req, std::string& err) {
    std::string name;
    if (!jv_str(req.get("name"), name) || trim_copy(name).empty()) {
        err = "missing name";
        return false;
    }
    int fi = find_fn_index(g_bp, name);
    if (fi < 0) {
        fi = engine_bp_add_fn();
        if (fi < 0) {
            err = "a blueprint holds at most 32 functions";
            return false;
        }
        show_edit(g_bp, fi);
        engine_bp_fn_set_name(name.c_str());
    } else show_edit(g_bp, fi);
    const JV* args = req.get("args");
    if (args && args->t == JV::ARR) {
        int n = (int)std::min<size_t>(args->a.size(), 4);
        engine_bp_fn_set_argc(n);
        for (int a = 0; a < n; ++a) {
            std::string s;
            if (jv_str(&args->a[a], s)) engine_bp_fn_set_arg(a, s.c_str());
        }
    }
    std::string rename;
    if (jv_str(req.get("rename"), rename) && !trim_copy(rename).empty()) engine_bp_fn_set_name(rename.c_str());
    return true;
}

/* Adds a JSON node to the active graph; returns its index or -1. */
int add_json_node(const JV& j, std::vector<std::string>& warn, std::string& err, bool place) {
    int kind = kind_from_json(j.get("type"));
    if (!kind) kind = kind_from_json(j.get("kind"));
    if (!kind) {
        std::string t;
        jv_str(j.get("type"), t);
        err = "unknown node type '" + t + "' (see bp_node_types)";
        return -1;
    }
    if (kind == BP_ENTRY) {
        int e = find_kind(g_bp, BP_ENTRY);
        if (e < 0) {
            err = "function_entry only exists in a function graph";
            return -1;
        }
        double num = 0;
        if (jv_num(j.get("x"), num)) g_bp.nodes[e].x = (int)num;
        if (jv_num(j.get("y"), num)) g_bp.nodes[e].y = (int)num;
        return e;
    }
    if (kind == BP_NODEIN || kind == BP_NODEOUT) {
        int e = find_kind(g_bp, kind);
        if (e < 0) err = "inputs and outputs only exist in a node of your own (path nodes/<name>)";
        else node_apply_json(e, j, warn);
        return e;
    }
    if ((kind == BP_INIT || kind == BP_UPDATE) && g_bp.edit_fn < 0) {
        int e = find_kind(g_bp, kind);
        if (e >= 0) {
            double num = 0;
            if (jv_num(j.get("x"), num)) g_bp.nodes[e].x = (int)num;
            if (jv_num(j.get("y"), num)) g_bp.nodes[e].y = (int)num;
            return e;
        }
    }
    double x = 0, y = 0;
    bool hasx = jv_num(j.get("x"), x);
    bool hasy = jv_num(j.get("y"), y);
    if (!hasx || !hasy) {
        if (place) {
            int maxx = 40, top = 40;
            for (const BpNode& n : g_bp.nodes) maxx = std::max(maxx, n.x + 260);
            if (!hasx) x = maxx;
            if (!hasy) y = top;
        }
    }
    int idx = engine_bp_add_node(kind, (int)x, (int)y);
    if (idx < 0) {
        if (path_is_own_node(g_bp.path) && !kind_fits_own_node(kind)) err = std::string(kind_name_of(kind)) + " belongs to one blueprint, so it can't go in a node of your own";
        else if (kind == BP_RETURN) err = "return only works inside a function graph";
        else if (kind == BP_INIT || kind == BP_UPDATE) err = std::string(kind_name_of(kind)) + " only goes in the event graph, once";
        else if (g_bp.nodes.size() >= 512) err = "a graph holds at most 512 nodes";
        else err = "could not add that node";
        return -1;
    }
    node_apply_json(idx, j, warn);
    return idx;
}

bool connect_json(const JV& j, const std::vector<int>* ids, std::string& err) {
    double a = -1, b = -1;
    auto map_id = [&](const JV* v, double& out) {
        if (!v) return false;
        if (ids && v->t == JV::STR) return false;
        if (!jv_num(v, out)) return false;
        if (ids) {
            int k = (int)out;
            if (k < 0 || k >= (int)ids->size() || (*ids)[k] < 0) return false;
            out = (*ids)[k];
        }
        return true;
    };
    if (!map_id(j.get("from"), a) || !map_id(j.get("to"), b)) {
        err = "link needs 'from' and 'to' node ids";
        return false;
    }
    int fn = (int)a, tn = (int)b;
    if (fn < 0 || tn < 0 || fn >= (int)g_bp.nodes.size() || tn >= (int)g_bp.nodes.size()) {
        err = "no node with that id";
        return false;
    }
    int fp = pin_from_json(g_bp, fn, j.get("from_pin"), 1);
    int tp = pin_from_json(g_bp, tn, j.get("to_pin"), 0);
    std::string fps = "(none given)", tps = "(none given)";
    jv_str(j.get("from_pin"), fps);
    jv_str(j.get("to_pin"), tps);
    if (fp < 0) {
        err = "node " + std::to_string(fn) + " (" + node_title_s(g_bp.nodes[fn]) + ") has no output '" + fps + "'";
        return false;
    }
    if (tp < 0) {
        err = "node " + std::to_string(tn) + " (" + node_title_s(g_bp.nodes[tn]) + ") has no input '" + tps + "'";
        return false;
    }
    if (!engine_bp_add_link(fn, fp, tn, tp)) {
        PinInfo p1 = pin_info(g_bp.nodes[fn], fp), p2 = pin_info(g_bp.nodes[tn], tp);
        err = std::string("can't wire ") + type_name_of(p1.type) + " '" + pin_label(g_bp, fn, fp) + "' to "
            + type_name_of(p2.type) + " '" + pin_label(g_bp, tn, tp) + "'";
        return false;
    }
    return true;
}

/* Places nodes that came without x/y in columns by how far down the wires they sit. */
void auto_layout(const std::vector<int>& unplaced) {
    if (unplaced.empty()) return;
    int N = (int)g_bp.nodes.size();
    std::vector<int> depth(N, 0);
    for (int it = 0; it < N; ++it) {
        bool moved = false;
        for (const BpLink& L : g_bp.links) {
            if (L.from_node >= N || L.to_node >= N) continue;
            PinInfo p = pin_info(g_bp.nodes[L.from_node], L.from_pin);
            int want = depth[L.from_node] + 1;
            if (!p.ok) continue;
            if (p.type != BP_EXEC) {
                /* Data feeds sit one column left of their reader. */
                int w2 = depth[L.to_node] - 1;
                if (w2 < 0) {
                    depth[L.to_node] += 1;
                    moved = true;
                    continue;
                }
                if (depth[L.from_node] != w2 && std::find(unplaced.begin(), unplaced.end(), L.from_node) != unplaced.end()) {
                    depth[L.from_node] = w2;
                    moved = true;
                }
                continue;
            }
            if (depth[L.to_node] < want && want < 64) {
                depth[L.to_node] = want;
                moved = true;
            }
        }
        if (!moved) break;
    }
    std::unordered_map<int, int> colY;
    for (int i = 0; i < N; ++i) {
        if (std::find(unplaced.begin(), unplaced.end(), i) != unplaced.end()) continue;
        int& cy = colY[depth[i]];
        cy = std::max(cy, g_bp.nodes[i].y + 200);
    }
    for (int i : unplaced) {
        int d = depth[i];
        int& cy = colY[d];
        if (cy < 40) cy = 40;
        g_bp.nodes[i].x = 40 + d * 280;
        g_bp.nodes[i].y = cy;
        int pins = pin_count_of(g_bp.nodes[i]);
        cy += 70 + pins * 14;
    }
}

#include "blueprint_tidy.inl"

/* "start > move", "axis.axis > move.x": the short way to write a wire. */
JV link_from_text(const std::string& s) {
    JV out;
    out.t = JV::OBJ;
    size_t gt = s.find('>');
    if (gt == std::string::npos) return out;
    auto end = [&](std::string t, const char* node, const char* pin) {
        t = trim_copy(t);
        size_t dot = t.find('.');
        std::string id = t.substr(0, dot);
        auto word = [](const std::string& w) {
            JV v;
            bool digits = !w.empty() && w.find_first_not_of("0123456789") == std::string::npos;
            v.t = digits ? JV::NUM : JV::STR;
            v.s = w;
            v.n = digits ? atoi(w.c_str()) : 0;
            return v;
        };
        out.o.emplace_back(node, word(id));
        if (dot != std::string::npos) out.o.emplace_back(pin, word(t.substr(dot + 1)));
    };
    end(s.substr(0, gt), "from", "from_pin");
    end(s.substr(gt + 1), "to", "to_pin");
    return out;
}

/* Replaces one graph (event or function) with JSON {nodes, links}. */
bool load_graph_json(const JV& gj, std::vector<std::string>& warn, std::string& err, const std::string& gname) {
    const JV* nodes = gj.get("nodes");
    const JV* links = gj.get("links");
    /* Clear the graph, keeping Init/Update/Entry (they are reused by id). */
    for (int i = (int)g_bp.nodes.size() - 1; i >= 0; --i) {
        int k = g_bp.nodes[i].kind;
        if (kind_stays(k)) continue;
        erase_node_at(g_bp.nodes, g_bp.links, i);
    }
    g_bp.links.clear();
    int placed = 0;
    TidyNotes notes;
    std::vector<std::pair<int, const JV*>> around;
    std::vector<int> ids;
    std::vector<int> unplaced;
    std::unordered_map<std::string, int> named_ids;
    bool init_given = false, update_given = false;
    if (nodes && nodes->t == JV::ARR) {
        for (size_t k = 0; k < nodes->a.size(); ++k) {
            const JV& j = nodes->a[k];
            int kind = kind_from_json(j.get("type"));
            if (!kind) kind = kind_from_json(j.get("kind"));
            if (kind == BP_INIT) init_given = true;
            if (kind == BP_UPDATE) update_given = true;
            std::string e2;
            int before = (int)g_bp.nodes.size();
            int idx = add_json_node(j, warn, e2, false);
            if (idx < 0) {
                err = gname + " node " + std::to_string(k) + ": " + e2;
                return false;
            }
            bool fresh = idx >= before;
            if (g_bp.nodes[idx].kind == BP_COMMENT && !(j.get("x") && j.get("y"))) around.push_back({ idx, j.get("around") });
            else if (fresh && !(j.get("x") && j.get("y"))) unplaced.push_back(idx);
            else if (fresh) ++placed;
            const JV* idv = j.get("id");
            int key = (int)k;
            if (idv && idv->t == JV::NUM) key = (int)idv->n;
            if (idv && idv->t == JV::STR) named_ids[idv->s] = idx;
            if (key >= 0 && key < 100000) {
                if ((int)ids.size() <= key) ids.resize(key + 1, -1);
                ids[key] = idx;
            }
        }
    }
    (void)init_given;
    (void)update_given;
    if (links && links->t == JV::ARR) {
        /* Link ends name nodes by the ids given in this JSON (numbers or strings). */
        auto resolve = [&](const JV& v) -> int {
            if (v.t == JV::NUM) {
                int k = (int)v.n;
                return (k >= 0 && k < (int)ids.size()) ? ids[k] : -1;
            }
            if (v.t == JV::STR) {
                auto it = named_ids.find(v.s);
                return it == named_ids.end() ? -1 : it->second;
            }
            return -1;
        };
        for (size_t k = 0; k < links->a.size(); ++k) {
            JV L = links->a[k];
            if (L.t == JV::STR) L = link_from_text(L.s);
            std::string e2;
            bool bad = false;
            for (auto& kv : L.o) {
                if (kv.first != "from" && kv.first != "to") continue;
                int real = resolve(kv.second);
                if (real < 0) bad = true;
                kv.second.t = JV::NUM;
                kv.second.n = real;
            }
            if (bad) {
                warn.push_back(gname + " link " + std::to_string(k) + ": 'from' or 'to' names no node in this graph");
                continue;
            }
            if (!connect_json(L, nullptr, e2)) warn.push_back(gname + " link " + std::to_string(k) + ": " + e2);
        }
    }
    for (auto& c : around) {
        std::vector<int> in;
        if (c.second && c.second->t == JV::ARR)
            for (const JV& v : c.second->a) {
                int k = v.t == JV::NUM ? (int)v.n : -1;
                auto it = v.t == JV::STR ? named_ids.find(v.s) : named_ids.end();
                int real = it != named_ids.end() ? it->second : k >= 0 && k < (int)ids.size() ? ids[k] : -1;
                if (real >= 0) in.push_back(real);
            }
        notes.push_back({ c.first, in });
    }
    if (!placed && !(unplaced.empty() && notes.empty())) tidy_graph(false, notes);
    else {
        auto_layout(unplaced);
        for (auto& note : notes) fit_note(note);
    }
    touch();
    return true;
}

} // namespace

/* ---------- editor calls ---------- */

extern "C" int engine_bp_commit() {
    if (!g_bp.open) {
        if (g_bpHistValid) history_reset();
        return 0;
    }
    if (!g_bpHistValid || !same_path(g_bpHistPath, g_bp.path)) {
        history_reset();
        refresh_issues(g_bpBase.bytes);
        return 0;
    }
    std::string bytes = doc_bytes(g_bp);
    if (bytes == g_bpBase.bytes) {
        refresh_issues(bytes);
        return 0;
    }
    g_bpUndo.push_back(std::move(g_bpBase));
    if (g_bpUndo.size() > 100) g_bpUndo.erase(g_bpUndo.begin());
    g_bpBase = take_snap();
    g_bpRedo.clear();
    refresh_issues(g_bpBase.bytes);
    return 1;
}

extern "C" int engine_bp_undo() {
    if (!g_bp.open) return 0;
    engine_bp_commit();
    if (g_bpUndo.empty()) return 0;
    g_bpRedo.push_back(std::move(g_bpBase));
    g_bpBase = std::move(g_bpUndo.back());
    g_bpUndo.pop_back();
    restore_snap(g_bpBase);
    g_bpBase.bytes = doc_bytes(g_bp);
    refresh_issues(g_bpBase.bytes);
    return 1;
}

extern "C" int engine_bp_redo() {
    if (!g_bp.open) return 0;
    engine_bp_commit();
    if (g_bpRedo.empty()) return 0;
    g_bpUndo.push_back(std::move(g_bpBase));
    g_bpBase = std::move(g_bpRedo.back());
    g_bpRedo.pop_back();
    restore_snap(g_bpBase);
    g_bpBase.bytes = doc_bytes(g_bp);
    refresh_issues(g_bpBase.bytes);
    return 1;
}

extern "C" int engine_bp_can_undo() { return (g_bp.open && !g_bpUndo.empty()) ? 1 : 0; }
extern "C" int engine_bp_can_redo() { return (g_bp.open && !g_bpRedo.empty()) ? 1 : 0; }

extern "C" void engine_bp_sel_clear() {
    for (BpNode& n : g_bp.nodes) n.sel = false;
}

extern "C" void engine_bp_sel_set(int i, int on) {
    BpNode* n = node_at(i);
    if (n) n->sel = on != 0;
}

extern "C" int engine_bp_sel_get(int i) {
    BpNode* n = node_at(i);
    return (n && n->sel) ? 1 : 0;
}

extern "C" int engine_bp_sel_count() {
    int c = 0;
    if (!g_bp.open) return 0;
    for (const BpNode& n : g_bp.nodes) c += n.sel ? 1 : 0;
    return c;
}

extern "C" int engine_bp_sel_first() {
    if (!g_bp.open) return -1;
    for (int i = 0; i < (int)g_bp.nodes.size(); ++i)
        if (g_bp.nodes[i].sel) return i;
    return -1;
}

/* Remembers where the selection starts a drag. A selected comment carries
   every node whose corner sits inside it. */
static std::vector<int> g_bpGrab;

extern "C" void engine_bp_sel_grab() {
    g_bpGrab.clear();
    if (!g_bp.open) return;
    int N = (int)g_bp.nodes.size();
    std::vector<char> take(N, 0);
    for (int i = 0; i < N; ++i) {
        const BpNode& n = g_bp.nodes[i];
        if (!n.sel) continue;
        take[i] = 1;
        if (n.kind != BP_COMMENT) continue;
        int w = (int)std::max(80.f, n.a), h = (int)std::max(60.f, n.b);
        for (int k = 0; k < N; ++k) {
            const BpNode& m = g_bp.nodes[k];
            if (k == i) continue;
            if (m.x >= n.x && m.y >= n.y && m.x < n.x + w && m.y < n.y + h) take[k] = 1;
        }
    }
    for (int i = 0; i < N; ++i) {
        if (!take[i]) continue;
        g_bp.nodes[i].gx = g_bp.nodes[i].x;
        g_bp.nodes[i].gy = g_bp.nodes[i].y;
        g_bpGrab.push_back(i);
    }
}

extern "C" void engine_bp_sel_drag(int dx, int dy) {
    bool moved = false;
    for (int i : g_bpGrab) {
        BpNode* n = node_at(i);
        if (!n) continue;
        int nx = n->gx + dx, ny = n->gy + dy;
        if (n->x != nx || n->y != ny) moved = true;
        n->x = nx;
        n->y = ny;
    }
    if (moved) touch();
}

extern "C" int engine_bp_sel_delete() {
    if (!g_bp.open) return 0;
    int c = 0;
    for (int i = (int)g_bp.nodes.size() - 1; i >= 0; --i) {
        const BpNode& n = g_bp.nodes[i];
        if (!n.sel) continue;
        if (kind_stays(n.kind)) continue;
        erase_node_at(g_bp.nodes, g_bp.links, i);
        ++c;
    }
    if (c) touch();
    g_bpGrab.clear();
    return c;
}

extern "C" int engine_bp_copy() {
    if (!g_bp.open) return 0;
    std::string j = selection_json();
    if (j.empty()) return 0;
    g_bpClip = j;
    int c = 0;
    for (const BpNode& n : g_bp.nodes) c += (n.sel && kind_pasteable(n.kind)) ? 1 : 0;
    return c;
}

extern "C" int engine_bp_clip_count() {
    if (g_bpClip.empty()) return 0;
    JV root;
    if (!json_parse(g_bpClip, root)) return 0;
    const JV* n = root.get("nodes");
    return n && n->t == JV::ARR ? (int)n->a.size() : 0;
}

extern "C" int engine_bp_paste(int x, int y) {
    if (!g_bp.open || g_bpClip.empty()) return 0;
    return paste_json(g_bpClip, x, y);
}

extern "C" int engine_bp_duplicate() {
    if (!g_bp.open) return 0;
    std::string j = selection_json();
    if (j.empty()) return 0;
    int minx = 1 << 30, miny = 1 << 30;
    for (const BpNode& n : g_bp.nodes) {
        if (!n.sel || !kind_pasteable(n.kind)) continue;
        minx = std::min(minx, n.x);
        miny = std::min(miny, n.y);
    }
    return paste_json(j, minx + 40, miny + 40);
}

/* Splits a wire with a reroute at (x, y). Returns the reroute or -1. */
extern "C" int engine_bp_split_link(int link, int x, int y) {
    if (!g_bp.open || link < 0 || link >= (int)g_bp.links.size()) return -1;
    BpLink L = g_bp.links[link];
    PinInfo p = pin_info(g_bp.nodes[L.from_node], L.from_pin);
    if (!p.ok) return -1;
    int r = engine_bp_add_node(BP_REROUTE, x, y);
    if (r < 0) return -1;
    g_bp.nodes[r].op = p.type;
    g_bp.links.erase(g_bp.links.begin() + link);
    engine_bp_add_link(L.from_node, L.from_pin, r, 0);
    engine_bp_add_link(r, 1, L.to_node, L.to_pin);
    touch();
    return r;
}

/* Wraps the selection in a comment, or drops one at (x, y). w, h: size of
   the selection box as the editor draws it (world units). */
extern "C" int engine_bp_wrap_comment(int x, int y, int w, int h) {
    if (!g_bp.open) return -1;
    int c = engine_bp_add_node(BP_COMMENT, x, y);
    if (c < 0) return -1;
    BpNode& n = g_bp.nodes[c];
    if (w > 40 && h > 40) {
        n.a = (float)w;
        n.b = (float)h;
    }
    for (BpNode& m : g_bp.nodes) m.sel = false;
    g_bp.nodes[c].sel = true;
    touch();
    return c;
}

extern "C" int engine_bp_issue_level(int node) {
    int lv = 0;
    for (const BpIssue& is : g_bpIssues)
        if (is.node == node && is.level > lv) lv = is.level;
    return lv;
}

extern "C" const char* engine_bp_issue_text(int node) {
    g_bpRet.clear();
    int lv = 0;
    for (const BpIssue& is : g_bpIssues) {
        if (is.node != node || is.level <= lv) continue;
        lv = is.level;
        g_bpRet = is.msg;
    }
    return g_bpRet.c_str();
}

extern "C" int engine_bp_issue_count(int level) {
    int c = 0;
    for (const BpIssue& is : g_bpIssues) c += is.level == level ? 1 : 0;
    return c;
}

extern "C" int engine_bp_pin_has_default(int node, int pin) {
    BpNode* n = node_at(node);
    return (n && has_default(*n, pin)) ? 1 : 0;
}

extern "C" const char* engine_bp_node_default(int node, int pin) {
    BpNode* n = node_at(node);
    g_bpRet = n ? get_default(g_bp, *n, pin) : "";
    return g_bpRet.c_str();
}

extern "C" int engine_bp_node_set_default(int node, int pin, const char* s) {
    BpNode* n = node_at(node);
    if (!n) return 0;
    BpNode before = *n;
    if (!set_default(g_bp, *n, pin, s ? s : "")) return 0;
    if (n->text != before.text || n->a != before.a || n->b != before.b || n->op != before.op) touch();
    return 1;
}

#include "blueprint_menu.inl"
#include "blueprint_own.inl"
#include "blueprint_examples.inl"

/* ---------- MCP commands ---------- */

static std::string bp_list_json() {
    proj_scan_dir(proj_join(g.projRoot, "scripts"), ".ebp", g.projBlueprints);
    std::string o = "{\"ok\":true,\"blueprints\":[";
    for (size_t i = 0; i < g.projBlueprints.size(); ++i) {
        const std::string& rel = g.projBlueprints[i];
        std::string full = proj_join(proj_join(g.projRoot, "scripts"), rel);
        bool live = g_bp.open && same_path(g_bp.path, full);
        BpDoc tmp;
        bool okRead = live ? true : load_into(tmp, full);
        const BpDoc& d = live ? g_bp : tmp;
        BpDoc flat = d;
        flush_active(flat);
        if (i) o += ",";
        o += "{\"path\":" + jq("scripts/" + rel) + ",\"script\":" + jq(rel_with_ext(rel, ".nxa"))
           + ",\"open_in_editor\":" + (live ? "true" : "false");
        if (okRead) {
            o += ",\"nodes\":" + std::to_string(flat.event.nodes.size()) + ",\"functions\":" + std::to_string(flat.fns.size())
               + ",\"variables\":" + std::to_string(flat.vars.size());
        } else o += ",\"error\":\"could not read\"";
        o += "}";
    }
    o += "],\"nodes\":[";
    bool first = true;
    for (const std::string& name : own_node_names()) {
        o += std::string(first ? "" : ",") + "{\"name\":" + jq(name) + ",\"path\":" + jq("nodes/" + name) + ",\"used\":" + std::to_string(own_node_uses(name)) + "}";
        first = false;
    }
    return o + "]}";
}

static std::string bp_types_json() {
    std::string o = "{\"ok\":true,\"pin_types\":[\"exec\",\"bool\",\"float\",\"text\",\"entity\"],\"types\":[";
    for (int i = 0; i < kBpTypeCount; ++i) {
        const BpTypeInfo& t = kBpTypes[i];
        if (i) o += ",";
        o += "{\"type\":" + jq(t.slug) + ",\"kind\":" + std::to_string(t.kind) + ",\"name\":" + jq(kind_name_of(t.kind))
           + ",\"category\":" + jq(t.cat) + ",\"doc\":" + jq(t.doc);
        OpChoice c = op_choice(t.kind);
        if (c.field) {
            o += ",\"choice\":{\"field\":" + jq(c.field) + ",\"values\":[";
            for (int k = 0; k < c.count; ++k) o += (k ? "," : "") + jq(c.names[k]);
            o += "]}";
        }
        BpNode probe;
        probe.kind = t.kind;
        if (t.kind == BP_ENTRY || t.kind == BP_CALL) probe.op = 1;
        if (t.kind == BP_REROUTE) probe.op = BP_FLOAT;
        int count = pin_count_of(probe);
        o += ",\"pins\":[";
        for (int p = 0; p < count; ++p) {
            PinInfo pi = pin_info(probe, p);
            std::string nm = pi.name;
            if (t.kind == BP_REROUTE) nm = p == 0 ? "in" : "out";
            if (nm.empty() && pi.type == BP_EXEC) nm = "exec";
            if (nm.empty()) nm = "arg1";
            if (p) o += ",";
            o += "{\"id\":" + std::to_string(p) + ",\"dir\":\"" + (pi.dir == 0 ? "in" : "out") + "\",\"type\":\""
               + type_name_of(pi.type) + "\",\"name\":" + jq(nm) + (pi.dir == 0 && has_default(probe, p) ? ",\"default\":true" : "") + "}";
        }
        o += "]";
        if (t.kind == BP_CALLON) o += ",\"note\":\"pins follow the function: exec, entity, one float per argument, then, result\"";
        if (bp_own_pins(t.kind)) o += ",\"note\":\"pins are its own ports\"";
        if (t.kind == BP_CALL) o += ",\"note\":\"pins follow the function: exec, one float per argument, then, result\"";
        if (t.kind == BP_GETVAR || t.kind == BP_SETVAR) o += ",\"note\":\"the value pin takes the value's type\"";
        o += "}";
    }
    return o + "]}";
}

static std::string warn_json(const std::vector<std::string>& w) {
    std::string o = "[";
    for (size_t i = 0; i < w.size(); ++i) o += (i ? "," : "") + jq(w[i]);
    return o + "]";
}

/* The script a blueprint translates to, relative to scripts/ (as entities store it). */
static bool bp_script_rel(const std::string& path, std::string& script, std::string& err) {
    std::string rel, full;
    if (!bp_resolve(path, rel, full, err)) return false;
    std::error_code ec;
    if (!fs::exists(full, ec)) {
        err = "no blueprint at scripts/" + rel;
        return false;
    }
    script = rel_with_ext(rel, ".nxa");
    return true;
}

static std::string bp_mcp(const std::string& cmd, const std::string& raw) {
    JV req;
    if (!json_parse(raw, req) || req.t != JV::OBJ) return jerr("request is not valid JSON");
    if (!g.projLoaded) return jerr("no project is open");
    std::string path, gname, s;
    jv_str(req.get("path"), path);
    if (path.empty()) jv_str(req.get("blueprint"), path);
    jv_str(req.get("graph"), gname);
    if (gname.empty()) jv_str(req.get("function"), gname);

    if (cmd == "bp_list") return bp_list_json();
    if (cmd == "bp_node_types") return bp_types_json();

    if (cmd == "bp_create") {
        std::string name;
        if (!jv_str(req.get("name"), name) || trim_copy(name).empty()) jv_str(req.get("path"), name);
        if (trim_copy(name).empty()) return jerr("missing name");
        for (char& c : name) if (c == '\\') c = '/';
        if (name.size() > 6 && eq_i(name.substr(0, 6), "nodes/")) {
            std::error_code ec;
            std::string want = clean_fn_name(rel_with_ext(name.substr(6), ""));
            if (want.empty() || fs::exists(own_node_path(want), ec)) return jerr("bad node name, or it already exists");
            std::string made = new_own_node(want);
            return made.empty() ? jerr("could not write the nodes folder") : "{\"ok\":true,\"path\":" + jq("nodes/" + made) + "}";
        }
        if (name.size() > 8 && eq_i(name.substr(0, 8), "scripts/")) name = name.substr(8);
        if (ends_with_i(name, ".ebp")) name = name.substr(0, name.size() - 4);
        std::string example;
        jv_str(req.get("example"), example);
        int which = example.empty() ? 0 : example_index(example);
        if (which < 0) return jerr("example must be one of: empty, door, pickup, enemy, moving_platform, player");
        BpDoc keep = std::move(g_bp);
        g_bp = BpDoc{};
        int okc = engine_bp_create_example(name.c_str(), which);
        std::string made = g_bp.path;
        g_bp = std::move(keep);
        if (!okc) {
            std::string last = "could not create the blueprint (bad name, or it already exists)";
            return jerr(last);
        }
        std::string rel, full, err;
        bp_resolve(made, rel, full, err);
        return "{\"ok\":true,\"path\":" + jq("scripts/" + rel) + ",\"script\":" + jq(rel_with_ext(rel, ".nxa")) + "}";
    }

    if (cmd == "bp_delete") {
        std::string rel, full, err;
        if (!bp_resolve(path, rel, full, err)) return jerr(err);
        if (g_bp.open && same_path(g_bp.path, full))
            return jerr("that blueprint is open in the editor; close it there first");
        std::error_code ec;
        if (!fs::exists(full, ec)) return jerr("no blueprint at scripts/" + rel);
        std::string nxa = nxa_for(full);
        std::string old = read_all(nxa);
        bool removedScript = false;
        if (!old.empty() && text_is_generated(old)) removedScript = fs::remove(nxa, ec);
        if (!fs::remove(full, ec)) return jerr("could not delete scripts/" + rel);
        proj_scan_dir(proj_join(g.projRoot, "scripts"), ".ebp", g.projBlueprints);
        return std::string("{\"ok\":true,\"deleted\":") + jq("scripts/" + rel) + ",\"removed_script\":"
             + (removedScript ? "true" : "false") + "}";
    }

    BpScope sc;
    if (!sc.open(path)) return jerr(sc.err);
    bool pins = true;
    if (const JV* c = req.get("compact")) pins = !(c->t == JV::BOOL ? c->b : c->n != 0.0);

    if (cmd == "bp_get") {
        std::string o = "{\"ok\":true,\"path\":" + jq(bp_shown_path(sc.rel, sc.full)) + ",\"script\":" + jq(rel_with_ext(sc.rel, ".nxa"))
                      + ",\"open_in_editor\":" + (sc.live ? "true" : "false") + "," + doc_json(pins) + "}";
        sc.finish(false);
        return o;
    }

    if (path_is_own_node(sc.full) && cmd == "bp_build") return jerr("a node of your own is built into the blueprints that use it; build those");

    if (cmd == "bp_validate") {
        std::vector<BpIssue> issues = check_doc(g_bp);
        int errors = 0, warnings = 0;
        for (const BpIssue& is : issues) (is.level >= 2 ? errors : warnings)++;
        std::string o = "{\"ok\":true,\"errors\":" + std::to_string(errors) + ",\"warnings\":" + std::to_string(warnings)
                      + ",\"issues\":" + issues_json(issues, g_bp) + "}";
        sc.finish(false);
        return o;
    }

    if (cmd == "bp_build") {
        std::vector<BpIssue> issues = check_doc(g_bp);
        bool force = false;
        if (const JV* f = req.get("force")) force = f->t == JV::BOOL ? f->b : f->n != 0.0;
        int okt = translate_doc(g_bp, force);
        std::string nxa = nxa_for(g_bp.path);
        int errors = 0;
        for (const BpIssue& is : issues) errors += is.level >= 2 ? 1 : 0;
        std::string o = std::string("{\"ok\":") + (okt ? "true" : "false") + ",\"script\":" + jq(rel_with_ext(sc.rel, ".nxa"))
                      + ",\"script_path\":" + jq(nxa) + ",\"errors\":" + std::to_string(errors)
                      + ",\"issues\":" + issues_json(issues, g_bp);
        if (!okt) o += ",\"error\":\"could not write the script (a hand-written .nxa of that name exists; pass force to overwrite)\"";
        sc.finish(false);
        return o + "}";
    }

    std::vector<std::string> warn;
    std::string err;
    bool changed = false;
    std::string extra;

    if (cmd == "bp_tidy") {
        if (!sc.graph(gname)) return jerr(sc.err);
        TidyNotes notes = notes_now();
        for (BpNode& n : g_bp.nodes) n.sel = false;
        tidy_graph(false, notes);
        changed = true;
    } else if (cmd == "bp_collapse") {
        if (!sc.graph(gname)) return jerr(sc.err);
        const JV* ids = req.get("ids");
        if (!ids || ids->t != JV::ARR || ids->a.empty()) return jerr("missing ids (the nodes to collapse)");
        std::string name;
        jv_str(req.get("name"), name);
        for (BpNode& n : g_bp.nodes) n.sel = false;
        for (const JV& v : ids->a) {
            if (v.t != JV::NUM || v.n < 0 || v.n >= g_bp.nodes.size()) return jerr("no node with one of those ids");
            g_bp.nodes[(int)v.n].sel = true;
        }
        int n = collapse_picked(name, err);
        if (n < 0) return jerr(err);
        extra = ",\"node\":" + node_json(g_bp, n, true) + ",\"note\":\"node ids changed; read them again with bp_get\"";
        changed = true;
    } else if (cmd == "bp_set") {
        if (jv_str(req.get("start_runs"), s)) g_bp.start_each = slug_of_text(s) != "once";
        /* Values first, then function shells, then every graph. */
        const JV* vars = req.get("variables");
        if (vars && vars->t == JV::ARR) {
            for (int i = (int)g_bp.vars.size() - 1; i >= 0; --i) {
                bool keep = false;
                for (const JV& v : vars->a) {
                    std::string nm;
                    if (jv_str(v.get("name"), nm) && eq_i(nm, g_bp.vars[i].name)) keep = true;
                }
                if (!keep) engine_bp_remove_var(i);
            }
            for (const JV& v : vars->a) {
                std::string e2;
                if (!set_variable(v, e2)) warn.push_back("variable: " + e2);
            }
        }
        const JV* fns = req.get("functions");
        if (fns && fns->t == JV::ARR) {
            for (int i = (int)g_bp.fns.size() - 1; i >= 0; --i) {
                bool keep = false;
                for (const JV& f : fns->a) {
                    std::string nm;
                    if (jv_str(f.get("name"), nm) && eq_i(nm, g_bp.fns[i].name)) keep = true;
                }
                if (!keep) engine_bp_remove_fn(i);
            }
            for (const JV& f : fns->a) {
                std::string e2;
                if (!set_function(f, e2)) {
                    err = "function: " + e2;
                    break;
                }
            }
        }
        if (err.empty() && req.get("event")) {
            show_edit(g_bp, -1);
            if (!load_graph_json(*req.get("event"), warn, err, "event")) {}
            if (err.empty()) {
                if (path_is_own_node(g_bp.path)) {}
                else if (find_kind(g_bp, BP_INIT) < 0) engine_bp_add_node(BP_INIT, 40, 40);
                if (!path_is_own_node(g_bp.path) && find_kind(g_bp, BP_UPDATE) < 0) engine_bp_add_node(BP_UPDATE, 40, 260);
            }
        }
        if (err.empty() && fns && fns->t == JV::ARR) {
            for (const JV& f : fns->a) {
                std::string nm;
                jv_str(f.get("name"), nm);
                if (!f.get("nodes")) continue;
                int fi = find_fn_index(g_bp, nm);
                if (fi < 0) continue;
                show_edit(g_bp, fi);
                if (!load_graph_json(f, warn, err, nm)) break;
            }
        }
        if (!err.empty()) return jerr(err); /* scope drops the changes */
        changed = true;
    } else if (cmd == "bp_add_node") {
        if (!sc.graph(gname)) return jerr(sc.err);
        const JV* nj = req.get("node");
        const JV& j = nj && nj->t == JV::OBJ ? *nj : req;
        int idx = add_json_node(j, warn, err, true);
        if (idx < 0) return jerr(err);
        extra = ",\"node\":" + node_json(g_bp, idx, true);
        changed = true;
    } else if (cmd == "bp_set_node") {
        if (!sc.graph(gname)) return jerr(sc.err);
        double id = -1;
        if (!jv_num(req.get("id"), id) && !jv_num(req.get("node"), id)) return jerr("missing id");
        int idx = (int)id;
        if (idx < 0 || idx >= (int)g_bp.nodes.size()) return jerr("no node with id " + std::to_string(idx));
        const JV* fields = req.get("fields");
        node_apply_json(idx, fields && fields->t == JV::OBJ ? *fields : req, warn);
        extra = ",\"node\":" + node_json(g_bp, idx, true);
        changed = true;
    } else if (cmd == "bp_remove_node") {
        if (!sc.graph(gname)) return jerr(sc.err);
        double id = -1;
        if (!jv_num(req.get("id"), id) && !jv_num(req.get("node"), id)) return jerr("missing id");
        int idx = (int)id;
        if (idx < 0 || idx >= (int)g_bp.nodes.size()) return jerr("no node with id " + std::to_string(idx));
        int k = g_bp.nodes[idx].kind;
        if (kind_stays(k)) return jerr("start nodes (On Start, Every Frame, function entry, inputs, outputs) can't be removed");
        engine_bp_remove_node(idx);
        extra = ",\"note\":\"ids above " + std::to_string(idx) + " moved down by one\"";
        changed = true;
    } else if (cmd == "bp_connect") {
        if (!sc.graph(gname)) return jerr(sc.err);
        if (!connect_json(req, nullptr, err)) return jerr(err);
        changed = true;
    } else if (cmd == "bp_disconnect") {
        if (!sc.graph(gname)) return jerr(sc.err);
        double nid = -1;
        if (jv_num(req.get("node"), nid)) {
            int node = (int)nid;
            if (node < 0 || node >= (int)g_bp.nodes.size()) return jerr("no node with that id");
            const JV* pv = req.get("pin");
            int pin = pin_from_json(g_bp, node, pv, 0);
            if (pin < 0) pin = pin_from_json(g_bp, node, pv, 1);
            if (pin < 0) return jerr("that node has no such pin");
            engine_bp_clear_pin(node, pin);
        } else {
            double a = -1, b = -1;
            if (!jv_num(req.get("from"), a) || !jv_num(req.get("to"), b)) return jerr("give node + pin, or from/from_pin/to/to_pin");
            int fn = (int)a, tn = (int)b;
            if (fn < 0 || tn < 0 || fn >= (int)g_bp.nodes.size() || tn >= (int)g_bp.nodes.size()) return jerr("no node with that id");
            int fp = pin_from_json(g_bp, fn, req.get("from_pin"), 1);
            int tp = pin_from_json(g_bp, tn, req.get("to_pin"), 0);
            size_t before = g_bp.links.size();
            g_bp.links.erase(std::remove_if(g_bp.links.begin(), g_bp.links.end(), [&](const BpLink& L) {
                return L.from_node == fn && L.to_node == tn && (fp < 0 || L.from_pin == fp) && (tp < 0 || L.to_pin == tp);
            }), g_bp.links.end());
            if (g_bp.links.size() == before) return jerr("no such wire");
            touch();
        }
        changed = true;
    } else if (cmd == "bp_set_variable") {
        if (!set_variable(req, err)) return jerr(err);
        changed = true;
    } else if (cmd == "bp_remove_variable") {
        std::string nm;
        jv_str(req.get("name"), nm);
        int vi = find_var_index(g_bp, nm);
        if (vi < 0) return jerr("no value named '" + nm + "'");
        engine_bp_remove_var(vi);
        changed = true;
    } else if (cmd == "bp_set_function") {
        if (!set_function(req, err)) return jerr(err);
        if (req.get("nodes")) {
            std::string nm;
            jv_str(req.get("rename"), nm);
            if (nm.empty()) jv_str(req.get("name"), nm);
            int fi = find_fn_index(g_bp, nm);
            if (fi >= 0) {
                show_edit(g_bp, fi);
                if (!load_graph_json(req, warn, err, nm)) return jerr(err);
            }
        }
        changed = true;
    } else if (cmd == "bp_remove_function") {
        std::string nm;
        jv_str(req.get("name"), nm);
        int fi = find_fn_index(g_bp, nm);
        if (fi < 0) return jerr("no function named '" + nm + "'");
        engine_bp_remove_fn(fi);
        changed = true;
    } else {
        return jerr("unknown blueprint command: " + cmd);
    }

    std::vector<BpIssue> issues = check_doc(g_bp);
    int errors = 0, cautions = 0;
    for (const BpIssue& is : issues) (is.level >= 2 ? errors : cautions) += 1;
    /* warnings: notes about this request. problems: what bp_validate would report for the whole blueprint. */
    std::string o = "{\"ok\":true,\"path\":" + jq(bp_shown_path(sc.rel, sc.full)) + ",\"live\":" + (sc.live ? "true" : "false") + extra
                  + ",\"warnings\":" + warn_json(warn) + ",\"problems\":{\"errors\":" + std::to_string(errors)
                  + ",\"warnings\":" + std::to_string(cautions) + "} }";
    if (cmd == "bp_set") {
        o.pop_back();
        o.pop_back();
        o += ",\"graph\":{" + doc_json(false) + "}}";
    }
    sc.finish(changed);
    return o;
}
