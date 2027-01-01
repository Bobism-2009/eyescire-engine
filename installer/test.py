"""Tests release/EyescireSetup.exe: install, update and uninstall.

    python installer/test.py

Everything goes into a temporary folder and under names of its own
(--test-id), so an Eyescire that is installed on this computer is not touched.
"""
import os
import pathlib
import shutil
import subprocess
import sys
import tempfile
import time
import winreg

ROOT = pathlib.Path(__file__).resolve().parent.parent
SETUP = ROOT / "release" / "EyescireSetup.exe"
PAYLOAD = ROOT / "installer" / "payload"
ID = "selftest"
UNINST = r"Software\Microsoft\Windows\CurrentVersion\Uninstall\Eyescire"
APPPATH = r"Software\Microsoft\Windows\CurrentVersion\App Paths\editor-%s.exe" % ID
OWN = r"Software\Eyescire-%s" % ID          # stands in for the user's PATH
PACKAGE = pathlib.Path.home() / ".nexa" / "packages" / ("eyescire-" + ID)
START = pathlib.Path(os.environ["APPDATA"]) / r"Microsoft\Windows\Start Menu\Programs" / f"Eyescire Engine-{ID}.lnk"
VERSION = (ROOT / "installer" / "VERSION").read_text().strip()
failed = 0


def check(what, ok):
    global failed
    print(("ok    " if ok else "FAIL  ") + what)
    if not ok:
        failed += 1


def values(key):
    try:
        with winreg.OpenKey(winreg.HKEY_CURRENT_USER, key) as k:
            return {n: (v, t) for n, v, t in (winreg.EnumValue(k, i) for i in range(winreg.QueryInfoKey(k)[1]))}
    except FileNotFoundError:
        return None


def run(cmd):
    return subprocess.run(cmd, capture_output=True, text=True, timeout=120, stdin=subprocess.DEVNULL)


def files(d):
    return {p.relative_to(d).as_posix() for p in d.rglob("*") if p.is_file()}


def wait_gone(p):
    end = time.time() + 25
    while p.exists() and time.time() < end:
        time.sleep(0.3)
    return not p.exists()


def uninstall():
    # as Windows does it: the command from Apps & features, with no folder given
    return run(values(UNINST + "-" + ID)["QuietUninstallString"][0])


def main():
    real_before, env_before = values(UNINST), values("Environment")
    tmp = pathlib.Path(tempfile.mkdtemp(prefix="eyescire-setup-test-"))
    at = tmp / "My 100% Games" / "Eyescire"
    old_path = r"%USERPROFILE%\tools;C:\Some Tool"
    with winreg.CreateKey(winreg.HKEY_CURRENT_USER, OWN) as k:
        winreg.SetValueEx(k, "Path", 0, winreg.REG_EXPAND_SZ, old_path)
    base = [str(SETUP), "--silent", "--test-id", ID, "--nexa", "0", "--nexium", "0", "--desktop", "0"]
    try:
        r = run(base + ["--dir", str(at)])
        check("installs " + r.stdout.strip(), r.returncode == 0)
        want = {f for f in files(PAYLOAD) if not f.startswith("package/")}
        check("every file is there", files(at) == want | {"Uninstall.exe"})
        same = [f for f in want - {"VERSION"} if (at / f).read_bytes() != (PAYLOAD / f).read_bytes()]
        check("files are unchanged " + str(same or ""), not same)
        check("Nexa package", files(PACKAGE) == files(PAYLOAD / "package"))
        reg = values(UNINST + "-" + ID) or {}
        check("listed in Apps & features", reg.get("DisplayVersion", [""])[0] == VERSION and reg["InstallLocation"][0] == str(at))
        check("Start menu shortcut", START.exists())
        check("PATH entries stay as written", values(OWN)["Path"] == (old_path + ";" + str(at), winreg.REG_EXPAND_SZ))

        # an older version, with what its editor left beside itself
        with winreg.OpenKey(winreg.HKEY_CURRENT_USER, UNINST + "-" + ID, 0, winreg.KEY_SET_VALUE) as k:
            winreg.SetValueEx(k, "DisplayVersion", 0, winreg.REG_SZ, "0.1")
        (at / "engine.dll").write_bytes(b"old")
        (at / "_play_snapshot.scene").write_text("x")
        (at / "eyescire_recent.txt").write_text("x")
        (at / "export/web/scripts").mkdir()
        for old in ("boot.js", "scripts/player.js"):     # the web player of 1.0
            (at / "export/web" / old).write_text("x")
        r = run(base)
        check("old web player is gone", not (at / "export/web/boot.js").exists() and not (at / "export/web/scripts").exists())
        check("updates the copy where it is", r.returncode == 0
              and (at / "engine.dll").read_bytes() == (PAYLOAD / "engine.dll").read_bytes()
              and values(UNINST + "-" + ID)["DisplayVersion"][0] == VERSION)
        check("PATH entry only once", values(OWN)["Path"][0].count(str(at)) == 1)

        (at / "export" / "web" / "mine.txt").write_text("keep me")
        r = uninstall()
        check("uninstalls " + r.stdout.strip(), r.returncode == 0)
        wait_gone(at / "Uninstall.exe")
        time.sleep(1)
        check("only the user's own file is left", files(at) == {"export/web/mine.txt"} if at.exists() else False)
        check("registry entries gone", values(UNINST + "-" + ID) is None and values(APPPATH) is None)
        check("shortcut and package gone", not START.exists() and not PACKAGE.exists())

        shutil.rmtree(at)
        run(base + ["--dir", str(at)])
        uninstall()
        check("a clean uninstall leaves no folder", wait_gone(at))
        check("the real install was not touched", values(UNINST) == real_before and values("Environment") == env_before)
    finally:
        for key in (UNINST + "-" + ID, APPPATH, OWN):
            try:
                winreg.DeleteKey(winreg.HKEY_CURRENT_USER, key)
            except FileNotFoundError:
                pass
        START.unlink(missing_ok=True)
        shutil.rmtree(PACKAGE, ignore_errors=True)
        shutil.rmtree(tmp, ignore_errors=True)
    print("all passed" if not failed else f"{failed} failed")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
