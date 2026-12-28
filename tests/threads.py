"""Independent Codex Desktop threads, shared parent and startup recovery."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import time
from codex import append, ask_async, event, line, meta, receipt, reply

exe = Path(sys.argv[1]).resolve()


def branch(kind, turn):
    return line("event_msg", type=kind, turn_id=turn, root_turn_id="parent",
                turn_attribution={"parent_turn_id": "parent", "turn_id": turn,
                                  "root_turn_id": "parent"})


with tempfile.TemporaryDirectory(dir="/tmp") as root:
    folder = Path(root)/"sessions"
    folder.mkdir()
    home = Path(root)/"settings"
    env = dict(os.environ, YK_HOME=str(home), CODEX_HOME=root, YK_MOCK="1")
    env.pop("YK_NO_SOURCE", None)

    def run(*args):
        return subprocess.check_output([exe, *args], env=env, timeout=7, text=True)

    def stop():
        run("ctl", "stop")
        for _ in range(100):
            if not (home/"yk.sock").exists():
                return
            time.sleep(.02)
        raise AssertionError("service did not stop")

    def expect(active, **sessions):
        for _ in range(60):
            status = json.loads(run("ctl", "status"))
            actual = {s["id"]: s["state"] for s in status["sessions"]}
            if status["active"] == active and actual == sessions:
                return
            time.sleep(.05)
        raise AssertionError((active, sessions, status["active"], actual))

    def independent(name):
        return meta(name, source="vscode", thread_source="agent_created_thread")

    a = folder/"rollout-a.jsonl"
    b = folder/"rollout-b.jsonl"
    normal = folder/"rollout-parent.jsonl"
    append(normal, meta("user", thread_source="user"), event("task_started", "parent"))
    append(a, independent("a"), branch("task_started", "ta"),
           ask_async("a1"), receipt("a1"),
           line("response_item", type="custom_tool_call_output", output="x"*180000))
    append(folder/"rollout-child.jsonl", meta("worker", source={"subagent": {}},
           thread_source="subagent"), branch("task_started", "worker"), ask_async("child"))
    append(folder/"rollout-review.jsonl", meta("review", thread_source="guardian_review"),
           event("task_started", "review"), ask_async("review"))
    append(folder/"rollout-finished.jsonl", independent("finished"),
           branch("task_started", "tf"), ask_async("old"), branch("task_complete", "tf"))
    run("start")
    try:
        expect("waiting", user="running", a="waiting")
        append(b, independent("b"), branch("task_started", "tb"))
        expect("waiting", user="running", a="waiting", b="running")
        append(b, ask_async("b1"), receipt("b1"))
        expect("waiting", user="running", a="waiting", b="waiting")
        stop()
        # The writer split a reply across startup, with an earlier timestamp.
        answer = reply("a1", count=2)
        append(a, answer[:128])
        run("start")
        expect("waiting", user="running", a="waiting", b="waiting")
        append(a, answer[128:])
        expect("waiting", user="running", a="running", b="waiting")
        stop()
        run("start")
        expect("waiting", user="running", a="running", b="waiting")
        append(b, reply("b1"))
        expect("running", user="running", a="running", b="running")
        append(a, branch("turn_aborted", "ta"))
        append(b, branch("task_complete", "tb"))
        expect("done", user="running", b="done")
        stop()
        run("start")
        expect("running", user="running")
        append(normal, event("turn_aborted", "parent"))
        expect("idle")
    finally:
        if (home/"yk.sock").exists():
            stop()
print("Independent desktop threads, ignored workers, separate replies and restart passed.")
