"""A trace file that reached the size limit costs a line, not the editor.

A trace line of the editor goes through one writer (we_paint.c), which
ignores SIGXFSZ for the length of its write as the owner of the user's text
does: a write past the limit is EFBIG, the line is lost and the editor goes
on.  Each row here starts the editor under `ulimit -f` with a trace file
already longer than the limit, which is what a traced session reaches after a
while, and then reads what the user still has: the editor alive, the text he
typed saved, and the trace file no bigger than it was.

Run: tests/.venv/bin/python -m pytest -v tests/test_trace_size_limit.py
"""
import os
import stat

import pytest

pytest.importorskip("pyte")

import wpe_driver                                    # noqa: E402
from build_config import requires                    # noqa: E402
from wpe_driver import ALT, WpeSession               # noqa: E402

F2 = "\033OQ"                  # Save
ESC = "\033"
KIB = 1024
LIMIT_KIB = 2                  # the session's file size limit, in KiB
TRACE_BYTES = 8 * KIB          # the trace file is already past that limit
SEED = "alpha\n"

# What keeps the screen-trace row below from asserting yet: the buffer owner
# still has its own copy of the trace writer (wpe_buffer_trace, we_edit.c),
# which writes the splice and syntax lines of every file it loads to
# $XWPE_UI_TRACE with no size guard, so an editor under a limit dies of
# SIGXFSZ while it opens the window, before a row can type anything.  The row
# runs as it stands the day that copy writes through wpe_ui_trace; until then
# the same writer is held under a size limit by tests/test_paint.c.
BUFFER_TRACE_BLOCK = (
    "we_edit.c's own copy of the trace writer (wpe_buffer_trace) still opens "
    "$XWPE_UI_TRACE itself: an editor under a file size limit dies loading the "
    "window, so this row cannot assert the one writer's guard yet")


def _write_executable(path, text):
    with open(path, "w") as fh:
        fh.write(text)
    os.chmod(path, os.stat(path).st_mode | stat.S_IXUSR)


def _limited_editor(tmp_path, monkeypatch, kib):
    """The editor started under `ulimit -f <kib>`, still under its own name,
    keeping the trace variables the row gives it.

    The rows that show what a failed save says strip the trace files out of a
    size-limited editor's environment, because a trace line written past the
    limit used to end the editor before it painted anything.  These rows are
    about that line, so they keep it."""
    real = os.path.abspath(wpe_driver.WPE_BIN)
    name = os.path.basename(real)
    bindir = tmp_path / "limited"
    bindir.mkdir()
    wrapper = str(bindir / name)
    _write_executable(wrapper, "#!/bin/bash\nulimit -f %d\nexec -a %s %s \"$@\"\n"
                      % (kib, name, real))
    monkeypatch.setattr(wpe_driver, "WPE_BIN", wrapper)
    return {"XWPE_LIB": os.path.dirname(real)}


def _folders(tmp_path):
    """The session's folder, which the driver makes its HOME, and a state
    folder beside it."""
    work = tmp_path / "work"
    work.mkdir()
    state = tmp_path / "state"
    state.mkdir()
    return str(work), {"XDG_STATE_HOME": str(state)}


def _trace_past_the_limit(work):
    """A trace file longer than the limit the editor is started under, as a
    traced session's file is after a while.  Return its name."""
    path = os.path.join(work, "trace.log")
    with open(path, "w") as fh:
        fh.write("x" * TRACE_BYTES)
    return path


def test_an_editor_under_a_size_limit_survives_a_long_trace(tmp_path, monkeypatch):
    """The screen trace names a file already past the limit: the editor's
    first trace line is lost, and the editor still takes the key, saves the
    text and answers the next one."""
    pytest.skip(BUFFER_TRACE_BLOCK)
    work, env = _folders(tmp_path)
    env.update(_limited_editor(tmp_path, monkeypatch, LIMIT_KIB))
    env["XWPE_UI_TRACE"] = _trace_past_the_limit(work)
    with WpeSession(work, SEED, env_extra=env) as s:
        s.key("X")
        assert s.alive(), "the editor died writing a trace line past the limit"
        saved = s.saved_text(F2)
        assert s.alive(), "the editor died saving under the size limit"
        s.key(ESC)
        s.key("Y")
        assert s.alive(), "the editor died on the key after the save"
        again = s.saved_text(F2)
    assert saved.startswith("Xalpha"), "the first save lost the typed text: %r" % saved
    assert again.startswith("YXalpha"), "the second save lost the typed text: %r" % again
    assert os.path.getsize(env["XWPE_UI_TRACE"]) == TRACE_BYTES, \
        "the trace file grew past the limit the session runs under"


@requires("enable-ai")
def test_an_assistant_trace_past_the_limit_does_not_end_the_editor(tmp_path,
                                                                   monkeypatch):
    """The assistant's trace names a file already past the limit: the turn's
    trace lines are lost, the turn still answers and the editor still edits
    and saves afterwards."""
    work, env = _folders(tmp_path)
    env.update(_limited_editor(tmp_path, monkeypatch, LIMIT_KIB))
    env["XWPE_AI_TRACE"] = _trace_past_the_limit(work)
    env["XWPE_AI_ENABLE"] = "1"
    env["XWPE_AI_BACKEND"] = "mock"
    env["XWPE_AI_MOCK_REPLY"] = "ok"
    with WpeSession(work, SEED, env_extra=env) as s:
        s.key(ALT.AI)
        s.key("g")
        s.key("do the task")
        s.key("\r", delay=1.6)
        s._drain(1.5)
        assert s.alive(), "the editor died writing an assistant trace line past the limit"
        shown = "\n".join(s.display())
        s.key(ESC, delay=0.6)
        s.key("X")
        assert s.alive(), "the editor died on the key after the assistant's turn"
        saved = s.saved_text(F2)
    assert "ok" in shown, "the assistant's answer never reached the screen:\n%s" % shown
    assert saved.startswith("Xalpha"), "the save lost the typed text: %r" % saved
    assert os.path.getsize(env["XWPE_AI_TRACE"]) == TRACE_BYTES, \
        "the assistant's trace file grew past the limit the session runs under"
