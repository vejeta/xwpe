"""The one box asks with text in it: it cuts nothing, and a key that writes waits for what it covers.

The hooks' question at `c` and the Edit review are two users of the same box.  What they must give:

- a line longer than the box is wrapped, never cut, and the end of a long change is on the screen;
- `a` in the hooks' question and `y` or `A` in the Edit review are taken only after every line they cover
  has been on the screen; a key typed too early answers nothing and the trace says so;
- Esc, and the keys that write nothing, answer at any time; Esc in the hooks' question makes no commit;
- an item too long to show is never applied;
- `PgDn PgDn a` typed at once answers nothing: the `a` was typed before the last lines were drawn;
- `A` in the Edit review still accepts the hunks after the one in the box without showing them.

A row asserts on the HOST (the disk, git) and the trace, never on the screen alone.
"""
import os

import pytest
from host_tools import needs
from wpe_driver import WpeSession, wait_until, wait_screen
from contain_support import must_have_sandbox
from test_ai_changeset import _ai_build, _trace_text, ORIG
from test_ai_contain_git_escapes import _git, _host
from test_ai_contain_round13 import _hooks, _head
from test_ai_contain_d185_commit import _env, _open_review, _press_c, _end_of_commit
import test_ai_review_box_contracts as edit_rows

pytestmark = [
    pytest.mark.skipif(not _ai_build(), reason="wpe built without --enable-ai"),
    pytest.mark.skipif(must_have_sandbox() is not None, reason=must_have_sandbox() or ""),
    needs("git"),
]

PGDN = "\033[6~"
PGUP = "\033[5~"
KEY_END = "\033[F"
TITLE = "apply the hook's changes"
OPEN_HINT = "a all"
NOT_SHOWN = "not shown: PgDn"
PAGES_MAX = 30
RUN_EDIT = "printf 'int x;\\n' > t.c && echo ok"
RUN_TWO = "printf 'int x;\\n' > t.c && printf 'int u2;\\n' > u.c && echo ok"
MANY = 60
REFUSED_A = "key=A refused"
HOOK_ASK = "box review-hook-apply"


def _many_lines_hook(n, extra=""):
    """A pre-commit hook that rewrites t.c as @n lines, so its diff is taller than the box."""
    return ("#!/bin/sh\nfor i in $(seq 1 %d); do echo \"int v$i;\"; done > t.c\ngit add t.c\n%s" % (n, extra))


def _screen_whole(s):
    return "\n".join(r.rstrip() for r in s.display(drain=0))


def _wait_box(s, trace):
    """Wait until the hooks' question is on the screen."""
    assert wait_until(s, lambda: TITLE in _screen_whole(s), 60, what="the hooks' question"), \
        "the hooks' question never came:\n" + _screen_whole(s)
    assert wait_until(s, lambda: "box review-hook-apply settled" in _trace_text(trace), 30,
                      what="the question to settle"), _trace_text(trace)[-400:]
    s._drain(0.8)


def _page_to_open(s, hint=OPEN_HINT, key=PGDN):
    """Page with @key until the key row offers the keys that write; the number of pages taken."""
    for n in range(PAGES_MAX):
        if hint in _screen_whole(s):
            return n
        s.key(key, delay=0.4)
    assert hint in _screen_whole(s), "the box never opened its keys:\n" + _screen_whole(s)
    return PAGES_MAX


def _hook_session(tmp_path, ws, command, steps, more=None, cols=80, rows=24):
    """Run @command, open the review, press c, wait for the question, call @steps(s, trace); the trace."""
    env, trace = _env(tmp_path, command, more)
    with WpeSession(str(ws), ORIG, filename="t.c", env_extra=env, cols=cols, rows=rows) as s:
        _open_review(s, trace)
        _press_c(s)
        _wait_box(s, trace)
        steps(s, trace)
        s._drain(0.8)
        s.key("a", delay=0.5)
    return _trace_text(trace)


def _finish(s, trace):
    _end_of_commit(s, trace)


# @scenario SC-ai-contain-d185-box-gate
def test_p_a_is_not_taken_before_the_end_and_nothing_is_written_unshown(tmp_path):
    ws = tmp_path / "ws"
    _hooks(ws, {"pre-commit": _many_lines_hook(MANY)})
    seen = {}

    def steps(s, trace):
        s.key("a", delay=1.0)
        seen["early"] = _trace_text(trace)
        seen["text_early"] = (ws / "t.c").read_text()
        assert NOT_SHOWN in _screen_whole(s), "the key row does not say lines are not shown:\n" + _screen_whole(s)
        _page_to_open(s)
        s.key("a", delay=1.0)
        _finish(s, trace)

    trace = _hook_session(tmp_path, ws, RUN_EDIT, steps)
    assert REFUSED_A in seen["early"], "the early `a` was not refused:\n" + seen["early"][-400:]
    assert seen["text_early"] == "int x;\n", "a file was written before the diff was shown"
    assert (ws / "t.c").read_text() == "".join("int v%d;\n" % i for i in range(1, MANY + 1)), \
        "the whole change was not applied after it was shown"


# @scenario SC-ai-contain-d185-box-end
def test_p_end_does_not_open_the_gate(tmp_path):
    ws = tmp_path / "ws"
    _hooks(ws, {"pre-commit": _many_lines_hook(MANY)})
    seen = {}

    def steps(s, trace):
        s.key(KEY_END, delay=0.6)
        s.key("a", delay=1.0)
        seen["after_end"] = _trace_text(trace)
        seen["text"] = (ws / "t.c").read_text()
        _page_to_open(s, key=PGUP)                  # End painted the last page only: PgUp reads the rest
        s.key("a", delay=1.0)
        _finish(s, trace)

    _hook_session(tmp_path, ws, RUN_EDIT, steps)
    assert REFUSED_A in seen["after_end"], "End opened the gate:\n" + seen["after_end"][-400:]
    assert seen["text"] == "int x;\n"


# @scenario SC-ai-contain-d185-box-typeahead
def test_p_a_typed_with_the_last_pgdn_answers_nothing(tmp_path):
    ws = tmp_path / "ws"
    _hooks(ws, {"pre-commit": _many_lines_hook(MANY)})
    seen = {}

    def steps(s, trace):
        for _ in range(PAGES_MAX):
            if OPEN_HINT in _screen_whole(s):
                break
            s.key(PGDN + PGDN + "a", delay=1.0)
        seen["text"] = (ws / "t.c").read_text()
        seen["trace"] = _trace_text(trace)
        s.key("\033", delay=0.5)

    _hook_session(tmp_path, ws, RUN_EDIT, steps)
    assert seen["text"] == "int x;\n", "an `a` typed with the last PgDn wrote a file:\n" + seen["trace"][-400:]
    assert "commit end" not in seen["trace"] or "answer=A" not in seen["trace"], seen["trace"][-400:]


# @scenario SC-ai-contain-d185-box-paste
def test_p_paste_never_answers(tmp_path):
    ws = tmp_path / "ws"
    _hooks(ws, {"pre-commit": _many_lines_hook(3)})
    seen = {}

    def steps(s, trace):
        s.key("\033[200~a\033[201~", delay=1.2)
        seen["text"] = (ws / "t.c").read_text()
        seen["trace"] = _trace_text(trace)
        s.key("\033", delay=0.5)

    _hook_session(tmp_path, ws, RUN_EDIT, steps)
    assert seen["text"] == "int x;\n", "pasted text answered the question:\n" + seen["trace"][-400:]


# @scenario SC-ai-contain-d185-box-esc
def test_p_esc_makes_no_commit_and_returns_to_the_review(tmp_path):
    ws = tmp_path / "ws"
    _hooks(ws, {"pre-commit": _many_lines_hook(3)})
    before = _head(ws, tmp_path)

    def steps(s, trace):
        s.key("\033", delay=1.0)
        assert wait_until(s, lambda: "left unanswered" in _screen_whole(s), 30, what="the unanswered line"), \
            _screen_whole(s)

    trace = _hook_session(tmp_path, ws, RUN_EDIT, steps)
    assert _head(ws, tmp_path) == before, "Esc made a commit:\n" + trace[-400:]
    assert (ws / "t.c").read_text() == "int x;\n", "Esc wrote a file"


# @scenario SC-ai-contain-d185-box-enter
def test_p_enter_answers_nothing(tmp_path):
    ws = tmp_path / "ws"
    _hooks(ws, {"pre-commit": _many_lines_hook(3)})
    before = _head(ws, tmp_path)

    def steps(s, trace):
        s.key("\r", delay=1.0)
        assert TITLE in _screen_whole(s), "Enter closed the question:\n" + _screen_whole(s)
        s.key("\033", delay=0.5)

    _hook_session(tmp_path, ws, RUN_EDIT, steps)
    assert _head(ws, tmp_path) == before


# @scenario SC-ai-contain-d185-box-long-line
def test_p_a_change_past_column_200_is_shown_or_not_applied(tmp_path):
    ws = tmp_path / "ws"
    tail = "TAILMARK"
    hook = "#!/bin/sh\nprintf 'int a;\\n%s%s\\n' > t.c\ngit add t.c\n" % ("x" * 300, tail)
    _hooks(ws, {"pre-commit": hook})
    seen = {}

    def steps(s, trace):
        for _ in range(PAGES_MAX):
            if tail in _screen_whole(s):
                break
            s.key(PGDN, delay=0.4)
        seen["tail_seen"] = tail in _screen_whole(s)
        _page_to_open(s)
        s.key("a", delay=1.0)
        _finish(s, trace)

    _hook_session(tmp_path, ws, RUN_EDIT, steps)
    written = (ws / "t.c").read_text()
    assert tail in written, "the apply did not write the long line"
    assert seen["tail_seen"], "the end of the long changed line was written but never shown"


# @scenario SC-ai-contain-d185-box-too-long
def test_p_an_item_too_long_is_never_applied(tmp_path):
    ws = tmp_path / "ws"
    hook = ("#!/bin/sh\nprintf 'int x;\\n' > t.c\nawk 'BEGIN{ s=\"\"; for(i=0;i<50000;i++) s=s \"y\"; print s }' > big.c\n"
            "printf 'int u3;\\n' > u.c\ngit add t.c big.c u.c\n")
    _hooks(ws, {"pre-commit": hook})
    seen = {}

    def steps(s, trace):
        _page_to_open(s)
        seen["screen"] = _screen_whole(s)
        s.key("a", delay=1.0)
        _finish(s, trace)

    _hook_session(tmp_path, ws, RUN_TWO, steps)            # the run lists u.c, so `a` may write it
    assert not (ws / "big.c").exists(), "an item too long to show was written"
    assert (ws / "u.c").read_text() == "int u3;\n", "the other item was not applied"


# @scenario SC-ai-contain-d185-box-unlisted
def test_p_a_tracked_file_the_review_did_not_list_is_applied_only_file_by_file(tmp_path):
    ws = tmp_path / "ws"
    hook = "#!/bin/sh\nprintf 'int  x ;\\n' > t.c\nprintf 'int  u9 ;\\n' > u.c\ngit add t.c u.c\n"
    _hooks(ws, {"pre-commit": hook})

    def steps(s, trace):
        s.key("a", delay=1.0)                              # u.c is tracked and was not in the review
        _finish(s, trace)

    _hook_session(tmp_path, ws, RUN_EDIT, steps)
    assert (ws / "t.c").read_text() == "int  x ;\n", "the listed file was not applied"
    assert (ws / "u.c").read_text() == "int u;\n", "`a` wrote a tracked file the review did not list"


# @scenario SC-ai-contain-d185-box-each
def test_p_file_by_file_applies_only_the_yes(tmp_path):
    ws = tmp_path / "ws"
    hook = "#!/bin/sh\nprintf 'int  x ;\\n' > t.c\nprintf 'int  u2 ;\\n' > u.c\ngit add t.c u.c\n"
    _hooks(ws, {"pre-commit": hook})

    def steps(s, trace):
        s.key("f", delay=1.0)
        assert wait_until(s, lambda: "apply this file" in _screen_whole(s), 30, what="the first file's question"), \
            _screen_whole(s)
        s.key("y", delay=1.0)
        assert wait_until(s, lambda: _trace_text(trace).count("box review-hook-each open") >= 2, 30,
                          what="the second file's question"), _trace_text(trace)[-400:]
        s.key("n", delay=1.0)
        _finish(s, trace)

    _hook_session(tmp_path, ws, RUN_TWO, steps)
    texts = {n: (ws / n).read_text() for n in ("t.c", "u.c")}
    applied = [n for n, t in texts.items() if "  " in t]
    assert len(applied) == 1, "file by file did not apply exactly the yes: %r" % texts


# @scenario SC-ai-contain-d185-box-fits
def test_p_view_fits_80x24(tmp_path):
    ws = tmp_path / "ws"
    _hooks(ws, {"pre-commit": _many_lines_hook(MANY)})
    seen = {}

    def steps(s, trace):
        rows = _screen_whole(s).splitlines()
        seen["rows"] = rows
        s.key("\033", delay=0.5)

    _hook_session(tmp_path, ws, RUN_EDIT, steps, cols=80, rows=24)
    rows = seen["rows"]
    assert len(rows) == 24
    assert any("M t.c" in r for r in rows), "the first summary line is not whole on 80x24:\n" + "\n".join(rows)
    key_rows = [r for r in rows if NOT_SHOWN in r]
    assert key_rows and "Esc no commit" in key_rows[0], "the key row is cut:\n" + "\n".join(rows)
    assert all(len(r) <= 80 for r in rows)


# ---- the Edit review: the same box, the same gate ----------------------------------------------
BIG_SEED = "".join("int v%02d = %d;\n" % (i, i) for i in range(60))
BIG_REPLY = (BIG_SEED.replace("".join("int v%02d = %d;\n" % (i, i) for i in range(3, 33)),
                              "".join("int w%02d = %d;\n" % (i, i + 1) for i in range(3, 33)))
             .replace("int v40 = 40;", "int v40 = 400;").replace("int v50 = 50;", "int v50 = 500;"))


def _edit_session(tmp_path, steps):
    with WpeSession(str(tmp_path), BIG_SEED, env_extra=edit_rows._env(tmp_path, BIG_REPLY), filename="t.c") as s:
        edit_rows._start_edit(s)
        assert wait_screen(s, edit_rows.BOX), "no review box"
        steps(s)
        assert s.alive()
    return edit_rows._trace(tmp_path)


# @scenario SC-ai-contain-d185-box-edit-y
def test_p_edit_review_y_needs_the_hunk_shown(tmp_path):
    seen = {}

    def steps(s):
        s.key("y", delay=0.8)
        seen["early"] = edit_rows._trace(tmp_path)
        assert edit_rows.NOT_SHOWN in "\n".join(s.display()), "the box did not stay closed:\n" + "\n".join(s.display())
        _page_to_open(s, hint=edit_rows.HINT)
        s.key("n", delay=0.8)

    _edit_session(tmp_path, steps)
    assert "key=Y refused" in seen["early"], seen["early"][-400:]
    assert "edit applied" not in seen["early"]


# @scenario SC-ai-contain-d185-box-edit-a
def test_p_edit_review_a_accepts_the_remaining_hunks_unwalked(tmp_path):
    seen = {}

    def steps(s):
        s.key("a", delay=0.8)
        seen["early"] = edit_rows._trace(tmp_path)
        _page_to_open(s, hint=edit_rows.HINT)
        s.key("a", delay=1.0)
        edit_rows._wait_trace(s, tmp_path, "edit applied")
        seen["end"] = edit_rows._trace(tmp_path)

    _edit_session(tmp_path, steps)
    assert "key=A refused" in seen["early"], seen["early"][-400:]
    assert "edit applied" not in seen["early"]
    assert seen["end"].count("box diff-box open") == 1, "A walked the remaining hunks through a box:\n" + seen["end"][-600:]


# @scenario SC-ai-contain-d185-box-edit-esc
def test_p_edit_review_esc_and_n_answer_at_any_time(tmp_path):
    def steps(s):
        s.key("\033", delay=0.8)
        assert edit_rows.BOX not in "\n".join(s.display()), "Esc did not close the box:\n" + "\n".join(s.display())

    _edit_session(tmp_path, steps)
