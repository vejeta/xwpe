"""Where the editor makes its temporary folder, and what it says about it.

At every start the editor makes a folder of its own for the files of the run
(the debugger's pipes, a print copy, the rooms of the assistant).  It goes
below $TMPDIR, and the editor says where in its trace ("run folder <path>"),
which is how a row finds the folder of its own editor without looking through
a shared /tmp.  A $TMPDIR that cannot hold the folder (missing, relative,
writable by others without the sticky bit) never stops the editor from
starting: the folder is made in /tmp and the trace says why.
"""
import contextlib
import os
import shutil
import signal
import stat

import pytest

import gui_owner
import host_tools
import wpe_driver
from build_config import requires
from host_tools import needs
from wpe_driver import WpeSession, expect_until, wait_settled, wait_until

TRACE_NAME = "ui.trace"
# How long the editor is given to make its folder and say so (before the
# wait scale).
FOLDER_DEADLINE_S = 10
RUN_FOLDER_MODE = 0o700
SEED = "x\n"
PAINTED = "t.c"
QUIT = "\033x"
QUIT_DEADLINE_S = 10
WORLD_WRITABLE = 0o777
READ_ONLY = 0o500
REFUSED_LINE = "run folder: TMPDIR refused"
# What the bottom row says when TMPDIR could not hold the folder (the front of a long line is cut).
STATUS_USING = "Using /tmp"
STATUS_ADVICE = "set TMPDIR to a folder you can write"
FAILURE_NAMES = "cannot make its temporary folder in /tmp: Read-only file system"
FAILURE_ADVICE = "set TMPDIR to a folder you can write"
UNSHARE_TIMEOUT_S = 30
# How long an editor is given to end after a signal, and how long a save
# that cannot finish is watched to show that it waits (before the scale).
SIGNAL_END_DEADLINE_S = 10
HUNG_SAVE_WATCH_S = 1.5


def trace_text(path):
    """What the editor has written to its trace so far."""
    try:
        with open(path, errors="replace") as fh:
            return fh.read()
    except OSError:
        return ""


def wait_for_run_folder(w):
    """The folder the editor says it made, waited for."""
    expect_until(w, w.run_folder, FOLDER_DEADLINE_S, "the editor's run folder")
    return w.run_folder()


@contextlib.contextmanager
def editor(tmp_path, env_extra=None):
    """An editor with a trace of its own; yields (session, trace path)."""
    trace = str(tmp_path / TRACE_NAME)
    extra = {"XWPE_UI_TRACE": trace}
    extra.update(env_extra or {})
    with WpeSession(str(tmp_path), SEED, filename="t.c", env_extra=extra) as w:
        yield w, trace


def remove_by_exact_path(path):
    """Remove the folder a row's editor made in a shared place, by its exact
    path, when the row failed before the editor could remove it."""
    if path and os.path.isdir(path):
        shutil.rmtree(path, ignore_errors=True)


def quit_editor(w):
    """End the editor by its own quit key and wait for it."""
    w.key(QUIT)
    w.ended_within(QUIT_DEADLINE_S, "the editor to quit")


# @scenario SC-run-folder-00
def test_the_editor_says_where_its_run_folder_is(tmp_path):
    with editor(tmp_path) as (w, trace):
        folder = wait_for_run_folder(w)
        assert folder, "the editor said no run folder:\n" + trace_text(trace)
        assert os.path.isdir(folder)
        assert stat.S_IMODE(os.stat(folder).st_mode) == RUN_FOLDER_MODE
        assert ("run folder %s" % folder) in trace_text(trace).splitlines()
        assert os.path.realpath(os.path.dirname(folder)) \
            == os.path.realpath(w.owned.env["TMPDIR"]), (
            "the folder is not below the editor's TMPDIR: " + folder)


# @scenario SC-run-folder-02
def test_the_run_folder_is_made_under_TMPDIR(tmp_path, tmp_path_factory):
    tm = tmp_path_factory.mktemp("tm")
    with editor(tmp_path, {"TMPDIR": str(tm)}) as (w, trace):
        folder = wait_for_run_folder(w)
        assert folder, "the editor said no run folder:\n" + trace_text(trace)
        assert os.path.realpath(os.path.dirname(folder)) == os.path.realpath(str(tm))
        assert [p.name for p in tm.iterdir() if p.name.startswith("xwpe_")]


def fall_back_and_start(tmp_path, bad_tmpdir):
    """Start with a TMPDIR the editor cannot use and check what the user
    gets: the editor paints, the folder is in /tmp (not under the bad value),
    the trace says the TMPDIR was refused, and a quit removes the folder."""
    folder = None
    try:
        with editor(tmp_path, {"TMPDIR": bad_tmpdir}) as (w, trace):
            folder = wait_for_run_folder(w)
            assert folder, "the editor said no run folder:\n" + trace_text(trace)
            assert os.path.dirname(folder) == "/tmp"
            assert not folder.startswith(bad_tmpdir)
            assert REFUSED_LINE in trace_text(trace)
            assert PAINTED in "\n".join(w.display()), "the editor did not paint"
            # The user is told, on the bottom row: where the folder is instead and what to do.
            said = wait_until(w, lambda: STATUS_ADVICE in "\n".join(w.display(drain=0)), 10,
                              what="the status row to say TMPDIR was not used")
            assert said, "TMPDIR was set aside in silence:\n" + "\n".join(w.display(drain=0))
            assert STATUS_USING in "\n".join(w.display(drain=0))
            quit_editor(w)
        assert not os.path.exists(folder), "the quit left " + folder
    finally:
        remove_by_exact_path(folder)


# @scenario SC-run-folder-03
def test_an_unusable_TMPDIR_falls_back_and_the_editor_starts(tmp_path):
    fall_back_and_start(tmp_path, str(tmp_path / "no-such-folder"))


# @scenario SC-run-folder-03
def test_a_relative_TMPDIR_falls_back_and_the_editor_starts(tmp_path):
    fall_back_and_start(tmp_path, "relative/tmp")


# @scenario SC-run-folder-03
def test_a_TMPDIR_others_can_write_without_the_sticky_bit_falls_back(
        tmp_path, tmp_path_factory):
    shared = tmp_path_factory.mktemp("shared")
    os.chmod(str(shared), WORLD_WRITABLE)
    fall_back_and_start(tmp_path, str(shared))
    assert not list(shared.iterdir()), "the editor made something in it"


# @scenario SC-run-folder-03
@pytest.mark.skipif(os.geteuid() == 0, reason="root can write a folder with no write bit")
def test_a_TMPDIR_the_user_cannot_write_falls_back_and_the_editor_starts(
        tmp_path, tmp_path_factory):
    locked = tmp_path_factory.mktemp("locked")
    os.chmod(str(locked), READ_ONLY)
    try:
        fall_back_and_start(tmp_path, str(locked))
    finally:
        os.chmod(str(locked), RUN_FOLDER_MODE)


# @scenario SC-run-folder-04
def test_a_quit_removes_the_run_folder(tmp_path):
    with editor(tmp_path) as (w, trace):
        folder = wait_for_run_folder(w)
        assert folder, "the editor said no run folder:\n" + trace_text(trace)
        quit_editor(w)
    assert not os.path.exists(folder), "the quit left " + folder


def wait_for_end(w, seconds):
    """The exit code, or None when the editor still runs after @seconds.
    The screen is read meanwhile, so the editor's last output never fills
    the pty and holds it up."""
    wait_settled(w, lambda: w.proc.poll() is not None, seconds, what="the editor to end")
    return w.proc.poll()


def end_by_signal_and_expect_no_folder(tmp_path, sig):
    """Send @sig to the editor, wait for it to end by it, and check that the
    folder it made is gone (the exact path it said in its own trace)."""
    folder = None
    try:
        with editor(tmp_path) as (w, trace):
            folder = wait_for_run_folder(w)
            assert folder and os.path.isdir(folder), "no run folder to begin with"
            os.kill(w.proc.pid, sig)
            code = wait_for_end(w, SIGNAL_END_DEADLINE_S)
            assert code == -sig, "the editor should end killed by the signal, got %r" % code
        assert not os.path.exists(folder), "the signal's end left " + folder
    finally:
        remove_by_exact_path(folder)


# @scenario SC-run-folder-01
def test_a_sigterm_end_removes_the_run_folder(tmp_path):
    end_by_signal_and_expect_no_folder(tmp_path, signal.SIGTERM)


# @scenario SC-run-folder-01
def test_a_sighup_end_removes_the_run_folder(tmp_path):
    end_by_signal_and_expect_no_folder(tmp_path, signal.SIGHUP)


# @scenario SC-run-folder-09
def test_a_second_signal_removes_an_empty_folder(tmp_path):
    """The emergency save hangs (a test seam stops it as a dead disk would);
    the first SIGTERM starts it, the second ends the editor at once, from the
    signal handler, which can only take away an empty folder."""
    folder = None
    try:
        extra = {"XWPE_TEST_FAULT": "emergency-save-hangs:1"}
        with editor(tmp_path, extra) as (w, trace):
            folder = wait_for_run_folder(w)
            w.key("typed", delay=0.6)
            os.kill(w.proc.pid, signal.SIGTERM)
            assert wait_for_end(w, HUNG_SAVE_WATCH_S) is None, "the save should be waiting"
            assert os.path.isdir(folder), "the folder went before the end finished"
            os.kill(w.proc.pid, signal.SIGTERM)
            code = wait_for_end(w, SIGNAL_END_DEADLINE_S)
            assert code == -signal.SIGTERM, code
        assert not os.path.exists(folder), "the second signal's end left " + folder
    finally:
        remove_by_exact_path(folder)


def end_a_hung_save_with_files_in_the_folder(tmp_path, w):
    """Put copies of his files in the run folder of @w, one in a folder made
    read-only, and end @w by a second signal while its save hangs.  Return the
    run folder."""
    folder = wait_for_run_folder(w)
    inner = os.path.join(folder, "copies")
    os.mkdir(inner)
    with open(os.path.join(inner, "his.c"), "w") as fh:
        fh.write(SEED)
    os.chmod(inner, READ_ONLY)
    w.key("typed", delay=0.6)
    os.kill(w.proc.pid, signal.SIGTERM)
    assert wait_for_end(w, HUNG_SAVE_WATCH_S) is None, "the save should be waiting"
    assert len(records_of(tmp_path)) == 1, records_of(tmp_path)
    os.kill(w.proc.pid, signal.SIGTERM)
    code = wait_for_end(w, SIGNAL_END_DEADLINE_S)
    assert code == -signal.SIGTERM, code
    return folder


HANGING_SAVE = {"XWPE_TEST_FAULT": "emergency-save-hangs:1"}


# @scenario SC-run-folder-09
@requires("async-fork")
def test_a_second_signal_removes_a_folder_with_files_and_its_record(tmp_path):
    """The same end with copies of his files in the folder: they go with the
    editor, and so does the record that would have the next start look for
    them.  A child does it, and a handler may only make one where the C library
    has _Fork; the row below is what every system gives."""
    folder = None
    try:
        with editor(tmp_path, HANGING_SAVE) as (w, trace):
            folder = end_a_hung_save_with_files_in_the_folder(tmp_path, w)
        assert not os.path.exists(folder), "the second signal's end left " + folder
        assert records_of(tmp_path) == [], "the record of a folder that is gone stayed"
    finally:
        remove_by_exact_path(folder)


# @scenario SC-run-folder-09
def test_after_a_second_signal_no_file_outlives_the_next_start(tmp_path):
    """Where the end itself could not take the copies away, the next editor
    does, and the record goes too."""
    folder = None
    try:
        with editor(tmp_path, HANGING_SAVE) as (w, trace):
            folder = end_a_hung_save_with_files_in_the_folder(tmp_path, w)
        start_next_editor(tmp_path, lambda: not os.path.exists(folder),
                          "the next editor to remove what the second signal left")
        assert records_of(tmp_path) == [], "a record stayed: %r" % records_of(tmp_path)
    finally:
        remove_by_exact_path(folder)


# @scenario SC-run-folder-10
def test_a_crash_leaves_no_empty_folder(tmp_path):
    folder = None
    try:
        extra = {"XDG_STATE_HOME": str(tmp_path / "state")}
        trace = str(tmp_path / TRACE_NAME)
        extra["XWPE_UI_TRACE"] = trace
        with WpeSession(str(tmp_path), SEED, filename="t.c", env_extra=extra,
                        expect_crash=signal.SIGSEGV) as w:
            folder = wait_for_run_folder(w)
            os.kill(w.proc.pid, signal.SIGSEGV)
            code = wait_for_end(w, SIGNAL_END_DEADLINE_S)
            assert code == -signal.SIGSEGV, code
        assert not os.path.exists(folder), "the crash left " + folder
    finally:
        remove_by_exact_path(folder)


STATE_RUN = os.path.join(".local", "state", "xwpe", "run")
SWEEP_DEADLINE_S = 20


def records_of(tmp_path):
    """The records of run folders the editors of this row's home left, by name."""
    try:
        return sorted(os.listdir(str(tmp_path / STATE_RUN)))
    except OSError:
        return []


def kill_editor(w):
    """End the editor by SIGKILL, so that nothing of its own end runs."""
    w.kill_editor()
    wait_for_end(w, SIGNAL_END_DEADLINE_S)


def killed_editors_folder(tmp_path, planted=None):
    """Start an editor, wait for its folder, SIGKILL it, and return the folder.
    The folder and its record are asserted to stand: a row that goes on from here
    is not helped by anything that removed them first."""
    trace = str(tmp_path / TRACE_NAME)
    extra = {"XWPE_UI_TRACE": trace}
    with WpeSession(str(tmp_path), SEED, filename="t.c", env_extra=extra,
                    expect_crash=signal.SIGKILL) as w:
        folder = wait_for_run_folder(w)
        assert folder and os.path.isdir(folder), "no run folder to begin with"
        if planted:
            with open(os.path.join(folder, planted), "w") as fh:
                fh.write("left by a command\n")
        assert records_of(tmp_path), "the editor kept no record of its folder"
        kill_editor(w)
    assert os.path.isdir(folder) or os.path.islink(folder), "the kill left no folder to sweep"
    return folder


def start_next_editor(tmp_path, until, what):
    """Start an editor in the same home and wait until @until() is true."""
    extra = {"XWPE_UI_TRACE": str(tmp_path / ("next-" + TRACE_NAME))}
    with WpeSession(str(tmp_path), SEED, filename="t.c", env_extra=extra) as w:
        assert wait_until(w, until, SWEEP_DEADLINE_S, what=what), "timed out waiting for " + what
        assert PAINTED in "\n".join(w.display()), "the next editor did not paint"
        quit_editor(w)


# @scenario SC-run-folder-05
def test_a_killed_editor_is_cleaned_at_the_next_start(tmp_path):
    folder = killed_editors_folder(tmp_path, planted="we_sys")
    try:
        start_next_editor(tmp_path, lambda: not os.path.exists(folder),
                          "the next editor to remove the killed one's folder")
        assert not records_of(tmp_path), "the record of the killed editor stands: %r" % records_of(tmp_path)
    finally:
        remove_by_exact_path(folder)


# @scenario SC-run-folder-06
def test_a_running_editor_is_left_alone(tmp_path):
    extra = {"XWPE_UI_TRACE": str(tmp_path / TRACE_NAME)}
    with WpeSession(str(tmp_path), SEED, filename="t.c", env_extra=extra) as first:
        folder = wait_for_run_folder(first)
        before = records_of(tmp_path)
        assert folder and len(before) == 1, "the first editor kept %r" % before
        start_next_editor(tmp_path, lambda: len(records_of(tmp_path)) == 2,
                          "the second editor to make its own record")
        assert os.path.isdir(folder), "the second editor removed the running one's folder"
        assert set(before) <= set(records_of(tmp_path)), "the running editor's record went"
        quit_editor(first)
    assert not os.path.exists(folder)


# @scenario SC-run-folder-07
def test_a_folder_swapped_for_a_link_is_not_followed(tmp_path):
    victim = tmp_path / "victim"
    victim.mkdir()
    (victim / "precious").write_text("keep\n")
    folder = killed_editors_folder(tmp_path)
    dead = set(records_of(tmp_path))
    try:
        os.rmdir(folder)
        os.symlink(str(victim), folder)
        start_next_editor(tmp_path, lambda: not (dead & set(records_of(tmp_path))),
                          "the next editor to drop the record")
        assert (victim / "precious").read_text() == "keep\n", "the sweep followed the link"
        assert os.path.islink(folder), "the sweep removed the link it was not asked to"
    finally:
        if os.path.islink(folder):
            os.unlink(folder)


# @scenario SC-run-folder-00
def test_a_trace_shared_with_other_editors_does_not_name_another_editors_folder(
        tmp_path, tmp_path_factory, monkeypatch):
    """A CI shard gives every editor of the run one trace file.  The folder a
    session reports is its own editor's, not the last one any editor in that
    file said (the editor of the row beside it)."""
    shared = str(tmp_path_factory.mktemp("shared") / TRACE_NAME)
    monkeypatch.setenv("XWPE_UI_TRACE", shared)
    first_dir = tmp_path_factory.mktemp("first")
    second_dir = tmp_path_factory.mktemp("second")
    with WpeSession(str(first_dir), SEED, filename="t.c") as first:
        expect_until(first, first.run_folder, FOLDER_DEADLINE_S, "the first editor's run folder")
        with WpeSession(str(second_dir), SEED, filename="t.c") as second:
            expect_until(second, second.run_folder, FOLDER_DEADLINE_S, "the second editor's run folder")
            assert os.path.realpath(os.path.dirname(first.run_folder())) \
                == os.path.realpath(first.owned.env["TMPDIR"]), first.run_folder()
            assert os.path.realpath(os.path.dirname(second.run_folder())) \
                == os.path.realpath(second.owned.env["TMPDIR"]), second.run_folder()


# @scenario SC-run-folder-03
@needs("fact:bind-mount", "unshare", "mount")
def test_a_start_that_can_make_no_folder_says_the_folder_and_the_way_out(tmp_path):
    """/tmp is a folder the editor cannot write (made so in a mount of its own),
    and TMPDIR names no other: the editor ends and the user reads the folder that
    refused, the system's reason and what to do, where there was a bare
    "Xwpe: : Read-only file system"."""
    closed = tmp_path / "closed"
    closed.mkdir()
    steps = [host_tools.bind_step(closed, "/tmp"),
             [host_tools.mount_program(), "-o", "remount,bind,ro", "/tmp"]]
    starter = host_tools.own_mounts_editor(tmp_path, "/bin/sh", steps)
    done = gui_owner.run_tool([starter, "-c", 'exec "$0" t.c 2>&1', wpe_driver.WPE_BIN],
                              UNSHARE_TIMEOUT_S, input=b"", cwd=str(tmp_path),
                              extra_env={"TERM": "xterm", "XWPE_LIB": wpe_driver.XWPE_LIB_DIR,
                                         "TMPDIR": "/tmp"})
    text = done.stdout.decode("utf-8", "replace")
    assert FAILURE_NAMES in text, text[-400:]
    assert FAILURE_ADVICE in text, text[-400:]
    assert "Xwpe: :" not in text, text[-400:]
