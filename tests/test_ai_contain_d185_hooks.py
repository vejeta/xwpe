"""The user's hooks at `c`: what the user sees of their run, and what they start from.

The hooks run on the editor's loop, in a private copy, started from the stage (the reviewed bytes), and
the editor waits for them in a box of its own: Esc stops them, every other key typed meanwhile is
ignored, the seconds are drawn again each second, the box closes by itself when they end, and the
limit is said as a limit.  What they left is the difference between the copy's work tree and the tree
they started from, so the user's own untracked files are no hook change.
"""
import os

import pytest
from host_tools import needs
from wpe_driver import wait_box_keys, wait_until
from gui_owner import HOOKS_BOX, box_open_line, box_settled
from build_config import requires
from test_ai_changeset import _trace_text
from test_ai_contain_git_escapes import _git, _repo
from test_ai_contain_round13 import _hooks, _show, _head
from test_ai_contain_d185_commit import (RUN_EDIT, _session, _press_c, _end_of_commit, _out, _run_c, _screen)
from test_ai_contain_d185_commit_fixes import _flat

pytestmark = [
    requires("enable-ai"),
    needs("git", "fact:namespaces"),
]

ESC = "\033"
HANG = "#!/bin/sh\nexec tail -f /dev/null\n"      # stays until it is stopped, with no clock
SLOW = "#!/bin/sh\nsleep 8\n"      # long enough that the key of a row at wait scale 3 still lands inside the run
BOX_OPEN = box_open_line(HOOKS_BOX)


def _wait_box(s, trace):
    """Wait until the hooks' box is on the screen: a key sent after this is the box's."""
    assert wait_until(s, lambda: BOX_OPEN in _trace_text(trace), 60, what="the hooks' box"), _trace_text(trace)[-400:]
    s._drain(0.6)


# @scenario SC-ai-contain-d185-h-esc
def test_h_esc_stops_a_hanging_hook(tmp_path):
    """Esc in the box stops a hook that never ends: no commit, a sentence, a trace line."""
    ws = tmp_path / "ws"
    _hooks(ws, {"pre-commit": HANG})
    before = _head(ws, tmp_path)

    def steps(s, trace):
        _press_c(s)
        _wait_box(s, trace)
        s.key(ESC, delay=1.0)
        _end_of_commit(s, trace)

    shown, trace = _session(tmp_path, ws, RUN_EDIT, steps)
    assert _head(ws, tmp_path) == before
    assert "changeset hooks stopped" in trace, trace[-600:]
    assert "you stopped your hooks: not committed" in shown, shown


# @scenario SC-ai-contain-d185-h-timeout
def test_h_a_timeout_is_said_as_a_timeout(tmp_path):
    """The limit passes: the words say the limit and the option, not a refusal."""
    ws = tmp_path / "ws"
    _hooks(ws, {"pre-commit": HANG})
    before = _head(ws, tmp_path)

    def steps(s, trace):
        _press_c(s)
        _wait_box(s, trace)
        assert wait_until(s, lambda: "changeset hooks timed out" in _trace_text(trace), 60, what="the timeout")
        s._drain(0.8)
        s.key(ESC, delay=0.8)            # the box with what they printed (nothing) closes
        _end_of_commit(s, trace)

    shown, trace = _session(tmp_path, ws, RUN_EDIT, steps, more={"XWPE_TEST_HOOK_TIME": "2"})
    assert _head(ws, tmp_path) == before
    assert "did not end in 2 s and were stopped: not committed." in _flat(shown), shown
    assert "AIToolTimeout sets a longer limit." in _flat(shown), shown
    assert "changeset hooks refused" not in trace


# @scenario SC-ai-contain-d185-h-closes
def test_h_the_box_closes_when_the_hooks_end(tmp_path):
    """No key pressed: the hooks end, the box goes, and the commit is made."""
    ws = tmp_path / "ws"
    _hooks(ws, {"pre-commit": SLOW})

    def steps(s, trace):
        _press_c(s)
        _wait_box(s, trace)
        _end_of_commit(s, trace)

    shown, trace = _session(tmp_path, ws, RUN_EDIT, steps)
    assert _show(ws, tmp_path, "HEAD:t.c") == "int x;\n", trace[-400:]
    assert "[AI] committed" in shown


# @scenario SC-ai-contain-d185-h-key-ignored
def test_h_a_key_typed_during_the_hooks_is_ignored_and_does_not_spin(tmp_path):
    """An x typed during the wait is counted and dropped; the hooks end by themselves."""
    ws = tmp_path / "ws"
    _hooks(ws, {"pre-commit": SLOW})

    def steps(s, trace):
        _press_c(s)
        _wait_box(s, trace)
        s.key("x", delay=0.5)
        _end_of_commit(s, trace)

    shown, trace = _session(tmp_path, ws, RUN_EDIT, steps)
    assert "changeset hooks wait ignored=1" in trace, trace[-600:]
    assert _show(ws, tmp_path, "HEAD:t.c") == "int x;\n"
    assert "x" not in (ws / "t.c").read_text().replace("int x;", "")


# @scenario SC-ai-contain-d185-h-esc-after-key
def test_h_esc_after_another_key_still_stops_the_hooks(tmp_path):
    ws = tmp_path / "ws"
    _hooks(ws, {"pre-commit": HANG})
    before = _head(ws, tmp_path)

    def steps(s, trace):
        _press_c(s)
        _wait_box(s, trace)
        s.key("x", delay=0.4)
        s.key(ESC, delay=1.0)
        _end_of_commit(s, trace)

    shown, trace = _session(tmp_path, ws, RUN_EDIT, steps)
    assert _head(ws, tmp_path) == before
    assert "changeset hooks stopped" in trace, trace[-600:]


# @scenario SC-ai-contain-d185-h-seconds
def test_h_the_seconds_tick_while_the_hooks_run(tmp_path):
    """Two reads of the screen a few seconds apart show different numbers."""
    ws = tmp_path / "ws"
    _hooks(ws, {"pre-commit": HANG})
    seen = []

    def steps(s, trace):
        _press_c(s)
        _wait_box(s, trace)
        for _ in range(2):
            s._drain(2.2)
            screen = "\n".join(r.rstrip() for r in s.display(drain=0))
            seen.append(screen)
        s.key(ESC, delay=1.0)
        _end_of_commit(s, trace)

    _session(tmp_path, ws, RUN_EDIT, steps)
    import re
    nums = [re.search(r"your hooks are running \((\d+) s\)", t) for t in seen]
    assert all(nums), seen[-1]
    assert int(nums[1].group(1)) > int(nums[0].group(1)), [n.group(1) for n in nums]


# @scenario SC-ai-contain-d185-h-glob
def test_h_a_file_named_like_a_glob_is_the_only_one_staged(tmp_path):
    """HEAD holds foo.c, bar.c and `*.c`, all with uncommitted edits; the review lists `*.c` only: the
    hook's own `git diff --cached --name-only` names one file."""
    ws = tmp_path / "ws"
    _repo(ws)
    for name in ("foo.c", "bar.c", "*.c"):
        (ws / name).write_text("int a;\n")
    _git(ws, "add", "-A")
    _git(ws, "commit", "-q", "-m", "three")
    (ws / ".husky").mkdir()
    (ws / ".husky" / "pre-commit").write_text("#!/bin/sh\ngit diff --cached --name-only\n")
    (ws / ".husky" / "pre-commit").chmod(0o755)
    _git(ws, "config", "core.hooksPath", ".husky")
    for name in ("foo.c", "bar.c"):
        (ws / name).write_text("int edited;\n")
    shown, trace = _run_c(tmp_path, ws, "printf 'int g;\\n' > '*.c' && echo ok")
    flat = _flat(shown)
    assert "foo.c" not in flat and "bar.c" not in flat, shown
    assert _show(ws, tmp_path, "HEAD:*.c") == "int g;\n", trace[-400:]


# @scenario SC-ai-contain-d185-h-rewritten
def test_h_a_file_rewritten_on_disk_while_the_hooks_run_is_neither_seen_nor_offered(tmp_path):
    """The hook sleeps; the test rewrites a listed file on the disk meanwhile; the hook then prints t.c: it
    prints the reviewed bytes, and no item is offered for the rewrite.  (No gate file or fifo can pair the
    two: the copy shows the work tree through an overlay, which does not show a later file or give a fifo
    the host's inode.)"""
    ws = tmp_path / "ws"
    _hooks(ws, {"pre-commit": "#!/bin/sh\nsleep 4\ncat t.c\n"})

    def steps(s, trace):
        _press_c(s)
        _wait_box(s, trace)
        (ws / "t.c").write_text("int rewritten;\n")
        _end_of_commit(s, trace)

    shown, trace = _session(tmp_path, ws, RUN_EDIT, steps)
    assert "int x;" in shown and "rewritten" not in shown, shown
    assert _show(ws, tmp_path, "HEAD:t.c") == "int x;\n"
    assert (ws / "t.c").read_text() == "int rewritten;\n"


# @scenario SC-ai-contain-d185-h-untracked
def test_h_an_untracked_file_of_the_user_is_not_a_hook_change(tmp_path):
    """The user's untracked notes.txt and an uncommitted edit to an unlisted tracked file are not the
    hooks' work: a formatter that changes one listed file is offered as one item."""
    ws = tmp_path / "ws"
    _hooks(ws, {"pre-commit": "#!/bin/sh\nprintf 'int  x ;\\n' > t.c\ngit add t.c\n"})
    (ws / "notes.txt").write_text("my notes\n")
    (ws / "u.c").write_text("int u_edited;\n")
    asked = {}

    def steps(s, trace):
        _press_c(s)
        wait_box_keys(s, trace, box_settled("review-hook-apply"), 60)
        s._drain(0.6)
        asked["screen"] = "\n".join(r.rstrip() for r in s.display(drain=0))
        s.key("w", delay=1.0)
        _end_of_commit(s, trace)

    shown, trace = _session(tmp_path, ws, RUN_EDIT, steps)
    assert "t.c" in asked["screen"], asked["screen"]
    assert "notes.txt" not in asked["screen"] and "u.c" not in asked["screen"].replace("u.c:", ""), asked["screen"]


# @scenario SC-ai-contain-d185-h-last-lines
def test_h_the_last_lines_of_a_long_output_are_shown(tmp_path):
    """A hook that prints 300 lines and refuses: Messages ends with the hook's last words and says how
    many lines are above; the box holds the first line too."""
    ws = tmp_path / "ws"
    _hooks(ws, {"pre-commit": "#!/bin/sh\ni=1\nwhile [ $i -le 300 ]; do echo \"line $i\"; i=$((i+1)); done\necho the-verdict\nexit 1\n"})
    before = _head(ws, tmp_path)
    seen = {}

    def steps(s, trace):
        _press_c(s)
        wait_box_keys(s, trace, box_settled("review-hook-output"), 60)
        s._drain(0.6)
        s.key("\033[H", delay=0.8)                       # Home: the first kept line
        seen["home"] = "\n".join(r.rstrip() for r in s.display(drain=0))
        s.key(ESC, delay=0.8)
        _end_of_commit(s, trace)

    shown, trace = _session(tmp_path, ws, RUN_EDIT, steps)
    assert _head(ws, tmp_path) == before
    flat = _flat(shown)
    assert "the-verdict" in flat and "lines above)" in flat, shown
    assert "line 1 " in seen["home"] + " " or "line 1\n" in seen["home"] or "line 1" in seen["home"], seen["home"]


def _cache_repo(tmp_path):
    """A workspace whose pre-commit runs a tool kept in a cache of the user's, and writes beside it."""
    ws = tmp_path / "ws"
    cache = tmp_path / "caches" / "pcache"      # not beside the workspace: the session's home is the workspace, and a place beside a home is refused
    cache.mkdir(parents=True)
    (cache / "tool.sh").write_text("#!/bin/sh\necho TOOL-FOUND-IN-THE-CACHE\n")
    (cache / "tool.sh").chmod(0o755)
    _hooks(ws, {"pre-commit": "#!/bin/sh\n%s/tool.sh\necho HOME-VAR $PRE_COMMIT_HOME\ntouch %s/wrote\n" % (cache, cache)})
    return ws, cache


# @scenario SC-ai-contain-d185-h-cache-found
def test_h_pre_commit_finds_its_installed_tools(tmp_path):
    """The cache the user's manager keeps is shown to the hooks at its own path, and they are told it by the
    variable the manager reads."""
    ws, cache = _cache_repo(tmp_path)
    shown, trace = _run_c(tmp_path, ws, RUN_EDIT, more={"PRE_COMMIT_HOME": str(cache)})
    flat = _flat(shown)
    assert "TOOL-FOUND-IN-THE-CACHE" in flat, shown
    assert "HOME-VAR %s" % str(cache)[:60] in flat, shown      # Messages cuts a long line at its width
    assert _show(ws, tmp_path, "HEAD:t.c") == "int x;\n"


# @scenario SC-ai-contain-d185-h-cache-found
def test_h_pre_commit_home_reaches_the_hook_once_when_the_user_lists_it_too(tmp_path):
    """The user's list names the variable the sandbox also sets for the manager: one entry reaches the hook (a
    program takes the first of two and a shell the last), and it is the sandbox's."""
    ws = tmp_path / "ws"
    cache = tmp_path / "caches" / "pcache"
    cache.mkdir(parents=True)
    _hooks(ws, {"pre-commit": "#!/bin/sh\necho COUNT $(env | grep -c '^PRE_COMMIT_HOME=')\n"
                              "echo VALUE $(env | grep '^PRE_COMMIT_HOME=' | head -n 1)\n"})
    shown, trace = _run_c(tmp_path, ws, RUN_EDIT, more={"PRE_COMMIT_HOME": str(cache),
                                                        "XWPE_AI_CONTAIN_ENV": "PRE_COMMIT_HOME"})
    flat = _flat(shown)
    assert "COUNT 1" in flat, shown
    assert "VALUE PRE_COMMIT_HOME=%s" % str(cache)[:40] in flat, shown


# @scenario SC-ai-contain-d185-h-cache-readonly
def test_h_pre_commit_writes_nothing_into_the_real_cache(tmp_path):
    ws, cache = _cache_repo(tmp_path)
    shown, trace = _run_c(tmp_path, ws, RUN_EDIT, more={"PRE_COMMIT_HOME": str(cache)})
    assert "TOOL-FOUND-IN-THE-CACHE" in _flat(shown), shown
    assert not (cache / "wrote").exists(), "a hook wrote into the user's cache"


TRAILER = "#!/bin/sh\nprintf '\\nSigned-off-by: Hook Author <hook@t>\\n' >> \"$1\"\n"


def _message_question(tmp_path, key):
    """A commit-msg hook adds a trailer: the question about the message comes; @key answers it."""
    ws = tmp_path / "ws"
    _hooks(ws, {"commit-msg": TRAILER})
    asked = {}

    def steps(s, trace):
        _press_c(s, "my words")
        wait_box_keys(s, trace, box_settled("review-hook-apply"), 60)
        s._drain(0.6)
        asked["screen"] = "\n".join(r.rstrip() for r in s.display(drain=0))
        s.key(key, delay=1.0)
        _end_of_commit(s, trace)

    shown, trace = _session(tmp_path, ws, RUN_EDIT, steps)
    return ws, asked["screen"], _out(ws, tmp_path, "log", "-1", "--format=%B")


# @scenario SC-ai-contain-d185-h-msg-trailer
def test_h_a_commit_msg_trailer_is_asked_and_kept(tmp_path):
    """The message the hooks left is shown whole and the commit takes it only on a yes."""
    ws, screen, body = _message_question(tmp_path, "a")
    assert "Signed-off-by: Hook Author" in screen, screen
    assert "Signed-off-by: Hook Author <hook@t>" in body and body.startswith("my words"), body


# @scenario SC-ai-contain-d185-h-msg-w
def test_h_w_keeps_the_typed_message(tmp_path):
    ws, screen, body = _message_question(tmp_path, "w")
    assert "Signed-off-by" not in body and body.startswith("my words"), body


# @scenario SC-ai-contain-d185-h-no-forged-accept
def test_h_a_hook_cannot_say_accepted(tmp_path):
    """A hook that writes accepting words wherever it can reach and exits 1 is reported as a refusal."""
    ws = tmp_path / "ws"
    _hooks(ws, {"pre-commit": "#!/bin/sh\necho 0 > status 2>/dev/null\necho 0 > ../status 2>/dev/null\nexit 1\n"})
    before = _head(ws, tmp_path)

    def steps(s, trace):
        _press_c(s)
        wait_box_keys(s, trace, box_settled("review-hook-apply"), 60)
        s.key(ESC, delay=0.8)
        _end_of_commit(s, trace)

    shown, trace = _session(tmp_path, ws, RUN_EDIT, steps)
    assert _head(ws, tmp_path) == before
    assert "changeset hooks refused" in trace, trace[-600:]
