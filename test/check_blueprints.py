"""Builds every blueprint node and every ready-made example with NexaC.

    python test/check_blueprints.py            the engine in build/
    python test/check_blueprints.py --engine <folder> --jobs 4

Run it after a change to the blueprint nodes, the script functions they use,
or NexaC. Build the engine first. It opens no window, works on Windows and
Linux, and leaves nothing behind.

Each node is tried with all of its choices, once with nothing wired into it and
once with every input wired; every output is used. A node this file does not
know how to try is an error, so a new one can't be forgotten.
"""
import argparse
import concurrent.futures as cf
import ctypes
import json
import os
import pathlib
import re
import shutil
import subprocess
import sys
import tempfile
import time

ROOT = pathlib.Path(__file__).resolve().parent.parent
WIN = os.name == "nt"
EXAMPLES = ["door", "pickup", "enemy", "moving_platform", "player"]

# Something that gives a value of each type: (node, its output pin).
SOURCE = {"bool": ("mouse", 0), "float": ("random", 2), "text": ("join_text", 2), "entity": ("self", 0)}
# Tried in blueprints of their own (extra_blueprints), or without pins.
SPECIAL = {"init", "update", "comment", "call", "return", "function_entry", "call_on_object",
           "get_value", "set_value", "my_node", "inputs", "outputs"}
FIELDS = {"on_action": {"action": "Jump"}, "action": {"action": "Jump"}, "action_text": {"action": "Jump"},
          "change_control": {"action": "Jump"}, "on_event": {"event": "go"}, "send_event": {"event": "go"},
          "send_event_to_all": {"event": "go"}}


class Trouble(Exception):
    pass


class Engine:
    def __init__(self, folder, project):
        name = folder / ("engine.dll" if WIN else "libengine.so")
        if not name.exists():
            raise Trouble(f"{name} is missing: build the engine first")
        if WIN:
            os.add_dll_directory(str(folder))
        self.lib = ctypes.CDLL(str(name))
        if not hasattr(self.lib, "engine_bp_request"):
            raise Trouble(f"{name} is older than this check: build the engine first")
        self.lib.engine_bp_request.restype = ctypes.c_char_p
        self.lib.engine_project_open.argtypes = self.lib.engine_scene_load.argtypes = self.lib.engine_bp_request.argtypes = [ctypes.c_char_p]
        self.project = project
        if not self.lib.engine_project_open(str(project).encode()):
            raise Trouble("the engine could not open the test project")

    def open_scene(self, name):
        path = self.project / "scenes" / (name + ".scene")
        if not self.lib.engine_scene_load(str(path).encode()):
            raise Trouble("the engine could not open the test scene")

    def ask(self, cmd, **args):
        got = json.loads(self.lib.engine_bp_request(json.dumps({"cmd": cmd, **args}).encode()))
        if not got.get("ok"):
            raise Trouble(f"{cmd}: {got.get('error', got)}")
        if got.get("warnings"):
            raise Trouble(f"{cmd}: {got['warnings']}")
        return got

    def script(self, name):
        self.ask("bp_build", path=name)
        return (self.project / "scripts" / (name + ".nxa")).read_text(encoding="utf-8")


def graph_for(node, wired):
    """All choices of one node, one after the other, from Every Frame."""
    nodes = [{"id": "start", "type": "update"}]
    links = []
    at = "start.0"

    def add(kind, **fields):
        nodes.append({"id": f"x{len(nodes)}", "type": kind, **fields})
        return nodes[-1]["id"]

    def use(src, pin, kind):
        nonlocal at
        if kind == "bool":
            i = add("branch")
            links.extend([f"{src}.{pin} > {i}.1", f"{at} > {i}.0"])
            at = f"{i}.2"
        elif kind == "entity":
            i = add("send_event", event="go")
            links.extend([f"{src}.{pin} > {i}.to", f"{at} > {i}.0"])
            at = f"{i}.then"
        else:
            if kind == "float":
                text = add("number_to_text")
                links.append(f"{src}.{pin} > {text}.0")
                src, pin = text, "text"
            i = add("log")
            links.extend([f"{src}.{pin} > {i}.1", f"{at} > {i}.0"])
            at = f"{i}.2"

    choice = node.get("choice")
    for value in choice["values"] if choice else [None]:
        fields = dict(FIELDS.get(node["type"], {}))
        if choice:
            fields[choice["field"]] = value
        me = add(node["type"], **fields)
        pins = node["pins"]
        if node["type"] == "reroute":                      # its pins are what it carries
            pins = [dict(p, type=value) for p in pins]
        steps_in = [p for p in pins if p["dir"] == "in" and p["type"] == "exec"]
        steps_out = [p for p in pins if p["dir"] == "out" and p["type"] == "exec"]
        values = [p for p in pins if p["dir"] == "out" and p["type"] != "exec"]
        if wired:
            for p in pins:
                if p["dir"] == "in" and p["type"] != "exec":
                    kind, out = SOURCE[p["type"]]
                    links.append(f"{add(kind)}.{out} > {me}.{p['id']}")
        if steps_in:
            links.append(f"{at} > {me}.{steps_in[0]['id']}")
        after = None
        for step in steps_out or [None]:
            if step:
                at = f"{me}.{step['id']}"
            for p in values:
                use(me, p["id"], p["type"])
            after = after or at
        at = after
    return {"nodes": nodes, "links": links}


def extra_blueprints(e):
    """Values, functions, calls between blueprints, a node of its own, examples."""
    made = {}
    kinds = ["bool", "float", "text"]
    e.ask("bp_create", name="values")
    nodes, links, at = [{"id": "u", "type": "update"}], [], "u.0"
    for kind in kinds:
        for shown in (True, False):
            name = f"{kind}{int(shown)}"
            e.ask("bp_set_variable", path="values", name=name, type=kind, inspector=shown)
            src, out = SOURCE[kind]
            nodes += [{"id": "g" + name, "type": "get_value", "variable": name},
                      {"id": "s" + name, "type": "set_value", "variable": name}, {"id": "r" + name, "type": src}]
            links += [f"{at} > s{name}.0", f"r{name}.{out} > s{name}.1"]
            at = f"s{name}.2"
            nodes.append({"id": "c" + name, "type": "branch" if kind == "bool" else "log"})
            pin = f"g{name}.0"
            if kind == "float":
                nodes.append({"id": "t" + name, "type": "number_to_text"})
                links.append(f"{pin} > t{name}.0")
                pin = f"t{name}.text"
            links += [f"{at} > c{name}.0", f"{pin} > c{name}.1"]
            at = f"c{name}.2"
    e.ask("bp_set", path="values", event={"nodes": nodes, "links": links})
    made["get_value, set_value"] = e.script("values")

    e.ask("bp_create", name="calls")
    e.ask("bp_set_function", path="calls", name="Twice", args=["n"],
          nodes=[{"id": "f", "type": "function_entry"}, {"id": "m", "type": "math", "operation": "multiply"},
                 {"id": "r", "type": "return"}],
          links=["f.exec > r", "f.n > m.a", "m.result > r.result"])
    e.ask("bp_set", path="calls", event={
        "nodes": [{"id": "u", "type": "update"}, {"id": "m", "type": "mouse"}, {"id": "n", "type": "not"},
                  {"id": "b", "type": "branch"}, {"id": "c", "type": "call", "function": "Twice"}, {"id": "s", "type": "self"},
                  {"id": "o", "type": "call_on_object", "blueprint": "calls", "function": "Twice"},
                  {"id": "t", "type": "number_to_text"}, {"id": "l", "type": "log"},
                  {"id": "t2", "type": "number_to_text"}, {"id": "l2", "type": "log"}, {"id": "k", "type": "comment", "text": "Hi"}],
        "links": ["u > b", "m.0 > n.0", "n.1 > b.1", "b.true > c", "c.then > l", "c.result > t.value", "t.text > l.text",
                  "l > o", "s.0 > o.entity", "o.then > l2", "o.result > t2.value", "t2.text > l2.text"]})
    made["call, call_on_object, return"] = e.script("calls")
    ids = [n["id"] for n in e.ask("bp_get", path="calls", compact=True)["event"]["nodes"] if n["type"] in ("mouse", "not", "branch")]
    e.ask("bp_collapse", path="calls", ids=ids, name="Clicked")
    made["my_node, inputs, outputs"] = e.script("calls")
    for scene in ("2d", "3d"):                             # an example can differ between them
        e.open_scene(scene)
        for name in EXAMPLES:
            e.ask("bp_create", name=f"{name}_{scene}", example=name)
            made[f"example {name} in {scene.upper()}"] = e.script(f"{name}_{scene}")
    return made


def compile_script(folder, name, text, engine):
    """The errors NexaC gives, or nothing when it builds."""
    src, out = folder / (name + ".nxa"), folder / (name + (".dll" if WIN else ".so"))
    src.write_text(text, encoding="utf-8", newline="\n")
    lib = engine / ("engine.lib" if WIN else "libengine.so")
    run = subprocess.run([shutil.which("NexaC"), str(src), "--dll" if WIN else "--shared", "--export-own", "--link", str(lib), "-p", "-o", str(out)],
                         cwd=folder, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                         text=True, errors="replace", timeout=300)
    built = out.exists() and run.returncode == 0
    out.unlink(missing_ok=True)
    if built:
        return []
    said = []
    for line in run.stdout.splitlines():
        got = re.search(r"(?:\.nxa: |\berror: )(.*)", line)
        if not got:
            continue
        what = got.group(1).strip()
        at = re.search(r"at line (\d+)$", what)
        if at and int(at.group(1)) <= text.count("\n"):       # the line of the script it is about
            what += ": " + text.split("\n")[int(at.group(1)) - 1].strip()
        if what not in said:
            said.append(what)
    return said[:3] or ["NexaC failed: " + run.stdout.strip()[-300:]]


def split_script(text):
    """The part every script starts with, and the part of its own."""
    cut = text.index("fn bp_start()")
    head = re.sub(r"^// EYESCIRE_BLUEPRINT .*\n", "", text[:cut])
    return head, text[cut:]


def merge(parts):
    head = parts[0][1][0]
    out = [head]
    for i, (_, (_, body)) in enumerate(parts):
        for fn in set(re.findall(r"^fn (\w+)", body, re.M)):
            body = re.sub(rf"\b{fn}\b", f"{fn}_{i}", body)
        out.append(body)
    return "\n".join(out) + "\nfn script_init() {}\nfn script_update() {}\n"


def main():
    ask = argparse.ArgumentParser(description="Builds every blueprint node and example.")
    ask.add_argument("--engine", type=pathlib.Path, default=ROOT / "build", help="folder with the engine library")
    ask.add_argument("--jobs", type=int, default=max(2, min(6, (os.cpu_count() or 4) - 2)), help="compiles at the same time")
    opt = ask.parse_args()
    engine = opt.engine.resolve()
    began = time.time()
    if not shutil.which("NexaC"):
        raise Trouble("NexaC is not in PATH")
    work = pathlib.Path(tempfile.mkdtemp(prefix="eyescire-bp-"))
    failed = {}
    try:
        project = work / "project"
        for d in ("scenes", "scripts", "assets"):
            (project / d).mkdir(parents=True)
        (project / "project.eye").write_text("EYESCIRE_PROJECT 1\nNAME Check\nSTART scenes/2d.scene\nSCENE scenes/2d.scene\n")
        (project / "scenes" / "2d.scene").write_text("EYESCIRE_SCENE 9\nNEXT_ID 1\n")
        (project / "scenes" / "3d.scene").write_text("EYESCIRE_SCENE 9\nNEXT_ID 1\nRENDER 3D\n")
        e = Engine(engine, project)
        scripts = {}
        types = e.ask("bp_node_types")["types"]
        e.ask("bp_create", name="node")
        for t in types:
            if t["type"] in SPECIAL:
                continue
            for wired in (False, True):
                what = f"{t['type']} ({t['name']}), {'inputs wired' if wired else 'nothing wired'}"
                try:
                    e.ask("bp_set", path="node", event=graph_for(t, wired))
                    scripts[what] = e.script("node")
                except (Trouble, KeyError) as x:
                    failed[what] = [f"could not make the blueprint: {x}"]
        scripts.update(extra_blueprints(e))

        together, alone = {}, []
        for what, text in scripts.items():
            head, body = split_script(text)
            together.setdefault(head, []).append((what, (head, body)))
        groups = []
        for parts in together.values():
            if len(parts) == 1:
                alone.append(parts[0][0])
            else:
                n = min(opt.jobs, len(parts) // 8 + 1)
                groups += [parts[i::n] for i in range(n)]

        count = 0

        def number():
            nonlocal count
            count += 1
            return f"s{count}"

        def try_group(parts):
            """Halves a group that fails until the broken ones are left."""
            if len(parts) == 1:
                what = parts[0][0]
                return {what: err} if (err := compile_script(work, number(), scripts[what], engine)) else {}
            if not compile_script(work, number(), merge(parts), engine):
                return {}
            half = len(parts) // 2
            found = {**try_group(parts[:half]), **try_group(parts[half:])}
            return found or {" + ".join(p[0] for p in parts): ["builds alone but not together"]}

        with cf.ThreadPoolExecutor(opt.jobs) as pool:
            # A mistake on purpose: it has to be noticed, or the check proves nothing.
            broken = next(iter(scripts.values())).replace("fn script_init() {", "fn script_init() {\n    let no: bool = bp_every(1);", 1)
            trap = pool.submit(compile_script, work, "trap", broken, engine)
            for job in [pool.submit(try_group, g) for g in groups + [[(w, None)] for w in alone]]:
                failed.update(job.result())
            if not trap.result():
                raise Trouble("a script with a mistake in it was built, so this check can't be trusted")
        for what, why in sorted(failed.items(), key=lambda f: ("inputs wired" in f[0], f[0])):
            print("FAIL ", what)
            for line in why:
                print("        " + line)
        tried = len(scripts) + sum(1 for w in failed if w not in scripts)
        nodes = len(types)
        print(f"{'FAILED' if failed else 'all good'}: {nodes} nodes and {len(EXAMPLES)} examples, {tried} blueprints, "
              f"{len(failed)} broken, {time.time() - began:.0f} s")
        return 1 if failed else 0
    finally:
        shutil.rmtree(work, ignore_errors=True)


if __name__ == "__main__":
    try:
        code = main()
    except Trouble as x:
        print("The check could not run:", x)
        code = 2
    sys.stdout.flush()
    os._exit(code)      # the engine library has no window to close
