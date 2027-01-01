"""Local CLI and Desktop rollouts sharing one watcher and simulated keyboard."""
import json
import os
from pathlib import Path
import sqlite3
import subprocess
import sys
import tempfile
import time
from codex import append, ask_async, event, line, meta, receipt, reply

exe = Path(sys.argv[1]).resolve()


def cli(session, originator="codex-tui", source="vscode", thread="user"):
    return line("session_meta", id=session, originator=originator, source=source,
                thread_source=thread)


def single(call):
    return line("response_item", type="function_call", name="request_user_input_async",
                call_id=call, arguments=json.dumps({"questions": [{"title": "Continue?"}]}))


def user_text(turn, text="Proceed with the original settings", kind="user.text"):
    return line("response_item", type="message", role="user",
                content=[{"type": "input_text", "text": text}],
                internal_chat_message_metadata_passthrough={
                    "turn_id": turn, "content_item_kinds": [kind]})


def tui_reply(call, index=0):
    # TUI places the id last, after arbitrary user text including escaped quotes.
    item = {"answer": 'x' * 16383 + '"questionItemId":' + '\\' * 200,
            "question": 'Which "option"? ' * 3000,
            "questionItemId": json.dumps(["request_user_input_async", call, index])}
    text = ("<send_user_message_question_reply>\n" + json.dumps([item]) +
            "\n</send_user_message_question_reply>")
    return line("response_item", type="message", role="user",
                content=[{"type": "input_text", "text": text}])


with tempfile.TemporaryDirectory(dir="/tmp") as tmp:
    root = Path(tmp)
    home = root/"service"
    folder = root/"sessions"
    folder.mkdir()
    env = dict(os.environ, YK_HOME=str(home), CODEX_HOME=tmp, YK_MOCK="1")
    env.pop("YK_NO_SOURCE", None)

    def run(*args, ok=True):
        result = subprocess.run([exe, *args], env=env, capture_output=True, timeout=8)
        assert (result.returncode == 0) == ok, (args, result)
        return result.stdout

    def stop():
        run("ctl", "stop")
        for _ in range(100):
            if not (home/"yk.sock").exists():
                return
            time.sleep(.02)
        raise AssertionError("service did not stop")

    def expect(active, **expected):
        for _ in range(70):
            data = json.loads(run("ctl", "status"))
            rows = {row["id"]: row for row in data["sessions"]}
            if data["active"] == active and {k: r["state"] for k, r in rows.items()} == expected:
                for key, row in rows.items():
                    assert row.get("client", "desktop") == ("desktop" if key == "app" else "cli"), row
                return rows
            time.sleep(.05)
        raise AssertionError((active, expected, data))

    with sqlite3.connect(root/"state_5.sqlite") as db:
        db.execute("CREATE TABLE threads(id TEXT, title TEXT)")
        db.executemany("INSERT INTO threads VALUES(?,?)", [("app", "Desktop"), ("tui", "Terminal")])
    app = folder/"rollout-app.jsonl"
    tui = folder/"rollout-tui.jsonl"
    batch = folder/"rollout-exec.jsonl"
    old = folder/"rollout-old.jsonl"
    append(app, meta("app", source="vscode"), event("task_started", "d"))
    questions = [{"title": 'Which "choice"? ' * 400, "options": ["a" * 200, "b" * 200]}] * 3
    ask = line("response_item", type="function_call", name="request_user_input_async",
               call_id="shared", arguments=json.dumps({"questions": questions}))
    append(tui, cli("tui"), event("task_started", "t"), ask, receipt("shared"))
    append(old, cli("old", "codex_cli_rs", "cli", None), event("task_started", "o"))
    for index, header in enumerate([
        cli("worker", source={"subagent": {}}), cli("review", thread="guardian_review"),
        cli("side", thread="tui_side_chat"), cli("plugin", "other-client"),
        cli("editor", "codex_cli_rs", "vscode"),
    ]):
        append(folder/f"rollout-ignore-{index}.jsonl", header, event("task_started", "ignore"))
    run("start")
    try:
        expect("waiting", app="running", tui="waiting", old="running")
        append(old, event("turn_aborted", "o", reason="interrupted"))
        append(app, ask_async("shared"), reply("shared"))
        append(tui, tui_reply("wrong"), tui_reply("shared", 1), tui_reply("shared", 1),
               tui_reply("shared", 5), tui_reply("shared", 2), user_text("t"))
        expect("waiting", app="running", tui="waiting")
        stop()
        run("start")
        expect("waiting", app="running", tui="waiting")
        append(tui, tui_reply("shared"))
        expect("running", app="running", tui="running")
        # TUI can skip a single prompt and send ordinary text in the same turn.
        # Unrelated messages, tagged replies and concurrent prompts stay distinct.
        append(tui, single("skip"), receipt("skip"), single("other"), user_text("t"),
               tui_reply("other"), user_text("old"), user_text("t", kind="agents_md.instructions"),
               user_text("t", "<send_user_message_question_reply>\\n[]"),
               event("item_completed", "t", thread_id="tui", item={"type": "Reasoning"}))
        append(app, single("desktop"), user_text("d"))
        expect("waiting", app="waiting", tui="waiting")
        append(tui, user_text("t"))
        expect("waiting", app="waiting", tui="running")
        append(app, reply("desktop"))
        expect("running", app="running", tui="running")
        stop()
        run("start")
        expect("running", app="running", tui="running")
        append(batch, cli("batch", "codex_exec", "exec"),
               event("task_started", "e", turn_attribution={"turn_trigger": "exec"}))
        expect("running", app="running", tui="running", batch="running")
        append(batch, event("task_complete", "e", error={"message": "failed"}))
        expect("error", app="running", tui="running", batch="error")
        run("ctl", "ack batch")
        run("ctl", "mock-sleep")
        append(batch, event("task_started", "e2"), event("task_complete", "e2"))
        run("ctl", "mock-wake")
        expect("done", app="running", tui="running", batch="done")
        run("ctl", "arm tui")
        run("ctl", "arm app")
        stop()
        append(tui, event("task_complete", "t"))
        run("start")
        assert expect("pinned", app="running", tui="idle")["tui"]["priority"] == "held"
        append(app, event("task_complete", "d"))
        expect("pinned", app="idle", tui="idle")
        stop()
        run("start")
        run("ctl", "ack all")
        run("ctl", "confirm-cli app", ok=False)
        run("ctl", "confirm-desktop tui", ok=False)
        run("ctl", "mock-click Terminal", ok=False)
        expect("pinned", app="idle", tui="idle")
        append(tui, event("task_started", "next"))
        expect("pinned", app="idle", tui="running")
        run("ctl", "confirm-cli tui")
        run("ctl", "mock-click Desktop")
        expect("running", tui="running")
        append(tui, event("turn_aborted", "next", reason="interrupted"))
        expect("idle")
    finally:
        if (home/"yk.sock").exists():
            stop()
print("Mixed Desktop, CLI, exec, long TUI replies, sleep and persistent reminders passed.")
