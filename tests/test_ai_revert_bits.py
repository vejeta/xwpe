"""The permission bits of a file are part of it: the review names a change of them and r takes it back.

A command of the assistant changes the mode of the user's files: a script loses its x, a file is made unreadable, a
private one is opened to all.  The review has a row for each, r puts the bits back, and the last line says ALL only
when they are.

Run: WPE_BIN=$PWD/wpe python3 -m pytest -q tests/test_ai_revert_bits.py
"""
import os
import re
import signal
import stat
import tempfile

import pytest

import gui_owner
import host_git
from build_config import requires
from mode_premise import folder_mode_is_obeyed
from seen_premise import BIRTHS, proves_age
from test_ai_changeset import ORIG, _messages_now
from test_ai_host_review_turn import in_his_file, shown
from test_ai_open_run import HOLDS, Cut, says_to_each
from test_ai_review_kept import ALT_X, AT_THE_START, Ws
from wpe_driver import (OwnWaySession, pane_rows_drawn, pane_says, pane_text_with_history, wait_file_question,
                        wait_screen, wait_until)

pytestmark = [requires("enable-ai"), pytest.mark.wpe_row_budget(300)]
GIT = pytest.mark.parametrize("git", [True, False], ids=["git", "no-git"])
ALL = "ALL changes reverted"
NOT_READ = "a folder or a file could not be read, so what the run did to how git stores files could not be checked"


def _bits(path):
    return stat.S_IMODE(os.lstat(path).st_mode)


def _workspace(tmp_path, git, command, files, config=()):
    """@files: {name: (text, bits)}, committed when there is git; the run is one command."""
    ws = Ws(tmp_path, git=git, builtin="TOOL run_command " + command + "@@TURN@@DONE ok")
    for name, (text, bits) in files.items():
        (ws.dir / name).write_text(text)
        (ws.dir / name).chmod(bits)
    if git:
        for key, value in config:
            ws.git("config", key, value)
        ws.commit(*files)
        for name, (_, bits) in files.items():
            assert _bits(ws.dir / name) == bits
    return ws


def _reviewed(ws):
    ws.ask()
    ws.owed()
    ws.open_it()
    return shown(ws.s)


def _open_again(ws):
    reviews = ws.trace().count(gui_owner.REVIEW_SETTLED)
    ws.s.open_question_by_key()
    ws.opens(count=reviews + 1)


# @scenario SC-ai-revert-bits-01
@GIT
def test_r_puts_the_bits_back_and_the_script_runs_again(tmp_path, git):
    files = {"run.sh": ("#!/bin/sh\necho it runs\n", 0o755), "key.txt": ("private\n", 0o600), "plain.txt": ("p\n", 0o644)}
    ws = _workspace(tmp_path, git, "chmod 644 run.sh key.txt; chmod 755 plain.txt", files)
    with ws.start() as s:
        screen = _reviewed(ws)
        messages = "\n".join(pane_rows_drawn(s, "Messages"))
        for words in ("run.sh:1: [runs] [AI] mode 0755 to 0644", "key.txt:1: [AI] mode 0600 to 0644",
                      "plain.txt:1: [runs] [AI] mode 0644 to 0755"):
            assert pane_says(messages, words), words + ":\n" + screen
        ws.answer("r")
        assert wait_until(s, lambda: all(_bits(ws.dir / n) == bits for n, (_, bits) in files.items()), 40,
                          what="the bits"), {n: oct(_bits(ws.dir / n)) for n in files}
        assert wait_screen(s, ALL[:20], 20), shown(s)
        assert "it runs" in str(gui_owner.run_tool([str(ws.dir / "run.sh")], 20))


# @scenario SC-ai-revert-bits-02
@GIT
@pytest.mark.skipif(os.getuid() == 0, reason="root reads every file")
def test_a_file_the_run_made_unreadable_comes_back(tmp_path, git):
    ws = _workspace(tmp_path, git, "chmod 000 key.txt", {"key.txt": ("his\n", 0o640)})
    with ws.start() as s:
        assert "key.txt" in _reviewed(ws), shown(s)
        ws.answer("r")
        assert wait_until(s, lambda: _bits(ws.dir / "key.txt") == 0o640, 40, what="the bits"), oct(_bits(ws.dir / "key.txt"))
        assert (ws.dir / "key.txt").read_text() == "his\n"


# @scenario SC-ai-revert-bits-15
@pytest.mark.skipif(os.getuid() == 0, reason="root reads every file")
def test_one_unreadable_file_hides_no_other_change_and_its_text_goes_back(tmp_path):
    """git gives up at a file it cannot read: the review still has the other rows.  What the run wrote into the file
    before it closed it goes back too, and the way back brings that text again."""
    ws = _workspace(tmp_path, True, "echo theirs > key.txt; chmod 000 key.txt; echo theirs > a.txt; echo theirs > b.txt",
                    {"key.txt": ("his\n", 0o600), "a.txt": ("a\n", 0o644), "b.txt": ("b\n", 0o644)})
    with ws.start() as s:
        screen = _reviewed(ws)
        assert "key.txt:1: [AI] mode 0600 to 0000" in screen, screen
        assert "a.txt:1: [AI] +1 -1" in screen and "b.txt:1: [AI] +1 -1" in screen, screen
        ws.answer("r")
        assert wait_until(s, lambda: (ws.dir / "b.txt").read_text() == "b\n" and _bits(ws.dir / "key.txt") == 0o600, 40,
                          what="the revert"), shown(s)
        assert wait_until(s, lambda: (ws.dir / "key.txt").read_text() == "his\n", 20, what="the text"), shown(s)
        assert wait_screen(s, ALL[:20], 20), shown(s)
        _open_again(ws)
        ws.answer("r")
        assert wait_until(s, lambda: _bits(ws.dir / "key.txt") == 0, 40, what="the way back"), shown(s)
        (ws.dir / "key.txt").chmod(0o600)
        assert (ws.dir / "key.txt").read_text() == "theirs\n"


# @scenario SC-ai-revert-bits-17
@GIT
def test_a_setuid_the_run_gave_goes(tmp_path, git):
    ws = _workspace(tmp_path, git, "chmod u+s,a+x tool", {"tool": ("t\n", 0o644)})
    with ws.start() as s:
        assert "tool:1: [runs] [AI] mode 0644" in _reviewed(ws), shown(s)
        ws.answer("r")
        assert wait_until(s, lambda: _bits(ws.dir / "tool") == 0o644, 40, what="the bits"), oct(_bits(ws.dir / "tool"))


# @scenario SC-ai-revert-bits-18
@GIT
def test_a_text_he_wrote_since_keeps_no_mode_of_the_run(tmp_path, git):
    """A private file the run opened to all, and he wrote to it before the review: his text stays, the mode goes."""
    ws = _workspace(tmp_path, git, "chmod 644 key.txt", {"key.txt": ("k\n", 0o600)})
    with ws.start() as s:
        ws.ask()
        ws.owed()
        (ws.dir / "key.txt").write_text("his new text\n")
        ws.open_it()
        screen = shown(s)
        assert "key.txt:1: [AI] mode 0600 to 0644" in screen and "key.txt:1: [AI] changed since" in screen, screen
        ws.answer("r")
        assert wait_until(s, lambda: _bits(ws.dir / "key.txt") == 0o600, 40, what="the bits"), shown(s)
        assert (ws.dir / "key.txt").read_text() == "his new text\n"


CLOSES = "echo run > d/in.txt; echo run > d/deep/in.txt; chmod 000 d/deep; chmod 000 d"
IN_D = ("d/in.txt", "d/deep/in.txt")


def _with_folder(tmp_path, git, command=CLOSES):
    """d and d/deep hold a file each; the run changes both files and closes the folders."""
    ws = _workspace(tmp_path, git, command, {"b.txt": ("b\n", 0o644)})
    (ws.dir / "d" / "deep").mkdir(parents=True)
    for folder in ("d/deep", "d"):
        (ws.dir / folder).chmod(0o755)
    for name in IN_D:
        (ws.dir / name).write_text("his\n")
    if git:
        ws.commit(*IN_D)
    return ws


def _open_folders(ws):
    for folder in ("d", "d/deep"):
        (ws.dir / folder).chmod(0o755)


# @scenario SC-ai-revert-bits-19
@pytest.mark.skipif(os.getuid() == 0, reason="root enters every folder")
@GIT
def test_a_folder_the_run_closed_is_opened_and_what_is_in_it_judged(tmp_path, git):
    """With git the texts go back and ALL is said; without it there is no copy of them, and ALL is not said."""
    ws = _with_folder(tmp_path, git)
    try:
        with ws.start() as s:
            screen = _reviewed(ws)
            changes = "\n".join(_messages_now(s))      # the pane beside it repeats the command, which names them
            assert "d:1: [AI] folder mode 0755 to 0000" in changes and "in.txt" not in changes, screen
            ws.answer("r")
            assert wait_until(s, lambda: _bits(ws.dir / "d") == 0o755 and _bits(ws.dir / "d/deep") == 0o755, 60, what="the folders"), shown(s)
            if not git:
                assert wait_screen(s, "reverted; 2 kept", 40), shown(s)
                assert ALL not in shown(s), shown(s)
                return
            assert wait_screen(s, ALL[:20], 40), shown(s)
            assert [(ws.dir / name).read_text() for name in IN_D] == ["his\n", "his\n"]
            _open_again(ws)                   # the way back closes them after the texts are in them
            ws.answer("r")
            assert wait_until(s, lambda: _bits(ws.dir / "d") == 0, 60, what="the way back"), shown(s)
            _open_folders(ws)
            assert [(ws.dir / name).read_text() for name in IN_D] == ["run\n", "run\n"]
    finally:
        _open_folders(ws)


def _he_was_in(ws, *folders, name="his.txt", closes=True):
    """He opens the folders the run closed, changes what is in the last one, and closes them again."""
    folder_mode_is_obeyed(str(ws.dir.parent), 0)
    for folder in folders:
        (ws.dir / folder).chmod(0o755)
    last = ws.dir / folders[-1]
    (last / name).write_text("mine\n")
    if (last / "in.txt").exists():
        (last / "in.txt").write_text("mine too\n")
    for folder in reversed(folders if closes else ()):
        (ws.dir / folder).chmod(0)


# @scenario SC-ai-revert-bits-30
@GIT
@pytest.mark.parametrize("when", ["before-the-review", "while-it-is-open", "left-open", "nested"])
def test_what_he_did_in_a_folder_the_run_had_closed_is_his(tmp_path, git, when):
    """The folder is closed again and has the bits the run gave it: only that somebody touched it tells of him."""
    folders = ("d", "d/deep") if when == "nested" else ("d",)
    ws = _with_folder(tmp_path, git, CLOSES if when == "nested" else "echo run > d/in.txt; chmod 000 d")
    try:
        with ws.start() as s:
            ws.ask()
            ws.owed()
            if when != "while-it-is-open":
                _he_was_in(ws, *folders, closes=when != "left-open")
            ws.open_it()
            if when == "while-it-is-open":
                _he_was_in(ws, *folders)
            ws.answer("r")
            assert wait_until(s, lambda: "changeset revert all failed=" in ws.trace(), 60, what="the revert"), shown(s)
            assert wait_screen(s, "[AI] Alt-A O", 20) or wait_screen(s, "kept", 5), shown(s)
            assert ALL not in shown(s), shown(s)
            _open_folders(ws)
            assert (ws.dir / folders[-1] / "his.txt").read_text() == "mine\n", shown(s)
            assert (ws.dir / folders[-1] / "in.txt").read_text() == "mine too\n", shown(s)
    finally:
        _open_folders(ws)


# @scenario SC-ai-revert-bits-31
@pytest.mark.skipif(os.getuid() == 0, reason="root enters every folder")
@GIT
def test_a_file_he_put_into_a_folder_the_run_made_and_closed_stays(tmp_path, git):
    ws = _workspace(tmp_path, git, "mkdir m; echo made > m/made.txt; chmod 000 m; echo run > b.txt", {"b.txt": ("b\n", 0o644)})
    try:
        with ws.start() as s:
            ws.ask()
            ws.owed()
            _he_was_in(ws, "m")
            ws.open_it()
            ws.answer("r")
            assert wait_until(s, lambda: "changeset revert all failed=" in ws.trace(), 60, what="the revert"), shown(s)
            (ws.dir / "m").chmod(0o755)
            assert (ws.dir / "m" / "his.txt").read_text() == "mine\n", shown(s)
    finally:
        (ws.dir / "m").chmod(0o755)


# @scenario SC-ai-revert-bits-33
@GIT
@pytest.mark.parametrize("bits, way", [("000", "open-before"), ("000", "other-name"), ("000", "nested"),
                                       ("100", "by-name"), ("111", "by-name"), ("300", "by-name")])
def test_text_he_wrote_without_opening_the_folder_is_his(tmp_path, git, bits, way):
    """Nothing of the folder tells of it: only the file itself was changed later than the run left the folder."""
    folder_mode_is_obeyed(str(tmp_path), 0)
    closes = CLOSES if way == "nested" else "echo run > d/in.txt; chmod %s d" % bits
    ws = _with_folder(tmp_path, git, closes)
    changed = ws.dir / ("d/deep/in.txt" if way == "nested" else "d/in.txt")
    outside = tmp_path / "outside.txt"
    os.link(changed, outside)
    try:
        with open(changed, "a") as before, ws.start() as s:
            ws.ask()
            ws.owed()
            with before if way == "open-before" else open(changed if way == "by-name" else outside, "a") as his:
                his.write("mine\n")
            ws.open_it()
            ws.answer("r")
            assert wait_until(s, lambda: "changeset revert all failed=" in ws.trace(), 60, what="the revert"), shown(s)
            assert wait_screen(s, "kept", 20), shown(s)
            assert ALL not in shown(s), shown(s)
            _open_folders(ws)
            assert changed.read_text() == "run\nmine\n", shown(s)
    finally:
        _open_folders(ws)


# @scenario SC-ai-revert-bits-39
@pytest.mark.parametrize("bits, he", [("100", "nobody"), ("111", "nobody")] +
                         [(bits, he) for bits in ("300", "311") for he in ("nobody", "new-file", "moved-in", "link-in")])
def test_a_folder_left_with_an_x_bit_goes_back_but_for_what_he_did(tmp_path, bits, he):
    """The names in it cannot be listed, and with an x bit he can still work in it by name.  With nobody there r is whole."""
    folder_mode_is_obeyed(str(tmp_path), 0)
    ws = _with_folder(tmp_path, True, "echo run > d/in.txt; echo new > d/new.txt; chmod %s d" % bits)
    his = ws.dir / "d" / "his.txt"
    try:
        with ws.start() as s:
            ws.ask()
            ws.owed()
            if he == "new-file":
                his.write_text("mine\n")
            elif he != "nobody":
                (tmp_path / "old.txt").write_text("mine\n")
                os.utime(tmp_path / "old.txt", (1, 1))
                (os.rename if he == "moved-in" else os.link)(tmp_path / "old.txt", his)
            ws.open_it()
            ws.answer("r")
            assert wait_until(s, lambda: "changeset revert all failed=" in ws.trace(), 60, what="the revert"), shown(s)
            assert wait_screen(s, "kept", 20) and ALL not in shown(s), shown(s)      # new.txt: no row had named it
            _open_folders(ws)
            assert (ws.dir / "d/new.txt").read_text() == "new\n", shown(s)
            if he == "nobody":
                assert (ws.dir / "d/in.txt").read_text() == "his\n", shown(s)
            else:
                assert his.read_text() == "mine\n", shown(s)
    finally:
        _open_folders(ws)


# @scenario SC-ai-revert-bits-34
@GIT
def test_text_he_wrote_into_a_file_the_run_made_unreadable_is_his(tmp_path, git):
    """The look at the run's end could not read the file; its change time tells that somebody wrote to it since."""
    folder_mode_is_obeyed(str(tmp_path), 0)
    ws = _workspace(tmp_path, git, "echo run > key.txt; chmod 000 key.txt", {"key.txt": ("his\n", 0o644)})
    with open(ws.dir / "key.txt", "a") as before, ws.start() as s:
        ws.ask()
        ws.owed()
        before.write("mine\n")
        before.flush()
        ws.open_it()
        ws.answer("r")
        assert wait_until(s, lambda: "changeset revert all failed=" in ws.trace(), 60, what="the revert"), shown(s)
        assert wait_screen(s, "kept", 20), shown(s)
        assert ALL not in shown(s), shown(s)
        if git:
            text = "\n".join(pane_text_with_history(s, ["Its text may have been changed since the run ended"]))
            assert "Its text may have been changed since the run ended" in text, text
        (ws.dir / "key.txt").chmod(0o644)
        assert (ws.dir / "key.txt").read_text() == "run\nmine\n", shown(s)


def _r_and_its_last_line(ws, count):
    """r at the open review; the screen once the revert number `count` is through."""
    ws.answer("r")
    assert wait_until(ws.s, lambda: ws.trace().count("changeset revert all failed=") >= count, 60, what="the revert"), shown(ws.s)
    ws.s._drain(0.5)
    return shown(ws.s)


# @scenario SC-ai-revert-bits-35
@GIT
def test_a_second_r_says_all_only_of_files_that_are_back(tmp_path, git):
    """r, the way back, r again.  Without git nobody has the old text of what is in d: it is still the run's after both,
    and the second r, which has only the list of the first, must not call that ALL."""
    folder_mode_is_obeyed(str(tmp_path), 0)
    ws = _with_folder(tmp_path, git)
    try:
        with ws.start() as s:
            _reviewed(ws)
            first = _r_and_its_last_line(ws, 1)
            assert (ALL in first) == git, first
            _open_again(ws)
            _r_and_its_last_line(ws, 2)
            assert wait_screen(s, "brought back", 20), shown(s)
            _open_again(ws)
            _r_and_its_last_line(ws, 3)
            assert _bits(ws.dir / "d") == 0o755, shown(s)
            texts = [(ws.dir / name).read_text() for name in IN_D]
            assert texts == (["his\n"] * 2 if git else ["run\n"] * 2)
            rows = shown(s).split("brought back")[-1]
            assert (ALL in rows) == git, rows
            assert git or "reverted; 2 kept" in rows, rows
    finally:
        _open_folders(ws)


# @scenario SC-ai-revert-bits-37
def test_a_second_r_counts_a_file_without_an_old_text(tmp_path):
    """The same with no folder and no mode in it: without git nobody has the old text of a file too large to copy."""
    ws = _workspace(tmp_path, False, "echo run > a.txt; echo new > new.txt", {"a.txt": ("a" * 4000001, 0o644)})
    with ws.start() as s:
        _reviewed(ws)
        for count, there in ((1, False), (2, True), (3, False)):
            if count > 1:
                _open_again(ws)
            screen = _r_and_its_last_line(ws, count)
            assert (ws.dir / "new.txt").exists() == there and (ws.dir / "a.txt").read_text() == "run\n", screen
        assert ALL not in screen and "reverted; 1 kept" in screen.split("brought back")[-1], screen


# @scenario SC-ai-revert-bits-36
@GIT
def test_a_file_he_kept_is_not_in_all(tmp_path, git):
    """He keeps the first file with y, leaves the rest for later, and takes that back with r: one file is the run's still."""
    ws = _workspace(tmp_path, git, "chmod 755 a.txt; chmod 755 b.txt", {"a.txt": ("a\n", 0o644), "b.txt": ("b\n", 0o644)})
    with ws.start() as s:
        _reviewed(ws)
        ws.answer("f")
        assert wait_file_question(s, "a.txt"), shown(s)
        s._drain(1.6)                         # past the quiet second of the question
        s.key("y", delay=0.8)
        assert wait_file_question(s, "b.txt"), shown(s)
        s._drain(1.6)
        s.key("\033", delay=0.8)
        _open_again(ws)
        _r_and_its_last_line(ws, 1)
        assert _bits(ws.dir / "a.txt") == 0o755 and _bits(ws.dir / "b.txt") == 0o644, shown(s)
        assert ALL not in shown(s) and "reverted; 1 kept" in shown(s), shown(s)


# @scenario SC-ai-revert-bits-43
@pytest.mark.parametrize("command", ["echo run > t.txt; chmod 755 t.txt", "echo run > t.txt"], ids=["text-and-mode", "text"])
def test_a_project_below_the_top_of_its_repository_hides_no_change(tmp_path, command):
    """The top has a file of the same name with the old text: git's hash of a relative name is that one's, not his.
    A sandbox shows git only the project, so the row is without one."""
    ws = _workspace(tmp_path, False, command, {"t.txt": ("his\n", 0o644)})
    ws.env["XWPE_AI_CONTAIN_FORCE"] = "no-bwrap"
    (tmp_path / "t.txt").write_text("his\n")
    top = lambda *words: host_git.run([*host_git.IDENTITY, "-c", "commit.gpgsign=false", *words], cwd=tmp_path, check=True)
    top("init", "-q")
    top("add", "t.txt", "ws/t.txt")
    top("commit", "-q", "-m", "seed")
    with ws.start() as s:
        assert re.search(r"t\.txt:1: (\[runs\] )?\[AI\] \+1 -1", _reviewed(ws)), shown(s)
        assert ALL in _r_and_its_last_line(ws, 1), shown(s)
        assert (ws.dir / "t.txt").read_text() == "his\n" and _bits(ws.dir / "t.txt") == 0o644


# @scenario SC-ai-revert-bits-40
@pytest.mark.parametrize("command", ["ln -sfn b.txt l", "ln -sfn nowhere l", "rm l", "rm l; echo run > l"],
                         ids=["other-target", "no-target", "removed", "a-file-now"])
def test_all_is_said_of_a_link_that_is_back(tmp_path, command):
    """r gives a committed link its target again: nothing of the run is left, and the look after r must see that."""
    ws = _workspace(tmp_path, True, command, {"a.txt": ("a\n", 0o644), "b.txt": ("b\n", 0o644)})
    (ws.dir / "l").symlink_to("a.txt")
    ws.commit("l")
    with ws.start() as s:
        _reviewed(ws)
        screen = _r_and_its_last_line(ws, 1)
        assert os.readlink(ws.dir / "l") == "a.txt", screen
        assert ALL in screen, screen + ws.trace()[-3000:]


# @scenario SC-ai-revert-bits-41
@GIT
def test_a_link_set_again_to_the_same_place_is_no_change(tmp_path, git):
    """A command that makes his links anew changes nothing for him: no row, and nothing is kept."""
    ws = _workspace(tmp_path, git, "ln -sfn a.txt l; echo run > b.txt", {"a.txt": ("a\n", 0o644), "b.txt": ("b\n", 0o644)})
    (ws.dir / "l").symlink_to("a.txt")
    if git:
        ws.commit("l")
    was = os.lstat(ws.dir / "l").st_ino, os.lstat(ws.dir / "l").st_ctime_ns
    with ws.start() as s:
        screen = _reviewed(ws)
        assert (os.lstat(ws.dir / "l").st_ino, os.lstat(ws.dir / "l").st_ctime_ns) != was, "the command made no new link"
        assert "b.txt:1:" in screen and "l:1:" not in screen.replace("tool:1:", ""), screen
        screen = _r_and_its_last_line(ws, 1)
        assert ALL in screen and (ws.dir / "b.txt").read_text() == "b\n", screen


# @scenario SC-ai-revert-bits-38
@GIT
def test_a_folder_that_only_lists_its_names_has_no_removed_files(tmp_path, git):
    """Mode 0400: the names can be read and nothing of the files can.  They are there, so the review calls none removed."""
    folder_mode_is_obeyed(str(tmp_path), 0)
    ws = _with_folder(tmp_path, git, "chmod 400 d")
    try:
        with ws.start() as s:
            screen = _reviewed(ws)
            assert "d:1: [AI] folder mode 0755 to 0400" in screen and "in.txt:1:" not in screen, screen
            ws.answer("r")
            assert wait_screen(s, ALL[:20], 60), shown(s)
            assert _bits(ws.dir / "d") == 0o755 and [(ws.dir / name).read_text() for name in IN_D] == ["his\n", "his\n"]
    finally:
        _open_folders(ws)


HIS_NOTES = "my notes\n"
MOVES = {     # his file, and what the run does with it before it closes d
    "never-added": ("ws/notes.txt", "mv notes.txt d/"),
    "ignored": ("ws/notes.txt", "mv notes.txt d/"),
    "tracked": ("ws/notes.txt", "mv notes.txt d/"),
    "no-git": ("ws/notes.txt", "mv notes.txt d/"),
    "outside": ("out/notes.txt", "mv ../out/notes.txt d/"),
    "outside-no-git": ("out/notes.txt", "mv ../out/notes.txt d/"),
    "copied-and-gone": ("ws/notes.txt", "cat notes.txt > d/notes.txt; mv b.txt notes.txt"),
    "over-a-file": ("out/notes.txt", "mv ../out/notes.txt d/in.txt"),
    "over-a-file-ignored": ("ws/notes.txt", "mv notes.txt d/in.txt"),
    "over-a-file-linked": ("out/notes.txt", "ln -f ../out/notes.txt d/in.txt"),
}


def _r_with_nobody_in_d(ws):
    """r, with d never opened by the row before it: whoever opens d makes r careful, and the row would show nothing."""
    with ws.start() as s:
        ws.ask()
        ws.owed()
        ws.open_it()
        ws.answer("r")
        assert wait_until(s, lambda: "changeset revert all failed=" in ws.trace(), 60, what="the revert"), shown(s)
        assert "folder was touched since the run" not in ws.trace(), "somebody was in d: the row shows nothing"
        s._drain(0.5)
        named = "was in a closed folder, so the review had not shown it"
        return shown(s), "\n".join(pane_text_with_history(s, ["was in a closed folder, so the review had not shown it"])), named


# @scenario SC-ai-revert-bits-44
@pytest.mark.parametrize("case", list(MOVES))
@pytest.mark.parametrize("birth", list(BIRTHS))
def test_his_file_that_the_run_moved_into_a_folder_it_closed_is_never_lost_unnamed(tmp_path, birth, case):
    """The review shows the closed folder alone.  A new file r meets in it can be his, whatever its times say: it stays
    and is named.  So does an older one in the place of a file the checkpoint knew, whatever the system says of the time
    a file was made."""
    folder_mode_is_obeyed(str(tmp_path), 0)
    at, command = MOVES[case]
    ws = _with_folder(tmp_path, "no-git" not in case, command + "; chmod 000 d")
    ws.env.update(BIRTHS[birth])
    ws.env["XWPE_AI_CONTAIN_FORCE"] = "none"      # a sandbox lets no run take a file from outside
    (tmp_path / "out").mkdir()
    (tmp_path / at).write_text(HIS_NOTES)
    if case.endswith("ignored"):
        (ws.dir / ".gitignore").write_text("notes.txt\n")
        ws.commit(".gitignore")
    if case == "tracked":
        ws.commit("notes.txt")
    try:
        screen, pane, named = _r_with_nobody_in_d(ws)
        _open_folders(ws)
        there = [p.name for p in (ws.dir / "d").iterdir() if p.is_file() and p.read_text() == HIS_NOTES]
        assert named in pane, pane
        assert there == ["in.txt" if case.startswith("over-a-file") else "notes.txt"], screen
        assert ALL not in screen and "kept" in screen, screen
    finally:
        _open_folders(ws)


MANY = 2100      # more than the look at a project without git lists


# @scenario SC-ai-revert-bits-55
@pytest.mark.wpe_row_budget(300)
@pytest.mark.parametrize("how", ["ln", "mv"])
@pytest.mark.parametrize("later", [False, True], ids=["now", "next-start"])
def test_a_look_that_stopped_at_its_limit_never_ends_in_all(tmp_path, how, later):
    """r takes away or keeps what the review listed, and the last line says that there is more, also after a kill."""
    ws = _with_folder(tmp_path, False, "%s ../out/tree m" % {"ln": "cp -rl", "mv": "mv"}[how])
    ws.env["XWPE_AI_CONTAIN_FORCE"] = "none"      # a sandbox lets no run take a file from outside
    tree = tmp_path / "out" / "tree"
    tree.mkdir(parents=True)
    for i in range(MANY):
        (tree / ("p%04d" % i)).write_text(HIS_NOTES)
    with ws.start() as s:
        ws.ask()
        ws.owed()
        if later:
            assert wait_until(s, lambda: "changeset kept files=" in ws.trace(), 60, what="the list on disk"), ws.trace()[-800:]
            s.kill_editor(signal.SIGKILL)
            assert s.ended_within(30) is not None
        else:
            ws.open_it()
            screen = _r_and_its_last_line(ws, 1)
    if later:
        with ws.start() as s:
            assert wait_screen(s, "for your review", 30), shown(s)
            ws.open_it()
            screen = _r_and_its_last_line(ws, 1)
    left = len(list((ws.dir / "m").iterdir()))
    assert left >= MANY - 2000 and ALL not in screen and "not seen" in screen, (left, screen)
    assert "0 not seen" not in screen, screen


# @scenario SC-ai-revert-bits-54
@pytest.mark.skipif(os.getuid() == 0, reason="root reads every file")
@pytest.mark.parametrize("birth", list(BIRTHS))
def test_his_file_that_the_run_put_in_the_place_of_another_and_made_unreadable_keeps_its_text(tmp_path, birth):
    """The row is about the mode, so nobody has seen the text: the mode goes back, and the file stays."""
    ws = _with_folder(tmp_path, True, "mv ../out/notes.txt d/in.txt; chmod 000 d/in.txt")
    ws.env.update(BIRTHS[birth])
    ws.env["XWPE_AI_CONTAIN_FORCE"] = "none"
    (tmp_path / "out").mkdir()
    (tmp_path / "out" / "notes.txt").write_text(HIS_NOTES)
    with ws.start():
        _reviewed(ws)
        screen = _r_and_its_last_line(ws, 1)
    assert (ws.dir / "d" / "in.txt").read_text() == HIS_NOTES, screen
    assert "reverted; 1 kept" in screen and ALL not in screen, screen


# @scenario SC-ai-revert-bits-45
@pytest.mark.skipif(not os.path.isdir("/dev/shm"), reason="no second file system that every user can write to")
@GIT
def test_his_file_from_another_file_system_stays(tmp_path, git):
    """mv between two file systems makes a new file and deletes the only one he had."""
    folder_mode_is_obeyed(str(tmp_path), 0)
    with tempfile.TemporaryDirectory(prefix="xwpe-moved-", dir="/dev/shm") as shm:
        his = os.path.join(shm, "notes.txt")
        with open(his, "w") as f:
            f.write(HIS_NOTES)
        ws = _with_folder(tmp_path, git, "mv %s d/; chmod 000 d" % his)
        ws.env["XWPE_AI_CONTAIN_FORCE"] = "none"
        try:
            screen, pane, named = _r_with_nobody_in_d(ws)
            assert not os.path.exists(his), "the run did not move it"
            _open_folders(ws)
            assert (ws.dir / "d" / "notes.txt").read_text() == HIS_NOTES, screen
            assert named in pane and ALL not in screen, pane
        finally:
            _open_folders(ws)


# @scenario SC-ai-revert-bits-47
@GIT
@pytest.mark.parametrize("how", ["mv ../out/notes.txt d/", "mv ../out/notes.txt d/; chmod 555 d", "mv ../out/notes.txt ."],
                         ids=["open", "read-only", "top"])
def test_a_file_older_than_the_run_is_not_the_runs(tmp_path, git, how):
    """In an open folder the review has a row for it.  It was made before the run began: the run moved it here.  Where
    the system does not tell when a file was made, it reads as a new one."""
    told = proves_age(tmp_path)
    ws =_with_folder(tmp_path, git, how + "; echo run > new.txt")
    ws.env["XWPE_AI_CONTAIN_FORCE"] = "none"      # a sandbox lets no run take a file from outside
    (tmp_path / "out").mkdir()
    (tmp_path / "out" / "notes.txt").write_text(HIS_NOTES)
    at = ws.dir / ("notes.txt" if how.endswith(" .") else "d/notes.txt")
    try:
        with ws.start() as s:
            screen = _reviewed(ws)
            assert "notes.txt:1: [AI] " + ("moved here" if told else "new file") in screen and "new.txt:1: [AI] new file" in screen, screen
            screen = _r_and_its_last_line(ws, 1)
            if not told:
                return
            assert at.read_text() == HIS_NOTES and not (ws.dir / "new.txt").exists(), screen
            assert "reverted; 1 kept" in screen and ALL not in screen, screen
    finally:
        _open_folders(ws)


def _store(tmp_path, names):
    """A folder beside the project with files older than the run, as a package tool's store."""
    out = tmp_path / "out"
    out.mkdir()
    for name in names:
        (out / name).write_text(HIS_NOTES + name)
    return out


# @scenario SC-ai-revert-bits-49
@GIT
def test_files_linked_in_from_a_store_go_and_a_moved_one_stays(tmp_path, git):
    """A package tool links thousands of older files into the project: the store still has them, so r clears them
    away.  The one that was moved has no other name.  The way back brings the names, and the next r takes them again.
    Where the system does not tell when a file was made, all of them read as new ones, and r takes them, both names of
    p3 too: that its change time moved when the first went is r's own doing."""
    told = proves_age(tmp_path)
    names = ["p1", "p2", "p3"]
    ws = _with_folder(tmp_path, git, "mkdir -p m/q; ln ../out/p1 m/; ln ../out/p2 m/q/; ln ../out/p3 .; ln ../out/p3 m/again; mv ../out/his d/")
    ws.env["XWPE_AI_CONTAIN_FORCE"] = "none"      # a sandbox lets no run take a file from outside
    out = _store(tmp_path, [*names, "his"])
    with ws.start():
        screen = _reviewed(ws)
        assert "his:1: [AI] " + ("moved here" if told else "new file") in screen, screen
        assert screen.count("[AI] new file") == (4 if told else 5), screen
        if not told:
            screen = _r_and_its_last_line(ws, 1)
            assert not (ws.dir / "m" / "p1").exists() and not (ws.dir / "m" / "q").exists(), screen
            assert not (ws.dir / "p3").exists() and not (ws.dir / "m").exists(), screen
            assert [(out / n).read_text() for n in names] == [HIS_NOTES + n for n in names]
            return
        for count in (1, 3):
            screen = _r_and_its_last_line(ws, count)
            assert not (ws.dir / "m").exists() and not (ws.dir / "p3").exists(), screen
            assert (ws.dir / "d" / "his").read_text() == HIS_NOTES + "his", screen
            assert "reverted; 1 kept" in screen and ALL not in screen, screen
            assert [(out / n).read_text() for n in names] == [HIS_NOTES + n for n in names]
            if count == 1:
                _open_again(ws)
                _r_and_its_last_line(ws, 2)
                assert (ws.dir / "m" / "q" / "p2").read_text() == HIS_NOTES + "p2", shown(ws.s)
                _open_again(ws)


ALL_NAMES_HERE = {"moved-then-linked": "mv ../out/his a.txt; ln a.txt z.txt", "both-moved": "mv ../out/his a.txt; mv ../out/his2 z.txt"}


# @scenario SC-ai-revert-bits-50
@GIT
@pytest.mark.parametrize("how", list(ALL_NAMES_HERE))
def test_a_file_whose_every_name_is_in_the_project_stays(tmp_path, git, how):
    """Each of the two names shows that the file has another one, and r would take both.  Where the system does not tell
    when a file was made, both read as new ones."""
    told = proves_age(tmp_path)
    ws = _with_folder(tmp_path, git, ALL_NAMES_HERE[how] + "; echo run > new.txt")
    ws.env["XWPE_AI_CONTAIN_FORCE"] = "none"
    out = _store(tmp_path, ["his"])
    if how == "both-moved":
        os.link(out / "his", out / "his2")
    with ws.start():
        screen = _reviewed(ws)
        assert (screen.count("[AI] moved here"), screen.count("[AI] new file")) == ((2, 1) if told else (0, 3)), screen
        if not told:
            return
        screen = _r_and_its_last_line(ws, 1)
        assert [(ws.dir / n).read_text() for n in ("a.txt", "z.txt")] == [HIS_NOTES + "his"] * 2, screen
        assert not (ws.dir / "new.txt").exists() and "reverted; 2 kept" in screen, screen


# @scenario SC-ai-revert-bits-51
@GIT
@pytest.mark.parametrize("birth", ["as-here", "can-be-set"])
@pytest.mark.parametrize("when", ["open-review", "next-start"])
def test_a_linked_file_whose_other_name_went_meanwhile_stays(tmp_path, git, when, birth):
    """The store is cleared between the look and r: the name in the project is the last one.  In the open review it
    stays on every system.  The next start takes it for the run's where the system does not prove when a file was
    made."""
    told = proves_age(tmp_path, BIRTHS[birth])
    ws = _with_folder(tmp_path, git, "ln ../out/p1 .; ln ../out/p2 .")
    ws.env.update(BIRTHS[birth])
    ws.env["XWPE_AI_CONTAIN_FORCE"] = "none"
    out = _store(tmp_path, ["p1", "p2"])
    with ws.start() as s:
        _reviewed(ws)
        if when == "next-start":
            assert wait_until(s, lambda: "changeset kept files=" in ws.trace(), 40, what="the list on disk"), ws.trace()[-800:]
            s.kill_editor(signal.SIGKILL)
            assert s.ended_within(30) is not None
        else:
            (out / "p1").unlink()
            screen = _r_and_its_last_line(ws, 1)
    if when == "next-start":
        (out / "p1").unlink()
        with ws.start() as s:
            assert wait_screen(s, "for your review", 30), shown(s)
            ws.open_it()
            screen = _r_and_its_last_line(ws, 1)
    stays = told or when == "open-review"
    assert (ws.dir / "p1").exists() == stays and not (ws.dir / "p2").exists() and (out / "p2").exists(), screen
    assert not stays or ((ws.dir / "p1").read_text() == HIS_NOTES + "p1" and ALL not in screen), screen


# @scenario SC-ai-revert-bits-48
@GIT
@pytest.mark.parametrize("when", ["in-the-run", "after-the-run"])
def test_the_next_start_tells_his_older_file_from_the_runs(tmp_path, git, when):
    """The editor is killed.  What counts is when the run's checkpoint was taken, not when the next editor started: the
    run's own file goes, his stays."""
    ws = _with_folder(tmp_path, git, "mv ../out/notes.txt d/; echo run > new.txt" + ("; " + HOLDS if when == "in-the-run" else ""))
    os.mkfifo(ws.dir / "go")                      # nobody writes to it: the run waits until it is killed
    ws.env["XWPE_AI_CONTAIN_FORCE"] = "none"      # a sandbox lets no run take a file from outside
    (tmp_path / "out").mkdir()
    (tmp_path / "out" / "notes.txt").write_text(HIS_NOTES)
    told = proves_age(tmp_path)
    with ws.start() as s:
        ws.ask()
        assert wait_until(s, (ws.dir / "new.txt").exists, 40, what="the run's file"), shown(s)
        if when == "after-the-run":
            ws.owed()
            assert wait_until(s, lambda: "changeset kept files=" in ws.trace(), 40, what="the list on disk"), ws.trace()[-800:]
        s.kill_editor(signal.SIGKILL)
        assert s.ended_within(30) is not None
    with ws.start() as s:
        assert wait_screen(s, "for your review", 30) or wait_screen(s, "ended while the assistant worked", 10), shown(s)
        ws.open_it()
        screen = _r_and_its_last_line(ws, 1)
        assert not told or (ws.dir / "d" / "notes.txt").read_text() == HIS_NOTES, screen
        assert ALL not in screen or not told, screen
        assert when == "in-the-run" or not (ws.dir / "new.txt").exists(), screen


# @scenario SC-ai-revert-bits-46
@GIT
def test_the_runs_new_file_in_a_folder_it_closed_is_named_and_kept(tmp_path, git):
    """The price of it: nobody can tell this one from his.  f opens the folder, the review shows the file, and r takes it."""
    folder_mode_is_obeyed(str(tmp_path), 0)
    ws = _with_folder(tmp_path, git, "echo new > d/new.txt; chmod 000 d")
    try:
        with ws.start() as s:
            _reviewed(ws)
            ws.answer("f")
            assert wait_file_question(s, "d"), shown(s)
            s._drain(1.6)                     # past the quiet second of the question
            s.key("n", delay=0.8)
            ws.opens(count=2)
            assert "d/new.txt:1: [AI] new file" in shown(s), shown(s)
            ws.answer("r")
            assert wait_until(s, lambda: not (ws.dir / "d" / "new.txt").exists(), 40, what="the shown file to go"), shown(s)
            assert wait_screen(s, ALL[:20], 20), shown(s)
    finally:
        _open_folders(ws)


# @scenario SC-ai-revert-bits-32
@pytest.mark.skipif(os.getuid() == 0, reason="root enters every folder")
def test_the_reverts_own_opening_is_not_taken_for_his(tmp_path):
    """f opens d, he leaves the review for later and comes back: what is in d is the run's still, and r takes it back."""
    ws = _with_folder(tmp_path, True)
    try:
        with ws.start() as s:
            _reviewed(ws)
            ws.answer("f")
            assert wait_file_question(s, "d"), shown(s)
            s._drain(1.6)                     # past the quiet second of the question
            s.key("n", delay=0.8)
            ws.opens(count=2)
            s.key("\033", delay=0.8)
            s.open_question_by_key()
            ws.opens(count=3)
            ws.answer("r")
            assert wait_screen(s, ALL[:20], 60), shown(s)
            assert [(ws.dir / name).read_text() for name in IN_D] == ["his\n", "his\n"]
            assert _bits(ws.dir / "d") == 0o755 and _bits(ws.dir / "d/deep") == 0o755
    finally:
        _open_folders(ws)


# @scenario SC-ai-revert-bits-20
@pytest.mark.skipif(os.getuid() == 0, reason="root enters every folder")
@GIT
def test_a_folder_that_stays_closed_is_named_in_the_last_line(tmp_path, git):
    """The system does not let him change it: it is another user's."""
    ws = _with_folder(tmp_path, git, "chmod 000 d; echo run > b.txt")
    ws.env.update({"XWPE_TEST_FAULT": "revert-not-his:1"})
    try:
        with ws.start() as s:
            _reviewed(ws)
            ws.answer("r")
            assert wait_screen(s, "[AI] d stays closed", 40), shown(s)
            assert ALL not in shown(s) and _bits(ws.dir / "d") == 0, shown(s)
    finally:
        _open_folders(ws)


# @scenario SC-ai-revert-bits-27
@pytest.mark.skipif(os.getuid() == 0, reason="root enters every folder")
def test_a_folder_he_closed_himself_since_keeps_his_mode_and_what_is_in_it(tmp_path):
    """He touched it: nobody can tell what in it is his, so it stays and is named."""
    folder_mode_is_obeyed(str(tmp_path), 0)
    ws = _with_folder(tmp_path, True, "echo run > d/in.txt; chmod 000 d")
    try:
        with ws.start() as s:
            ws.ask()
            ws.owed()
            (ws.dir / "d").chmod(0o200)
            ws.open_it()
            ws.answer("r")
            assert wait_screen(s, "kept", 60), shown(s)
            assert ALL not in shown(s) and _bits(ws.dir / "d") == 0o200, shown(s)
            _open_folders(ws)
            assert (ws.dir / "d" / "in.txt").read_text() == "run\n"
    finally:
        _open_folders(ws)


# @scenario SC-ai-revert-bits-28
@pytest.mark.skipif(os.getuid() == 0, reason="root enters every folder")
@pytest.mark.parametrize("how", ["git", "no-git", "f", "next-start"])
def test_a_folder_the_run_made_and_closed_is_named_and_shown_before_it_goes(tmp_path, how):
    """git says nothing of a folder it cannot enter.  Nobody has seen what is in it: r names it and leaves it, f opens
    it and the review shows its files, and only then r takes them away."""
    ws = _workspace(tmp_path, how != "no-git", "mkdir -p new/in; echo x > new/in/made.txt; chmod 000 new", {"b.txt": ("b\n", 0o644)})
    try:
        with ws.start() as s:
            if how == "next-start":
                ws.ask()
                ws.owed()
                assert wait_until(s, lambda: "changeset kept files=" in ws.trace(), 40, what="the list on disk"), ws.trace()[-800:]
                s.kill_editor(signal.SIGKILL)
                assert s.ended_within(30) is not None
            else:
                assert "new:1: [AI] new folder, closed" in _reviewed(ws), shown(s)
            if how == "f":
                ws.answer("f")
                assert wait_file_question(s, "new"), shown(s)
                s._drain(1.6)                 # past the quiet second of the question
                s.key("n", delay=0.8)
                ws.opens(count=2)
                assert "new/in/made.txt:1: [AI] new file" in shown(s), shown(s)
            if how in ("no-git", "git"):
                ws.answer("r")
                assert wait_screen(s, "[AI] new stays closed", 40), shown(s)
                assert _bits(ws.dir / "new") == 0
                (ws.dir / "new").chmod(0o755)
                assert (ws.dir / "new" / "in" / "made.txt").exists(), "r took away what nobody had seen"
                return
            if how == "f":
                ws.answer("r")
                assert wait_until(s, lambda: not (ws.dir / "new").exists(), 40, what="the folder to go"), shown(s)
                assert wait_screen(s, ALL[:20], 20), shown(s)
                return
        with ws.start() as s:
            assert wait_screen(s, "for your review", 30), shown(s)
            ws.open_it()
            assert "new:1: [AI] new folder, closed" in shown(s), shown(s)
            ws.answer("r")
            assert wait_screen(s, "[AI] new stays closed", 40), shown(s)
            assert _bits(ws.dir / "new") == 0
    finally:
        if (ws.dir / "new").exists():
            (ws.dir / "new").chmod(0o755)


# @scenario SC-ai-revert-bits-42
@pytest.mark.parametrize("where, made", [("empty", "mkdir new; chmod 000 new"),
                                         ("ignored", "mkdir -p ign/new; echo x > ign/new/a.txt; chmod 000 ign/new"),
                                         ("nested", "mkdir -p new/in; echo x > new/in/a.txt; chmod 000 new/in new")])
def test_a_closed_new_folder_is_never_in_all(tmp_path, where, made):
    folder_mode_is_obeyed(str(tmp_path), 0)
    ws = _workspace(tmp_path, True, made + "; echo run > b.txt", {"b.txt": ("b\n", 0o644), ".gitignore": ("ign/\n", 0o644)})
    name = "ign/new" if where == "ignored" else "new"
    if where == "ignored":
        (ws.dir / "ign").mkdir()
        (ws.dir / "ign" / "his.txt").write_text("his\n")
    try:
        with ws.start() as s:
            assert name + ":1: [AI] new folder, closed" in _reviewed(ws), shown(s)
            if where == "empty":
                ws.answer("f")
                assert wait_file_question(s, ""), shown(s)
                s._drain(1.6)                 # past the quiet second of the question
                s.key("y" if "b.txt ?" in shown(s) else "n", delay=0.8)
                s._drain(1.6)
                s.key("n", delay=0.8)
                assert wait_until(s, lambda: not (ws.dir / "new").exists(), 20, what="the empty folder to go"), shown(s)
                return
            screen = _r_and_its_last_line(ws, 1)
            assert wait_screen(s, "stays closed", 20) and ALL not in shown(s), screen
            assert (ws.dir / "b.txt").read_text() == "b\n" and _bits(ws.dir / name) == 0, screen
    finally:
        for folder in (name, "new/in"):
            if (ws.dir / folder).exists():
                (ws.dir / folder).chmod(0o755)


# @scenario SC-ai-revert-bits-21
@pytest.mark.skipif(os.getuid() == 0, reason="root enters every folder")
def test_f_opens_a_folder_and_then_asks_about_what_is_in_it(tmp_path):
    ws = _with_folder(tmp_path, True, "echo run > d/in.txt; chmod 000 d")
    try:
        with ws.start() as s:
            reviews = 1
            _reviewed(ws)
            ws.answer("f")
            assert wait_file_question(s, "d"), shown(s)
            s._drain(1.6)                     # past the quiet second of the question
            s.key("n", delay=0.8)
            ws.opens(count=reviews + 1)
            assert "d/in.txt:1: [AI] +1 -1" in shown(s), shown(s)
            ws.answer("r")
            assert wait_until(s, lambda: (ws.dir / "d/in.txt").read_text() == "his\n", 40, what="the text"), shown(s)
    finally:
        _open_folders(ws)


def _open_runs(ws):
    """The files that say what the run did and lead to the old texts the checkpoint holds."""
    return list((ws.top / "state" / "xwpe" / "checkpoints").glob("*/open"))


# @scenario SC-ai-revert-bits-23
@pytest.mark.skipif(os.getuid() == 0, reason="root enters every folder")
@pytest.mark.parametrize("he_opens", [False, True], ids=["r-opens-it", "he-opened-it"])
def test_at_the_next_start_a_closed_folder_is_not_seen(tmp_path, he_opens):
    """Nobody looked into it before the editor ended, and only the list is there, not what the checkpoint held.  The
    start counts what the list has, also when no file of it can be told changed, and r never says ALL."""
    ws = _with_folder(tmp_path, True)
    try:
        with ws.start() as s:
            ws.ask()
            ws.owed()
            assert wait_until(s, lambda: "changeset kept files=" in ws.trace(), 40, what="the list on disk"), ws.trace()[-800:]
            s.kill_editor(signal.SIGKILL)
            assert s.ended_within(30) is not None
        for run in _open_runs(ws):
            run.unlink()
        if he_opens:
            (ws.dir / "d").chmod(0o755)
        with ws.start() as s:
            assert wait_screen(s, "1 file waits for your review", 30), shown(s)
            ws.open_it() if not he_opens else s.open_question_by_key()
            assert wait_screen(s, "not seen", 40), shown(s)
            if not he_opens:
                ws.answer("r")
                assert wait_until(s, lambda: _bits(ws.dir / "d") == 0o755, 40, what="the folder"), shown(s)
                assert wait_screen(s, "reverted;", 20), shown(s)
            assert ALL not in shown(s) and "no files changed" not in shown(s), shown(s)
    finally:
        _open_folders(ws)


def _ends_with_d_closed(ws, command_ends=True, he_quits=False):
    """The run closed d, and the editor ends: after the run, by a kill or the quit; or killed while the command runs."""
    with ws.start() as s:
        ws.ask()
        if command_ends:
            ws.owed()
            assert wait_until(s, lambda: "changeset kept files=" in ws.trace(), 40, what="the list on disk"), ws.trace()[-800:]
        else:
            assert wait_until(s, lambda: (ws.dir / "d").exists() and _bits(ws.dir / "d") == 0, 40, what="the closed folder"), shown(s)
        if he_quits:
            in_his_file(s)
            s.key(ALT_X, delay=0.0)
            assert s.ended_within(60) == 0, shown(s)
            return
        s.kill_editor(signal.SIGKILL)
        assert s.ended_within(30) is not None


# @scenario SC-ai-revert-bits-52
@pytest.mark.skipif(os.getuid() == 0, reason="root enters every folder")
@pytest.mark.parametrize("he_quits", [False, True], ids=["killed", "he-quit"])
def test_the_next_start_gives_back_what_is_in_a_folder_the_run_closed(tmp_path, he_quits):
    """What the checkpoint holds stays until he has answered.  Until r the folder stays closed, and the review names no
    file of it: so a new one in it stays, and is named then.  What he changed elsewhere in between is not the run's."""
    ws = _with_folder(tmp_path, True, "echo run > d/in.txt; rm d/deep/in.txt; echo new > d/new.txt; chmod 000 d/deep; chmod 000 d")
    try:
        _ends_with_d_closed(ws, he_quits=he_quits)
        (ws.dir / "b.txt").write_text("mine\n")
        with ws.start() as s:
            assert wait_screen(s, "1 file waits for your review", 30), shown(s)
            ws.open_it()
            assert _bits(ws.dir / "d") == 0 and "d:1: [AI] folder mode 0755 to 0000" in shown(s), shown(s)
            assert "b.txt" not in shown(s) and "by it or by you" not in shown(s), shown(s)
            screen = _r_and_its_last_line(ws, 1)
            assert (_bits(ws.dir / "d"), _bits(ws.dir / "d" / "deep")) == (0o755, 0o755), screen
            assert [(ws.dir / name).read_text() for name in IN_D] == ["his\n"] * 2, screen
            said = "\n".join(pane_text_with_history(s, ["d/new.txt", "ALL changes reverted"]))
            assert (ws.dir / "d" / "new.txt").read_text() == "new\n" and "d/new.txt" in said and ALL not in said, screen
            assert (ws.dir / "b.txt").read_text() == "mine\n", screen
            assert _open_runs(ws) == [], "the review is answered, and what stood for it is still there"
    finally:
        _open_folders(ws)


# @scenario SC-ai-revert-bits-53
@pytest.mark.skipif(os.getuid() == 0, reason="root enters every folder")
@pytest.mark.parametrize("ends", [True, False], ids=["he-was-in-it", "killed-in-the-run"])
def test_the_next_start_leaves_what_may_be_his_in_a_closed_folder(tmp_path, ends):
    """He opened the folder, wrote and closed it again; or no look saw how the run left it.  r names the file."""
    ws = _with_folder(tmp_path, True, "echo run > d/in.txt; chmod 000 d" + ("" if ends else "; " + HOLDS))
    os.mkfifo(ws.dir / "go")                      # nobody writes to it: the run waits until it is killed
    folder_mode_is_obeyed(str(ws.top), 0)
    text = "run\n"
    try:
        _ends_with_d_closed(ws, command_ends=ends)
        if ends:
            text = "mine\n"
            (ws.dir / "d").chmod(0o755)
            (ws.dir / "d" / "in.txt").write_text(text)
            (ws.dir / "d").chmod(0)
        with ws.start() as s:
            assert wait_screen(s, "for your review", 30) or wait_screen(s, "ended while the assistant worked", 10), shown(s)
            ws.open_it()
            screen = _r_and_its_last_line(ws, 1)
            said = "\n".join(pane_text_with_history(s, ["d/in.txt", "ALL changes reverted"]))
            assert ALL not in said and "d/in.txt" in said, screen
            _open_folders(ws)
            assert (ws.dir / "d" / "in.txt").read_text() == text, screen
    finally:
        _open_folders(ws)


# @scenario SC-ai-revert-bits-24
@pytest.mark.skipif(os.getuid() == 0, reason="root writes into every folder")
def test_what_the_run_did_in_a_read_only_folder_goes_back_and_it_stays_read_only(tmp_path):
    ws = _workspace(tmp_path, True, "chmod 755 d; rm d/in.txt; echo run > d/made.txt; chmod 555 d", {"b.txt": ("b\n", 0o644)})
    (ws.dir / "d").mkdir()
    (ws.dir / "d" / "in.txt").write_text("his\n")
    ws.commit("d/in.txt")
    (ws.dir / "d").chmod(0o555)
    try:
        with ws.start() as s:
            _reviewed(ws)
            ws.answer("r")
            assert wait_screen(s, ALL[:20], 40), shown(s)
            assert [p.name for p in (ws.dir / "d").iterdir()] == ["in.txt"], shown(s)
            assert (ws.dir / "d" / "in.txt").read_text() == "his\n" and _bits(ws.dir / "d") == 0o555
            _open_again(ws)
            ws.answer("r")
            assert wait_until(s, (ws.dir / "d" / "made.txt").exists, 40, what="the way back"), shown(s)
            assert wait_until(s, lambda: not (ws.dir / "d" / "in.txt").exists(), 20, what="the way back"), shown(s)
            assert _bits(ws.dir / "d") == 0o555
    finally:
        (ws.dir / "d").chmod(0o755)


# @scenario SC-ai-revert-bits-26
@pytest.mark.skipif(os.getuid() == 0, reason="root writes into every folder")
@pytest.mark.parametrize("bits", [0o555, 0o111], ids=["read-only", "enter-only"])
def test_a_folder_the_run_removed_in_a_read_only_folder_comes_back(tmp_path, bits):
    ws = _workspace(tmp_path, True, "chmod 755 d; rm -r d/e; chmod %o d" % bits, {"b.txt": ("b\n", 0o644)})
    (ws.dir / "d" / "e" / "f").mkdir(parents=True)
    (ws.dir / "d" / "e" / "f" / "in.txt").write_text("his\n")
    ws.commit("d/e/f/in.txt")
    (ws.dir / "d").chmod(bits)
    try:
        with ws.start() as s:
            _reviewed(ws)
            ws.answer("r")
            assert wait_screen(s, "everted", 40), shown(s)
            assert wait_until(s, (ws.dir / "d" / "e" / "f" / "in.txt").exists, 20, what="the file"), shown(s)
            assert (ws.dir / "d" / "e" / "f" / "in.txt").read_text() == "his\n" and _bits(ws.dir / "d") == bits
    finally:
        (ws.dir / "d").chmod(0o755)


# @scenario SC-ai-revert-bits-25
@pytest.mark.skipif(os.getuid() == 0, reason="root enters every folder")
def test_what_could_not_be_read_is_not_said_as_a_change_of_git_attributes(tmp_path):
    ws = _with_folder(tmp_path, True)
    try:
        with ws.start() as s:
            _reviewed(ws)
            text = "\n".join(pane_text_with_history(s, []))
            assert "without your filters" not in text, text
            assert NOT_READ not in text, text
            assert "this run changed a git attributes" not in text, text
    finally:
        _open_folders(ws)


# @scenario SC-ai-revert-bits-22
@pytest.mark.skipif(os.getuid() == 0, reason="root writes to every file")
@pytest.mark.parametrize("how", ["git", "no-git", "opened-and-closed-by-the-run"])
def test_a_read_only_file_has_its_text_back_and_stays_read_only(tmp_path, how):
    """Without git only what the assistant wrote itself has a copy, so there the run writes with its own tool."""
    git = how != "no-git"
    if git:
        was = 0o444 if how == "git" else 0o644
        ws = _workspace(tmp_path, True, "chmod 644 a.txt; echo run > a.txt; chmod 444 a.txt", {"a.txt": ("his\n", was)})
    else:
        was = 0o644
        ws = Ws(tmp_path, git=False, builtin="TOOL write_file a.txt\nrun\n@@END@@TURN@@TOOL run_command chmod 444 a.txt@@TURN@@DONE ok")
        (ws.dir / "a.txt").write_text("his\n")
        (ws.dir / "a.txt").chmod(was)
    with ws.start() as s:
        _reviewed(ws)
        ws.answer("r")
        assert wait_until(s, lambda: (ws.dir / "a.txt").read_text() == "his\n", 40, what="the text"), shown(s)
        assert _bits(ws.dir / "a.txt") == was, oct(_bits(ws.dir / "a.txt"))
        assert wait_screen(s, ALL[:20], 20), shown(s)


# @scenario SC-ai-revert-bits-03
@GIT
def test_a_text_and_its_bits_go_back_together(tmp_path, git):
    ws = _workspace(tmp_path, git, "echo other > run.sh; chmod 600 run.sh", {"run.sh": ("#!/bin/sh\n", 0o755)})
    with ws.start() as s:
        assert "run.sh" in _reviewed(ws), shown(s)
        ws.answer("r")
        assert wait_until(s, lambda: (ws.dir / "run.sh").read_text() == "#!/bin/sh\n", 40, what="the text"), shown(s)
        assert _bits(ws.dir / "run.sh") == 0o755


# @scenario SC-ai-revert-bits-04
@GIT
def test_the_way_back_brings_the_runs_bits_and_reverts_them_again(tmp_path, git):
    ws = _workspace(tmp_path, git, "chmod 755 a.txt", {"a.txt": ("a\n", 0o644)})
    at = ws.dir / "a.txt"
    with ws.start() as s:
        _reviewed(ws)
        ws.answer("r")
        assert wait_until(s, lambda: _bits(at) == 0o644, 40, what="r"), oct(_bits(at))
        for want in (0o755, 0o644):
            _open_again(ws)
            ws.answer("r")
            assert wait_until(s, lambda: _bits(at) == want, 40, what="the way back"), oct(_bits(at))


# @scenario SC-ai-revert-bits-05
@GIT
def test_bits_he_set_after_the_run_stay(tmp_path, git):
    ws = _workspace(tmp_path, git, "chmod 755 a.txt", {"a.txt": ("a\n", 0o644)})
    with ws.start() as s:
        ws.ask()
        ws.owed()
        (ws.dir / "a.txt").chmod(0o700)
        ws.open_it()
        assert "a.txt" in shown(s), shown(s)
        ws.answer("r")
        assert wait_screen(s, "reverted;", 40), shown(s)
        assert _bits(ws.dir / "a.txt") == 0o700


# @scenario SC-ai-revert-bits-06
def test_core_filemode_off_hides_nothing_from_the_review(tmp_path):
    """git sees no change then: the review does, and says that a commit will not hold it."""
    ws = _workspace(tmp_path, True, "chmod 755 a.txt", {"a.txt": ("a\n", 0o644)}, config=(("core.fileMode", "false"),))
    with ws.start() as s:
        screen = _reviewed(ws)
        assert "mode 0644 to 0755" in screen, screen
        ws.answer("r")
        assert wait_until(s, lambda: _bits(ws.dir / "a.txt") == 0o644, 40, what="the bits"), shown(s)


# @scenario SC-ai-revert-bits-07
@GIT
def test_two_names_of_one_file_both_go_back(tmp_path, git):
    ws = _workspace(tmp_path, git, "chmod 755 a.txt", {"a.txt": ("a\n", 0o644)})
    os.link(ws.dir / "a.txt", ws.dir / "b.txt")
    if git:
        ws.commit("b.txt")
    with ws.start() as s:
        _reviewed(ws)
        ws.answer("r")
        assert wait_until(s, lambda: _bits(ws.dir / "a.txt") == 0o644, 40, what="the bits"), shown(s)
        assert wait_screen(s, ALL[:20], 20), shown(s)


# @scenario SC-ai-revert-bits-08
@GIT
def test_the_same_change_of_many_files_is_one_row(tmp_path, git):
    files = {"m%d.txt" % i: ("m\n", 0o644) for i in range(40)}
    ws = _workspace(tmp_path, git, "chmod 755 m*.txt; echo changed > old.txt", files)
    with ws.start() as s:
        screen = _reviewed(ws)
        assert "40 files" in screen and "old.txt" in screen, screen
        ws.answer("r")
        assert wait_until(s, lambda: all(_bits(ws.dir / n) == 0o644 for n in files), 40, what="the bits"), shown(s)


# @scenario SC-ai-revert-bits-10
@GIT
def test_the_text_goes_back_and_the_bits_he_set_since_stay(tmp_path, git):
    ws = Ws(tmp_path, git=git, builtin="TOOL write_file old.txt\nthe run's\n@@END@@TURN@@DONE ok")
    with ws.start() as s:
        ws.ask()
        ws.owed()
        (ws.dir / "old.txt").chmod(0o700)
        ws.open_it()
        ws.answer("r")
        ws.is_put_back()
        assert _bits(ws.dir / "old.txt") == 0o700, shown(s)


# @scenario SC-ai-revert-bits-11
@GIT
def test_f_asks_about_the_mode_and_does_what_he_says(tmp_path, git):
    ws = _workspace(tmp_path, git, "chmod 755 a.txt b.txt", {"a.txt": ("a\n", 0o644), "b.txt": ("b\n", 0o644)})
    with ws.start() as s:
        _reviewed(ws)
        ws.answer("f")
        for name, key in (("a.txt", "n"), ("b.txt", "y")):
            assert wait_file_question(s, name), shown(s)
            s._drain(1.6)                     # past the quiet second of the question
            s.key(key, delay=0.8)
        assert wait_screen(s, "file-by-file review done", 20), shown(s)
        assert (_bits(ws.dir / "a.txt"), _bits(ws.dir / "b.txt")) == (0o644, 0o755), shown(s)


# @scenario SC-ai-revert-bits-12
@GIT
def test_a_review_kept_for_the_next_start_puts_the_bits_back(tmp_path, git):
    ws = _workspace(tmp_path, git, "chmod 644 run.sh; chmod 000 key.txt", {"run.sh": ("r\n", 0o755), "key.txt": ("k\n", 0o600)})
    with ws.start() as s:
        ws.ask()
        ws.owed()
        assert wait_until(s, lambda: "changeset kept files=" in ws.trace(), 40, what="the list on disk"), ws.trace()[-800:]
        s.kill_editor(signal.SIGKILL)
        assert s.ended_within(30) is not None
    with ws.start() as s:
        assert wait_screen(s, AT_THE_START, 30), shown(s)
        ws.open_it()
        screen = shown(s)
        assert "mode 0755 to 0644" in screen and "mode 0600 to 0000" in screen, screen
        ws.answer("r")
        assert wait_until(s, lambda: (_bits(ws.dir / "run.sh"), _bits(ws.dir / "key.txt")) == (0o755, 0o600), 40,
                          what="the bits"), shown(s)


# @scenario SC-ai-revert-bits-13
@GIT
def test_after_a_run_that_was_cut_off_the_bits_are_a_doubt(tmp_path, git):
    """Nobody saw the end of the run: r leaves the bits, f asks."""
    ws = Cut(tmp_path, git=git, command="chmod 755 asked.txt left.txt; " + HOLDS)
    for name in ("asked.txt", "left.txt"):
        (ws.dir / name).write_text("a\n")
        (ws.dir / name).chmod(0o644)
    if git:
        ws.commit("asked.txt", "left.txt")
    with ws.start() as s:
        ws.ask()
        assert wait_until(s, (ws.dir / "began").exists, 90, what="the run at work"), shown(s)
        ws.end("SIGKILL")
    with ws.start() as s:
        ws.offered()
        ws.open_it()
        assert "asked.txt:1: [runs] [AI] mode 0644" in shown(s), shown(s)
        ws.answer("f")
        says_to_each(ws, lambda question: "y" if "left.txt" in question else "n")
        assert wait_until(s, lambda: _bits(ws.dir / "asked.txt") == 0o644, 40, what="the bits"), shown(s)
        assert _bits(ws.dir / "left.txt") == 0o755


# @scenario SC-ai-revert-bits-14
@pytest.mark.parametrize("filemode", ["true", "false"])
def test_a_commit_holds_the_x_bit_and_says_what_it_does_not_hold(tmp_path, filemode):
    ws = _workspace(tmp_path, True, "chmod 755 run.sh his.txt; chmod 600 key.txt",
                    {"run.sh": ("r\n", 0o644), "key.txt": ("k\n", 0o644)}, config=(("core.fileMode", filemode),))
    (ws.dir / "his.txt").write_text("never added\n")
    with ws.start() as s:
        _reviewed(ws)
        ws.answer("c")
        assert wait_screen(s, "Commit message", 20), shown(s)
        s.key("bits", delay=0.3)
        s.key("\r", delay=0.8)
        if filemode == "true":                # with no commit the review comes back, and its rows push this line up
            assert wait_screen(s, "not in the commit: the mode", 60), shown(s) + ws.trace()[-1500:]

        def held():
            out = host_git.run(["show", "--raw", "--format=%s", "HEAD"], cwd=ws.dir, check=True, capture_output=True, text=True)
            return out.stdout
        if filemode == "false":               # git was told not to look: nothing is left for a commit
            assert wait_screen(s, "nothing is left to commit", 60), shown(s) + ws.trace()[-1500:]
            assert held().startswith("more"), held()
            return
        assert wait_until(s, lambda: held().startswith("bits"), 60, what="the commit"), shown(s) + ws.trace()[-1500:]
        assert ":100644 100755" in held() and "run.sh" in held(), held()
        assert "key.txt" not in held() and "his.txt" not in held(), held()


# @scenario SC-ai-revert-bits-16
def test_a_removed_private_file_comes_back_private(tmp_path):
    """git knows only whether a file runs: the bits are those the checkpoint saw."""
    ws = _workspace(tmp_path, True, "rm key.txt", {"key.txt": ("k\n", 0o600)})
    with ws.start() as s:
        assert "key.txt" in _reviewed(ws), shown(s)
        ws.answer("r")
        assert wait_until(s, (ws.dir / "key.txt").exists, 40, what="the file"), shown(s)
        assert _bits(ws.dir / "key.txt") == 0o600


# @scenario SC-ai-revert-bits-09
def test_a_link_whose_target_changed_its_bits_is_no_row(tmp_path):
    ws = _workspace(tmp_path, True, "chmod 755 a.txt", {"a.txt": ("a\n", 0o644)})
    os.symlink("a.txt", ws.dir / "link.txt")
    ws.commit("link.txt")
    with ws.start() as s:
        screen = _reviewed(ws)
        assert "link.txt" not in screen and "mode 0644 to 0755" in screen, screen


def _run_from(ws, folder):
    """The review of @ws's run, the editor started in @folder, which is not the workspace; its screen.  No sandbox
    holds the run, so a mode changed inside a git folder is there to be seen."""
    env = dict(ws.env, XWPE_AI_CONTAIN_FORCE="none", XWPE_AI_TRACE=str(ws.top / "ai1.trace"),
               XWPE_UI_TRACE=str(ws.top / "ui1.trace"))
    ws.ai = ws.top / "ai1.trace"
    ws.s = OwnWaySession(str(folder), ORIG, env_extra=env, filename=str(ws.dir / "t.c"), rows=50)
    with ws.s:
        return _reviewed(ws)


def _folder_0755(path):
    """@path, made with the bits 0755 whatever the umask."""
    path.mkdir(parents=True, exist_ok=True)
    path.chmod(0o755)
    return path


def _bare_repository(ws, path):
    """A git folder at @path, of another name than .git, with its objects folder 0755."""
    ws.git("init", "-q", "--bare", str(path))
    _folder_0755(path / "objects")


# @scenario SC-ai-revert-bits-56
def test_a_git_folder_of_another_name_in_a_sub_folder_is_not_walked(tmp_path):
    """d/store is a git folder: what is in it is no row, wherever the editor was started."""
    ws = _workspace(tmp_path, True, "chmod 700 d/store/objects plain", {"b.txt": ("b\n", 0o644)})
    _bare_repository(ws, _folder_0755(ws.dir / "d") / "store")
    _folder_0755(ws.dir / "plain")
    screen = _run_from(ws, _folder_0755(tmp_path / "elsewhere"))
    assert "plain:1: [AI] folder mode" in screen, screen
    assert "d/store/objects:1:" not in screen, screen


# @scenario SC-ai-revert-bits-57
def test_a_folder_named_as_a_git_folder_beside_the_editor_is_walked(tmp_path):
    """e/notes is an ordinary folder.  x/notes is a git folder, and the editor was started in x."""
    ws = _workspace(tmp_path, True, "chmod 700 e/notes/inner plain", {"b.txt": ("b\n", 0o644)})
    _bare_repository(ws, _folder_0755(ws.dir / "x") / "notes")
    _folder_0755(ws.dir / "e" / "notes" / "inner")
    _folder_0755(ws.dir / "plain")
    screen = _run_from(ws, ws.dir / "x")
    assert "plain:1: [AI] folder mode" in screen, screen
    assert "e/notes/inner:1: [AI] folder mode" in screen, screen
