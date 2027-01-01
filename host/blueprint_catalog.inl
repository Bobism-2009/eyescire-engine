// =============================================================================
// Every blueprint node: the name people see, the group it sits in, what it
// does in plain words, and other words that should find it in the search.
// Included by blueprint.inl inside its namespace. The order here is the order
// in the Add Node menu.
//
// Names here can change freely: files store the kind number, and the agent
// tools use the fixed slugs in blueprint_tools.inl.
// =============================================================================

struct BpCatInfo {
    const char* name;
    int r, g, b;
};

const BpCatInfo kBpCats[] = {
    { "Events", 222, 150, 56 },
    { "Flow", 84, 136, 214 },
    { "Input", 196, 98, 178 },
    { "Position & Movement", 64, 176, 128 },
    { "Physics", 84, 156, 176 },
    { "Look", 214, 112, 92 },
    { "Objects & Scenes", 80, 148, 220 },
    { "Sound & Music", 190, 122, 66 },
    { "Messages", 232, 126, 60 },
    { "Walking & Senses", 96, 184, 104 },
    { "Animation", 198, 96, 136 },
    { "Math", 150, 110, 230 },
    { "Logic", 118, 104, 224 },
    { "Text", 214, 176, 80 },
    { "Values", 48, 168, 150 },
    { "Saving", 72, 158, 214 },
    { "Functions", 134, 112, 206 },
    { "My Nodes", 90, 198, 206 },
    { "Notes & Wires", 130, 146, 176 },
};
const int kBpCatCount = (int)(sizeof(kBpCats) / sizeof(kBpCats[0]));

enum BpCat {
    BC_EVENTS, BC_FLOW, BC_INPUT, BC_MOVE, BC_PHYSICS, BC_LOOK, BC_OBJECTS, BC_SOUND, BC_MESSAGES,
    BC_WALKING, BC_ANIM, BC_MATH, BC_LOGIC, BC_TEXT, BC_VALUES, BC_SAVING, BC_FUNCTIONS, BC_MYNODES, BC_NOTES
};

struct BpKindInfo {
    int kind;
    const char* name;
    int cat;
    const char* help;
    const char* words;
};

const BpKindInfo kBpKinds[] = {
    { BP_INIT, "On Start", BC_EVENTS, "Runs once, when the object starts. Put your set-up here.", "init begin play ready first load" },
    { BP_UPDATE, "Every Frame", BC_EVENTS, "Runs again and again, on every frame of the game (about 60 times a second). Use it for things that never stop, such as moving.", "update tick loop always step process" },
    { BP_KEYEVENT, "On Key", BC_EVENTS, "Runs when a key is used: Pressed once as it goes down, Released once as it comes up, Held on every frame in between.", "keyboard press button input key event" },
    { BP_ACTIONEV, "On Action", BC_EVENTS, "Runs when the player uses an action such as Jump, with whatever key or gamepad button it has. Actions are set in Project Settings, under Controls.", "input button key gamepad pressed controls jump" },
    { BP_ZONEEV, "On Zone", BC_EVENTS, "For a blueprint on a Trigger Zone. Runs Entered for each object that comes into it and Left for each that goes out. Object is the one it was.", "trigger area enter leave exit checkpoint volume" },
    { BP_JOINEV, "On Player Joined", BC_EVENTS, "Runs when another player joins a split screen game while it is being played. Player is their number, 1 to 4.", "split screen multiplayer join press start co-op" },
    { BP_COLLIDE, "On Touch", BC_EVENTS, "Runs Start when this object begins to touch another one, and End when they part. Other is the object it touched.", "collision collide overlap hit trigger enter exit" },
    { BP_EVERY, "Every Few Seconds", BC_EVENTS, "Runs Tick over and over, with this many seconds in between.", "timer interval repeat clock" },
    { BP_ONEVENT, "On Event", BC_EVENTS, "Runs when an event with this name is sent to this object, by another blueprint or a script. You make up the name.", "custom message receive signal listen event" },
    { BP_ARRIVED, "On Arrived", BC_EVENTS, "Runs Arrived when this object gets to where it was walking (or to a waypoint of its route), and Failed when it cannot get there.", "navigation walk reach destination finish" },
    { BP_SENSEEV, "On Seen / Heard", BC_EVENTS, "For an object with Senses on. Runs Seen when it is sure it sees what it watches for, Lost when it loses it, and Heard when it hears a noise. Who is what it noticed.", "sense see hear spot notice detect ai enemy" },

    { BP_IF, "If Number", BC_FLOW, "Compares two numbers and goes one of two ways: True when the comparison is right, False when it is not.", "compare condition greater less equal check" },
    { BP_BRANCH, "If True", BC_FLOW, "Goes one of two ways: True when the switch wired into it is on, False when it is off.", "branch condition bool check if else" },
    { BP_SEQUENCE, "Do In Order", BC_FLOW, "Runs everything wired to First, then everything wired to Second.", "sequence then both split two" },
    { BP_DELAY, "Wait", BC_FLOW, "Waits this many seconds, then carries on. Running it again while it is still waiting does nothing. It does not work inside a function.", "delay pause sleep timer later seconds" },
    { BP_ONCE, "Do Once", BC_FLOW, "Lets the first run through and stops every one after it. Run Reset to let one through again.", "single first time only" },
    { BP_FLIPFLOP, "Take Turns", BC_FLOW, "Runs A, then B the next time, then A again. Good for a switch that opens and closes.", "flip flop toggle alternate swap switch" },
    { BP_FOR, "Repeat", BC_FLOW, "Runs Body once for each whole number from First to Last, all in the same frame. Index is the number it is on. Done runs at the end.", "for loop count times while" },
    { BP_LOG, "Log Message", BC_FLOW, "Writes a line in the Log at the bottom of the editor. The quickest way to see if something ran.", "print debug console write show" },

    { BP_ACTIONHELD, "Action Is Held", BC_INPUT, "True while the player holds an action such as Run. Strength is how far a stick or trigger is pushed, from 0 to 1.", "input button key gamepad controls down" },
    { BP_ACTIONAXIS, "Action Axis", BC_INPUT, "Turns two actions into one number from -1 to 1, such as Left and Right. Works with keys and with a gamepad stick.", "axis move direction stick horizontal vertical input controls" },
    { BP_ACTIONKEY, "Control For Action", BC_INPUT, "The key and the gamepad button an action has now, as text. For telling the player what to press. It shows ... while Change Control waits.", "key name binding button text hint controls" },
    { BP_REBIND, "Change Control", BC_INPUT, "The next key or gamepad button the player presses becomes the control for this action, and is remembered. Escape leaves it as it was.", "rebind remap key binding settings controls options" },
    { BP_RESETCTL, "Reset Controls", BC_INPUT, "Puts every control the player changed back to how the game came.", "rebind remap default controls" },
    { BP_PLAYERS, "Players In Game", BC_INPUT, "How many people are playing now, and the most this scene has cameras for.", "split screen multiplayer count number co-op" },
    { BP_PLAYERIN, "Is Player In Game?", BC_INPUT, "True when the player with this number, 1 to 4, is playing.", "split screen multiplayer joined co-op" },
    { BP_ADDPLAYER, "Add Player", BC_INPUT, "Lets the next player into a split screen game. The screen splits by itself. Does nothing when the scene has no camera for another one.", "split screen multiplayer join co-op" },
    { BP_DROPPLAYER, "Remove Player", BC_INPUT, "Takes a player out of a split screen game, with what belongs to them. The last one stays.", "split screen multiplayer leave quit co-op" },
    { BP_SETPLAYER, "Set Player", BC_INPUT, "Gives an object to a player, 1 to 4, or with 0 to everyone. A camera becomes their part of the screen, and a character listens to their controls.", "split screen multiplayer owner belongs co-op" },
    { BP_PLAYEROF, "Player Of", BC_INPUT, "Whose object it is: 1 to 4, or 0 for everyone. Good for knowing who touched something. With nothing wired in: this object.", "split screen multiplayer owner belongs who co-op" },
    { BP_KEY, "Key Is Held", BC_INPUT, "True while this key is down.", "keyboard pressed button down" },
    { BP_AXIS, "Two-Key Axis", BC_INPUT, "Turns two keys into one number: 1 while the first is held, -1 while the second is held, 0 for neither or both. Good for left and right.", "axis wasd arrows direction horizontal vertical" },
    { BP_MOUSE, "Mouse Button Is Held", BC_INPUT, "True while this mouse button is down.", "click left right middle pressed" },
    { BP_LOOK, "Mouse Look", BC_INPUT, "Hides the pointer and tells you how far the mouse moved this frame, as a turn and a tilt. For first person cameras.", "camera fps turn aim view" },

    { BP_NUDGE, "Move By", BC_MOVE, "Moves this object by X, Y and Z from where it is now. With a Speed set, X, Y and Z are the direction and it moves smoothly at that many pixels a second.", "translate offset nudge slide move speed walk" },
    { BP_TOWARD, "Move Toward", BC_MOVE, "Moves an object in a straight line toward a spot at a steady speed. Run it every frame. There is true once it has arrived. Unwired, it moves this object.", "chase go to approach follow homing platform enemy move" },
    { BP_WALK, "Walk And Jump", BC_MOVE, "First person walking in 3D: Forward and Strafe move it the way it faces, Jump jumps, and it falls to the ground on its own. Run it every frame.", "fps player move character controller gravity" },
    { BP_GET, "Get My Position", BC_MOVE, "Where this object is.", "location x y z where" },
    { BP_SET, "Set My Position", BC_MOVE, "Puts this object at X and Y.", "location teleport place move" },
    { BP_ENTPOS, "Get Object Position", BC_MOVE, "Where an object is. With nothing wired in: this object.", "location entity x y z where" },
    { BP_SETENTPOS, "Set Object Position", BC_MOVE, "Puts an object at X, Y and Z. With nothing wired in: this object.", "location entity teleport place move" },
    { BP_GETROT, "Get Object Rotation", BC_MOVE, "How an object is turned, in degrees. With nothing wired in: this object.", "angle yaw pitch direction" },
    { BP_SETROT, "Set Object Rotation", BC_MOVE, "Turns an object to this angle, in degrees. With nothing wired in: this object.", "angle spin rotate" },
    { BP_GETYAW, "Get Facing (Yaw)", BC_MOVE, "Which way this object faces in 3D, in degrees round.", "direction turn heading angle" },
    { BP_YAW, "Set Facing (Yaw)", BC_MOVE, "Turns this object round in 3D, in degrees.", "direction turn heading angle rotate spin" },
    { BP_GETPITCH, "Get Look Up/Down (Pitch)", BC_MOVE, "How far this object is tilted up or down in 3D, in degrees.", "tilt angle" },
    { BP_PITCH, "Look Up/Down (Pitch)", BC_MOVE, "Tilts this object up or down in 3D, from -85 to 85 degrees.", "tilt angle set" },
    { BP_VIEW, "Offset From View", BC_MOVE, "Turns so many steps forward, right and down into X, Y and Z for something that faces this way. Use it to put a bullet in front of the camera.", "direction forward vector aim camera" },
    { BP_TWEEN, "Glide To", BC_MOVE, "Moves this object smoothly to a new spot and angle over so many seconds. Run it once.", "tween animate ease slide move lerp" },
    { BP_DISTANCE, "Distance Between", BC_MOVE, "How far apart two objects are, in pixels. One left unwired is this object.", "far near range length close" },

    { BP_HIT, "If Touching", BC_PHYSICS, "Checks right now whether this object touches one whose name starts with this. Goes Touching or Not Touching.", "overlap collision hit check contact" },
    { BP_VEL, "Set Velocity", BC_PHYSICS, "Sets how fast this object moves, in pixels a second. It needs a physics body.", "speed move jump body" },
    { BP_GETVEL, "Get Velocity", BC_PHYSICS, "How fast this object's physics body is moving.", "speed fall body" },
    { BP_FORCE, "Push (Force)", BC_PHYSICS, "Pushes this object's physics body for as long as it keeps running. Run it every frame.", "apply thrust wind body" },
    { BP_IMPULSE, "Kick (Impulse)", BC_PHYSICS, "Gives this object's physics body one sudden kick. Run it once, for a jump or a knock back.", "apply jump hit launch body" },

    { BP_INZONE, "What Is In Zone", BC_PHYSICS, "How many objects are in a Trigger Zone, whether one of them is Object, and the first of them. Unwired, both are this object.", "trigger area inside count overlap" },

    { BP_PLAYFX, "Play Effect", BC_LOOK, "Plays a particle effect once where an object is, in 3D: a ready-made one such as Explosion, Dust Puff or Pickup Sparkle, or the name of a Particles object of yours. Size 1 is as it was made.", "particles fx spawn explosion smoke fire sparks burst emit" },
    { BP_SETLOOK, "Set Look", BC_LOOK, "Fades the colors of the whole 3D picture to a look: Film, Blockbuster, Black and White, Old Film, Horror, Night, Gritty, Noir, Dream, Golden Hour, Vivid, Pastel, Cold Winter, Desert Heat, Toxic or Neon. Strength is 0 to 100. With no name the colors are plain again. Look Zones still win.", "color grading filter mood film horror dream screen" },
    { BP_LOOKNOW, "Look Now", BC_LOOK, "The name of the look on the screen, from a Look Zone, Set Look or World Settings. Empty when there is none.", "color grading filter mood" },
    { BP_FXSTART, "Start Particles", BC_LOOK, "Starts a Particles object, from its beginning. With nothing wired in: this object.", "emitter effect fx play on emit" },
    { BP_FXSTOP, "Stop Particles", BC_LOOK, "Stops a Particles object. What is already in the air lives out its time. With nothing wired in: this object.", "emitter effect fx off end" },
    { BP_VISIBLE, "Show / Hide", BC_LOOK, "Shows or hides this object.", "visible invisible appear disappear" },
    { BP_COLOR, "Set Color", BC_LOOK, "Paints this object: red, green and blue, each from 0 to 255.", "colour tint paint rgb" },
    { BP_SIZE, "Set My Size", BC_LOOK, "Sets how wide and tall this object is, in pixels.", "scale width height bigger smaller" },
    { BP_GETSIZE, "Get Object Size", BC_LOOK, "How wide and tall an object is, in pixels. With nothing wired in: this object.", "scale width height" },
    { BP_SETTEXT, "Set Text", BC_LOOK, "Changes the words this object shows. For labels and buttons.", "label ui score write" },
    { BP_FADE, "Fade To", BC_LOOK, "Fades this object to an opacity over so many seconds: 0 cannot be seen, 1 is solid.", "tween alpha transparent opacity" },

    { BP_SELF, "This Object", BC_OBJECTS, "The object this blueprint is on.", "self me entity owner" },
    { BP_OBJECT, "Scene Object", BC_OBJECTS, "One object from your scene. Drag it in from the Outliner. The pins on the right read it; run it to write the ones on the left.", "entity reference pick" },
    { BP_FIND, "Find Object", BC_OBJECTS, "Finds an object by its name. Found is false when there is none.", "entity search name get lookup" },
    { BP_SPAWN, "Create 2D Object", BC_OBJECTS, "Makes a new 2D object while the game runs.", "spawn make new instantiate add rect circle" },
    { BP_SPAWN3, "Create 3D Object", BC_OBJECTS, "Makes a new 3D object while the game runs. It can be given a blueprint or script of its own.", "spawn actor make new instantiate bullet sphere cube" },
    { BP_DESTROY, "Destroy Object", BC_OBJECTS, "Removes an object from the game. With nothing wired in: this object.", "delete remove kill despawn" },
    { BP_SCENE, "Load Scene", BC_OBJECTS, "Leaves this scene and opens another one.", "level change next map restart" },

    { BP_SFX, "Play Sound", BC_SOUND, "Plays a sound file once.", "audio sfx effect wav noise" },
    { BP_MUSIC, "Play Music", BC_SOUND, "Plays a music file, once or in a loop.", "audio song background ogg" },
    { BP_MUSIC_STOP, "Stop Music", BC_SOUND, "Stops the music that is playing.", "audio song silence" },

    { BP_SEND, "Send Event", BC_MESSAGES, "Sends an event to one object. If its blueprint has an On Event with the same name, that runs right away. Value is a number to send along.", "custom message signal call tell trigger" },
    { BP_SENDALL, "Send Event To Everyone", BC_MESSAGES, "Sends an event to every object in the scene. All those with an On Event of this name run it. Value is a number to send along.", "broadcast custom message signal all" },
    { BP_CALLON, "Call On Object", BC_MESSAGES, "Runs a function of another object's blueprint and gives you its answer. Pick the blueprint and the function on the right.", "function direct other blueprint ask result" },

    { BP_MOVETO, "Walk To", BC_WALKING, "Makes an object find its way to a spot, round walls, inside a Nav Area. In 3D, Y is the height to stand at. With nothing wired in: this object.", "navigation move path go ai pathfinding" },
    { BP_FOLLOW, "Follow", BC_WALKING, "Makes an object keep walking after Target, stopping at the distance set in its Navigation settings.", "navigation chase ai pathfinding enemy" },
    { BP_PATROL, "Patrol", BC_WALKING, "Makes an object walk its route of waypoints from the first one. The route is set in its Navigation settings.", "navigation guard route ai waypoint" },
    { BP_WANDER, "Wander", BC_WALKING, "Makes an object walk to a random spot it can reach, within Radius meters.", "navigation random roam ai" },
    { BP_NAVSTOP, "Stop Walking", BC_WALKING, "Makes an object stop where it is.", "navigation halt ai stay" },
    { BP_NAVSTATUS, "Walking Status", BC_WALKING, "Whether an object is walking or has arrived, and how far it still has to go.", "navigation moving arrived distance ai" },
    { BP_SENSES, "What It Senses", BC_WALKING, "What an object with Senses on knows: can it see its target, its state (0 calm, 1 suspicious, 2 alert, 3 searching), who the target is, and how sure it is from 0 to 1.", "sight see hear detect ai enemy vision" },
    { BP_NOISE, "Make Noise", BC_WALKING, "Makes a noise at a spot. Objects with Senses on hear it within Radius meters, less through walls. The player hears nothing.", "sound alert ai hear distract" },

    { BP_ANIMPLAY, "Play Animation", BC_ANIM, "Plays an animation of a model, blending over from what it was doing. Give the name of a clip, or of a state in its graph.", "clip state model character" },
    { BP_ANIMVALUE, "Set Animation Value", BC_ANIM, "Sets a value the model's state graph watches, such as speed.", "parameter blend state model" },
    { BP_ANIMTRIGGER, "Trigger Animation", BC_ANIM, "Fires a trigger of the model's state graph once, such as jump.", "state model jump attack" },
    { BP_MOTION, "Play Keyframes", BC_ANIM, "Plays the keyframes set on an object. Backward runs them back to the start, like a door that closes.", "motion timeline door move" },

    { BP_MATH, "Math", BC_MATH, "Adds, subtracts, multiplies or divides two numbers.", "add subtract multiply divide plus minus times calculate + - * /" },
    { BP_RANDOM, "Random Number", BC_MATH, "A new random number between Min and Max each time it is read.", "chance dice luck" },
    { BP_CLAMP, "Keep Between", BC_MATH, "Gives Value back, but never less than Min or more than Max.", "clamp limit range min max" },
    { BP_LERP, "Blend", BC_MATH, "A number part of the way from A to B: Blend of 0 gives A, 1 gives B, 0.5 the middle.", "lerp mix interpolate between" },
    { BP_FUNC2, "Smallest / Largest / Power", BC_MATH, "The smaller or larger of two numbers, one to the power of the other, what is left after dividing, or the angle of a direction.", "min max pow modulo remainder atan2 angle" },
    { BP_FUNC1, "Round, Sine And More", BC_MATH, "One number in, one out: drop the minus sign, square root, round, sine, cosine and more. Angles are in degrees.", "abs sqrt floor ceil sin cos tan negate math function" },
    { BP_DT, "Time Since Last Frame", BC_MATH, "The seconds since the last frame, about 0.016. Multiply a speed by it to move the same on every computer.", "delta time dt seconds" },

    { BP_COMPARE, "Compare Numbers", BC_LOGIC, "True when A and B compare this way.", "equal greater less than bigger smaller same" },
    { BP_LOGIC, "And / Or", BC_LOGIC, "Puts two true/false answers together. And: both are true. Or: at least one is. Only One: exactly one is.", "both either xor combine bool" },
    { BP_NOT, "Not", BC_LOGIC, "Turns true into false and false into true.", "opposite invert bool" },

    { BP_JOIN, "Join Text", BC_TEXT, "Puts text B straight after text A.", "append combine add string concat" },
    { BP_TOTEXT, "Number To Text", BC_TEXT, "Turns a number into text, so you can show or join it.", "string convert format score" },

    { BP_GETVAR, "Get Value", BC_VALUES, "Reads one of this blueprint's values. Until something sets it, you get what it starts at.", "variable read" },
    { BP_SETVAR, "Set Value", BC_VALUES, "Changes one of this blueprint's values. Each object has its own copy.", "variable write store save remember" },

    { BP_SAVEGAME, "Save Game", BC_SAVING, "Writes a numbered save: the scene, every saved value, and all objects with Keep in saves ticked.", "store write progress checkpoint slot file" },
    { BP_LOADGAME, "Load Game", BC_SAVING, "Goes back to a numbered save: opens its scene and puts everything as it was. No Save runs when there is none.", "restore continue read slot file" },
    { BP_SAVENUM, "Save Number", BC_SAVING, "Remembers a number under a name, such as coins. In the saved game it is written by Save Game. A setting is kept for every save, by itself.", "store keep remember write value setting score" },
    { BP_SAVEDNUM, "Saved Number", BC_SAVING, "Reads a number that Save Number remembered. If None is what you get when there is none yet.", "load read value setting score" },
    { BP_SAVETEXT, "Save Text", BC_SAVING, "Remembers text under a name. In the saved game it is written by Save Game. A setting is kept for every save, by itself.", "store keep remember write value setting string" },
    { BP_SAVEDTEXT, "Saved Text", BC_SAVING, "Reads text that Save Text remembered. If None is what you get when there is none yet.", "load read value setting string" },
    { BP_SAVEINFO, "Is There A Save?", BC_SAVING, "Whether a numbered save exists, and when it was made. For a Continue button.", "exists slot continue date time" },
    { BP_DELSAVE, "Delete Save", BC_SAVING, "Removes a numbered save.", "erase remove slot" },
    { BP_FORGET, "Forget Saved Values", BC_SAVING, "Empties the saved values in memory, for a new game. Saves on the disk and settings stay.", "clear reset new game" },

    { BP_CALL, "Call Function", BC_FUNCTIONS, "Runs one of this blueprint's functions. Result is what it returns.", "run" },
    { BP_RETURN, "Return", BC_FUNCTIONS, "Ends the function and sends this number back.", "result answer end" },
    { BP_ENTRY, "Function", BC_FUNCTIONS, "Where the function starts.", "entry" },

    { BP_USE, "My Node", BC_MYNODES, "One of your own nodes. Open it to see what is inside. Changing it changes it everywhere it is used.", "custom macro reuse collapsed" },
    { BP_NODEIN, "Inputs", BC_MYNODES, "What comes into this node. Every pin here is a pin on the left of the finished node.", "start" },
    { BP_NODEOUT, "Outputs", BC_MYNODES, "What goes out of this node. Every pin here is a pin on the right of the finished node.", "end result" },

    { BP_COMMENT, "Comment", BC_NOTES, "A note box behind the nodes. Drag its title to move it with everything inside, or its corner to resize it.", "note group label box frame" },
    { BP_REROUTE, "Wire Bend", BC_NOTES, "A bend in a wire, to lead it round other nodes. Double-click a wire to add one.", "reroute knot dot" },
};

const BpKindInfo* kind_info(int kind) {
    static const BpKindInfo* at[256] = {};
    static bool ready = false;
    if (!ready) {
        for (const BpKindInfo& k : kBpKinds) at[k.kind] = &k;
        ready = true;
    }
    return kind > 0 && kind < 256 ? at[kind] : nullptr;
}

const char* kind_name_of(int kind) {
    const BpKindInfo* k = kind_info(kind);
    return k ? k->name : "";
}

/* What a pin is called on screen. Files, scripts and agent tools keep the
   short names, so these can be plain words. */
const char* pin_word(int kind, const char* name) {
    struct Word { int kind; const char* from; const char* to; };
    static const Word words[] = {
        { BP_COLOR, "r", "red" }, { BP_COLOR, "g", "green" }, { BP_COLOR, "b", "blue" },
        { BP_VISIBLE, "on", "show" },
        { BP_LOOK, "yaw", "turn" }, { BP_LOOK, "pitch", "tilt" },
        { BP_HIT, "hit", "touching" }, { BP_HIT, "miss", "not touching" }, { BP_HIT, "entity", "object" },
        { BP_LERP, "t", "blend" },
        { BP_WALK, "ground", "on ground" }, { BP_WALK, "yaw", "facing" },
        { BP_VIEW, "yaw", "facing" }, { BP_VIEW, "pitch", "tilt" },
        { BP_FADE, "alpha", "opacity" },
        { BP_SCENE, "path", "scene" }, { BP_SFX, "path", "sound" }, { BP_MUSIC, "path", "music" },
        { BP_FLIPFLOP, "is a", "was a" },
        { BP_AXIS, "axis", "direction" },
        { BP_KEY, "pressed", "held" }, { BP_MOUSE, "down", "held" },
        { BP_SENSES, "awareness", "how sure" },
        { BP_CALLON, "entity", "object" },
        { 0, "entity", "object" },
        { 0, "sec", "seconds" }, { 0, "dt", "seconds" },
        { 0, "vx", "speed x" }, { 0, "vy", "speed y" },
        { 0, "rot", "rotation" }, { 0, "set rot", "set rotation" },
        { 0, "w", "width" }, { 0, "h", "height" },
        { 0, "radius m", "radius (m)" },
        { 0, "bool", "true / false" }, { 0, "float", "number" },
    };
    for (const Word& w : words)
        if ((w.kind == 0 || w.kind == kind) && std::strcmp(w.from, name) == 0) return w.to;
    return name;
}
