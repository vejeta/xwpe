"""The language server's start question keeps his text, on X11.

Opening a Scala file asks, by itself, whether Metals may start (it runs the
folder's build).  The question takes no plain key: Alt and its letter, or Tab
then Enter, answer it.  What the user types for his file while it is up is not
an answer and is not lost: it is in his file when the box is gone, in the order
he typed it, with what he typed before the box was read.  The editor is stopped
just before the box's first read (XWPE_UI_HOLD), so "before" and "during" are
by order of events, not by a time.  The Wayland twin runs this same body; the
terminal rows are in tests/test_lsp_menu.py.
"""
import os
import re

import pytest

from conftest import wait_for
import test_lsp_on_the_loop as L

START_BOX = "Command from this folder"
UI = "ui.trace"
SOURCE = "object Demo\n"
BEFORE = ("H", "E")
DURING = ("L", "L", "7", "space", "BackSpace", "BackSpace", "dead_acute", "e")
AFTER = ("O",)
SAID = "HELL\u00e9O"
TRACE_S = 30


class Rig:
    """What the row needs in its own folder before the editor starts: a
    `metals` that ends at once, first on PATH; the start box's hold; the trace;
    and the eager start the other graphical rows turn off."""

    def __call__(self, tmp_path):
        bindir = tmp_path / "bin"
        bindir.mkdir()
        server = bindir / "metals"
        server.write_text("#!/bin/sh\nexit 0\n")
        server.chmod(0o755)
        fifo = tmp_path / "box.fifo"
        os.mkfifo(str(fifo))
        return {"PATH": "%s:%s" % (bindir, os.environ.get("PATH", "")),
                "XWPE_UI_TRACE": str(tmp_path / UI),
                "XWPE_UI_HOLD": "%s=%s" % (START_BOX, fifo),
                "XWPE_LSP_NO_EAGER": None}


def _ui(tmp_path):
    return L._read(str(tmp_path / UI))


def _wait_ui(tmp_path, what, needle):
    wait_for(lambda: needle in _ui(tmp_path), what, TRACE_S,
             state_fn=lambda: _ui(tmp_path)[-1500:])


@pytest.mark.parametrize("xwpe", [{"XWPE_TEST_ENV_FOR": Rig(), "XWPE_TEST_SOURCE": SOURCE,
                                   "XWPE_TEST_FILE": "Demo.scala"}], indirect=True)
def test_letters_typed_before_during_and_after_the_start_box_reach_the_file(xwpe, tmp_path):
    _wait_ui(tmp_path, "the editor to stop before the box's first read", "hold %s" % START_BOX)
    for key in BEFORE:
        xwpe.key_now(key)
    keeper = os.open(str(tmp_path / "box.fifo"), os.O_RDWR)
    os.write(keeper, b"x")
    os.close(keeper)
    _wait_ui(tmp_path, "the box to read its first key", "ask %s dropped=" % START_BOX)
    for key in DURING:
        xwpe.key_now(key)
    xwpe.key("alt+r", delay=0.3)
    _wait_ui(tmp_path, "the answer", "startcmd answer lsp/metals run")
    for key in AFTER:
        xwpe.key_now(key)
    xwpe.save()
    assert xwpe.saved_text().startswith(SAID + SOURCE), xwpe.saved_text() + _ui(tmp_path)


@pytest.mark.parametrize("xwpe", [{"XWPE_TEST_ENV_FOR": Rig(), "XWPE_TEST_SOURCE": SOURCE,
                                   "XWPE_TEST_FILE": "Demo.scala"}], indirect=True)
def test_a_tab_and_a_return_typed_into_the_start_box_are_his_text_and_choose_nothing(xwpe, tmp_path):
    """Typing "a", Tab, "b", Return while the box is up (no pause before the
    Tab): nothing is chosen, and the file has all of it."""
    _wait_ui(tmp_path, "the editor to stop before the box's first read", "hold %s" % START_BOX)
    keeper = os.open(str(tmp_path / "box.fifo"), os.O_RDWR)
    os.write(keeper, b"x")
    os.close(keeper)
    _wait_ui(tmp_path, "the box to read its first key", "ask %s dropped=" % START_BOX)
    for key in ("a", "Tab", "b", "Return"):
        xwpe.key_now(key)
    assert "startcmd answer" not in _ui(tmp_path), _ui(tmp_path)
    xwpe.key("alt+r", delay=0.3)
    _wait_ui(tmp_path, "the answer", "startcmd answer lsp/metals run")
    xwpe.save()
    assert re.match(r"a\s+b\n" + SOURCE, xwpe.saved_text()), xwpe.saved_text() + _ui(tmp_path)


@pytest.mark.parametrize("pace_s", [0.0, 1.3], ids=["fast", "slow"])
@pytest.mark.parametrize("xwpe", [{"XWPE_TEST_ENV_FOR": Rig(), "XWPE_TEST_SOURCE": SOURCE,
                                   "XWPE_TEST_FILE": "Demo.scala"}], indirect=True)
def test_code_typed_into_the_start_box_runs_nothing_at_a_fast_and_a_slow_pace(xwpe, tmp_path, pace_s):
    """a, Return, Tab, Return: the first key is text, so Tab and Return are text
    for as long as the box stands; nothing answers it and all of it is in the
    file when Alt-R answers."""
    _wait_ui(tmp_path, "the editor to stop before the box's first read", "hold %s" % START_BOX)
    keeper = os.open(str(tmp_path / "box.fifo"), os.O_RDWR)
    os.write(keeper, b"x")
    os.close(keeper)
    _wait_ui(tmp_path, "the box to read its first key", "ask %s dropped=" % START_BOX)
    for key in ("a", "Return", "Tab", "Return"):
        if pace_s:
            xwpe.key(key, delay=pace_s)
        else:
            xwpe.key_now(key)
    assert "startcmd answer" not in _ui(tmp_path), _ui(tmp_path)
    xwpe.key("alt+r", delay=0.3)
    _wait_ui(tmp_path, "the answer", "startcmd answer lsp/metals run")
    xwpe.save()
    assert re.match(r"a\n\s*\n\s*" + SOURCE, xwpe.saved_text()), xwpe.saved_text() + _ui(tmp_path)


@pytest.mark.parametrize("pace_s", [0.0, 1.3], ids=["fast", "slow"])
@pytest.mark.parametrize("xwpe", [{"XWPE_TEST_ENV_FOR": Rig(), "XWPE_TEST_SOURCE": SOURCE,
                                   "XWPE_TEST_FILE": "Demo.scala"}], indirect=True)
def test_tab_tab_return_on_an_empty_line_runs_nothing_and_is_all_in_the_file(xwpe, tmp_path, pace_s):
    """Two Tabs and Return before any other key: only Alt with its letter, a
    click and Esc answer the box, so nothing runs and all three keys are in the
    file (an indent of two Tabs, then a line break)."""
    _wait_ui(tmp_path, "the editor to stop before the box's first read", "hold %s" % START_BOX)
    keeper = os.open(str(tmp_path / "box.fifo"), os.O_RDWR)
    os.write(keeper, b"x")
    os.close(keeper)
    _wait_ui(tmp_path, "the box to read its first key", "ask %s dropped=" % START_BOX)
    for key in ("Tab", "Tab", "Return"):
        if pace_s:
            xwpe.key(key, delay=pace_s)
        else:
            xwpe.key_now(key)
    assert "startcmd answer" not in _ui(tmp_path), _ui(tmp_path)
    xwpe.key("alt+r", delay=0.3)
    _wait_ui(tmp_path, "the answer", "startcmd answer lsp/metals run")
    xwpe.save()
    assert re.match(r"\s+\n\s*" + SOURCE, xwpe.saved_text()), xwpe.saved_text() + _ui(tmp_path)


@pytest.mark.parametrize("xwpe", [{"XWPE_TEST_ENV_FOR": Rig(), "XWPE_TEST_SOURCE": SOURCE,
                                   "XWPE_TEST_FILE": "Demo.scala"}], indirect=True)
def test_alt_f_and_s_typed_under_the_start_box_open_the_menu_and_save_when_it_is_gone(xwpe, tmp_path):
    """abc, Alt-F, s under the box, then Escape: Alt-F is no button of the box,
    so it is one of his keys, kept in its place; when the box is gone abc is in
    the file and the menu's s has saved it."""
    _wait_ui(tmp_path, "the editor to stop before the box's first read", "hold %s" % START_BOX)
    keeper = os.open(str(tmp_path / "box.fifo"), os.O_RDWR)
    os.write(keeper, b"x")
    os.close(keeper)
    _wait_ui(tmp_path, "the box to read its first key", "ask %s dropped=" % START_BOX)
    for key in ("a", "b", "c"):
        xwpe.key_now(key)
    xwpe.key("alt+f", delay=0.3)
    xwpe.key("s", delay=0.3)
    assert "startcmd answer" not in _ui(tmp_path), _ui(tmp_path)
    xwpe.key("Escape", delay=0.6)
    wait_for(lambda: (tmp_path / "Demo.scala").read_text() == "abc" + SOURCE, "the menu's Save",
             TRACE_S, state_fn=lambda: (tmp_path / "Demo.scala").read_text() + _ui(tmp_path)[-800:])
