"""The user's hooks at `c`: the rows of the wait that guard its edges.

The first rows of the wait are in test_ai_contain_d185_hooks.py (Esc, the limit, the box closing, the
ignored key, the seconds).  These are the rest of the design's list: an Esc typed before the box exists,
a resize, input at its end, the room after an Esc, a very long output, an end request, the network, and
an Esc that is already queued.  The covered window and the displays other than the terminal are in
tests/x11/test_ai_contain_d185_hooks.py (the same module runs under native Wayland).
"""
import os
import socket
import subprocess
import signal
import time

import pytest
import gui_owner
from host_tools import needs, named_process_lines
from wpe_driver import WpeSession, wait_until
from procinfo import cpu_seconds
from build_config import requires
from test_ai_changeset import _trace_text, ORIG
from test_ai_contain_round13 import _hooks, _show, _head
from test_ai_contain_d185_commit import RUN_EDIT, _env, _open_message, _open_review, _session, _press_c, _end_of_commit
from test_ai_contain_d185_commit_fixes import _flat
from test_ai_contain_d185_hooks import ESC, HANG, _wait_box
from test_ai_contain_d185 import _rooms_of, _journal_folder

pytestmark = [
    requires("enable-ai"),
    needs("git", "fact:namespaces"),
]

OUTPUT_SETTLED = "box review-hook-output settled"
DEFERRED = "contain room drop deferred"
DROPPED = "contain room dropped"
MIB = 1 << 20
CPU_LIMIT_S = 0.5
# The most one read-only lookup of the hooks' processes takes.
PGREP_S = 30


def _whole(s):
    return "\n".join(r.rstrip() for r in s.display(drain=0))


# @scenario SC-ai-contain-d185-h-esc-before-box
def test_h_an_esc_typed_before_the_box_stops_the_hooks(tmp_path):
    """Esc sent with the Enter of the commit message, before the box is painted: Esc always means stop, so the
    hooks are stopped at the box's first turn and nothing is committed."""
    ws = tmp_path / "ws"
    _hooks(ws, {"pre-commit": "#!/bin/sh\nsleep 3\n"})
    before = _head(ws, tmp_path)

    def steps(s, trace):
        _open_message(s)
        s.burst("\r", ESC, delay=0.2)
        _end_of_commit(s, trace)

    shown, trace = _session(tmp_path, ws, RUN_EDIT, steps)
    assert "changeset hooks stopped" in trace, trace[-600:]
    assert _head(ws, tmp_path) == before


# @scenario SC-ai-contain-d185-h-resize
def test_h_a_resize_during_the_hooks_lays_the_box_out_again(tmp_path):
    ws = tmp_path / "ws"
    _hooks(ws, {"pre-commit": HANG})
    seen = {}

    def steps(s, trace):
        _press_c(s)
        _wait_box(s, trace)
        s.resize(70, 22, delay=2.5)
        seen["small"] = [r.rstrip() for r in s.display(drain=0)]
        s.resize(150, 40, delay=2.5)
        seen["big"] = [r.rstrip() for r in s.display(drain=0)]
        s.key(ESC, delay=1.0)
        _end_of_commit(s, trace)

    shown, trace = _session(tmp_path, ws, RUN_EDIT, steps)
    assert "changeset hooks wait relaid" in trace, trace[-600:]
    for k in ("small", "big"):
        rows = seen[k]
        body = [r for r in rows if "your hooks are running" in r]
        keys = [r for r in rows if "Esc stops them" in r]
        assert len(body) == 1 and len(keys) == 1, k + "\n" + "\n".join(rows)
        assert sum(r.count("Your hooks") for r in rows) == 1, k + "\n" + "\n".join(rows)


# @scenario SC-ai-contain-d185-h-closed-input
def test_h_a_closed_terminal_input_does_not_spin(tmp_path):
    """The editor's input is at its end while the hooks run: it does not spin, and the hooks end by themselves.

    Limit (rule 21): the driver can end the input only by closing the write end of the pipe the keys travel
    through, which leaves the editor a hang-up it already handles; the case the empty-wake rule is for (an
    input that is readable and gives nothing, as /dev/null is) cannot be made headlessly here, so dropping
    that rule leaves this row green.  It guards the hang-up and the hooks ending by themselves.  The manual
    check is to run the editor with its input redirected from /dev/null and press c."""
    ws = tmp_path / "ws"
    _hooks(ws, {"pre-commit": "#!/bin/sh\nsleep 4\n"})
    env, trace = _env(tmp_path, RUN_EDIT)
    with WpeSession(str(ws), ORIG, filename="t.c", env_extra=env, cols=160, rows=40, stdin_is_terminal=False) as s:
        s.owned.expect_exit()       # the hang-up ends it by itself with a failure code
        _open_review(s, trace)
        _press_c(s)
        _wait_box(s, trace)
        os.close(s.input_fd)
        s.input_fd = -1
        before = cpu_seconds(s.proc.pid)

        def editor_ended():
            return s.proc.poll() is not None

        def wait_is_over():
            return editor_ended() or gui_owner.box_closed_line(gui_owner.HOOKS_BOX) in _trace_text(trace)

        assert wait_until(s, wait_is_over, 60, what="the wait to end or the editor to end")
        if editor_ended():
            # An editor that ends on its closed input within the bound is the other way of not spinning: it
            # is gone, so there is no CPU to sample and no commit left to finish.
            return
        after = cpu_seconds(s.proc.pid)
        assert before is not None and after is not None, "this system cannot say how much CPU the live editor used"
        spent = after - before                            # the wait alone, not what the editor does after it
        _end_of_commit(s, trace)
    assert "changeset commit verify same" in _trace_text(trace), _trace_text(trace)[-400:]
    assert spent < CPU_LIMIT_S, "the editor spent %.2f s of CPU waiting with its input closed" % spent


# @scenario SC-ai-contain-d185-h-esc-room
def test_h_esc_then_the_room_is_gone_after_the_run_ended(tmp_path):
    """A hook that ignores the end signal: the room is not removed under it, and is gone after it."""
    ws = tmp_path / "ws"
    name = "zzroom34"
    _hooks(ws, {"pre-commit": "#!/bin/sh\n" + named_process_lines(name) +
                ": > \"$WS_OUT/alive\"\ntrap '' TERM HUP INT\n/tmp/%s 20\n" % name})
    seen = {"early": False}

    def hook_processes():
        return subprocess.run(["pgrep", "-x", name], capture_output=True, text=True,
                              timeout=PGREP_S).stdout.split()

    def hooks_rooms():
        """The rooms of the hooks' start: the one whose out/ holds what the hook wrote (the stage is another)."""
        return [r for r in _rooms_of(tmp_path) if os.path.exists(os.path.join(r, "out", "alive"))]

    def steps(s, trace):
        _press_c(s)
        _wait_box(s, trace)
        assert wait_until(s, lambda: bool(hook_processes()) and bool(hooks_rooms()), 30, what="the hook and its room")
        seen["rooms"] = hooks_rooms()
        s.key(ESC, delay=0.4)

        def hook_over():
            if hook_processes() and not all(os.path.exists(r) for r in seen["rooms"]):
                seen["early"] = True            # a room removed under a hook that still runs
            return not hook_processes()
        assert wait_until(s, hook_over, 60, what="the hook to end")
        assert wait_until(s, lambda: not any(os.path.exists(r) for r in seen["rooms"]), 30, what="the room to go")
        _end_of_commit(s, trace)

    ui = tmp_path / "ui.trace"
    shown, trace = _session(tmp_path, ws, RUN_EDIT, steps, more={"XWPE_UI_TRACE": str(ui)})
    said = ui.read_text() if ui.exists() else ""
    assert not seen["early"], "the room was removed while the hook still ran"
    assert "could not be removed" not in shown, shown
    assert not _rooms_of(tmp_path)
    for room in seen["rooms"]:
        dropped = "%s %s" % (DROPPED, room)
        deferred = "%s %s" % (DEFERRED, room)
        assert dropped in said, said[-800:]
        if deferred in said:                    # the owner held the drop back: it is done after, not before
            assert said.index(deferred) < said.index(dropped), said[-800:]


def _largest_file(top):
    """The size of the largest file below @top, 0 when there is none."""
    largest = 0
    for here, _dirs, names in os.walk(top):
        for name in names:
            try:
                largest = max(largest, os.lstat(os.path.join(here, name)).st_size)
            except OSError:
                pass
    return largest


# @scenario SC-ai-contain-d185-h-big-output
def test_h_twenty_megabytes_of_output_leave_no_file(tmp_path):
    """The output stays in the editor: while a hook prints 20 MB the room holds no file over 1 MiB."""
    ws = tmp_path / "ws"
    _hooks(ws, {"pre-commit": "#!/bin/sh\nhead -c 20000000 /dev/zero | tr '\\000' x\necho the-verdict-v34\nexit 1\n"})
    seen = {"largest": 0}

    def settled(s, trace):
        for room in _rooms_of(tmp_path):
            seen["largest"] = max(seen["largest"], _largest_file(room))
        return OUTPUT_SETTLED in _trace_text(trace)

    def steps(s, trace):
        _press_c(s)
        assert wait_until(s, lambda: settled(s, trace), 120, what="the output box"), _trace_text(trace)[-400:]
        s._drain(0.6)
        seen["screen"] = _whole(s)
        s.key(ESC, delay=0.8)
        _end_of_commit(s, trace)

    _session(tmp_path, ws, RUN_EDIT, steps)
    assert seen["largest"] < MIB, "a file of %d bytes was written in the hooks' room" % seen["largest"]
    assert "the-verdict-v34" in _flat(seen["screen"]), seen["screen"]


# @scenario SC-ai-contain-d185-h-sigterm
def test_h_sigterm_during_the_hooks_leaves_nothing(tmp_path):
    """The editor is told to end while the hooks run: no process of theirs, no room and no record is left."""
    ws = tmp_path / "ws"
    name = "zzsig34"
    _hooks(ws, {"pre-commit": "#!/bin/sh\n" + named_process_lines(name) + "exec /tmp/%s 300\n" % name})
    before = _head(ws, tmp_path)
    env, trace = _env(tmp_path, RUN_EDIT)

    def hook_processes():
        return subprocess.run(["pgrep", "-x", name], capture_output=True, text=True,
                              timeout=PGREP_S).stdout.split()

    with WpeSession(str(ws), ORIG, filename="t.c", env_extra=env, cols=160, rows=40) as s:
        _open_review(s, trace)
        _press_c(s)
        _wait_box(s, trace)
        assert wait_until(s, lambda: bool(hook_processes()), 30, what="the hook's process")
        rooms = _rooms_of(tmp_path)
        s.proc.send_signal(signal.SIGTERM)
        s.ended_within(60, what="the editor to end after SIGTERM")
        assert gui_owner.holds_within(
            lambda: not (hook_processes() or any(os.path.exists(r) for r in rooms)),
            "the hook's processes and rooms to be gone", 20, poll=0.3), \
            "hook processes %s, rooms %s" % (hook_processes(), [r for r in rooms if os.path.exists(r)])
    assert not hook_processes(), "a process of the hooks is still running"
    assert rooms and not any(os.path.exists(r) for r in rooms), "a room is left: %s" % rooms
    left = [n for n in os.listdir(_journal_folder(tmp_path))] if os.path.isdir(_journal_folder(tmp_path)) else []
    assert not left, "a record is left: %s" % left
    assert _head(ws, tmp_path) == before


# @scenario SC-ai-contain-d185-h-no-network
def test_h_hooks_have_no_network_with_the_web_on(tmp_path):
    """A hook cannot reach a port of the host even while the assistant's web switch is on."""
    ws = tmp_path / "ws"
    srv = socket.socket()
    srv.bind(("127.0.0.1", 0))
    srv.listen(1)
    srv.settimeout(0)
    port = srv.getsockname()[1]
    hook = ("#!/bin/bash\nif (exec 3<>/dev/tcp/127.0.0.1/%d) 2>/dev/null; then echo CONNECTED-V34; "
            "else echo NOCONNECT-V34; fi\nexit 1\n" % port)
    _hooks(ws, {"pre-commit": hook})
    seen = {}

    def steps(s, trace):
        _press_c(s)
        assert wait_until(s, lambda: OUTPUT_SETTLED in _trace_text(trace), 60, what="the output box"), _trace_text(trace)[-400:]
        s._drain(0.6)
        seen["screen"] = _whole(s)
        s.key(ESC, delay=0.8)
        _end_of_commit(s, trace)

    try:
        _session(tmp_path, ws, RUN_EDIT, steps, more={"XWPE_AI_WEB": "1"})
        try:
            srv.accept()
            connected = True
        except BlockingIOError:
            connected = False
    finally:
        srv.close()
    assert not connected, "a hook connected to a port of the host"
    assert "NOCONNECT-V34" in _flat(seen["screen"]), seen["screen"]


# @scenario SC-ai-contain-d185-h-esc-queued
def test_h_an_esc_already_queued_stops_the_hooks_within_two_seconds(tmp_path):
    """An Esc handed over without a readable descriptor (the seam) is taken by the wait's first turn."""
    ws = tmp_path / "ws"
    _hooks(ws, {"pre-commit": HANG})
    before = _head(ws, tmp_path)

    def steps(s, trace):
        _press_c(s)
        assert wait_until(s, lambda: "changeset hooks stopped" in _trace_text(trace), 2, what="the hooks to be stopped"), \
            _trace_text(trace)[-600:]
        _end_of_commit(s, trace)

    shown, trace = _session(tmp_path, ws, RUN_EDIT, steps, more={"XWPE_TEST_FAULT": "wait-key-queued:1"})
    assert _head(ws, tmp_path) == before
