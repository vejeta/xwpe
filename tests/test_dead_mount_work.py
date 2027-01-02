"""Work the user asks for on a folder that stopped answering (a dead network mount): opening a file, and starting with
one or with a project of it.  The editor goes on taking keys and says once what it left.

The folder is the FUSE folder of tests/deadfs.py, as in tests/test_dead_mount.py.

Run: WPE_BIN=$PWD/wpe python3 -m pytest -q tests/test_dead_mount_work.py
"""
import os
import shlex

import pytest

pytest.importorskip("pyte")

import gui_owner  # noqa: E402
import host_git  # noqa: E402
import wpe_driver  # noqa: E402
from host_tools import needs  # noqa: E402
from procinfo import command_line, descendants  # noqa: E402
from test_dead_mount import (ALT_WINDOW, ALT_X, ASSISTANT_DEADLINE_S, CHILDREN_A_FOLDER, END_DEADLINE_S,  # noqa: E402
                             ESC, F2, F3, F9, LONG_LIFE_S,PAST_ASKED_AGAIN_S, _ask_the_assistant,
                             _assistant_in_the_project, _editor_over_dead_mount, _editor_over_python_files,
                             _ended_with, _hang_up, _mount_anew, _running, _screen, _session, _trace, _type_into,
                             dead_mount)
from test_startplan import Folder  # noqa: E402
from wpe_driver import ALT, WpeSession, pane_logical_lines, wait_pane_words, wait_screen, wait_until  # noqa: E402

SILENT = "not answering"


def _refusal_read_and_closed(w):
    """The box that names the folder is there, and Esc closes it."""
    assert wait_screen(w, SILENT, END_DEADLINE_S), _screen(w)
    w.key(ESC, delay=0.5)
    assert SILENT not in _screen(w), _screen(w)


def _leave(w):
    w.key(ALT_X)
    w.key("n")
    assert _ended_with(w) == 0, _screen(w)


@dead_mount
@pytest.mark.parametrize("name", ["mnt/a.txt", "mnt", "mnt/"], ids=["file", "folder", "folder_with_its_slash"])
def test_open_a_file_of_a_dead_mount(tmp_path, monkeypatch, name):
    """The name typed in the File Manager: the text that is open stays and takes letters."""
    flag = _editor_over_dead_mount(tmp_path, monkeypatch)
    with _session(tmp_path, "local.txt") as w:
        _type_into(w, "ONE")
        flag.touch()
        w.key(F3, delay=3)
        w.key("%s/%s" % (tmp_path, name), delay=0.5)
        w.key("\r")
        _refusal_read_and_closed(w)
        w.key(ESC, delay=0.5)
        w.key("TWO", delay=0.5)
        assert "ONETWO" in _screen(w), _screen(w)
        _leave(w)


@dead_mount
@pytest.mark.parametrize("args", [(), ("local.txt",)], ids=["alone", "beside_a_local_file"])
def test_start_with_a_file_of_a_dead_mount(tmp_path, monkeypatch, args):
    """The screen stayed empty and no key was taken."""
    flag = _editor_over_dead_mount(tmp_path, monkeypatch)
    (tmp_path / "local.txt").write_text("local text\n")
    flag.touch()
    with _session(tmp_path, "mnt/a.txt", args) as w:
        _refusal_read_and_closed(w)
        if args:
            _type_into(w, "ONE")
            _leave(w)
        else:
            w.key(ALT_X)
            assert _ended_with(w) == 0, _screen(w)


def _linked_worktree_over(tmp_path, monkeypatch, job=None, life=LONG_LIFE_S):
    """tmp_path/work is a linked worktree whose repository lies in the folder that is mounted: it is made here and
    carried below the mount before the editor starts.  Return: the flag that kills the mount, and the worktree."""
    def git(folder, *words):
        host_git.run([*host_git.IDENTITY, "-c", "commit.gpgsign=false", "-C", str(folder), *words], check=True)

    main, work, repo = tmp_path / "main", tmp_path / "work", tmp_path / "mnt" / "repo.git"
    main.mkdir()
    (main / "keep.txt").write_text("kept\n")
    if job:
        (main / "job.py").write_text(job)
    git(main, "init", "-q")
    git(main, "add", ".")
    git(main, "commit", "-qm", "one")
    git(main, "worktree", "add", "-q", str(work))
    (work / ".git").write_text("gitdir: %s\n" % (repo / "worktrees" / "work"))
    inner = tmp_path / "wpe"
    # with tmp_path/dies-at-start the folder is dead from the editor's first look
    inner.write_text("#!/bin/sh\ncp -r %s %s\n[ -e %s ] && : > %s\nexec %s \"$@\"\n" % tuple(shlex.quote(str(p)) for p in (
        main / ".git", repo, tmp_path / "dies-at-start", tmp_path / "dead", os.path.abspath(wpe_driver.WPE_BIN))))
    inner.chmod(0o755)
    monkeypatch.setattr(wpe_driver, "WPE_BIN", str(inner))
    return _editor_over_dead_mount(tmp_path, monkeypatch, life=life), work


@dead_mount
@needs("git")
@pytest.mark.parametrize("dies", ["before", "after"])
def test_edit_in_a_linked_worktree_whose_repository_died(tmp_path, monkeypatch, dies):
    """A file of the worktree is opened, changed and saved: none of it waits for the repository."""
    flag, work = _linked_worktree_over(tmp_path, monkeypatch)
    if dies == "before":
        (tmp_path / "dies-at-start").touch()
    with _session(work, "local.txt") as w:
        flag.touch()
        w.key(F3, delay=3)
        w.key(str(work / "keep.txt"), delay=0.5)
        w.key("\r", delay=1.0)
        assert wait_screen(w, "kept", END_DEADLINE_S), _screen(w)
        w.key("ONE", delay=0.5)
        w.key(F2)
        assert wait_until(w, lambda: "ONE" in (work / "keep.txt").read_text(), END_DEADLINE_S, what="the save"), \
            _screen(w)
        _leave(w)


@dead_mount
@needs("git")
@pytest.mark.parametrize("contain", ["none", ""], ids=["bare", "sandbox"])
@pytest.mark.parametrize("dies", ["before", "during"])
def test_the_assistant_in_a_linked_worktree_whose_repository_died(tmp_path, monkeypatch, dies, contain):
    """The command of the assistant in a worktree whose repository is dead: it runs, the folder is named, no git is
    left asleep and he types on."""
    flag, work = _linked_worktree_over(tmp_path, monkeypatch, job=WRITES_KEEP)
    os.mkfifo(str(work / "go"))
    env = _assistant_in_the_project(tmp_path, "python3 job.py", contain)
    with _session(work, "local.txt", env=env) as w:
        _type_into(w, "ONE")
        if dies == "before":
            flag.touch()
        _ask_the_assistant(w)
        assert wait_until(w, lambda: _running(w, "job.py"), ASSISTANT_DEADLINE_S, what="the command"), \
            _screen(w) + _trace(tmp_path)[-3000:]
        if dies == "during":
            flag.touch()
            w._read_for(PAST_ASKED_AGAIN_S, 0)        # it died under a command that runs on
        (work / "go").write_text("")
        assert _question_waits(w, tmp_path), _screen(w) + _trace(tmp_path)[-3000:]
        said ="checkpoint through git not run" if dies == "before" else "changeset git not read"
        assert any(line.startswith(said) and "repo.git" in line and SILENT in line
                   for line in _trace(tmp_path).splitlines()), _trace(tmp_path)[-3000:]
        assert not [pid for pid in descendants(w.proc.pid) if (command_line(pid) or "").startswith("git ")]
        w.goes_to_questions = False
        w.key(ESC, delay=1.0)
        w.key(ALT_WINDOW % 1, delay=1.0)
        w.key("TWO")
        assert wait_screen(w, "TWO", END_DEADLINE_S), _screen(w) + _trace(tmp_path)[-3000:]
        _hang_up(w, END_DEADLINE_S)


@dead_mount
@needs("git")
@pytest.mark.parametrize("key", ["c", "r"])
def test_c_and_r_in_a_worktree_review_after_the_repository_died(tmp_path, monkeypatch, key):
    """The review is on the screen when the repository's folder dies.  c names it and commits nothing; r names it or
    puts the text back from the copy kept, and nothing sleeps."""
    flag, work = _linked_worktree_over(tmp_path, monkeypatch, job="open('keep.txt', 'w').write('by the run')\n")
    env = _assistant_in_the_project(tmp_path, "python3 job.py", "none")
    with _session(work, "local.txt", env=env) as w:
        _ask_the_assistant(w)
        assert wait_screen(w, "keep.txt:1: [AI] +1 -1", ASSISTANT_DEADLINE_S), _screen(w) + _trace(tmp_path)[-3000:]
        w.goes_to_questions = False
        flag.touch()
        w._read_for(PAST_ASKED_AGAIN_S, 0)            # it died while the review waited, not in the second of an ask
        w.key(key, delay=1.0)
        w.key("\r")
        if key == "r":
            assert wait_until(w, lambda: any("revert failed" in line and SILENT in line and "repo.git" in line
                                             for line in _trace(tmp_path).splitlines()),
                              ASSISTANT_DEADLINE_S, what="the folder"), _screen(w) + _trace(tmp_path)[-3000:]
        else:
            assert wait_until(w, lambda: "changeset not committed" in _trace(tmp_path), ASSISTANT_DEADLINE_S,
                              what="the refusal"), _screen(w) + _trace(tmp_path)[-3000:]
            assert wait_screen(w, "not over: the folder", END_DEADLINE_S), _screen(w) + _trace(tmp_path)[-3000:]
        assert "git did not answer" not in _screen(w), _screen(w)
        assert (work / "keep.txt").read_text() == "by the run", _screen(w)
        w.key(ESC, delay=1.0)
        w.key(ALT_WINDOW % 1, delay=1.0)
        w.key("TWO")
        assert wait_screen(w, "TWO", END_DEADLINE_S), _screen(w) + _trace(tmp_path)[-3000:]
        _hang_up(w, END_DEADLINE_S)


SLOW_ANSWERS_S = "slow 1.0"       # each call on the folder takes a second
SEEN_WITHIN_S = 8                 # the box, and his Esc: a few calls of the slow folder
READING_BOX_S = 5                 # after Enter: the pane opens without a look at the folder, and the box soon after
ESC_SEEN_S = 5                    # two calls of a second each between two looks at the keyboard, and some room
BEFORE_THE_COPY_S = 120          # the task's other looks at the slow folder, before the checkpoint begins


@dead_mount
def test_the_copy_before_a_command_in_a_slow_folder_is_seen_and_stopped(tmp_path, monkeypatch):
    """The copy of the files is made by the editor itself: it showed nothing for long, then a box whose seconds
    stood still, and Esc was not read.  Now the box comes, Esc stops it, and the command does not run."""
    flag = _editor_over_dead_mount(tmp_path, monkeypatch, standing_in="", life=LONG_LIFE_S)
    made = tmp_path / "made"
    env = _assistant_in_the_project(tmp_path, "touch %s" % made, "none")
    with _session(tmp_path, "local.txt", env=env) as w:
        flag.write_text(SLOW_ANSWERS_S)
        _ask_the_assistant(w)
        assert wait_until(w, lambda: "checkpoint before the first step" in _trace(tmp_path), BEFORE_THE_COPY_S,
                          what="the checkpoint"), _screen(w) + _trace(tmp_path)[-3000:]
        assert wait_screen(w, "taking the checkpoint", SEEN_WITHIN_S), _screen(w) + _trace(tmp_path)[-3000:]
        w.key(ESC, delay=0.2)
        assert wait_until(w, lambda: "checkpoint stopped by=key" in _trace(tmp_path), ESC_SEEN_S,
                          what="the stop"), _screen(w) + _trace(tmp_path)[-3000:]
        flag.unlink()
        assert wait_screen(w, "stopped while the checkpoint was taken", END_DEADLINE_S), _screen(w)
        assert "left out of the checkpoint" not in _screen(w), _screen(w)
        w.key(ESC, delay=1.0)
        w.key(ALT_WINDOW % 1, delay=1.0)
        w.key("TWO")
        assert wait_screen(w, "TWO", END_DEADLINE_S), _screen(w) + _trace(tmp_path)[-3000:]
        assert not made.exists()
        _hang_up(w, END_DEADLINE_S)


READING = "reading the project ("
NOTHING_SENT = "stopped while the project was read; nothing was sent"


def _task(w, words):
    """The task box with @words typed; Enter is the caller's."""
    w.key(ALT.AI)
    w.key("g", delay=0.5)
    w.key(words)


def _question(w, words):
    """The assistant's input row with @words typed; Enter is the caller's."""
    w.key(ALT.AI)
    w.key("a", delay=0.6)
    w.key(words)


def _stop_the_reading(w, tmp_path, flag, start):
    """@start types the words, the folder turns slow, Enter, Esc in the box of the reading; then it is quick again."""
    start()
    flag.write_text(SLOW_ANSWERS_S)
    w.key("\r", delay=0.3)
    assert wait_screen(w, READING, READING_BOX_S), _screen(w) + _trace(tmp_path)[-3000:]
    w.key(ESC, delay=0.2)
    assert wait_until(w, lambda: "project reading stopped" in _trace(tmp_path), SEEN_WITHIN_S,
                      what="the stop"), _screen(w) + _trace(tmp_path)[-3000:]
    flag.unlink()
    assert wait_pane_words(w, NOTHING_SENT, END_DEADLINE_S), _screen(w) + _trace(tmp_path)[-3000:]


SLOW_PATH_S = "slow 4.0"          # each look on PATH takes as long
DRAWN_S = 2                       # a frame at the terminal's new width, or a bar of the other key style
ALT_MODERN = "\x1bc"              # Options > Editor: the Modern style


@dead_mount
def test_a_window_is_drawn_at_once_with_a_slow_folder_on_path(tmp_path, monkeypatch):
    """The bar of a C file names its language server.  The server was looked for on PATH each time the frame was
    drawn, so a folder there that answers slowly held up the screen."""
    flag = _editor_over_dead_mount(tmp_path, monkeypatch, life=LONG_LIFE_S)
    path = "%s:%s" % (tmp_path / "mnt", os.environ.get("PATH", ""))
    with _session(tmp_path, "local.c", env={"PATH": path}) as w:
        assert wait_screen(w, "clangd", END_DEADLINE_S), _screen(w)
        flag.write_text(SLOW_PATH_S)
        w.resize(110, 30, delay=0)
        assert wait_until(w, lambda: any("local.c" in row and len(row.rstrip()) > 105 for row in w.display(drain=0)),
                          DRAWN_S, what="the frame at the new width"), _screen(w)
        assert wait_screen(w, "clangd", DRAWN_S), _screen(w)
        flag.unlink()


@dead_mount
def test_the_key_style_changes_at_once_with_a_slow_folder_on_path(tmp_path, monkeypatch):
    """Options > Editor, the Modern style, Ok: the bar names its keys at once.  Each file window's bar is chosen anew
    there, and whether the file has a language server was asked on PATH, twice for each window."""
    flag = _editor_over_dead_mount(tmp_path, monkeypatch, life=LONG_LIFE_S)
    path = "%s:%s" % (tmp_path / "mnt", os.environ.get("PATH", ""))
    with _session(tmp_path, "local.c", env={"PATH": path}) as w:
        assert wait_screen(w, "clangd", END_DEADLINE_S), _screen(w)
        w.key(ALT.OPTIONS, delay=0.7)
        w.key("e", delay=0.9)
        w.key(ALT_MODERN, delay=0.5)
        flag.write_text(SLOW_PATH_S)
        w.key("\r", delay=0)
        assert wait_until(w, lambda: "^S Save" in w.display(drain=0)[-1] and "clangd" in w.display(drain=0)[-1],
                          DRAWN_S, what="the bar of the Modern style"), _screen(w)
        flag.unlink()


def _erase(w, words):
    for _ in words:
        w.key("\x7f", delay=0.05)


def _multi_file_edit(w, words):
    """The box of the multi-file edit with @words typed; Enter is the caller's."""
    w.key(ALT.AI)
    w.key("f", delay=0.5)
    w.key(words)


# The start, and what the trace says when it went out with the words he had typed.
STARTS = {"task": (_task, "agent done"), "question": (_question, "chat stream"),
          "multi-file": (_multi_file_edit, "plan proposals=0"), "hosted": (_task, "host send")}


def _hosted_env(tmp_path, env):
    """@env with an engine of his own in the place of the hosted one: it leaves the file "ran" and waits."""
    engine = tmp_path / "engine.sh"
    engine.write_text("echo ran >> %s\nexec cat > /dev/null\n" % shlex.quote(str(tmp_path / "ran")))
    return dict(env, XWPE_AI_AGENT_ENGINE="claude-code", XWPE_AI_HOST_CMD="sh %s" % engine)


@dead_mount
@pytest.mark.parametrize("kind", list(STARTS))
def test_the_looks_before_a_start_in_a_slow_folder_are_seen_and_stopped(tmp_path, monkeypatch, kind):
    """The project is read before a start goes out: a slow folder showed nothing for long and Esc was not read.
    Now the box comes, Esc stops it, nothing is sent, and his words are there: Enter alone sends them."""
    start, gone_out = STARTS[kind]
    flag = _editor_over_dead_mount(tmp_path, monkeypatch, standing_in="", life=LONG_LIFE_S)
    env = _assistant_in_the_project(tmp_path, "true", "none")
    env["XWPE_AI_MOCK_REPLY"] = "DONE answered"
    if kind == "hosted":
        env = _hosted_env(tmp_path, env)
    with _session(tmp_path, "local.txt", env=env) as w:
        _stop_the_reading(w, tmp_path, flag, lambda: start(w, "keptwords"))
        stopped = _trace(tmp_path)
        assert gone_out not in stopped and "checkpoint" not in stopped, stopped
        assert not (tmp_path / "ran").exists()
        assert "canceled" not in _screen(w), _screen(w)      # no file is said to be unreadable: he stopped it
        if kind != "question":
            start(w, "")                     # the box again: the words are in it
        w.key("\r", delay=0.3)
        assert wait_until(w, lambda: gone_out in _trace(tmp_path), END_DEADLINE_S,
                          what="the second start"), _screen(w) + _trace(tmp_path)[-3000:]
        assert wait_pane_words(w, "keptwords", END_DEADLINE_S), _screen(w)
        _hang_up(w, END_DEADLINE_S)


@dead_mount
def test_a_hosted_task_stopped_in_the_checkpoint_is_in_the_next_box(tmp_path, monkeypatch):
    """Esc while the checkpoint of a hosted session was taken started nothing, and what he had typed was gone."""
    flag = _editor_over_dead_mount(tmp_path, monkeypatch, standing_in="", life=LONG_LIFE_S)
    env = _hosted_env(tmp_path, _assistant_in_the_project(tmp_path, "true", "none"))
    with _session(tmp_path, "local.txt", env=env) as w:
        _task(w, "keptwords")
        flag.write_text(SLOW_ANSWERS_S)
        w.key("\r", delay=0.3)
        assert wait_screen(w, "taking the checkpoint", BEFORE_THE_COPY_S), _screen(w) + _trace(tmp_path)[-3000:]
        w.key(ESC, delay=0.2)
        assert wait_until(w, lambda: "host start stopped" in _trace(tmp_path), END_DEADLINE_S,
                          what="the stop"), _screen(w) + _trace(tmp_path)[-3000:]
        flag.unlink()
        assert not (tmp_path / "ran").exists()
        _task(w, "")                         # the box again: the words are in it
        w.key("\r", delay=0.3)
        assert wait_until(w, lambda: "host send" in _trace(tmp_path), END_DEADLINE_S,
                          what="the second start"), _screen(w) + _trace(tmp_path)[-3000:]
        assert wait_pane_words(w, "keptwords", END_DEADLINE_S), _screen(w)
        _hang_up(w, END_DEADLINE_S)


@dead_mount
def test_the_reading_of_a_later_turn_of_a_chat_is_seen_and_stopped(tmp_path, monkeypatch):
    """Each turn of a chat reads the project again: the same box, and Esc ends the chat as during its answer."""
    flag = _editor_over_dead_mount(tmp_path, monkeypatch, standing_in="", life=LONG_LIFE_S)
    env = _assistant_in_the_project(tmp_path, "true", "none")
    env["XWPE_AI_MOCK_REPLY"] = "TOOL read_file nothere.txt\n@@END@@TURN@@never asked for"
    env.update(gui_owner.product_env("XWPE_AI_MOCK_DELAY_MS", 2000))    # the folder turns slow meanwhile
    with _session(tmp_path, "local.txt", env=env) as w:
        _question(w, "whatisit")
        w.key("\r", delay=0.1)
        assert wait_until(w, lambda: "chat stream" in _trace(tmp_path), END_DEADLINE_S, what="the first turn")
        flag.write_text(SLOW_ANSWERS_S)
        assert wait_screen(w, READING, ASSISTANT_DEADLINE_S), _screen(w) + _trace(tmp_path)[-3000:]
        w.key(ESC, delay=0.2)
        assert wait_until(w, lambda: "project reading stopped" in _trace(tmp_path), SEEN_WITHIN_S,
                          what="the stop"), _screen(w) + _trace(tmp_path)[-3000:]
        flag.unlink()
        assert wait_pane_words(w, "[AI] cancelled", END_DEADLINE_S), _screen(w) + _trace(tmp_path)[-3000:]
        assert "nothing was sent" not in _screen(w), _screen(w)      # the first turn was
        _question(w, "andnow")
        w.key("\r", delay=0.3)
        assert wait_until(w, lambda: "chat prompt=andnow" in _trace(tmp_path), END_DEADLINE_S, what="the next question")
        assert _trace(tmp_path).split("chat prompt=andnow")[0].count("chat stream") == 1, _trace(tmp_path)
        _hang_up(w, END_DEADLINE_S)


@dead_mount
def test_a_queued_question_stopped_in_the_reading_is_back_in_the_row(tmp_path, monkeypatch):
    """The question waited behind a task and he has gone back to his file: its row has the words, his file the keys."""
    flag = _editor_over_dead_mount(tmp_path, monkeypatch, standing_in="", life=LONG_LIFE_S)
    env = _assistant_in_the_project(tmp_path, "true", "none")
    env["XWPE_AI_MOCK_REPLY"] = "DONE answered"
    env.update(gui_owner.product_env("XWPE_AI_MOCK_DELAY_MS", 8000))    # the task lasts while he types
    with _session(tmp_path, "local.txt", env=env) as w:
        _task(w, "work")
        w.key("\r", delay=0.3)
        _question(w, "queuedwords")
        w.key("\r", delay=0.3)
        assert wait_pane_words(w, 'queued "queuedwords"', END_DEADLINE_S), _screen(w)
        w.key(ALT_WINDOW % 1, delay=0.5)     # back in the file
        flag.write_text(SLOW_ANSWERS_S)
        assert wait_screen(w, READING, ASSISTANT_DEADLINE_S), _screen(w) + _trace(tmp_path)[-3000:]
        w.key(ESC, delay=0.2)
        assert wait_until(w, lambda: "project reading stopped" in _trace(tmp_path), SEEN_WITHIN_S,
                          what="the stop"), _screen(w) + _trace(tmp_path)[-3000:]
        flag.unlink()
        assert wait_screen(w, "> queuedwords", END_DEADLINE_S), _screen(w)
        assert "chat stream" not in _trace(tmp_path), _trace(tmp_path)
        _hang_up(w, END_DEADLINE_S)


@dead_mount
def test_alt_x_during_the_reading_quits_after_it_and_his_keys_stay_his_files(tmp_path, monkeypatch):
    """Alt-X in the box is kept: the box says so and the quit comes when the reading is over."""
    flag = _editor_over_dead_mount(tmp_path, monkeypatch, standing_in="", life=LONG_LIFE_S)
    env = _assistant_in_the_project(tmp_path, "true", "none")
    env["XWPE_AI_MOCK_REPLY"] = "DONE answered"
    with _session(tmp_path, "local.txt", env=env) as w:
        _task(w, "work")
        flag.write_text(SLOW_ANSWERS_S)
        w.key("\r", delay=0.3)
        assert wait_screen(w, READING, SEEN_WITHIN_S), _screen(w) + _trace(tmp_path)[-3000:]
        w.key("typedmeanwhile")
        w.key(ALT_X, delay=0.2)
        assert wait_until(w, lambda: "leave wished in the reading box" in _trace(tmp_path), SEEN_WITHIN_S,
                          what="the wish"), _screen(w) + _trace(tmp_path)[-3000:]
        flag.unlink()
        assert wait_screen(w, "quitting ends it", END_DEADLINE_S), _screen(w)
        w.key(ESC, delay=0.5)                # Cancel: he stays, and his file has what he typed
        assert wait_screen(w, "typedmeanwhile", END_DEADLINE_S), _screen(w)
        assert "project reading stopped" not in _trace(tmp_path), _trace(tmp_path)
        _hang_up(w, END_DEADLINE_S)


@dead_mount
@pytest.mark.parametrize("start", [_task, _question], ids=["task", "question"])
def test_a_start_stopped_while_the_project_was_read_is_not_in_the_talk(tmp_path, monkeypatch, start):
    """The next request carries the talk so far: the words that were never sent are not in it."""
    flag = _editor_over_dead_mount(tmp_path, monkeypatch, standing_in="", life=LONG_LIFE_S)
    env = _assistant_in_the_project(tmp_path, "true", "none")
    env["XWPE_AI_MOCK_REPLY"] = "DONE answered"
    with _session(tmp_path, "local.txt", env=env) as w:
        _stop_the_reading(w, tmp_path, flag, lambda: start(w, "firstwords"))
        if start is _task:
            w.key(ALT.AI)
            w.key("g", delay=0.5)
        _erase(w, "firstwords")              # the kept words make room for the next ones
        mark = len(_trace(tmp_path))
        w.key("secondwords")
        w.key("\r", delay=0.3)
        gone_out = "agent done" if start is _task else "chat stream"
        assert wait_until(w, lambda: gone_out in _trace(tmp_path)[mark:], END_DEADLINE_S,
                          what="the next request"), _screen(w) + _trace(tmp_path)[-3000:]
        assert "firstwords" not in _trace(tmp_path)[mark:], _trace(tmp_path)[mark:]
        _hang_up(w, END_DEADLINE_S)


CHANGED = "pane: [agent] project instructions changed"


@dead_mount
def test_a_stopped_look_does_not_say_the_instructions_are_gone(tmp_path, monkeypatch):
    """A file that was not read is not a file that went: no line about it, then or at the next task."""
    flag = _editor_over_dead_mount(tmp_path, monkeypatch, standing_in="", life=LONG_LIFE_S)
    env = _assistant_in_the_project(tmp_path, "true", "none")
    env["XWPE_AI_MOCK_REPLY"] = "DONE answered"

    def ends(w, count):
        assert wait_until(w, lambda: _trace(tmp_path).count("agent done") >= count, END_DEADLINE_S,
                          what="the task's end"), _screen(w) + _trace(tmp_path)[-3000:]

    def written_and_run(w, count):
        w.key("be brief")
        w.key(F2, delay=1.0)
        _task(w, "one")
        w.key("\r", delay=0.3)
        ends(w, count)

    with _session(tmp_path, "AGENTS.md", env=env) as w:      # the session that records what the file holds
        written_and_run(w, 1)
        assert "project memory AGENTS.md" in _trace(tmp_path), _trace(tmp_path)
        _hang_up(w, END_DEADLINE_S)
    with _session(tmp_path, "AGENTS.md", env=env) as w:      # the folder is mounted anew: the same file again
        w.key("be brief")
        w.key(F2, delay=1.0)
        _stop_the_reading(w, tmp_path, flag, lambda: _task(w, "two"))
        assert "canceled" not in _screen(w), _screen(w)      # nor that it cannot be read
        _task(w, "")                         # the kept words are in the box
        w.key("\r", delay=0.3)
        ends(w, 2)
        assert CHANGED not in _trace(tmp_path), _trace(tmp_path)
        _hang_up(w, END_DEADLINE_S)


WORKS = {"make": F9, "run": "\x1b[20;5~", "debugger": "\x07r"}
WORKED = {"make": "Success", "run": "Return-Code: 0", "debugger": "Starting program"}
C_TEXT = "int main(void) { return 0; }"


def _type_beside(w):
    """The local window, number 2 beside the one of the mount, takes letters."""
    w.key(ALT_WINDOW % 2, delay=0.5)
    w.key("ONE", delay=0.5)
    assert "ONE" in _screen(w), _screen(w)


@dead_mount
@needs("gcc", "gdb")
@pytest.mark.parametrize("work", sorted(WORKS))
def test_build_and_run_a_file_of_a_dead_mount(tmp_path, monkeypatch, work):
    """The editor slept in a look at the source.  F9 builds the file when the folder answers again."""
    flag = _editor_over_python_files(tmp_path, monkeypatch, ("mnt/t.c",), C_TEXT)
    with _session(tmp_path, "local.txt", ("mnt/t.c",), {"XWPE_TEST_TOOLS": "unshare gcc gdb"}) as w:
        w.key(ALT_WINDOW % 1, delay=0.5)
        assert "int main" in _screen(w), _screen(w)
        flag.touch()
        w.key(WORKS[work])
        _refusal_read_and_closed(w)
        _type_beside(w)
        flag.unlink()
        w.key(ALT_WINDOW % 1, delay=0.5)
        w.key(F9)
        assert wait_screen(w, "Success", END_DEADLINE_S), _screen(w)
        _leave(w)


@dead_mount
@needs("gcc", "gdb")
@pytest.mark.parametrize("work", sorted(WORKS))
def test_build_and_run_a_local_file_beside_one_of_a_dead_mount(tmp_path, monkeypatch, work):
    """Only the window behind it is of the dead mount: the local program is built, run and debugged."""
    flag = _editor_over_python_files(tmp_path, monkeypatch, ("mnt/t.c",), C_TEXT)
    with WpeSession(str(tmp_path), C_TEXT + "\n", filename="near.c", args=("mnt/t.c",), cols=100,
                    env_extra={"XWPE_TEST_TOOLS": "unshare gcc gdb"}) as w:
        assert "near.c" in _screen(w), _screen(w)
        flag.touch()
        w.key(WORKS[work])
        assert wait_screen(w, WORKED[work], END_DEADLINE_S), _screen(w)
        _type_beside(w)


@dead_mount
@needs("gcc")
def test_build_again_after_the_mount_was_made_anew(tmp_path, monkeypatch):
    """F9 pressed many times at a folder that hangs, then the folder is mounted anew: F9 builds."""
    flag = _editor_over_python_files(tmp_path, monkeypatch, ("mnt/t.c",), C_TEXT)
    with _session(tmp_path, "local.txt", ("mnt/t.c",), {"XWPE_TEST_TOOLS": "unshare gcc"}) as w:
        w.key(ALT_WINDOW % 1, delay=0.5)
        flag.touch()
        for _ in range(CHILDREN_A_FOLDER + 1):
            w.key(F9)
            _refusal_read_and_closed(w)
        _mount_anew(w, flag)
        w._read_for(PAST_ASKED_AGAIN_S, 0)           # the product's own ten seconds, not to be stretched
        w.key(F9)
        assert wait_screen(w, "Success", END_DEADLINE_S), _screen(w)
        _leave(w)


LANGUAGE_TEXTS = {"go": ("t.go", "package main\nfunc main() { println(7) }"),
                  "rustc": ("t.rs", "fn main() { println!(\"7\"); }"),
                  "python3": ("t.py", "print(7)")}


# @scenario SC-compile-65
@dead_mount
@pytest.mark.parametrize("tool", [pytest.param(tool, marks=needs(tool)) for tool in sorted(LANGUAGE_TEXTS)])
def test_build_and_run_another_language_of_a_dead_mount(tmp_path, monkeypatch, tool):
    """F9 and Run of a source that is not C: the same sentence, and F9 builds when the folder is back."""
    name, text = LANGUAGE_TEXTS[tool]
    flag = _editor_over_python_files(tmp_path, monkeypatch, ("mnt/" + name,), text)
    env = {"XWPE_TEST_TOOLS": "unshare gcc " + tool,
           "DEADFS_NAMES": "1"}                      # Python writes its bytecode under another name first
    with _session(tmp_path, "local.txt", ("mnt/" + name,), env) as w:
        flag.touch()
        for work in ("make", "run"):
            w.key(ALT_WINDOW % 1, delay=0.5)
            w.key(WORKS[work])
            _refusal_read_and_closed(w)
            _type_beside(w)
        flag.unlink()
        w.key(ALT_WINDOW % 1, delay=0.5)
        w.key(F9)
        assert wait_screen(w, "0 errors, 0 warnings", LANGUAGE_BUILD_S), _screen(w)
        assert "failed" not in _screen(w), _screen(w)
        _leave(w)


RUN_IT_LOCKED_S = 2.5               # the box takes no answer in its first second
LANGUAGE_BUILD_S = 40               # a first Go build compiles its own library
LET_GO_S = 12                       # the two signals of a stopped build, and the word that it is over
INSTALL_KEY, COMPILE_KEY = "\x1bl", "\x1bc"
PROJECT_WORKS = dict(WORKS, install=INSTALL_KEY, compile=COMPILE_KEY)


def _project_over(tmp_path, files, compiler="gcc", exedir="."):
    """A trusted project ws/demo.prj of the local disk with the sources @files; a.c is one of its own."""
    folder = Folder(tmp_path)
    (folder.ws / "a.c").write_text(C_TEXT + "\n")
    (folder.ws / "link.c").symlink_to(tmp_path / "mnt" / "b.c")
    (folder.ws / "demo.prj").write_text("CMP=\t%s\nCMPFLAGS=\t-g\nEXENAME=\tdemo\nFILES=\t%s\ninstall:\n"
                                        "\ttouch installed\n" % (compiler, files))
    folder.own_config("[Programming]\nExedir : %s\nProject : %s\n" % (exedir, folder.ws / "demo.prj"))
    return folder


def _project_session(folder):
    return folder.session(filename="t.c", seed="int t;\n", env={"XWPE_TEST_TOOLS": "unshare gcc gdb"})


def _build_agreed(w):
    w.key(F9)
    assert wait_screen(w, "Run it", END_DEADLINE_S), _screen(w)
    w._read_for(RUN_IT_LOCKED_S, 0)                  # the product's own second, not to be stretched
    w.key("r")


def _types_in_the_source(w):
    w.key(ALT_WINDOW % 1, delay=0.5)
    w.key("ONE", delay=0.5)
    assert "ONEint t;" in _screen(w), _screen(w)


# @scenario SC-compile-65
@dead_mount
@needs("gcc", "gdb")
@pytest.mark.parametrize("work, lies_there", [(work, "source") for work in sorted(PROJECT_WORKS)]
                         + [("make", "link"), ("make", "exedir"), ("run", "exedir")])
def test_a_project_with_a_part_on_a_dead_mount(tmp_path, monkeypatch, work, lies_there):
    """Only the project file was asked: the editor slept in the look at its source or its program."""
    flag = _editor_over_python_files(tmp_path, monkeypatch, ("mnt/b.c",), "int b;")
    source = {"source": "a.c %s" % (tmp_path / "mnt" / "b.c"), "link": "a.c link.c", "exedir": "a.c"}[lies_there]
    folder = _project_over(tmp_path, source, exedir=str(tmp_path / "mnt" / "d1") if lies_there == "exedir" else ".")
    with _project_session(folder) as w:
        _build_agreed(w)
        assert wait_screen(w, "0 errors, 0 warnings", END_DEADLINE_S), _screen(w)
        flag.touch()
        w.key(PROJECT_WORKS[work])
        _refusal_read_and_closed(w)
        _types_in_the_source(w)
        assert not (folder.ws / "installed").exists()
        flag.unlink()
        w.key(F9)
        assert wait_until(w, lambda: "0 errors, 0 warnings" in _screen(w) or "nothing to build" in _screen(w),
                          END_DEADLINE_S, what="the build once the folder is back"), _screen(w)
        assert SILENT not in _screen(w), _screen(w)


# @scenario SC-compile-65
@dead_mount
@needs("gcc")
@pytest.mark.parametrize("name", ["b.c", "my b.c"], ids=["plain", "with_a_blank"])
def test_add_a_file_of_a_dead_mount_to_a_project(tmp_path, monkeypatch, name):
    """The name typed in the box of Add Item is added or refused, and typing goes on."""
    flag = _editor_over_python_files(tmp_path, monkeypatch, ("mnt/b.c",), "int b;")
    folder = _project_over(tmp_path, "a.c")
    with _project_session(folder) as w:
        w.key("\x1bp", delay=0.6)
        w.key("a")
        assert wait_screen(w, "Add Files to Project", END_DEADLINE_S), _screen(w)
        flag.touch()
        w.key(str(tmp_path / "mnt" / name).replace(" ", "\\ "), delay=0.6)
        w.key("\r")
        assert wait_until(w, lambda: "Added to project" in _screen(w) or SILENT in _screen(w), END_DEADLINE_S,
                          what="an answer to the added name"), _screen(w)
        for _ in range(3):
            w.key(ESC, delay=0.5)
        _types_in_the_source(w)


def _compiler_the_folder_dies_under(tmp_path, flag, asleep):
    """A compiler whose folder stops answering when it starts: gcc itself sleeps there, or a child of it."""
    tool = tmp_path / "dying-cc"
    tool.write_text("#!/bin/sh\necho hold > %s\n%s gcc \"$@\"\n" % (flag, "exec" if asleep == "itself" else "env"))
    if asleep != "itself":
        tool.write_text(tool.read_text() + "exit $?\n")
    tool.chmod(0o755)
    return tool


def _compiling_when_the_folder_dies(tmp_path, monkeypatch, asleep, of="project"):
    """A session whose compiler sleeps in the kernel, in a folder that died after it started."""
    flag = _editor_over_python_files(tmp_path, monkeypatch, ("mnt/b.c",), C_TEXT)
    tool = _compiler_the_folder_dies_under(tmp_path, flag, asleep)
    if of == "project":
        return flag, _project_session(_project_over(tmp_path, str(tmp_path / "mnt" / "b.c"), str(tool)))
    folder = Folder(tmp_path)
    folder.own_config("[Programming]\nExedir : .\n[Language/C]\nCompiler : %s\nCompilerOptions : -g\n" % tool)
    return flag, WpeSession(str(folder.ws), "int t;\n", filename="t.c", args=(str(tmp_path / "mnt" / "b.c"),),
                            env_extra={"HOME": str(folder.home), "XWPE_TEST_TOOLS": "unshare gcc"})


def _started_and_asleep(w, flag, of="project"):
    if of == "project":
        _build_agreed(w)
    else:
        w.key(ALT_WINDOW % 1, delay=0.5)
        w.key(F9)
    assert wait_until(w, flag.exists, END_DEADLINE_S, what="the compiler to start"), _screen(w)
    assert wait_screen(w, "building ...", END_DEADLINE_S), _screen(w)


# @scenario SC-compile-65
@dead_mount
@needs("gcc")
@pytest.mark.parametrize("of", ["project", "file"])
@pytest.mark.parametrize("asleep", ["itself", "its_child"])
def test_esc_ends_a_build_whose_compiler_sleeps_in_a_dead_folder(tmp_path, monkeypatch, asleep, of):
    """No signal reaches it: the build counted its seconds for good and F9 was refused until the end."""
    flag, session = _compiling_when_the_folder_dies(tmp_path, monkeypatch, asleep, of)
    with session as w:
        _started_and_asleep(w, flag, of)
        w.key(ESC)
        assert wait_screen(w, "build cancelled", LET_GO_S), _screen(w)
        assert "The compiler did not end." in _screen(w), _screen(w)
        assert "building ..." not in _screen(w), _screen(w)
        w.key(F9)
        assert wait_screen(w, "Cannot open file", END_DEADLINE_S), _screen(w)   # not "A build is running"


# @scenario SC-compile-65
@dead_mount
@needs("gcc")
def test_quit_beside_a_compiler_that_sleeps_in_a_dead_folder(tmp_path, monkeypatch):
    """Ctrl-C copies and stops nothing; typing goes on; Quit asks for the unsaved text and ends."""
    flag, session = _compiling_when_the_folder_dies(tmp_path, monkeypatch, "itself")
    with session as w:
        _started_and_asleep(w, flag)
        w.key("\x03", delay=0.5)
        _types_in_the_source(w)
        w.key(ALT_X)
        w.key("y")
        assert _ended_with(w) == 0, _screen(w)
    assert (tmp_path / "ws" / "t.c").read_text().startswith("ONEint t;")


def _git_project_over(tmp_path, tracked):
    """A repository in the working folder; with @tracked its index names a file of the folder that is mounted."""
    def git(*words):
        host_git.run([*host_git.IDENTITY, "-c", "commit.gpgsign=false", "-C", str(tmp_path), *words], check=True)

    names = ["keep.txt"] + (["mnt/a.txt"] if tracked else [])
    for name in names:
        (tmp_path / name).write_text("kept\n")
    (tmp_path / "job.py").write_text("open('go').read()\nopen('made', 'w').close()\n")
    os.mkfifo(str(tmp_path / "go"))
    git("init", "-q")
    git("add", *names)
    git("commit", "-qm", "one")


@dead_mount
@needs("git")
@pytest.mark.parametrize("contain", ["none", ""], ids=["bare", "sandbox"])
@pytest.mark.parametrize("tracked", [False, True], ids=["untracked", "tracked"])
@pytest.mark.parametrize("dies", ["before", "during"])
def test_the_assistant_in_a_git_project_with_a_dead_mount(tmp_path, monkeypatch, dies, tracked, contain):
    """git slept in the mount until the tool limit of ten minutes.  Now the command runs, the folder is named, the
    question of the review comes and he types on.  With the folder dead before the run the review lists the new file;
    with one that died under the command git's checkpoint cannot be compared, and the review is kept."""
    flag = _editor_over_dead_mount(tmp_path, monkeypatch, life=LONG_LIFE_S)
    _git_project_over(tmp_path, tracked)
    env = _assistant_in_the_project(tmp_path, "python3 job.py", contain)
    with _session(tmp_path, "local.txt", env=env) as w:
        _type_into(w, "ONE")
        if dies == "before":
            flag.touch()
        _ask_the_assistant(w)
        assert wait_until(w, lambda: _running(w, "job.py"), ASSISTANT_DEADLINE_S, what="the command"), _screen(w)
        if dies == "during":
            flag.touch()
        (tmp_path / "go").write_text("")
        assert wait_until(w, lambda: "agent question waits for the user" in _trace(tmp_path), ASSISTANT_DEADLINE_S,
                          what="the review's question"), _screen(w) + _trace(tmp_path)[-3000:]
        said = "checkpoint through git not run" if dies == "before" else "changeset git not read"
        assert any(line.startswith(said) and "mnt is not answering" in line
                   for line in _trace(tmp_path).splitlines()), _trace(tmp_path)[-3000:]
        assert not [pid for pid in descendants(w.proc.pid) if (command_line(pid) or "").startswith("git ")]
        w.goes_to_questions = False                   # he works on in his file
        w.key(ESC, delay=1.0)                         # "later"
        w.key(ALT_WINDOW % 1, delay=1.0)
        w.key("TWO")
        assert wait_screen(w, "TWO", END_DEADLINE_S), _screen(w) + _trace(tmp_path)[-3000:]
        _hang_up(w, END_DEADLINE_S)


def _question_waits(w, tmp_path):
    return wait_until(w, lambda: "agent question waits for the user" in _trace(tmp_path), ASSISTANT_DEADLINE_S,
                      what="the review's question")


@dead_mount
@needs("git")
def test_the_review_is_read_again_when_the_folder_is_back(tmp_path, monkeypatch):
    """The folder died under the command, so git was not asked.  It answers again, though what was asked of it
    before never gets an answer: Alt-A O then lists what the run did, and r puts his text back from git."""
    flag = _editor_over_dead_mount(tmp_path, monkeypatch, life=LONG_LIFE_S)
    _git_project_over(tmp_path, False)
    (tmp_path / "job.py").write_text("open('go').read()\nopen('keep.txt', 'w').write('by the run')\n")
    env = _assistant_in_the_project(tmp_path, "python3 job.py", "none")
    with _session(tmp_path, "local.txt", env=env) as w:
        _ask_the_assistant(w)
        assert wait_until(w, lambda: _running(w, "job.py"), ASSISTANT_DEADLINE_S, what="the command"), _screen(w)
        flag.touch()
        (tmp_path / "go").write_text("")
        assert _question_waits(w, tmp_path), _screen(w) + _trace(tmp_path)[-3000:]
        w.goes_to_questions = False
        assert wait_until(w, lambda: "changeset review stays" in _trace(tmp_path), ASSISTANT_DEADLINE_S,
                          what="the review that could not be read"), _screen(w) + _trace(tmp_path)[-3000:]
        flag.unlink()
        w._read_for(PAST_ASKED_AGAIN_S, 0)
        w.key(ALT.AI)
        w.key("o")
        assert wait_screen(w, "keep.txt:1: [AI] +1 -1", ASSISTANT_DEADLINE_S), _screen(w) + _trace(tmp_path)[-3000:]
        w.key("r")
        assert wait_until(w, lambda: (tmp_path / "keep.txt").read_text() == "kept\n", ASSISTANT_DEADLINE_S,
                          what="his text back"), _screen(w)
        _hang_up(w, END_DEADLINE_S)


def _pane_text(w):
    """What the assistant's pane says, its wrapped lines joined."""
    return " ".join(" ".join(pane_logical_lines(w.display())).split())


WRITES_KEEP ="open('go').read()\nopen('keep.txt', 'w').write('by the run')\n"


def _the_folder_dies_under_the_command(w, tmp_path, flag):
    """The assistant's command runs, the folder dies, the command ends: the review waits and could not be read."""
    _ask_the_assistant(w)
    assert wait_until(w, lambda: _running(w, "job.py"), ASSISTANT_DEADLINE_S, what="the command"), _screen(w)
    flag.touch()
    (tmp_path / "go").write_text("")
    assert wait_until(w, lambda: "changeset review stays" in _trace(tmp_path), ASSISTANT_DEADLINE_S,
                      what="the review that could not be read"), _screen(w) + _trace(tmp_path)[-3000:]
    w.goes_to_questions = False
    w.key(ALT_WINDOW % 1, delay=1.0)


@dead_mount
@needs("git")
@pytest.mark.parametrize("kept", [True, False], ids=["kept", "no_room_for_it"])
def test_quit_says_what_is_true_of_a_review_that_could_not_be_read(tmp_path, monkeypatch, kept):
    """The box said that the review cannot be kept, and the next start had it.  Kept, he is asked nothing and the
    next start offers it; where nothing can be written beside the checkpoint the box is there, and is true."""
    starter = wpe_driver.WPE_BIN
    flag = _editor_over_dead_mount(tmp_path, monkeypatch, life=LONG_LIFE_S)
    _git_project_over(tmp_path, False)
    (tmp_path / "job.py").write_text(WRITES_KEEP)
    env = _assistant_in_the_project(tmp_path, "python3 job.py", "none")
    env["XDG_STATE_HOME"] = str(tmp_path / "state")
    folder = tmp_path / "state" / "xwpe" / "checkpoints"
    folder.parent.mkdir(parents=True, mode=0o700)
    if not kept:
        folder.write_text("a file where the folder would be\n")      # the editor is root in its namespace: bits stop nothing
    with _session(tmp_path, "local.txt", env=env) as w:
        _the_folder_dies_under_the_command(w, tmp_path, flag)
        w.key(ALT_X)
        if not kept:
            assert wait_screen(w, "cannot be kept for the next", END_DEADLINE_S), _screen(w)
            w.key("q")
        assert _ended_with(w) == 0, _screen(w)
    if not kept:
        return
    flag.unlink()
    monkeypatch.setattr(wpe_driver, "WPE_BIN", starter)
    with _session(tmp_path, "local.txt", env=env) as w:
        assert wait_screen(w, "Alt-A O", ASSISTANT_DEADLINE_S), _screen(w)
        w.key(ALT.AI)
        w.key("o")
        assert wait_screen(w, "keep.txt", ASSISTANT_DEADLINE_S), _screen(w) + _trace(tmp_path)[-3000:]
        w.goes_to_questions = False
        w.key("r")
        assert wait_until(w, lambda: (tmp_path / "keep.txt").read_text() == "kept\n", ASSISTANT_DEADLINE_S,
                          what="his text back"), _screen(w) + _trace(tmp_path)[-3000:]
        _hang_up(w, END_DEADLINE_S)


@dead_mount
@needs("git")
@pytest.mark.parametrize("dies", ["before", "during", "during_then_c"])
def test_a_dead_mount_beside_the_opened_folder_does_not_hold_git(tmp_path, monkeypatch, dies):
    """He works in src of a repository; the folder beside it, with files git tracks, has died.  git slept in it.
    Dead before the run, the pane names it.  With a checkpoint from before, the review is read as ever and r works:
    what git is asked then lies in src.  c would compare the whole repository: it names the folder and commits nothing."""
    flag = _editor_over_dead_mount(tmp_path, monkeypatch, life=LONG_LIFE_S)
    _git_project_over(tmp_path, True)
    src = tmp_path / "src"
    src.mkdir()
    (src / "keep.txt").write_text("kept\n")
    host_git.run([*host_git.IDENTITY, "-c", "commit.gpgsign=false", "-C", str(tmp_path), "add", "src"], check=True)
    host_git.run([*host_git.IDENTITY, "-c", "commit.gpgsign=false", "-C", str(tmp_path), "commit", "-qm", "two"], check=True)
    (src / "job.py").write_text(WRITES_KEEP)
    os.mkfifo(str(src / "go"))
    env = _assistant_in_the_project(tmp_path, "python3 job.py", "none")
    with _session(src, "local.txt", env=env) as w:
        if dies == "before":
            flag.touch()
        _ask_the_assistant(w)
        assert wait_until(w, lambda: _running(w, "job.py"), ASSISTANT_DEADLINE_S, what="the command"), \
            _screen(w) + _trace(tmp_path)[-3000:]
        flag.touch()
        (src / "go").write_text("")
        assert _question_waits(w, tmp_path), _screen(w) + _trace(tmp_path)[-3000:]
        assert not [pid for pid in descendants(w.proc.pid) if (command_line(pid) or "").startswith("git ")]
        named = [line for line in _trace(tmp_path).splitlines() if "mnt is not answering" in line]
        assert bool(named) == (dies == "before"), _trace(tmp_path)[-3000:]
        w.goes_to_questions = False
        if dies != "before":
            assert wait_screen(w, "keep.txt:1: [AI] +1 -1", ASSISTANT_DEADLINE_S), _screen(w) + _trace(tmp_path)[-3000:]
        if dies == "during_then_c":
            w.key("c", delay=1.0)
            w.key("\r")
            assert wait_until(w, lambda: "not committed: the folder" in _pane_text(w), ASSISTANT_DEADLINE_S,
                              what="the refusal"), _screen(w) + _trace(tmp_path)[-3000:]
            w.key(ESC, delay=1.0)
        elif dies == "during":
            w.key("r")
            assert wait_until(w, lambda: (src / "keep.txt").read_text() == "kept\n", ASSISTANT_DEADLINE_S,
                              what="his text back"), _screen(w)
        else:
            w.key(ESC, delay=1.0)
        w.key(ALT_WINDOW % 1, delay=1.0)
        w.key("TWO")
        assert wait_screen(w, "TWO", END_DEADLINE_S), _screen(w) + _trace(tmp_path)[-3000:]
        _hang_up(w, END_DEADLINE_S)


@dead_mount
@needs("git")
def test_the_next_run_has_a_checkpoint_of_git_again_when_the_folder_is_back(tmp_path, monkeypatch):
    """Dead at the first run, which kept copies and said so: the run after the folder came back goes through git."""
    flag = _editor_over_dead_mount(tmp_path, monkeypatch, life=LONG_LIFE_S)
    _git_project_over(tmp_path, False)
    (tmp_path / "job.py").write_text("print('no change')\n")
    env = _assistant_in_the_project(tmp_path, "python3 job.py", "none")
    env["XWPE_AI_MOCK_REPLY"] = "@@TURN@@".join([env["XWPE_AI_MOCK_REPLY"]] * 2)      # the second run has a command too
    with _session(tmp_path, "local.txt", env=env) as w:
        flag.touch()
        _ask_the_assistant(w)
        assert wait_until(w, lambda: "checkpoint through git not run" in _trace(tmp_path), ASSISTANT_DEADLINE_S,
                          what="the checkpoint without git"), _screen(w) + _trace(tmp_path)[-3000:]
        assert wait_until(w, lambda: "agent end reason=done" in _trace(tmp_path), ASSISTANT_DEADLINE_S,
                          what="the end of the run"), _screen(w) + _trace(tmp_path)[-3000:]
        assert "checkpoint git ref=" not in _trace(tmp_path)
        flag.unlink()
        w._read_for(PAST_ASKED_AGAIN_S, 0)
        w.key(ALT_WINDOW % 1, delay=1.0)
        _ask_the_assistant(w)
        assert wait_until(w, lambda: "approve question open" in _trace(tmp_path) and "question armed" in
                          _trace(tmp_path).rsplit("approve question open", 1)[-1],
                          ASSISTANT_DEADLINE_S, what="the question about the command"), _screen(w)
        w.key("y")                       # it follows the first command's output, so it is asked about
        assert wait_until(w, lambda: "checkpoint git ref=" in _trace(tmp_path), ASSISTANT_DEADLINE_S,
                          what="git's checkpoint"), _screen(w) + _trace(tmp_path)[-3000:]
        _hang_up(w, END_DEADLINE_S)


@dead_mount
@needs("git")
def test_c_in_a_review_with_a_dead_folder_says_why(tmp_path, monkeypatch):
    """The review is on the screen when the folder dies: c starts no git that would sleep, the pane names the folder
    (it said "git did not answer", and git was not started), and nothing is committed."""
    flag = _editor_over_dead_mount(tmp_path, monkeypatch, life=LONG_LIFE_S)
    _git_project_over(tmp_path, False)
    (tmp_path / "job.py").write_text("open('keep.txt', 'w').write('by the run\\n')\n")

    def commits():
        return host_git.run(["-C", str(tmp_path), "rev-list", "--count", "HEAD"], check=True,
                            capture_output=True, text=True).stdout.strip()

    env = _assistant_in_the_project(tmp_path, "python3 job.py", "none")
    with _session(tmp_path, "local.txt", env=env) as w:
        _ask_the_assistant(w)
        assert wait_screen(w, "keep.txt:1: [AI] +1 -1", ASSISTANT_DEADLINE_S), _screen(w) + _trace(tmp_path)[-3000:]
        w.goes_to_questions = False
        flag.touch()
        w.key("c", delay=1.0)
        w.key("\r")
        assert wait_until(w, lambda: "changeset not committed" in _trace(tmp_path), ASSISTANT_DEADLINE_S,
                          what="the refusal"), _screen(w) + _trace(tmp_path)[-3000:]
        assert wait_pane_words(w, "not answering", END_DEADLINE_S), _screen(w) + _trace(tmp_path)[-3000:]
        assert "git did not answer" not in _pane_text(w), _screen(w)
        assert commits() == "1"
        _hang_up(w, END_DEADLINE_S)


@dead_mount
@needs("git")
def test_a_mount_inside_a_dead_one_does_not_hold_the_review(tmp_path, monkeypatch):
    """A second folder is mounted inside the one that dies: even a look at its name sleeps in the first."""
    flag = _editor_over_dead_mount(tmp_path, monkeypatch, life=LONG_LIFE_S, also=("mnt/d1",))
    _git_project_over(tmp_path, False)
    env = _assistant_in_the_project(tmp_path, "python3 job.py", "none")
    with _session(tmp_path, "local.txt", env=env) as w:
        _ask_the_assistant(w)
        assert wait_until(w, lambda: _running(w, "job.py"), ASSISTANT_DEADLINE_S, what="the command"), _screen(w)
        flag.touch()
        (tmp_path / "go").write_text("")
        assert _question_waits(w, tmp_path), _screen(w) + _trace(tmp_path)[-3000:]
        w.goes_to_questions = False
        w.key(ESC, delay=1.0)
        w.key(ALT_WINDOW % 1, delay=1.0)
        w.key("TWO")
        assert wait_screen(w, "TWO", END_DEADLINE_S), _screen(w) + _trace(tmp_path)[-3000:]
        _hang_up(w, END_DEADLINE_S)


@dead_mount
def test_start_where_the_project_is_on_a_dead_mount(tmp_path, monkeypatch):
    """The folder's own xwperc names a project of the mount: it is not opened, and the file named is."""
    flag = _editor_over_dead_mount(tmp_path, monkeypatch)
    (tmp_path / "xwperc").write_text("[Programming]\nProject : %s\n" % (tmp_path / "mnt" / "demo.prj"))
    flag.touch()
    with _session(tmp_path, "local.txt") as w:
        _refusal_read_and_closed(w)
        _type_into(w, "ONE")
        _leave(w)


FM_DIR_FIELD, FM_FILE_LIST, FM_DIR_TREE = "\x1bd", "\x1bf", "\x1bt"
UP, DOWN, REMOVE = "\x1b[A", "\x1b[B", "\x1br"
# the pick after the folder died: where the File Manager stands, the keys to the entry, the key that
# acts on it, what the folder showed
PICKS = {
    "file": ("", (FM_FILE_LIST,), "\r", "a.txt"),
    "remove": ("", (FM_FILE_LIST,), REMOVE, "a.txt"),
    "subfolder": ("", (FM_DIR_TREE, DOWN), "\r", "d1"),
    "parent": ("d1", (FM_DIR_TREE, UP), "\r", "x"),
}


def _listed_by_the_file_manager(w, folder, shown):
    w.key(F3, delay=1.5)
    w.key(FM_DIR_FIELD, delay=0.5)
    w.key("\x1b[F" + "\x7f" * 200 + str(folder), delay=0.5)
    w.key("\r")
    assert wait_screen(w, shown, END_DEADLINE_S), _screen(w)


@dead_mount
@pytest.mark.parametrize("pick", sorted(PICKS))
def test_pick_in_the_file_manager_after_its_folder_died(tmp_path, monkeypatch, pick):
    """The list was on the screen, then the folder died: one sentence, then the File Manager closes with Esc."""
    below, keys, act, shown = PICKS[pick]
    flag = _editor_over_dead_mount(tmp_path, monkeypatch)
    with _session(tmp_path, "local.txt") as w:
        _type_into(w, "ONE")
        _listed_by_the_file_manager(w, tmp_path / "mnt" / below, shown)
        for key in keys:
            w.key(key, delay=0.7)
        flag.touch()
        w.key(act)
        _refusal_read_and_closed(w)
        w.key(ESC, delay=0.5)                      # one box only: this one closes the File Manager
        assert wait_until(w, lambda: "File-Manager" not in _screen(w) and SILENT not in _screen(w),
                          END_DEADLINE_S, what="the File Manager to close"), _screen(w)
        w.key("TWO", delay=0.5)
        assert "ONETWO" in _screen(w), _screen(w)
        _leave(w)
