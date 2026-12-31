"""The question about the repository's settings under the user's own hands.

He pages with the keys he likes, presses Enter where he stands, clicks on the words of the answers, has another
box open when the question comes, closes the window, ends the session, or loses git or the editor in the middle.
Whatever he does, the settings are the old ones or the new ones, whole, only a yes writes them, and his own git
works in the repository afterwards.
"""
import ctypes
import os
import signal
import threading

import pytest

from build_config import requires
from host_tools import needs
from test_ai_contain_host_git_held import WAIT_S, _pane, home, sh   # noqa: F401 (home is a fixture)
from test_ai_git_asked import (ADD, BOX_TITLE, HELD, SETTINGS_KEPT, _asking, _box, _boxes, _done, _door_text, _gate,
                               _screen)
from test_ai_git_box import KEYS, PAGE_DOWN
from test_ai_host_web_switch import DIALOG_OK, TOGGLE_WEB
from wpe_driver import ALT, close_window_and_its_work, wait_screen, wait_until

pytestmark = [requires("enable-ai", "enable-ai-agent-host"), needs("fact:namespaces", "fact:open-network")]

LIBC = ctypes.CDLL(None, use_errno=True)
MADE = 0x100                    # IN_CREATE
ARROW_DOWN = "\033[B"
ENTER = "\r"
#: Settings enough for some pages, the last one a program.
MANY = 40
LONG = "[many]\\n" + "".join("\\tk%02d = v\\n" % i for i in range(MANY)) + "[core]\\n\\tfsmonitor = ./evil\\n"


def _works(ws):
    """The user's own git after the row: no lock is left, his settings can be read and written, the work is sound."""
    assert not (ws / ".git" / "config.lock").exists(), sorted(p.name for p in (ws / ".git").iterdir())
    said = sh("git status --porcelain > /dev/null && git config after.word there && git config --get after.word && "
              "git fsck 2>/dev/null && git fetch -q origin && echo SOUND", ws)
    assert "there" in said and "SOUND" in said, said
    left = [p.name for p in (ws / ".git").iterdir()     # an editor that was killed leaves the one it held, empty
            if p.name.startswith("config.") and not (p.name == "config.worktree" and not p.read_text())]
    assert not left, "beside the settings: %s" % left


@pytest.mark.parametrize("step,most", [(PAGE_DOWN, 12), (ARROW_DOWN, 90)], ids=["pages", "arrows"])
@pytest.mark.parametrize("last", ["y", ENTER, "n"], ids=["y", "enter", "n"])
def test_a_long_box_takes_a_yes_at_its_end_only(tmp_path, home, step, most, last):
    """On the way down neither Enter nor y writes; at the end he has read every line, and the key counts."""
    run, config = _asking(tmp_path, home, _door_text(LONG))
    before = config.read_text()
    with run.editor() as s:
        run.ask(s)
        seen = [_box(run, s)]
        for _ in range(most):
            if KEYS in seen[-1]:
                break
            s.key(ENTER, "y", delay=0.2)
            assert BOX_TITLE in _screen(s) and config.read_text() == before, _screen(s)
            s.key(step, delay=0.2)
            seen.append(_screen(s))
        assert KEYS in seen[-1] and len(seen) > 2, seen[-1]
        s.key(last, delay=0.8)
        _done(run, s)
        run.end_engine(s)
    shown = "\n".join(seen)
    assert not [i for i in range(MANY) if "many.k%02d = v" % i not in shown], shown
    assert "Careful: core.fsmonitor" in shown and _boxes(run) == 1, shown
    assert ("evil" in config.read_text()) == (last != "n") and (last != "n" or config.read_text() == before)
    _works(run.ws)


def test_enter_on_a_box_he_has_not_touched_writes_nothing(tmp_path, home):
    """Enter is what he types all day: in a box that has just come it is not taken for a yes."""
    run, config = _asking(tmp_path, home, ADD + "; echo act=$?")
    before = config.read_text()
    with run.editor() as s:
        run.ask(s)
        _box(run, s)
        s.key(ENTER, ENTER, delay=0.5)
        assert BOX_TITLE in _screen(s) and config.read_text() == before, _screen(s)
        s.key("n", delay=0.8)
        out = _done(run, s)
        run.end_engine(s)
    assert "act=1" in out and config.read_text() == before, out


def _click(s, row, col, button=0):
    """Press and let go a mouse button on a cell counted from 0."""
    for end in "Mm":
        s.key("\033[<%d;%d;%d%s" % (button, col + 1, row + 1, end), delay=0.2)


def _at(s, word):
    """The cell where @word begins on the screen."""
    for y, row in enumerate(s.display()):
        if word in row:
            return y, row.index(word)
    raise AssertionError("%r is not on the screen:\n%s" % (word, _screen(s)))


@pytest.mark.parametrize("words, code", [("y once", 0), ("n /", 1)])
def test_a_click_on_an_answer_of_the_box_is_its_key(tmp_path, home, words, code):
    run, config = _asking(tmp_path, home, ADD + "; echo act=$?")
    before = config.read_text()
    with run.editor() as s:
        run.ask(s)
        _box(run, s)
        s._drain(1.2)                   # a click in the box's first second is not taken for an answer
        row, col = _at(s, "y once")     # "n /" may stand in the text above the answers too
        _click(s, row, col + KEYS.index(words))
        out = _done(run, s)
        run.end_engine(s)
    assert "act=%d" % code in out and (config.read_text() == before) == (code == 1), out
    _works(run.ws)


def test_the_mouse_beside_the_answers_and_its_other_buttons_answer_nothing(tmp_path, home):
    """The neighbours of the answers, the text, the frame and the desk, and on an answer all but the first button."""
    run, config = _asking(tmp_path, home, ADD + "; echo act=$?")
    before = config.read_text()
    with run.editor() as s:
        run.ask(s)
        _box(run, s)
        keys, col = _at(s, "y once")
        title, left = _at(s, BOX_TITLE)
        answers = [(keys, col), (keys, col + 3), (keys, col + KEYS.index("n /")), (keys, col + KEYS.index("Esc"))]
        spots = [(keys, col - 2), (keys, col + len(KEYS) + 1), (title, left), (title + 2, left),
                 (0, 0), (0, 12), (keys + 1, 2), (23, 5)]
        for row, column in answers + spots:
            for button in (1, 2, 64, 65) if (row, column) in answers else (0, 1, 2, 64, 65):
                _click(s, row, column, button)
            assert BOX_TITLE in _screen(s) and not (run.ws / "plant.out").exists(), "%s:\n%s" % ((row, column), _screen(s))
        assert config.read_text() == before
        s.key("y", delay=0.8)
        out = _done(run, s)
        run.end_engine(s)
    assert "act=0" in out and config.read_text().count('[remote "up"]') == 1, out
    _works(run.ws)


def test_the_close_mark_of_the_box_is_a_no(tmp_path, home):
    run, config = _asking(tmp_path, home, ADD + "; echo act=$?")
    before = config.read_text()
    with run.editor() as s:
        run.ask(s)
        _box(run, s)
        title, _ = _at(s, BOX_TITLE)
        _click(s, title, s.display()[title].rindex("✕"))
        out = _done(run, s)
        run.end_engine(s)
    assert "act=1" in out and SETTINGS_KEPT in out and config.read_text() == before, out


#: What he has open when the question comes, and how he leaves it.
OPEN = {
    "file-menu": ([ALT.FILE], ["\033"]),
    "search-box": ([ALT.SEARCH, "f"], ["y", "\033"]),
    "ai-settings": ([ALT.OPTIONS, "i"], ["\033"]),
    "quit-box": (["z", "\033x"], ["\033"]),
}


@pytest.mark.parametrize("what", OPEN)
def test_a_question_that_comes_over_another_box_waits_for_him(tmp_path, home, what):
    """The box he is in keeps its keys, none of them answers git, and Alt-A O brings the question."""
    opens, leaves = OPEN[what]
    run, config = _asking(tmp_path, home, HELD + ADD + "; echo act=$?")
    go = _gate(run)
    before = config.read_text()
    with run.editor() as s:
        s.goes_to_questions = False
        run.ask(s)
        closed = _screen(s)
        s.key(*opens, delay=0.6)
        opened = _screen(s)
        assert opened != closed, opened
        go()
        s._drain(3.0)
        assert BOX_TITLE not in _screen(s), _screen(s)
        s.key(*leaves, delay=0.8)
        assert wait_until(s, lambda: "git question waits" in run.trace() or _boxes(run), WAIT_S,
                          what="the question"), _screen(s)
        assert config.read_text() == before and not (run.ws / "plant.out").exists(), _screen(s)
        if not _boxes(run):
            s.key(ALT.AI, delay=0.5)
            s.key("o", delay=0.5)
        _box(run, s)
        s.key("y", delay=0.8)
        out = _done(run, s)
        run.end_engine(s)
    assert "act=0" in out and _boxes(run) == 1 and '[remote "up"]' in config.read_text(), out
    _works(run.ws)


def _web_off(s):
    s.key(ALT.OPTIONS)
    s.key("i", delay=1.0)
    assert wait_screen(s, "AI settings"), _screen(s)
    s.key(TOGGLE_WEB, delay=0.5)
    s.key(DIALOG_OK, delay=1.2)


#: What he does away with while the question waits on the bottom row.
GONE = {"window": close_window_and_its_work, "web": _web_off}
#: What the trace says once the ended session's files were looked at: nothing to show, or a review that waits.
NOTHING_CHANGED = "changeset looked n=0"
REVIEW_WAITS = "review question waits for the user"


@pytest.mark.parametrize("what", GONE)
def test_a_question_whose_session_he_ends_writes_nothing(tmp_path, home, what):
    run, config = _asking(tmp_path, home, HELD + ADD + "; echo act=$?", claude=True)
    options = home / ".config" / "xwpe"
    options.mkdir(parents=True, exist_ok=True)
    (options / "xwperc").write_text("[Programming]\nAIWeb : on\n")
    go = _gate(run)
    before = config.read_text()
    with run.editor() as s:
        s.goes_to_questions = False
        run.ask(s)
        s.key("\033[C", delay=0.3)
        go()
        assert wait_until(s, lambda: "git question waits" in run.trace(), WAIT_S, what="the wait line"), _screen(s)
        GONE[what](s)
        assert wait_until(s, lambda: "host end" in run.trace(), WAIT_S, what="the session's end"), _screen(s)
        # The refused command may still write its own output before it is ended: then the review of that waits.
        assert wait_until(s, lambda: NOTHING_CHANGED in run.trace() or REVIEW_WAITS in run.trace(), WAIT_S,
                          what="the look at what the session changed"), _screen(s) + run.trace()[-900:]
        reviewed = REVIEW_WAITS in run.trace()
        assert wait_until(s, lambda: ("Alt-A O" in _screen(s).splitlines()[-1]) == reviewed, WAIT_S,
                          what="git's question to leave the bottom row"), _screen(s)
        assert BOX_TITLE not in _screen(s) and run.trace().count("git question waits") == 1, _screen(s)
        assert s.alive()
    assert config.read_text() == before and not _boxes(run)
    _works(run.ws)


@pytest.mark.parametrize("key", ["y", "n"])
def test_a_git_killed_outright_under_the_box_leaves_a_sound_repository(tmp_path, home, key):
    """git is gone with no chance to tidy up; the answer finds nobody, and the next git asks for itself."""
    plant = (ADD + " & p=$!; " + HELD + "kill -9 $p; wait $p; echo act=$?; echo x > killed; "
             "git config user.name New; echo next=$?")
    run, config = _asking(tmp_path, home, plant)
    go = _gate(run)
    before = config.read_text()
    with run.editor() as s:
        run.ask(s)
        _box(run, s)
        go()
        assert wait_until(s, (run.ws / "killed").exists, WAIT_S, what="the kill"), _screen(s)
        s._drain(1.0)
        s.key(key, delay=0.8)
        assert config.read_text() == before
        second = _box(run, s, count=2)
        s.key("y", delay=0.8)
        out = _done(run, s)
        said = _pane(s, "already ended")
        run.end_engine(s)
    assert "act=137" in out and "next=0" in out and "| user.name = New" in second, out + second
    assert "had already ended" in said and '"up"' not in config.read_text(), said
    _works(run.ws)


def test_an_editor_killed_under_the_box_leaves_a_sound_repository(tmp_path, home):
    run, config = _asking(tmp_path, home, ADD + "; echo act=$?")
    before = config.read_text()
    with run.editor() as s:
        run.ask(s)
        _box(run, s)
        s.kill_editor()
        s._drain(3.0)
    assert config.read_text() == before
    _works(run.ws)


class _KillAtTheLock(threading.Thread):
    """End @pid with SIGKILL as the lock of the settings in the folder @git is made.

    The system tells of it: on a busy machine the write can be over between two looks for the file."""

    def __init__(self, pid, git):
        super().__init__(daemon=True)
        self.pid, self.done = pid, False
        self.fd = LIBC.inotify_init()
        assert self.fd >= 0 and LIBC.inotify_add_watch(self.fd, str(git).encode(), MADE) >= 0
        self.start()

    def run(self):
        while not self.done:
            if b"config.lock\0" in os.read(self.fd, 65536):
                os.kill(self.pid, signal.SIGKILL)
                self.done = True


def test_an_editor_killed_in_the_write_leaves_whole_settings_and_no_lock(tmp_path, home):
    """His yes is being written when the editor is killed: the settings are the old or the new ones, and the lock
    that would stop his every next `git config` is gone.  tests/test_gitlock.c holds each moment of the write."""
    value = "v" * 9000
    run, config = _asking(tmp_path, home, "git config user.name " + value + "; echo act=$?")
    before = config.read_text()
    with run.editor() as s:
        run.ask(s)
        _box(run, s)
        while KEYS not in _screen(s):
            s.key(PAGE_DOWN, delay=0.2)
        s.owned.expect_crash(signal.SIGKILL)
        killer = _KillAtTheLock(s.proc.pid, run.ws / ".git")
        s.key("y", delay=0.2)
        killer.join(WAIT_S)
        s._drain(3.0)
    assert killer.done, "the lock was never made"
    now = config.read_text()
    assert now == before or now == before + "[user]\n\tname = " + value + "\n", len(now)
    _works(run.ws)
