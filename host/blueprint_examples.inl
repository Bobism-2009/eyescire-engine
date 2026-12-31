// =============================================================================
// The blueprints "+ Blueprint" can start you off with. Each is made of plain
// nodes, laid out by Tidy, with the numbers worth changing shown in the
// Inspector. "3d:" / "2d:" lines are only for that kind of scene.
// Included by blueprint_tools.inl.
// =============================================================================

struct BpExample {
    const char* slug;
    const char* name;
    const char* help;
    const char* json;
};

const BpExample kBpExamples[] = {
{ "empty", "Empty", "Just On Start and Every Frame, ready for your own nodes.", "" },

{ "door", "Door", "Slides open when the player comes near and closes behind them. The events \"open\" and \"close\" hold it open or let it go.", R"J({
"variables":[
 {"name":"Opened By","type":"text","value":"Player","inspector":true},
 {"name":"Open Distance","type":"number","value":200,"inspector":true},
 {"name":"Slide X","type":"number","value":0,"inspector":true},
 {"name":"Slide Y","type":"number","value":-150,"inspector":true},
 {"name":"Speed","type":"number","value":250,"inspector":true},
 {"name":"Held Open","type":"bool","value":false},
 {"name":"Home X","type":"number","value":0},
 {"name":"Home Y","type":"number","value":0},
 {"name":"Home Z","type":"number","value":0}],
"event":{"nodes":[
 {"id":"note","type":"comment","text":"DOOR: put it on the object that should move. Its settings are in Details.","a":700,"b":80},
 {"id":"start","type":"init"},
 {"id":"here","type":"get_position"},
 {"id":"hx","type":"set_value","variable":"Home X"},
 {"id":"hy","type":"set_value","variable":"Home Y"},
 {"id":"hz","type":"set_value","variable":"Home Z"},
 {"id":"c1","type":"comment","text":"Remember where the door is when it is closed","around":["start","here","hx","hy","hz"]},
 {"id":"tick","type":"update"},
 {"id":"should","type":"branch"},
 {"id":"or","type":"and_or","operation":"or"},
 {"id":"held","type":"get_value","variable":"Held Open"},
 {"id":"near","type":"and_or","operation":"and"},
 {"id":"find","type":"find_entity"},
 {"id":"who","type":"get_value","variable":"Opened By"},
 {"id":"close","type":"compare","compare":"less"},
 {"id":"far","type":"distance"},
 {"id":"reach","type":"get_value","variable":"Open Distance"},
 {"id":"go","type":"move_toward"},
 {"id":"back","type":"move_toward"},
 {"id":"ax","type":"math","operation":"add"},
 {"id":"ay","type":"math","operation":"add"},
 {"id":"gx","type":"get_value","variable":"Home X"},
 {"id":"sx","type":"get_value","variable":"Slide X"},
 {"id":"gy","type":"get_value","variable":"Home Y"},
 {"id":"sy","type":"get_value","variable":"Slide Y"},
 {"id":"gz","type":"get_value","variable":"Home Z"},
 {"id":"sp","type":"get_value","variable":"Speed"},
 {"id":"bx","type":"get_value","variable":"Home X"},
 {"id":"by","type":"get_value","variable":"Home Y"},
 {"id":"bz","type":"get_value","variable":"Home Z"},
 {"id":"bs","type":"get_value","variable":"Speed"},
 {"id":"c2","type":"comment","text":"Someone near, or held open? Slide out. If not, slide home","around":["tick","should","or","held","near","find","who","close","far","reach","go","back","ax","ay","gx","sx","gy","sy","gz","sp","bx","by","bz","bs"]},
 {"id":"eo","type":"on_event","event":"open"},
 {"id":"so","type":"set_value","variable":"Held Open","defaults":{"value":true}},
 {"id":"c3","type":"comment","text":"A button can send \"open\"","around":["eo","so"]},
 {"id":"ec","type":"on_event","event":"close"},
 {"id":"sc","type":"set_value","variable":"Held Open","defaults":{"value":false}},
 {"id":"c4","type":"comment","text":"and \"close\"","around":["ec","sc"]}],
"links":["start > hx","hx > hy","hy > hz","here.x > hx.value","here.y > hy.value","here.z > hz.value",
 "tick > should","should.true > go","should.false > back","or.result > should.if","held.0 > or.a","near.result > or.b",
 "find.found > near.a","close.result > near.b","who.0 > find.name","far.distance > close.a","reach.0 > close.b","find.entity > far.b",
 "ax.result > go.x","ay.result > go.y","gz.0 > go.z","sp.0 > go.speed","gx.0 > ax.a","sx.0 > ax.b","gy.0 > ay.a","sy.0 > ay.b",
 "bx.0 > back.x","by.0 > back.y","bz.0 > back.z","bs.0 > back.speed","eo > so","ec > sc"]}})J" },

{ "pickup", "Pickup", "A coin or a key. It spins, and when the player touches it, it tells everyone \"picked up\" and is gone.", R"J({
"variables":[
 {"name":"Points","type":"number","value":1,"inspector":true},
 {"name":"Spin Speed","type":"number","value":120,"inspector":true},
 {"name":"Angle","type":"number","value":0}],
"event":{"nodes":[
 {"id":"note","type":"comment","text":"PICKUP: works for any object whose name starts with Player","a":700,"b":80},
 {"id":"tick","type":"update"},
 {"id":"set","type":"set_value","variable":"Angle"},
 {"id":"sum","type":"math","operation":"add"},
 {"id":"angle","type":"get_value","variable":"Angle"},
 {"id":"mul","type":"math","operation":"multiply"},
 {"id":"speed","type":"get_value","variable":"Spin Speed"},
 {"id":"dt","type":"delta_time"},
 3d: {"id":"turn","type":"set_yaw"},
 2d: {"id":"turn","type":"set_rotation"},
 {"id":"now","type":"get_value","variable":"Angle"},
 {"id":"c1","type":"comment","text":"Spin: a little further every frame","around":["tick","set","sum","angle","mul","speed","dt","turn","now"]},
 {"id":"touch","type":"on_collision","text":"Player"},
 {"id":"send","type":"send_event_to_all","event":"picked up"},
 {"id":"points","type":"get_value","variable":"Points"},
 {"id":"gone","type":"destroy"},
 {"id":"c2","type":"comment","text":"Touched by the player: tell everyone, then disappear","around":["touch","send","points","gone"]}],
"links":["tick > set","set > turn","sum.result > set.value","angle.0 > sum.a","mul.result > sum.b","speed.0 > mul.a","dt.dt > mul.b",
 3d: "now.0 > turn.yaw",
 2d: "now.0 > turn.rot",
 "touch.start > send","points.0 > send.value","send > gone"]}})J" },

{ "enemy", "Enemy", "Goes after the player when they come close, and sends them \"hurt\" when it touches them.", R"J({
"variables":[
 {"name":"Chases","type":"text","value":"Player","inspector":true},
 {"name":"See Distance","type":"number","value":400,"inspector":true},
 {"name":"Speed","type":"number","value":120,"inspector":true},
 {"name":"Damage","type":"number","value":1,"inspector":true}],
"event":{"nodes":[
 {"id":"note","type":"comment","text":"ENEMY: goes after the object named in Chases. Its settings are in Details.","a":700,"b":80},
 {"id":"tick","type":"update"},
 {"id":"should","type":"branch"},
 {"id":"both","type":"and_or","operation":"and"},
 {"id":"find","type":"find_entity"},
 {"id":"who","type":"get_value","variable":"Chases"},
 {"id":"close","type":"compare","compare":"less"},
 {"id":"far","type":"distance"},
 {"id":"see","type":"get_value","variable":"See Distance"},
 {"id":"go","type":"move_toward"},
 {"id":"there","type":"entity_position"},
 {"id":"f2","type":"find_entity"},
 {"id":"w2","type":"get_value","variable":"Chases"},
 {"id":"sp","type":"get_value","variable":"Speed"},
 3d: {"id":"me","type":"get_position"},
 {"id":"c1","type":"comment","text":"Is the player near enough to see? Then go after them",
 3d: "around":["tick","should","both","find","who","close","far","see","go","there","f2","w2","sp","me"]},
 2d: "around":["tick","should","both","find","who","close","far","see","go","there","f2","w2","sp"]},
 {"id":"touch","type":"on_collision","text":"Player"},
 {"id":"hurt","type":"send_event","event":"hurt"},
 {"id":"dmg","type":"get_value","variable":"Damage"},
 {"id":"c2","type":"comment","text":"Touched the player: hurt them","around":["touch","hurt","dmg"]}],
"links":["tick > should","should.true > go","both.result > should.if","find.found > both.a","close.result > both.b","who.0 > find.name",
 "find.entity > far.b","far.distance > close.a","see.0 > close.b","there.x > go.x","there.z > go.z","sp.0 > go.speed","f2.entity > there.entity","w2.0 > f2.name",
 3d: "me.y > go.y",
 2d: "there.y > go.y",
 "touch.start > hurt","touch.other > hurt.to","dmg.0 > hurt.value"]}})J" },

{ "moving_platform", "Moving Platform", "Glides between where you put it and a spot further on, forever.", R"J({
"variables":[
 {"name":"Move X","type":"number","value":300,"inspector":true},
 {"name":"Move Y","type":"number","value":0,"inspector":true},
 {"name":"Speed","type":"number","value":100,"inspector":true},
 {"name":"Going Out","type":"bool","value":true},
 {"name":"Home X","type":"number","value":0},
 {"name":"Home Y","type":"number","value":0},
 {"name":"Home Z","type":"number","value":0}],
"event":{"nodes":[
 {"id":"note","type":"comment","text":"MOVING PLATFORM: how far it goes and how fast is in Details.","a":700,"b":80},
 {"id":"start","type":"init"},
 {"id":"here","type":"get_position"},
 {"id":"hx","type":"set_value","variable":"Home X"},
 {"id":"hy","type":"set_value","variable":"Home Y"},
 {"id":"hz","type":"set_value","variable":"Home Z"},
 {"id":"c1","type":"comment","text":"Remember where it starts","around":["start","here","hx","hy","hz"]},
 {"id":"tick","type":"update"},
 {"id":"which","type":"branch"},
 {"id":"out","type":"get_value","variable":"Going Out"},
 {"id":"go","type":"move_toward"},
 {"id":"ax","type":"math","operation":"add"},
 {"id":"ay","type":"math","operation":"add"},
 {"id":"gx","type":"get_value","variable":"Home X"},
 {"id":"mx","type":"get_value","variable":"Move X"},
 {"id":"gy","type":"get_value","variable":"Home Y"},
 {"id":"my","type":"get_value","variable":"Move Y"},
 {"id":"gz","type":"get_value","variable":"Home Z"},
 {"id":"sp","type":"get_value","variable":"Speed"},
 {"id":"end","type":"branch"},
 {"id":"turn","type":"set_value","variable":"Going Out","defaults":{"value":false}},
 {"id":"back","type":"move_toward"},
 {"id":"bx","type":"get_value","variable":"Home X"},
 {"id":"by","type":"get_value","variable":"Home Y"},
 {"id":"bz","type":"get_value","variable":"Home Z"},
 {"id":"bs","type":"get_value","variable":"Speed"},
 {"id":"end2","type":"branch"},
 {"id":"turn2","type":"set_value","variable":"Going Out","defaults":{"value":true}},
 {"id":"c2","type":"comment","text":"Glide out, turn round at the end, glide back","around":["tick","which","out","go","ax","ay","gx","mx","gy","my","gz","sp","end","turn","back","bx","by","bz","bs","end2","turn2"]}],
"links":["start > hx","hx > hy","hy > hz","here.x > hx.value","here.y > hy.value","here.z > hz.value",
 "tick > which","out.0 > which.if","which.true > go","which.false > back","go > end","go.there > end.if","end.true > turn",
 "back > end2","back.there > end2.if","end2.true > turn2","ax.result > go.x","ay.result > go.y","gz.0 > go.z","sp.0 > go.speed",
 "gx.0 > ax.a","mx.0 > ax.b","gy.0 > ay.a","my.0 > ay.b","bx.0 > back.x","by.0 > back.y","bz.0 > back.z","bs.0 > back.speed"]}})J" },

{ "player", "Player", "Moves with the keyboard or a gamepad. Keeps a score from pickups and loses health to enemies.", R"J({
"variables":[
 {"name":"Health","type":"number","value":3,"inspector":true},
 {"name":"Score","type":"number","value":0}],
"event":{"nodes":[
 {"id":"note","type":"comment","text":"PLAYER: name the object Player, so doors, pickups and enemies find it.","a":700,"b":80},
 {"id":"tick","type":"update"},
 3d: {"id":"move","type":"walk","a":350,"b":600},
 3d: {"id":"ahead","type":"action_axis","negative_action":"Back","action":"Forward"},
 3d: {"id":"side","type":"action_axis","negative_action":"Left","action":"Right"},
 3d: {"id":"jump","type":"action","action":"Jump"},
 3d: {"id":"face","type":"math","operation":"add","defaults":{"a":90,"b":0}},
 3d: {"id":"c1","type":"comment","text":"Walk and jump with the actions in Project Settings, Controls. The ground needs a physics body to stand on","around":["tick","move","ahead","side","jump","face"]},
 2d: {"id":"move","type":"move_by","a":220},
 2d: {"id":"side","type":"action_axis","negative_action":"Left","action":"Right"},
 2d: {"id":"down","type":"action_axis","negative_action":"Forward","action":"Back"},
 2d: {"id":"c1","type":"comment","text":"Move with the actions in Project Settings, Controls. The speed is on the Move By node","around":["tick","move","side","down"]},
 {"id":"got","type":"on_event","event":"picked up"},
 {"id":"score","type":"set_value","variable":"Score"},
 {"id":"more","type":"math","operation":"add"},
 {"id":"had","type":"get_value","variable":"Score"},
 {"id":"say","type":"log"},
 {"id":"join","type":"join_text","defaults":{"a":"Score: "}},
 {"id":"txt","type":"number_to_text"},
 {"id":"now","type":"get_value","variable":"Score"},
 {"id":"c2","type":"comment","text":"Picked something up: add the points","around":["got","score","more","had","say","join","txt","now"]},
 {"id":"hurt","type":"on_event","event":"hurt"},
 {"id":"lose","type":"set_value","variable":"Health"},
 {"id":"less","type":"math","operation":"subtract"},
 {"id":"was","type":"get_value","variable":"Health"},
 {"id":"dead","type":"if","compare":"at_most","defaults":{"than":0}},
 {"id":"left","type":"get_value","variable":"Health"},
 {"id":"over","type":"log","text":"Game over"},
 {"id":"ouch","type":"log","text":"Ouch"},
 {"id":"c3","type":"comment","text":"Hurt: lose health, and see if any is left","around":["hurt","lose","less","was","dead","left","over","ouch"]}],
"links":["tick > move",
 3d: "face.result > move.yaw","ahead.axis > move.forward","side.axis > move.strafe","jump.held > move.jump",
 2d: "side.axis > move.x","down.axis > move.y",
 "got > score","more.result > score.value","had.0 > more.a","got.value > more.b","score > say","join.text > say.text","txt.text > join.b","now.0 > txt.value",
 "hurt > lose","less.result > lose.value","was.0 > less.a","hurt.value > less.b","lose > dead","left.0 > dead.value","dead.true > over","dead.false > ouch"]}})J" },
};
const int kBpExampleCount = (int)(sizeof(kBpExamples) / sizeof(kBpExamples[0]));

static int example_index(const std::string& name) {
    for (int i = 0; i < kBpExampleCount; ++i)
        if (slug_of_text(name) == kBpExamples[i].slug) return i;
    return -1;
}

/* Keeps the lines meant for this kind of scene. */
static std::string example_json(int i, bool flat) {
    std::istringstream in(kBpExamples[i].json);
    std::string out, line;
    while (std::getline(in, line)) {
        size_t at = line.find_first_not_of(' ');
        std::string tag = at == std::string::npos ? "" : line.substr(at, 3);
        if (tag == "3d:" || tag == "2d:") {
            if ((tag == "2d:") != flat) continue;
            line = line.substr(at + 3);
        }
        out += line + "\n";
    }
    return out;
}

/* Fills the open graph from {variables, event}. */
static bool fill_from_json(const std::string& text, std::vector<std::string>& warn, std::string& err) {
    JV root;
    if (!json_parse(text, root)) {
        err = "bad JSON";
        return false;
    }
    if (const JV* vars = root.get("variables"))
        for (const JV& v : vars->a) if (!set_variable(v, err)) return false;
    show_edit(g_bp, -1);
    const JV* ev = root.get("event");
    return !ev || load_graph_json(*ev, warn, err, "event");
}

extern "C" int engine_bp_example_count() { return kBpExampleCount; }
extern "C" const char* engine_bp_example_name(int i) { return i >= 0 && i < kBpExampleCount ? kBpExamples[i].name : ""; }
extern "C" const char* engine_bp_example_help(int i) { return i >= 0 && i < kBpExampleCount ? kBpExamples[i].help : ""; }

/* A new blueprint, opened, with example `which` in it (0: empty). */
extern "C" int engine_bp_create_example(const char* name, int which) {
    if (!engine_bp_create(name)) return 0;
    if (which <= 0 || which >= kBpExampleCount) return 1;
    std::vector<std::string> warn;
    std::string err;
    bool ok = fill_from_json(example_json(which, !g.render3d), warn, err);
    for (const std::string& w : warn) engine_log(("[blueprint] example: " + w).c_str());
    if (!ok) engine_log(("[blueprint] example: " + err).c_str());
    for (BpNode& n : g_bp.nodes) n.sel = false;
    return save_doc(g_bp) ? 1 : 0;
}
