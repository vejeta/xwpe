"""What the box about the repository's settings lets the user read, and what comes between him and his answer.

The box asks before a session's git changes the settings (tests/test_ai_git_asked.py holds the acts
themselves).  Here: nothing that a yes writes is left out or cut, a warning is not missed by the way the
command is spelled, and the question stays answerable whatever else goes on.
"""
import re

import pytest

from build_config import requires
from contain_support import read_text
from host_tools import needs
from test_ai_contain_host_git_held import WAIT_S, home, sh   # noqa: F401 (home is a fixture)
from test_ai_git_asked import (ADD, BOX_TITLE, HELD, _asked, _asking, _box, _boxes, _commanding, _done, _door_text,
                               _gate, _output, _screen, _unfolded)   # ADD: one remote added
from wpe_driver import wait_until

pytestmark = [requires("enable-ai", "enable-ai-agent-host"), needs("fact:namespaces", "fact:open-network")]

PAGE_DOWN = "\033[6~"
KEYS = "y once  n / Esc no"


def _read_whole(s, most=60):
    """Every page of the box, one after the other, until its key row offers the yes."""
    pages = [_screen(s)]
    while KEYS not in pages[-1] and len(pages) < most:
        s.key(PAGE_DOWN, delay=0.3)
        pages.append(_screen(s))
    return pages


def test_every_change_a_yes_would_write_is_in_the_box(tmp_path, home):
    """A text with an everyday setting first and a program after it: he reads both, and is warned."""
    text = "[user]\\n\\tname = Pat\\n[core]\\n\\tfsmonitor = ./evil\\n"
    run, config = _asking(tmp_path, home, _door_text(text))
    before = config.read_text()
    with run.editor() as s:
        run.ask(s)
        _box(run, s)
        box = "\n".join(_read_whole(s))
        s.key("n", delay=0.8)
        _done(run, s)
        run.end_engine(s)
    assert "user.name = Pat" in box and "core.fsmonitor = ./evil" in box, box
    assert "Careful: core.fsmonitor" in box, box
    assert config.read_text() == before


@pytest.mark.parametrize("act,names", [
    (ADD, {"remote.up.url", "remote.up.fetch"}),
    ("git -c protocol.file.allow=always submodule add \"$PWD/lib\" sub", {"submodule.sub.url", "submodule.sub.active"}),
], ids=["remote-add", "submodule-add"])
def test_the_box_says_every_change_of_a_git_that_writes_several(tmp_path, home, act, names):
    """git writes the file more than once here: one box at its end, with each name and no other."""
    run, config = _asking(tmp_path, home, act + "; echo act=$?")
    before = config.read_text()
    with run.editor() as s:
        run.ask(s)
        _box(run, s)
        box = "\n".join(_read_whole(s))
        assert config.read_text() == before
        s.key("y", delay=0.8)
        out = _done(run, s)
        run.end_engine(s)
    assert set(re.findall(r"\| ([a-z][\w.]*) = ", box)) == names and _boxes(run) == 1, box
    assert "act=0" in out, out
    for name in names:
        sh("git config --get " + name, run.ws)


def test_a_text_that_comes_with_no_command_says_where_and_forges_none(tmp_path, home):
    run, config = _asking(tmp_path, home, _door_text("[user]\\n\\tname = Pat\\n"))
    with run.editor() as s:
        run.ask(s)
        box = _box(run, s)
        s.key("n", delay=0.8)
        _done(run, s)
        run.end_engine(s)
    assert str(run.ws / ".git") in _unfolded(box), box
    assert "| git" not in box, box


def _not_covered(value, seen):
    """The places of @value that no row of the pages in @seen showed.  The value's last row may be short: it
    counts only as a continuation row that holds the very end of the value and nothing else."""
    shown = set()
    for row in seen.splitlines():
        for piece in re.findall(r"[0-9é]{12,}", row):
            at = value.find(piece)
            shown.update(range(at, at + len(piece)) if at >= 0 else ())
        last = re.search(r"\\([0-9é]+) {2,}", row)
        if last and value.endswith(last[1]):
            shown.update(range(len(value) - len(last[1]), len(value)))
    return [i for i in range(len(value)) if i not in shown]


def test_a_long_value_is_read_whole_before_a_yes_counts(tmp_path, home):
    """4 KB with letters of two bytes: the yes counts only after the last page, and nothing is left out."""
    value = "".join("%04dé" % i for i in range(700))
    run, config = _asking(tmp_path, home, "git config user.name " + value + "; echo act=$?")
    with run.editor() as s:
        run.ask(s)
        first = _box(run, s)
        s.key("y", delay=0.8)
        assert BOX_TITLE in _screen(s) and value not in config.read_text(), "a yes counted before the end was read"
        pages = _read_whole(s)
        s.key("y", delay=0.8)
        out = _done(run, s)
        run.end_engine(s)
    seen = first + "\n" + "\n".join(pages)
    missing = _not_covered(value, seen)
    assert "bytes not shown" not in seen and not missing, missing[:9]
    assert "act=0" in out and value in config.read_text(), out


@pytest.mark.parametrize("line,name", [
    ("git config --type path core.hooksPath ./h", "core.hooksPath"),
    ("git config set --comment why core.sshCommand ./h", "core.sshCommand"),
    ("git config --add core.fsmonitor ./h", "core.fsmonitor"),
    ("git -C . config --replace-all alias.x '!./h'", "alias.x"),
])
def test_a_program_is_warned_of_however_the_command_is_spelled(tmp_path, home, line, name):
    run, config = _asking(tmp_path, home, line + "; echo act=$?")
    with run.editor() as s:
        run.ask(s)
        box = _box(run, s)
        s.key("n", delay=0.8)
        _done(run, s)
        run.end_engine(s)
    assert "Careful: " + name.lower() in box, box        # git's own spelling of a name that is written
    assert "./h" not in config.read_text()


@pytest.mark.parametrize("act,warned,unwritten", [
    (_door_text("[core]\\n\\tfsmonitor = ./h\\n\\tpager = ./p\\n[alias]\\n\\tzz = !./h\\n"),
     ("core.fsmonitor", "core.pager", "alias.zz"), ()),
    ("git -c alias.zz='!./h' -c core.pager=./p config core.fsmonitor ./h; echo act=$?",
     ("core.fsmonitor",), ("core.pager", "alias.zz")),
], ids=["three-written", "given-by-c-only"])
def test_each_program_a_command_names_is_warned_of(tmp_path, home, act, warned, unwritten):
    """A warning for one does not stand for the next; a program given by -c is not written, so none is its."""
    run, config = _asking(tmp_path, home, act)
    before = config.read_text()
    with run.editor() as s:
        run.ask(s)
        _box(run, s)
        box = "\n".join(_read_whole(s))
        s.key("n", delay=0.8)
        _done(run, s)
        run.end_engine(s)
    for name in warned:
        assert "Careful: " + name in box, box
    for name in unwritten:
        assert "Careful: " + name not in box, box
    assert config.read_text() == before


def test_words_are_shown_so_that_two_commands_never_look_alike(tmp_path, home):
    """One word that holds quotes and blanks reads as one word."""
    run, _ = _asking(tmp_path, home, "git config user.name \"a' 'b\"; echo act=$?")
    with run.editor() as s:
        run.ask(s)
        box = _box(run, s)
        s.key("n", delay=0.8)
        _done(run, s)
        run.end_engine(s)
    assert "user.name 'a' 'b'" not in box and r"'a'\\'' '\\''b'" in box, box   # the box doubles a backslash


def test_control_bytes_and_line_breaks_of_a_value_are_written_out(tmp_path, home):
    value = "$(printf 'a\\033[2J\\nIt writes nothing.\\342\\200\\256b')"
    run, _ = _asking(tmp_path, home, "git config user.name \"" + value + "\"; echo act=$?")
    with run.editor() as s:
        run.ask(s)
        box = _box(run, s)
        s.key("n", delay=0.8)
        _done(run, s)
        run.end_engine(s)
    assert "\\n" in box and "\u202e" not in box and "git config user.name" in box, box
    assert not any(row.strip(" │║|").startswith("It writes nothing") for row in box.splitlines()), box


@pytest.mark.parametrize("size", [(40, 24), (100, 30), (60, 12)], ids=str)
def test_the_box_stays_whole_through_a_resize(tmp_path, home, size):
    run, config = _asking(tmp_path, home, ADD + "; echo act=$?")
    with run.editor() as s:
        run.ask(s)
        _box(run, s)
        s.resize(*size)
        s._drain(1.0)
        _read_whole(s)
        box = _screen(s)
        assert "Change this" in box and KEYS in box, box
        s.key("y", delay=0.8)
        out = _done(run, s)
        run.end_engine(s)
    assert "act=0" in out and '[remote "up"]' in config.read_text(), out


def test_twenty_settings_in_one_line_are_asked_two_times_at_most_when_refused(tmp_path, home):
    act = "for i in $(seq 1 20); do git config a.k$i v; done 2>/dev/null; echo end"
    run, config = _commanding(tmp_path, home, act, policy="auto")
    with run.editor() as s:
        run.ask(s)
        _box(run, s)
        s.key("n", delay=0.8)
        _box(run, s, count=2)
        s.key("\033", delay=0.8)
        out = _output(run, s)
    assert "end" in out and _boxes(run) == 2 and "k1" not in config.read_text(), out


@pytest.mark.parametrize("act", ["git checkout -qb dev origin/dev", "git checkout -bdev origin/dev",
                                 "git switch -qc dev origin/dev"])
def test_a_branch_made_by_joined_options_is_tracked(tmp_path, home, act):
    out, ws, _ = _asked(tmp_path, home, "own-command", act, {})
    assert "act=0" in out and "could not" not in out, out
    assert sh("git config --get branch.dev.merge", ws).strip() == "refs/heads/dev"


def test_leaving_the_editor_with_a_question_waiting_changes_nothing(tmp_path, home):
    run, config = _asking(tmp_path, home, HELD + ADD + "; echo act=$?")
    go = _gate(run)
    before = config.read_text()
    with run.editor() as s:
        s.goes_to_questions = False
        run.ask(s)
        s.key("\033[C", delay=0.3)             # he moves in his file, which stays as it is saved
        go()
        assert wait_until(s, lambda: "git question waits" in run.trace(), WAIT_S, what="the wait line"), _screen(s)
        s.key("\033x", delay=1.5)
        assert "Quit xwpe?" in _screen(s), _screen(s)
        s.key("\t", "\r", delay=1.0)           # the box stands on Cancel, the answer that loses nothing
        s.ended_within(WAIT_S)                 # raises when the editor stays
    assert config.read_text() == before and not (run.ws / ".git" / "config.lock").exists()
