#!/usr/bin/env python3
"""Build and exercise the macOS session watcher using temporary rollout files."""
import ctypes
from datetime import datetime, timezone
import json
import os
from pathlib import Path
import select
import subprocess
import tempfile
import time


ROOT = Path(__file__).resolve().parents[1]


def line(kind, **payload):
    timestamp = datetime.now(timezone.utc).isoformat(timespec="milliseconds")
    return (json.dumps({"timestamp": timestamp.replace("+00:00", "Z"),
                        "type": kind, "payload": payload}) + "\n").encode()


def meta(session, **extra):
    return line("session_meta", id=session, originator="Codex Desktop", **extra)


def event(kind, turn, **extra):
    return line("event_msg", type=kind, turn_id=turn, root_turn_id=turn, **extra)


def ask_async(call):
    return line("response_item", type="function_call", status="completed",
                name="request_user_input_async", call_id=call, arguments="{}")


def receipt(call, accepted=True):
    return line("response_item", type="function_call_output", call_id=call,
                output=json.dumps({"accepted": accepted}, separators=(",", ":")))


def reply(call, count=1, role="user", tool="request_user_input_async", size=400):
    items = [{"questionItemId": json.dumps([tool, call, i], separators=(",", ":")),
              "question": "Example?", "answer": "x" * size} for i in range(count)]
    text = ("<send_user_message_question_reply>\n" + json.dumps(items, separators=(",", ":"))
            + "\n</send_user_message_question_reply>\n")
    return line("response_item", type="message", role=role,
                content=[{"type": "input_text", "text": text}])


def append(path, *records):
    with path.open("ab") as stream:
        stream.writelines(records)


def main():
    with tempfile.TemporaryDirectory(prefix="keyboard-codex-test-") as temp:
        temp_path = Path(temp)
        library = temp_path / "codex.dylib"
        subprocess.run(["clang", "-fblocks", "-Wall", "-Wextra", "-Werror", "-Os", "-dynamiclib",
                        str(ROOT / "core/codex.c"), "-framework", "CoreServices",
                        "-framework", "CoreFoundation", "-o", str(library)], check=True)
        codex = ctypes.CDLL(str(library))
        codex.codex_start.argtypes = [ctypes.c_char_p, ctypes.c_int, ctypes.c_void_p]
        codex.codex_start.restype = ctypes.c_bool
        codex.codex_stop.restype = None

        sessions = temp_path / "sessions"
        previous = sessions / "2025/01/01"
        previous.mkdir(parents=True)
        old = previous / "rollout-original.jsonl"
        append(old, meta("editor"), event("task_started", "past"),
               event("task_complete", "past"))

        read_fd, write_fd = os.pipe()
        os.set_blocking(write_fd, False)
        buffered = b""

        def expect(value=None):
            nonlocal buffered
            if value is None:
                assert not buffered and not select.select([read_fd], [], [], 0.5)[0], (
                    buffered, os.read(read_fd, 4096) if select.select([read_fd], [], [], 0)[0]
                    else b"")
                return
            while b"\n" not in buffered:
                assert select.select([read_fd], [], [], 4)[0], f"Missing {value!r}"
                buffered += os.read(read_fd, 4096)
            result, buffered = buffered.split(b"\n", 1)
            assert result.decode() == value, (result, value)

        try:
            assert codex.codex_start(os.fsencode(sessions), write_fd, None)
            expect()
            with old.open("ab", buffering=0) as writer:
                writer.write(event("task_started", "resumed"))
                expect("event editor running resumed")
            append(old, event("task_complete", "resumed", last_agent_message="a" * 120000))
            expect("event editor done resumed")

            new = sessions / "2025/01/02"
            new.mkdir()
            edited = new / "rollout-original_edited.jsonl"
            running = event("task_started", "edited", collaboration_mode_kind="plan")
            with edited.open("ab", buffering=0) as writer:
                writer.write(meta("editor", thread_source="user") + running[:40])
                expect()
                writer.write(running[40:])
                expect("event editor running edited")

            child = new / "rollout-other.jsonl"
            append(child, meta("child", source={"subagent": {}}, thread_source="subagent"),
                   event("task_started", "child-turn"), event("task_complete", "child-turn"))
            append(old, event("task_complete", "past"))
            expect()

            append(edited, line("response_item", type="message", role="assistant",
                                content=[{"text": "Would you like to continue?"}]))
            expect()
            append(edited, line("response_item", type="function_call",
                                name="request_user_input", call_id="immediate"),
                   line("response_item", type="function_call_output", call_id="immediate"))
            expect()
            append(edited, line("response_item", type="function_call",
                                namespace="message_user", name="request_user_input",
                                call_id="question", arguments='{"questions":[]}'))
            expect("event editor waiting edited")
            append(edited, line("response_item", type="function_call_output", call_id="question"))
            expect("event editor running edited")
            append(edited, event("turn_aborted", "edited", reason="interrupted"))
            expect("event editor cancel")
            append(edited, event("task_complete", "edited"))
            expect()

            # The delivery acknowledgement can arrive in the same write as the request.
            append(edited, event("task_started", "async", collaboration_mode_kind="default"),
                   ask_async("one"), receipt("one"))
            expect("event editor waiting async")
            append(edited, event("item_completed", "async", thread_id="editor"),
                   line("response_item", type="message", role="user",
                        content=[{"type":"input_text", "text":"one"}]),
                   reply("mismatch"), reply("one", role="assistant"),
                   reply("one", tool="other"), ask_async("two"), receipt("two"),
                   reply("two"), reply("two"))
            expect()
            # A long, multi-question answer split over multiple file writes.
            answer = reply("one", count=3, size=48000)
            append(edited, answer[:2048])
            expect()
            append(edited, answer[2048:])
            expect("event editor running async")
            append(edited, ask_async("rejected"), receipt("rejected", False))
            expect()
            append(edited, ask_async("unfinished"))
            expect("event editor waiting async")
            append(edited, event("task_complete", "async"))
            expect("event editor done async")
            append(edited, event("task_started", "next"), ask_async("new"), receipt("new"))
            expect("event editor waiting next")
            append(edited, reply("unfinished"))
            expect()
            append(edited, event("turn_aborted", "next", reason="interrupted"))
            expect("event editor cancel")
            append(edited, event("task_started", "mixed", collaboration_mode_kind="plan"),
                   ask_async("async-question"), receipt("async-question"))
            expect("event editor waiting mixed")
            append(edited, line("response_item", type="function_call", name="request_user_input",
                                call_id="sync-question"), reply("async-question", size=2))
            expect()
            append(edited, line("response_item", type="function_call_output", call_id="sync-question"))
            expect("event editor running mixed")

            append(edited, event("turn_aborted", "mixed", reason="interrupted"))
            expect("event editor cancel")

            append(edited, event("task_started", "failed"))
            expect("event editor running failed")
            append(edited, event("error", "failed", message="Temporary network failure"))
            expect()
            append(edited, event("task_complete", "failed", error={"message": "Failed"}))
            expect("event editor error failed")
            append(edited, event("task_complete", "failed", error={"message": "Failed"}))
            expect()

            codex.codex_stop()
            assert codex.codex_start(os.fsencode(sessions), write_fd, None)
            expect()
            # First new record after enabling the watcher can itself be a question.
            append(old, ask_async("restart"), receipt("restart"))
            expect("event editor waiting")
            append(old, reply("restart"))
            expect("event editor running")
            codex.codex_stop()
            assert codex.codex_start(os.fsencode(sessions), write_fd, None)
            append(edited, event("item_completed", "active-on-restart", thread_id="other"))
            expect()
            append(edited, event("item_completed", "active-on-restart", thread_id="editor"))
            expect("event editor running active-on-restart")
            append(edited, event("task_complete", "active-on-restart"))
            expect("event editor done active-on-restart")

            # Hold the reader back until the watcher hits a full event pipe.
            filled = 0
            for size in (4096, 1):
                while True:
                    try:
                        filled += os.write(write_fd, b"x" * size)
                    except BlockingIOError:
                        break
            append(edited, event("task_started", "backpressure"))
            time.sleep(0.5)
            while filled:
                filled -= len(os.read(read_fd, min(4096, filled)))
            expect("event editor running backpressure")
        finally:
            codex.codex_stop()
            os.close(read_fd)
            os.close(write_fd)
    print("Codex watcher integration tests passed.")


if __name__ == "__main__":
    main()
