"""OpenCode plugin messages through the same local socket used by the app."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import time

core = Path(sys.argv[1]).resolve()
with tempfile.TemporaryDirectory(dir="/tmp") as work:
    env = dict(os.environ, YK_HOME=work, YK_NO_SOURCE="1", YK_MOCK="1")

    def run(*args, ok=True):
        result = subprocess.run([core, *args], env=env, text=True, capture_output=True, timeout=5)
        assert (result.returncode == 0) == ok, result
        return result.stdout

    def command(*args, ok=True):
        return run("ctl", *args, ok=ok)

    def status():
        return json.loads(command("status"))

    def event(state, turn="turn-a"):
        command("opencode-event", "ses_demo", state, turn)

    def stop():
        command("stop")
        for _ in range(50):
            if not (Path(work) / "yk.sock").exists():
                return
            time.sleep(.05)
        raise AssertionError("background failed to stop")

    run("start")
    try:
        assert not status()["openCodeConnected"]
        command("opencode-heartbeat")
        assert status()["openCodeConnected"]
        command("opencode-event", "broken", "running", ok=False)
        command("opencode-event", "ses_demo", "invalid", ok=False)
        command("event", "ses_demo", "running", "codex-turn")
        event("running")
        command("arm", "oc.ses_demo")
        event("waiting")
        assert status()["agentLights"] == {"codex": True, "opencode": True}
        command("agent-lights", "opencode", "off")
        assert status()["active"] == "running"
        assert status()["agentLights"] == {"codex": True, "opencode": False}
        assert status()["openCodeConnected"]
        command("agent-lights", "codex", "off")
        assert status()["active"] == "idle"
        command("agent-lights", "opencode", "on")
        command("agent-lights", "unknown", "off", ok=False)
        command("agent-lights", "codex", "off", "extra", ok=False)
        event("done", "previous-turn")
        assert status()["active"] == "waiting"
        event("running")
        event("done")
        event("done")
        assert status()["active"] == "pinned"
        command("confirm-desktop", "oc.ses_demo", ok=False)
        command("agent-lights", "opencode", "off")
        assert status()["active"] == "idle"
        stop()
        run("start")
        assert status()["agentLights"] == {"codex": False, "opencode": False}
        assert status()["sessions"] == [
            {"id": "oc.ses_demo", "state": "idle", "client": "opencode", "priority": "held"}
        ]
        assert status()["active"] == "idle"
        assert not status()["openCodeConnected"]
        command("agent-lights", "opencode", "on")
        assert status()["active"] == "pinned"
        command("confirm-cli", "oc.ses_demo")
        command("agent-lights", "codex", "on")
        event("running", "turn-b")
        event("error", "turn-b")
        assert status()["active"] == "error"
        command("ack", "oc.ses_demo")
        event("waiting", "turn-c")
        event("cancel", "turn-c")
        assert status()["active"] == "idle"
    finally:
        if (Path(work) / "yk.sock").exists():
            stop()

print("OpenCode and Codex isolation, stale verdicts, errors and persistent reminders passed.")
