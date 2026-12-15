"""Exercise the installed-style CLI over loopback with ephemeral ports."""
import json
import subprocess
import sys

cli = sys.argv[1]
server = subprocess.Popen(
    [cli, "serve", "--local", "--http", "0", "--osc", "0", "--seconds", "15"],
    stdout=subprocess.PIPE, text=True,
)
try:
    port = next(line.split()[-1] for line in server.stdout if "OSCQuery on HTTP" in line)

    def call(command, *args, expected=0):
        result = subprocess.run([cli, command, "127.0.0.1", port, *args],
                                capture_output=True, text=True, timeout=5)
        if result.returncode != expected:
            raise RuntimeError((result.args, result.returncode, result.stderr))
        return result.stdout

    path = "/timecode/run"
    nodes = [json.loads(line) for line in call("browse", "--json").splitlines()]
    assert path in {node["path"] for node in nodes}
    call("set", path, "true")
    assert json.loads(call("get", path, "--json"))["value"] == [True]
    call("set", path, "invalid", expected=1)
    assert json.loads(call("get", path, "--json"))["value"] == [True]
    call("get", "/missing", expected=1)
finally:
    if server.poll() is None:
        server.terminate()
    server.wait(timeout=5)

# A project starts without any application or GUI process declaring its controls.
from pathlib import Path
from tempfile import TemporaryDirectory

with TemporaryDirectory() as folder:
    file = Path(folder) / "show.json"
    file.write_text(json.dumps({
        "version": 2,
        "ranges": {"/mix/level": [0, 100]},
        "state": {"values": {"/mix/level": [25], "/mix/on": [True], "/name": ["Front"]}},
    }), encoding="utf-8")
    server = subprocess.Popen(
        [cli, "project", str(file), "--local", "--seconds", "12"],
        stdout=subprocess.PIPE, text=True,
    )
    try:
        port = str(json.loads(server.stdout.readline())["http"])
        assert json.loads(call("get", "/mix/level", "--json"))["value"] == [25]
        assert json.loads(call("get", "/mix/on", "--json"))["value"] == [True]
        assert json.loads(call("get", "/name", "--json"))["value"] == ["Front"]
        call("set", "/mix/level", "75")
        assert json.loads(call("get", "/mix/level", "--json"))["value"] == [75]
    finally:
        if server.poll() is None:
            server.terminate()
        server.wait(timeout=5)
