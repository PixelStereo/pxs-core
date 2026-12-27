"""The programs as a user runs them: command lines, project files, and one application driving another. Only loopback and free ports.

    programs.py DIRECTORY-OF-pxs-headless DIRECTORY-OF-THE-APPS [SCENARIO]...
"""
import json
import os
import signal
import socket
import struct
import subprocess
import sys
import tempfile
import time
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

WINDOWS = os.name == "nt"
PATIENCE = 10  # never slept: how long before something that does not come is a failure
HEADLESS_DIR, APPS_DIR = Path(sys.argv[1]), Path(sys.argv[2])


def program(name):
    return str((HEADLESS_DIR if name == "headless" else APPS_DIR) / f"pxs-{name}")


def call(name, *args, expected=0):
    """Runs a command to its end; its output (its errors, when it is to fail)"""
    done = subprocess.run([program(name), *map(str, args)], capture_output=True, text=True, encoding="utf-8", timeout=PATIENCE)
    assert done.returncode == expected, (name, args, done.returncode, done.stdout, done.stderr)
    return done.stderr if expected else done.stdout


def until(read, wanted):
    """Reads until it is what is wanted"""
    end = time.monotonic() + PATIENCE
    while not wanted(seen := read()):
        assert time.monotonic() < end, f"still {seen!r}"
    return seen


class App:
    """A program that runs, seen through the other commands: get, set. Leaving it interrupts it, as Ctrl-C does"""

    def __init__(self, name, *args, local=True):
        flags = subprocess.CREATE_NEW_PROCESS_GROUP if WINDOWS else 0
        words = [program(name), *map(str, args), *(["--local"] if local else []), "--seconds", "60"]
        self.process = subprocess.Popen(words, stdout=subprocess.PIPE, text=True, encoding="utf-8", creationflags=flags)
        self.http = self.osc = 0

    def __enter__(self):
        for line in self.process.stdout:
            if line.startswith("{"):  # pxs-headless project
                ports = json.loads(line)
                self.osc, self.http = ports["osc"], ports["http"]
            elif "OSCQuery on HTTP" in line:  # "OSC on UDP 1, OSCQuery on HTTP 2"
                self.osc, self.http = int(line.split(",")[0].split()[-1]), int(line.split()[-1])
            if self.http:
                return self
        raise AssertionError(f"{self.process.args} did not start: {self.process.wait()}")

    def __exit__(self, kind, *_):
        if self.process.poll() is None:
            self.process.send_signal(signal.CTRL_BREAK_EVENT if WINDOWS else signal.SIGTERM)
        try:
            status = self.process.wait(PATIENCE)
        except subprocess.TimeoutExpired:
            self.process.kill()
            raise
        finally:
            self.process.stdout.close()
        assert kind or status == 0, (self.process.args, status)

    def get(self, path):
        return json.loads(call("headless", "get", "127.0.0.1", self.http, path, "--json"))["value"][0]

    def set(self, path, value=1, expected=0):
        return call("headless", "set", "127.0.0.1", self.http, path, value, expected=expected)

    def becomes(self, path, value):
        until(lambda: self.get(path), lambda seen: seen == value or (isinstance(value, float) and abs(seen - value) < 1e-4))

    def send(self, address, value):
        """A float over OSC, as any other software sends it"""
        def text(s):
            return s.encode() + b"\0" * (4 - len(s) % 4)
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as out:
            out.sendto(text(address) + text(",f") + struct.pack(">f", value), ("127.0.0.1", self.osc))


class Stage:
    """What the lights receive: an Art-Net node"""

    def __init__(self):
        self.socket = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.socket.bind(("127.0.0.1", 0))
        self.socket.settimeout(PATIENCE)
        self.port = self.socket.getsockname()[1]

    def __enter__(self):
        return self

    def __exit__(self, *_):
        self.socket.close()

    def levels(self, count=4):
        packet = self.socket.recv(2048)
        assert packet[:10] == b"Art-Net\0\0\x50", packet[:10]
        return list(packet[18:18 + count])

    def shows(self, *levels):
        return until(lambda: self.levels(len(levels)), lambda seen: seen == list(levels))


def edit(file, change):
    project = json.loads(file.read_text(encoding="utf-8"))
    change(project)
    file.write_text(json.dumps(project), encoding="utf-8")


def console_project(folder, stage, *words):
    """A project made by the command line, then its output sent to this stage"""
    file = folder / "console.json"
    call("dmx-console", "--artnet", "127.0.0.1", "--fixture", "front", 1, 1, "dimmer,red", "--fixture", "back", 1, 3, "dimmer,pan:16",
         *words, "--save", file, "--local", "--seconds", 0.01)
    edit(file, lambda p: p["outputs"][0].update(port=stage.port))
    return file


# ---- the scenarios


def wrong_command_lines(folder):
    for name, line in [
        ("headless", ""), ("headless", "serve --osc 65536"), ("headless", "serve --http -1"), ("headless", "serve --seconds nan"),
        ("headless", "serve --rate 26"), ("headless", "discover --seconds 1e30"), ("headless", "browse localhost 10abc"),
        ("headless", "get localhost 0 /value"), ("headless", "set localhost 1234 /value"), ("headless", "project"),
        ("headless", "project missing --seconds nan"), ("headless", "link localhost 1 localhost 2 /from"), ("headless", "link a 1 b 0 /a /b"),
        ("timecode-server", "--osc"), ("timecode-server", "--unknown"),
        ("dmx-console", ""), ("dmx-console", "--project a.json --artnet 127.0.0.1"), ("dmx-console", "--artnet 127.0.0.1 --cc 128 /master"),
        ("dmx-console", "--smooth 1"), ("cue-player", "--channels 0"), ("cue-player", "--rate 12"),
    ]:
        assert "usage:" in call(name, *line.split(), expected=2), (name, line)
    for line, why in [
        ("--artnet nowhere", ""), ("--artnet 127.0.0.1 --fixture a 1 512 red,green", ""), ("--fixture a 1 1 red", "name its output"),
        ("--artnet 127.0.0.1 --map /a /nothing", "nothing at /nothing"),
        ("--sacn 127.0.0.1 --fixture a 0 1 dimmer", "sACN has universes 1 to 63999"),
        ("--artnet 127.0.0.1 --fixture a 32768 1 dimmer", "Art-Net has universes 0 to 32767"),
    ]:
        said = call("dmx-console", *line.split(), expected=2)
        assert said.strip() and "usage:" not in said and why in said, (line, said)
    both = subprocess.run([program("dmx-console"), *"--artnet 127.0.0.1 --fixture a 1 1 red --fixture b 1 1 red --local --seconds 0.01".split()],
                          capture_output=True, text=True, timeout=PATIENCE)
    assert both.returncode == 0 and "a and b are both on channel 1 of universe 1" in both.stderr, both  # said, not refused
    assert "not a timecode" in call("timecode-server", "--start", "25:00:00:00", expected=2)


def wrong_projects(folder):
    file = folder / "wrong.json"
    for text in ["", "{", "[]", '{"version": 2}', '{"version":"unsupported","state":{"values":{}}}', "[" * 100000]:
        file.write_text(text, encoding="utf-8")
        call("headless", "project", file, "--local", "--seconds", 0.05, expected=1)
        call("dmx-console", "--project", file, "--local", "--seconds", 0.05, expected=1)
        call("cue-player", "--project", file, "--local", "--seconds", 0.05, expected=1)
        assert file.read_text(encoding="utf-8") == text  # never written over
    deep = "[" * 200000 + "]" * 200000
    file.write_text('{"version":1,"outputs":[],"app":{},"patch":' + deep + "}", encoding="utf-8")
    call("dmx-console", "--project", file, "--local", "--seconds", 0.05, expected=1)
    file.write_text('{"version":1,"app":{},"cues":' + deep + "}", encoding="utf-8")
    call("cue-player", "--project", file, "--local", "--seconds", 0.05, expected=1)
    call("dmx-console", "--project", folder / "missing.json", expected=1)
    call("headless", "project", folder, "--local", "--seconds", 0.05, expected=1)  # a folder is not a project
    call("dmx-console", "--project", folder, "--local", "--seconds", 0.05, expected=1)
    call("cue-player", "--project", folder, "--local", "--seconds", 0.05, expected=1)
    nowhere = folder / "no folder" / "show.json"
    assert "cannot write" in call("dmx-console", "--artnet", "127.0.0.1", "--save", nowhere, expected=1)


def a_project_without_an_application(folder):
    file = folder / "Façade d'été.json"  # Windows gives the words of a command line in its own code page unless told otherwise
    values = {"/mix/level": [25], "/mix/on": [True], "/name": ["Façade"]}
    file.write_text(json.dumps({"version": 2, "ranges": {"/mix/level": [0, 100]}, "state": {"values": values}}), encoding="utf-8")
    with App("headless", "project", file) as app:
        assert [app.get(path) for path in values] == [25, True, "Façade"]
        app.set("/mix/level", 75)
        app.becomes("/mix/level", 75)
        app.set("/mix/level", "loud", expected=1)
        app.set("/missing", expected=1)
        assert "no value" in call("headless", "get", "127.0.0.1", app.http, "/missing", expected=1)


def a_timecode_is_watched_and_driven(folder):
    with App("timecode-server", "--start", "10:00:00:00") as server:
        listed = [json.loads(line)["path"] for line in call("headless", "browse", "127.0.0.1", server.http, "--json").splitlines()]
        assert {"/timecode", "/timecode/run"} <= set(listed)
        assert server.get("/timecode") == "10:00:00:00"

        def heard():
            said = call("headless", "browse", "127.0.0.1", server.http, "--listen", "/timecode", "--set", "/timecode/run", "true", "--seconds", 0.8)
            return [line.split(" = ")[1] for line in said.splitlines() if line.startswith("/timecode = ")]

        times = until(heard, lambda times: len(set(times)) >= 5)
        assert times == sorted(times), times
        server.set("/timecode/run", "perhaps", expected=1)
        assert server.get("/timecode/run") is True
        server.set("/timecode/run", "false")
        server.becomes("/timecode/run", False)
        server.set("/timecode/locate")
        server.becomes("/timecode", "10:00:00:00")


def a_console_plays_its_project(folder):
    with Stage() as stage:
        file = console_project(folder, stage, "--map", "/desk/1", "/front/dimmer", "--smooth", 0.3)
        edit(file, lambda p: p["app"]["interactions"]["interactions"][0].update(takeover="jump"))
        with App("dmx-console", "--project", file, "--save", file) as console:
            stage.shows(0, 0, 0)
            console.send("/desk/1", 0.1)  # another software's fader, through the mapping and its filter, which starts at what it is given
            stage.shows(26)
            console.send("/desk/1", 1.0)
            rise = [stage.levels(1)[0]]
            until(lambda: rise.append(stage.levels(1)[0]) or rise[-1], lambda level: level >= 254)
            assert rise == sorted(rise) and any(30 < level < 235 for level in rise), rise
            console.set("/front/red", 0.2)
            console.set("/back/pan", 1)
            stage.shows(255, 51, 0, 255, 255)
            console.set("/preset/store", "look")
            console.set("/master", 0.5)
            stage.shows(128, 51)
            console.set("/blackout", "true")
            stage.shows(0, 51)
            console.set("/front/red", 0)
            stage.shows(0, 0)
        # Again, from what it kept: the levels, the dark, and the preset made meanwhile
        with App("dmx-console", "--project", file) as console:
            assert (console.get("/master"), console.get("/blackout"), console.get("/front/red")) == (0.5, True, 0)
            console.set("/blackout", "false")
            console.set("/master", 1)
            console.set("/preset/recall", "look")
            stage.shows(255, 51, 0, 255, 255)


def a_crash_leaves_the_project(folder):
    with Stage() as stage:
        file = console_project(folder, stage)
        console = App("dmx-console", "--project", file, "--save", file).__enter__()
        kept = file.read_text(encoding="utf-8")
        console.set("/front/red", 1)
        console.process.kill()
        console.process.wait()
        console.process.stdout.close()
        assert file.read_text(encoding="utf-8") == kept
        assert [f.name for f in folder.iterdir()] == [file.name]
        with App("dmx-console", "--project", file) as console:
            assert console.get("/front/red") == 0


def cues_drive_the_console(folder):
    """The whole chain: GO, the cue's fade, a link between two applications, the console's master, the lights"""
    cues = folder / "cues.json"
    with Stage() as stage, App("dmx-console", "--project", console_project(folder, stage)) as console:
        with App("cue-player", "--channels", 2, "--project", cues) as player:
            player.set("/cue/fade", 0.4)
            for name, one, two in [("warm", 1, 0.2), ("dark", 0, 0)]:
                player.set("/channel/1", one)
                player.set("/channel/2", two)
                player.becomes("/channel/2", float(two))
                player.set("/cue/record", name)
            player.becomes("/cue/next", "warm")
        assert [step["description"] for step in json.loads(cues.read_text(encoding="utf-8"))["cues"]["sequences"][0]["steps"]] == ["warm", "dark"]
        with App("cue-player", "--channels", 2, "--project", cues) as player:
            ends = ["127.0.0.1", str(player.http), "127.0.0.1", str(console.http)]
            assert "no value" in call("headless", "link", *ends, "/nothing", "/front/red", expected=1)
            assert "nothing at" in call("headless", "link", *ends, "/channel/1", "/nothing", expected=1)
            link = subprocess.Popen([program("headless"), "link", *ends, "/channel/1", "/front/dimmer", "/channel/2", "/front/red"],
                                    stdout=subprocess.PIPE, text=True)
            try:
                assert "linked" in link.stdout.readline()
                stage.shows(0, 0)
                player.set("/cue/go")
                fade = [stage.levels(1)[0]]
                until(lambda: fade.append(stage.levels(1)[0]) or fade[-1], lambda level: level == 255)
                assert any(0 < level < 255 for level in fade), fade
                stage.shows(255, 51)
                assert (player.get("/cue/current"), player.get("/cue/next")) == ("warm", "dark")
                console.set("/master", 0.5)
                stage.shows(128, 51)
                player.set("/cue/goto", "dark")
                stage.shows(0, 0)
            finally:
                link.kill()
                link.wait()
                link.stdout.close()


def a_project_commands_another(folder):
    """An action kept in a project: what happens in one application sends OSC to another, with no program between them"""
    cues = folder / "cues.json"
    call("cue-player", "--channels", 1, "--project", cues, "--local", "--seconds", 0.01)
    with Stage() as stage, App("dmx-console", "--project", console_project(folder, stage)) as console:
        def sends(value):
            return [{"osc_destination": f"127.0.0.1:{console.osc}", "osc_address": "/front/dimmer", "osc_arguments": [value]}]
        action = {"id": "1", "source": "internal", "source_layer": "0", "source_param": "/channel/1", "mode": "action",
                  "conditions": [{"op": "ge", "a": 0.5}], "if_true": sends(1.0), "if_false": sends(0.4)}
        edit(cues, lambda p: p["app"]["interactions"]["interactions"].append(action))
        with App("cue-player", "--channels", 1, "--project", cues) as player:
            player.set("/channel/1", 0.8)
            stage.shows(255)
            player.set("/channel/1", 0.1)
            stage.shows(102)


def a_timecode_plays_the_cues(folder):
    cues = folder / "scène.json"
    with App("cue-player", "--channels", 1, "--project", cues, "--run") as player:
        player.set("/cue/fade", 0)
        player.set("/channel/1", 0.5)
        player.becomes("/channel/1", 0.5)
        player.set("/cue/record", "timed")  # while the timecode runs: at that time
        until(lambda: player.get("/cue/next") + player.get("/cue/current"), lambda names: names == "timed")
        player.set("/channel/1", 0)
        player.becomes("/channel/1", 0.0)

    def later(project):
        step = project["cues"]["sequences"][0]["steps"][0]
        assert step["at"] > 0, step
        step["at"] = 0.6

    edit(cues, later)
    with App("cue-player", "--channels", 1, "--project", cues, "--run") as player:
        player.becomes("/cue/current", "timed")
        player.becomes("/channel/1", 0.5)
        assert player.get("/timecode") >= "00:00:00:15"


SCENARIOS = [wrong_command_lines, wrong_projects, a_project_without_an_application, a_timecode_is_watched_and_driven,
             a_console_plays_its_project, a_crash_leaves_the_project, cues_drive_the_console, a_project_commands_another,
             a_timecode_plays_the_cues]


def run(scenario):
    start = time.monotonic()
    with tempfile.TemporaryDirectory() as folder:
        try:
            scenario(Path(folder))
        except Exception:  # the others still say what they found
            import traceback
            return f"FAILED {scenario.__name__}\n{traceback.format_exc()}"
    print(f"ok {scenario.__name__} {time.monotonic() - start:.2f} s", flush=True)
    return None


with ThreadPoolExecutor(4) as pool:
    failures = [f for f in pool.map(run, [s for s in SCENARIOS if not sys.argv[3:] or s.__name__ in sys.argv[3:]]) if f]
print("\n".join(failures))
sys.exit(1 if failures else 0)
