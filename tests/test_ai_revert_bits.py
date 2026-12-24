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

import pytest

import gui_owner
import host_git
from build_config import requires
from test_ai_host_review_turn import shown
from test_ai_open_run import HOLDS, Cut, says_to_each
from test_ai_review_kept import AT_THE_START, Ws
from wpe_driver import wait_screen, wait_until

pytestmark = [requires("enable-ai"), pytest.mark.wpe_row_budget(300)]
GIT = pytest.mark.parametrize("git", [True, False], ids=["git", "no-git"])
ALL = "ALL changes reverted"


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
        # Messages cuts a row at its edge, behind the mark of a file that runs
        for words in (r"run\.sh:1: \[runs\] \[AI\] mode 0755 to 0", r"key\.txt:1: \[AI\] mode 0600 to 0644",
                      r"plain\.txt:1: \[runs\] \[AI\] mode 0644 to"):
            assert re.search(words, screen), words + ":\n" + screen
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
        _reviewed(ws)
        if not os.lstat(ws.dir / "tool").st_mode & stat.S_IXUSR:
            pytest.skip("no command of the run may give a file setuid here")
        ws.answer("r")
        assert wait_until(s, lambda: _bits(ws.dir / "tool") == 0o644, 40, what="the bits"), oct(_bits(ws.dir / "tool"))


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
            assert wait_screen(s, name + " ?  y = keep  n = revert", 20), shown(s)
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
