"""AI assistant -- what `r` puts back for a tracked file of a git checkpoint.

`ws_git_restored_text` is the one place that chooses the text `r` writes for a tracked file:
git's stored bytes when a filter is named for the file (no program is run), git's bytes through
the line-end conversion otherwise, a link as a link and no text.  The restore asks that one
function, so whatever else asks what `r` would put back (the write that must know whether the
text it replaces is held) gets the same bytes.

Each row makes the mock agent change a tracked file, presses `r` and reads the bytes on disk.
They are guard rows: they hold the bytes `r` wrote before the choice had one owner and must
still be written.

Run: WPE_BIN=$PWD/wpe pytest tests/test_ai_ckrec_restore_text.py (as wpe).
"""
import os
import subprocess

from host_tools import needs
from build_config import requires
from test_ai_changeset import _auto_run, _revert_all, _trace_text, _commit_all

pytestmark = [
    requires("enable-ai"),
    needs("git"),
]

FILTER_DISK = "hello\n"       # the work tree
FILTER_BLOB = "HELLO\n"       # clean = uppercase, so the blob holds this
NEW_TEXT = "TEXT THE ASSISTANT WROTE\n"


def _write(path, text):
    return "TOOL write_file %s\n%s@@END@@TURN@@DONE changed it" % (path, text)


def _git(tmp_path, *words):
    return subprocess.run(["git", "-c", "user.name=t", "-c", "user.email=t@t",
                           "-c", "commit.gpgsign=false", *words], cwd=tmp_path, check=True,
                          stdout=subprocess.PIPE, stderr=subprocess.PIPE).stdout


# @scenario SC-ai-checkpoint-restore-text-01
def test_a_plain_tracked_file_comes_back_as_it_was(tmp_path):
    """No attribute names a filter or a conversion: `r` writes the committed bytes."""
    def prepare(t):
        (tmp_path / "p.txt").write_text("one\ntwo\n")
        _commit_all(tmp_path, "plain")
    with _auto_run(tmp_path, "git", _write(tmp_path / "p.txt", NEW_TEXT), prepare=prepare) as (s, t, trace):
        assert (tmp_path / "p.txt").read_text() == NEW_TEXT, _trace_text(trace)
        _revert_all(s, trace)
        assert (tmp_path / "p.txt").read_bytes() == b"one\ntwo\n", _trace_text(trace)


# @scenario SC-ai-checkpoint-restore-text-02
def test_a_filtered_file_comes_back_as_git_stores_it(tmp_path):
    """A filter is named for the file: no program runs, git's stored bytes are written."""
    def prepare(t):
        _git(tmp_path, "config", "filter.up.clean", "tr a-z A-Z")
        _git(tmp_path, "config", "filter.up.smudge", "tr A-Z a-z")
        (tmp_path / ".gitattributes").write_text("*.dat filter=up\n")
        (tmp_path / "f.dat").write_text(FILTER_DISK)
        _git(tmp_path, "add", ".gitattributes", "f.dat")
        _git(tmp_path, "commit", "-qm", "filtered")
    with _auto_run(tmp_path, "git", _write(tmp_path / "f.dat", NEW_TEXT), prepare=prepare) as (s, t, trace):
        assert (tmp_path / "f.dat").read_text() == NEW_TEXT, _trace_text(trace)
        _revert_all(s, trace)
        assert (tmp_path / "f.dat").read_text() == FILTER_BLOB, _trace_text(trace)


# @scenario SC-ai-checkpoint-restore-text-03
def test_a_converted_file_comes_back_through_the_line_end_conversion(tmp_path):
    """core.autocrlf=input stores LF; no filter is named, so `r` writes the converted bytes."""
    def prepare(t):
        _git(tmp_path, "config", "core.autocrlf", "input")
        (tmp_path / "w.txt").write_bytes(b"one\r\ntwo\r\n")
        _git(tmp_path, "add", "w.txt")
        _git(tmp_path, "commit", "-qm", "crlf")
    with _auto_run(tmp_path, "git", _write(tmp_path / "w.txt", NEW_TEXT), prepare=prepare) as (s, t, trace):
        assert (tmp_path / "w.txt").read_text() == NEW_TEXT, _trace_text(trace)
        _revert_all(s, trace)
        assert (tmp_path / "w.txt").read_bytes() == b"one\ntwo\n", _trace_text(trace)


# @scenario SC-ai-checkpoint-restore-text-04
def test_a_link_comes_back_as_a_link(tmp_path):
    """git holds a link: `r` puts the link back by its target, never text."""
    def prepare(t):
        (tmp_path / "target.txt").write_text("target\n")
        os.symlink("target.txt", tmp_path / "lnk")
        _commit_all(tmp_path, "link")
    reply = "TOOL run_command rm -f lnk && echo X > lnk@@TURN@@DONE changed it"
    with _auto_run(tmp_path, "git", reply, prepare=prepare) as (s, t, trace):
        assert not (tmp_path / "lnk").is_symlink(), _trace_text(trace)
        _revert_all(s, trace)
        assert (tmp_path / "lnk").is_symlink(), _trace_text(trace)
        assert os.readlink(tmp_path / "lnk") == "target.txt", _trace_text(trace)
