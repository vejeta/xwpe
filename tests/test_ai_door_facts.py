"""AI assistant -- the door says where the text a write replaces is held.

Before the assistant's first write to a file the door (wpe_ai_checkpoint_before_write) asks the
checkpoint's record where the text the write is about to replace is held: in the checkpoint
(`r` puts it back), in the run's own last write, or nowhere.  The answer is read from the bytes
and never from a clock.  A git checkpoint holds no image the editor can compare, so the door asks
git once per file for the very bytes `r` would write back (the one owner of that choice), in a
wait the user can stop with Esc.

The door writes one trace line for every answer:

    checkpoint door <path> cover=<n> old=<n> from=<n> stopped=<n> writer=<n>

where old is the WpeCkOld number and from says who holds the checkpoint's text (0 an image the
editor kept, 1 the tool, git).  These rows read that line, the disk and, for a file `r` puts back,
the bytes `r` writes.  They do not look at what the write does with the answer.

Run: WPE_BIN=$PWD/wpe pytest tests/test_ai_door_facts.py (as wpe).
"""
import os
import re
import subprocess

import gui_owner
import host_git
from host_tools import needs
from build_config import requires
from git_questions import unanswered
from test_ai_changeset import _auto_run, _revert_all, _trace_text, _commit_all, ORIG
from git_standin import GitStandin
from test_ai_capture_wait import _env, _launch, _wait_words, ESC, GONE_S, LATE_REPLY_MS
from test_ai_contain_git_escapes import _repo, _git
from wpe_driver import WpeSession, wait_until

pytestmark = [
    requires("enable-ai"),
    needs("git"),
]

# WpeCkOld, as the door's trace line numbers it.
OLD_NOTHING, OLD_HELD, OLD_OWN, OLD_EDITED, OLD_MADE, OLD_NO_COPY, OLD_NOT_CHECKED, OLD_ASK_TOOL = range(8)
FROM_IMAGE, FROM_TOOL = 0, 1
NEW_TEXT = "TEXT THE ASSISTANT WROTE\n"
TOO_LARGE_BYTES = 4000001        # one more than a before image holds
DOOR_LINE = r"checkpoint door \S*/%s cover=(\d+) old=(\d+) from=(\d+) stopped=(\d+) writer=(\d+)"
LINK_WORDS = "the checkpoint holds a link under this name"
SUBMODULE_WORDS = "the file is inside a submodule"
DOOR_WAIT_WORDS = "checking p.txt against the checkpoint"


def _write(path, text=NEW_TEXT):
    return "TOOL write_file %s\n%s@@END" % (path, text)


def _turns(*steps):
    """The mock model's replies, one turn each, and a last one that ends the run."""
    return "@@TURN@@".join(list(steps) + ["DONE changed it"])


def _command(text):
    return "TOOL run_command %s" % text


def _doors(trace, name):
    """The door's answers for the file called @name, in order: (cover, old, from, stopped, writer)."""
    text = _trace_text(trace)
    return [tuple(int(n) for n in m) for m in re.findall(DOOR_LINE % re.escape(name), text)]


def _first_door(trace, name):
    found = _doors(trace, name)
    assert found, "the door wrote no answer for %s:\n%s" % (name, _trace_text(trace)[-1200:])
    return found[0]


def _asks_git(trace, name):
    return len(re.findall(r"checkpoint door \S*/%s asks git" % re.escape(name), _trace_text(trace)))


def _git_in(ws, *args):
    return host_git.run([*host_git.IDENTITY, "-c", "commit.gpgsign=false",
                         "-c", "protocol.file.allow=always", *args], cwd=ws, check=True,
                        stdout=subprocess.PIPE, stderr=subprocess.PIPE).stdout


# @scenario SC-ai-door-facts-01
def test_an_unedited_tracked_file_of_a_git_checkpoint_is_held_by_the_tool_and_r_gives_the_same_bytes(tmp_path):
    """git holds p.txt and nobody changed it: the door says HELD, from the tool; `r` writes the very bytes
    the door compared, so the answer means "`r` puts this text back".

    Red on 1a04d3bb: the door writes no `old=` and asks git nothing (the line has no answer at all)."""
    def prepare(t):
        (tmp_path / "p.txt").write_text("one\ntwo\n")
        _commit_all(tmp_path, "plain")
    with _auto_run(tmp_path, "git", _turns(_write("p.txt")), prepare=prepare) as (s, t, trace):
        assert _first_door(trace, "p.txt")[1:3] == (OLD_HELD, FROM_TOOL), _trace_text(trace)[-1200:]
        assert (tmp_path / "p.txt").read_text() == NEW_TEXT
        _revert_all(s, trace)
        assert (tmp_path / "p.txt").read_bytes() == b"one\ntwo\n", "r gave other bytes than the door compared"


# @scenario SC-ai-door-facts-02
def test_a_file_the_checkpoint_copied_as_an_image_is_held_from_the_image(tmp_path):
    """A plain folder: the checkpoint is copies.  The file is copied by the door at its first write, and the
    question is answered from that image: HELD, from the image, and git is not asked.

    Red on 1a04d3bb: no `old=` in the door's line."""
    def prepare(t):
        (tmp_path / "p.txt").write_text("one\ntwo\n")
    with _auto_run(tmp_path, "snapshot", _turns(_write("p.txt")), prepare=prepare) as (s, t, trace):
        assert _first_door(trace, "p.txt")[1:3] == (OLD_HELD, FROM_IMAGE), _trace_text(trace)[-1200:]
        assert _asks_git(trace, "p.txt") == 0
        _revert_all(s, trace)
        assert (tmp_path / "p.txt").read_bytes() == b"one\ntwo\n"


# @scenario SC-ai-door-facts-03
def test_a_file_changed_during_the_run_is_edited_not_held(tmp_path):
    """A command of the run rewrites p.txt, then the run writes it: git's text is not the file's text now, so
    the door says EDITED, and the text the write replaces is held by nobody.

    Red on 1a04d3bb: no `old=` in the door's line."""
    def prepare(t):
        (tmp_path / "p.txt").write_text("one\ntwo\n")
        _commit_all(tmp_path, "plain")
    steps = _turns(_command("printf 'CHANGED\\n' > p.txt && echo ok"), _write("p.txt"))
    with _auto_run(tmp_path, "git", steps, prepare=prepare) as (s, t, trace):
        assert _first_door(trace, "p.txt")[1:3] == (OLD_EDITED, FROM_TOOL), _trace_text(trace)[-1200:]


# @scenario SC-ai-door-facts-04
def test_a_file_git_stores_through_a_filter_is_compared_with_the_stored_bytes_r_writes(tmp_path):
    """filter=up uppercases on the way in and lowercases on the way out.  The file as the user keeps it is
    lower case, git stores upper case, and `r` writes git's stored bytes (no filter program runs): the file
    is not the text `r` gives, so the door says EDITED.  A file that is the stored bytes is HELD.

    Red on 1a04d3bb: no `old=` in the door's line.  Red when the door asks for git's text through its
    conversions (the first form is smudged to lower case and the second would no longer equal the disk)."""
    def prepare(t):
        _git_in(tmp_path, "config", "filter.up.clean", "tr a-z A-Z")
        _git_in(tmp_path, "config", "filter.up.smudge", "tr A-Z a-z")
        (tmp_path / ".gitattributes").write_text("*.dat filter=up\n")
        (tmp_path / "lower.dat").write_text("hello\n")
        (tmp_path / "upper.dat").write_text("HELLO\n")
        _commit_all(tmp_path, "filtered")
    steps = _turns(_write("lower.dat"), _write("upper.dat"))
    with _auto_run(tmp_path, "git", steps, prepare=prepare) as (s, t, trace):
        assert _first_door(trace, "lower.dat")[1:3] == (OLD_EDITED, FROM_TOOL), _trace_text(trace)[-1500:]
        assert _first_door(trace, "upper.dat")[1:3] == (OLD_HELD, FROM_TOOL), _trace_text(trace)[-1500:]
        _revert_all(s, trace)
        assert (tmp_path / "upper.dat").read_bytes() == b"HELLO\n", "r gave other bytes than the door compared"
        assert (tmp_path / "lower.dat").read_bytes() == b"HELLO\n", "r writes git's stored bytes, no filter runs"


# @scenario SC-ai-door-facts-05
def test_a_file_whose_line_ends_git_converts_and_back_is_held(tmp_path):
    """`text eol=crlf`: git stores LF and `r` writes CRLF, the form the file has on disk.  The conversion
    round-trips, the door compares the converted bytes, and the file is HELD.

    Red on 1a04d3bb: no `old=` in the door's line."""
    def prepare(t):
        (tmp_path / ".gitattributes").write_text("*.txt text eol=crlf\n")
        (tmp_path / "w.txt").write_bytes(b"one\r\ntwo\r\n")
        _commit_all(tmp_path, "crlf")
    with _auto_run(tmp_path, "git", _turns(_write("w.txt")), prepare=prepare) as (s, t, trace):
        assert _first_door(trace, "w.txt")[1:3] == (OLD_HELD, FROM_TOOL), _trace_text(trace)[-1200:]
        _revert_all(s, trace)
        assert (tmp_path / "w.txt").read_bytes() == b"one\r\ntwo\r\n", "r gave other bytes than the door compared"


# @scenario SC-ai-door-facts-06
def test_a_file_kept_with_crlf_that_git_stores_as_lf_is_not_what_r_gives(tmp_path):
    """core.autocrlf=input: the file keeps CRLF on disk, git stores LF and `r` writes LF.  Nobody edited the
    file during the run, but `r` would not give back its bytes: the door says EDITED, which keeps a copy.
    The conversion does not round-trip, so the safe side wins.

    Red on 1a04d3bb: no `old=` in the door's line."""
    def prepare(t):
        _git_in(tmp_path, "config", "core.autocrlf", "input")
        (tmp_path / "w.txt").write_bytes(b"one\r\ntwo\r\n")
        _commit_all(tmp_path, "crlf")
    with _auto_run(tmp_path, "git", _turns(_write("w.txt")), prepare=prepare) as (s, t, trace):
        assert _first_door(trace, "w.txt")[1:3] == (OLD_EDITED, FROM_TOOL), _trace_text(trace)[-1200:]
        _revert_all(s, trace)
        assert (tmp_path / "w.txt").read_bytes() == b"one\ntwo\n", "r writes the converted bytes"


# @scenario SC-ai-door-facts-07
def test_a_name_that_was_a_link_in_git_and_is_a_file_now_is_not_compared(tmp_path):
    """git holds `lnk` as a link, a command of the run replaced it with a file, then the run writes it.  `r`
    puts a link back, there is no text to compare: NOT_CHECKED, with its reason in the trace.

    Red on 1a04d3bb: no `old=` in the door's line."""
    def prepare(t):
        (tmp_path / "target.txt").write_text("target\n")
        os.symlink("target.txt", tmp_path / "lnk")
        _commit_all(tmp_path, "link")
    steps = _turns(_command("rm -f lnk && printf 'X\\n' > lnk && echo ok"), _write("lnk"))
    with _auto_run(tmp_path, "git", steps, prepare=prepare) as (s, t, trace):
        assert _first_door(trace, "lnk")[1] == OLD_NOT_CHECKED, _trace_text(trace)[-1200:]
        assert "checkpoint door %s/lnk reason: %s" % (tmp_path, LINK_WORDS) in _trace_text(trace)


# @scenario SC-ai-door-facts-08
def test_a_file_the_run_made_is_not_there_when_the_run_began(tmp_path):
    """A command of the run makes n.txt and the run then writes it: git's commit has no such file, the answer
    is MADE (not NOT_CHECKED, git answered).

    Red on 1a04d3bb: no `old=` in the door's line."""
    steps = _turns(_command("printf 'made\\n' > n.txt && echo ok"), _write("n.txt"))
    with _auto_run(tmp_path, "git", steps) as (s, t, trace):
        assert _first_door(trace, "n.txt")[1:3] == (OLD_MADE, FROM_TOOL), _trace_text(trace)[-1200:]


# @scenario SC-ai-door-facts-09
def test_a_file_over_the_image_limit_is_not_sent_to_git(tmp_path):
    """git tracks big.bin and it is one byte over what a before image holds.  `r` cannot put it back and git
    would only be slow: the answer is NO_COPY and git is not asked.

    Red on 1a04d3bb: no `old=` in the door's line.  Red when the size rule is taken out (git is asked)."""
    def prepare(t):
        (tmp_path / "big.bin").write_bytes(b"y" * TOO_LARGE_BYTES)
        _commit_all(tmp_path, "big")
    with _auto_run(tmp_path, "git", _turns(_write("big.bin")), prepare=prepare) as (s, t, trace):
        assert _first_door(trace, "big.bin")[1] == OLD_NO_COPY, _trace_text(trace)[-1200:]
        assert _asks_git(trace, "big.bin") == 0, "git was asked about a file r cannot restore"


# @scenario SC-ai-door-facts-10
def test_a_file_inside_a_submodule_is_not_compared_and_not_called_new(tmp_path):
    """sub/f.txt belongs to a submodule: it is not in the superproject's commit.  The answer is NOT_CHECKED
    with "inside a submodule", never MADE ("was not there").

    Red on 1a04d3bb: no `old=` in the door's line.  Red when git's "no such path" is not told apart
    from a path below a gitlink (the answer would be MADE)."""
    src = tmp_path.parent / (tmp_path.name + ".subsrc")

    def prepare(t):
        src.mkdir()
        _git_in(src, "init", "-q")
        (src / "f.txt").write_text("inner\n")
        _git_in(src, "add", "f.txt")
        _git_in(src, "commit", "-q", "-m", "inner")
        _git_in(tmp_path, "submodule", "add", "-q", str(src), "sub")
        _git_in(tmp_path, "commit", "-q", "-m", "sub")
    with _auto_run(tmp_path, "git", _turns(_write("sub/f.txt")), prepare=prepare) as (s, t, trace):
        assert _first_door(trace, "f.txt")[1] == OLD_NOT_CHECKED, _trace_text(trace)[-1500:]
        assert SUBMODULE_WORDS in _trace_text(trace)


# @scenario SC-ai-door-facts-11
def test_a_git_that_gives_no_text_is_not_checked_and_the_reason_is_git_s(tmp_path):
    """git-unanswered:show: the question for git's copy gets no answer.  The door says NOT_CHECKED with a
    reason, the safe side.

    Red on 1a04d3bb: no `old=` in the door's line.  Red when no answer is read as HELD."""
    def prepare(t):
        (tmp_path / "p.txt").write_text("one\ntwo\n")
        _commit_all(tmp_path, "plain")
    with _auto_run(tmp_path, "git", _turns(_write("p.txt")), prepare=prepare,
                   env_extra=unanswered("show")) as (s, t, trace):
        assert _first_door(trace, "p.txt")[1] == OLD_NOT_CHECKED, _trace_text(trace)[-1200:]
        assert re.search(r"checkpoint door \S*/p\.txt reason: \S", _trace_text(trace)), _trace_text(trace)[-1200:]


# @scenario SC-ai-door-facts-12
def test_git_is_asked_once_per_file_however_often_the_run_writes_it(tmp_path):
    """The run writes p.txt twice: the second write finds git's text in the record and starts no git of its own.

    Red on 1a04d3bb: the door's line has no `asks git` and no `old=`."""
    def prepare(t):
        (tmp_path / "p.txt").write_text("one\ntwo\n")
        _commit_all(tmp_path, "plain")
    steps = _turns(_write("p.txt", "FIRST\n"), _write("p.txt", "SECOND\n"))
    with _auto_run(tmp_path, "git", steps, prepare=prepare) as (s, t, trace):
        assert len(_doors(trace, "p.txt")) == 2, _trace_text(trace)[-1500:]
        assert _asks_git(trace, "p.txt") == 1, _trace_text(trace)[-1500:]


def _held_door_run(tmp_path, more=None):
    """A session whose run writes the tracked p.txt and whose door's question to git (git's `ls-tree`) the row holds.

    Returns (ws, env, trace, standin)."""
    ws = tmp_path / "ws"
    _repo(ws)
    (ws / "p.txt").write_text("one\ntwo\n")
    _git(ws, "add", "p.txt")
    _git(ws, "commit", "-q", "-m", "plain")
    standin = GitStandin(tmp_path)
    env, trace = _env(tmp_path, standin, "unused",
                      more={"XWPE_AI_MOCK_REPLY": _turns(_write("p.txt")),
                            **gui_owner.product_env("XWPE_AI_MOCK_DELAY_MS", LATE_REPLY_MS), **(more or {})})
    return ws, env, trace, standin


def _hold_the_door_question(s, trace, standin):
    """Let the run reach its write with git held on the link question the door asks first."""
    assert wait_until(s, lambda: "stream start backend=mock" in _trace_text(trace), 60,
                      what="the first request, after the checkpoint"), _trace_text(trace)[-400:]
    standin.hold_family(gui_owner.DOOR_CHECK_BOX, "ls-tree")   # armed at an event: the first request is out
    assert wait_until(s, lambda: "agent tool=write_file" in _trace_text(trace), 60, what="the write"), \
        _trace_text(trace)[-400:]


# @scenario SC-ai-door-facts-13
def test_esc_at_the_door_s_question_to_git_writes_nothing_and_stops_the_run(tmp_path):
    """git is held while the door asks it for p.txt.  After a second the box says which file is being checked
    against the checkpoint, Esc stops it, the held git goes, nothing is written and the run is stopped.

    Red on 1a04d3bb: the door asks git nothing, no box opens, the file is written.  Red when the stop is
    taken as `not checked` (the write goes on)."""
    ws, env, trace, standin = _held_door_run(tmp_path)
    with WpeSession(str(ws), ORIG, env_extra=env, cols=160, rows=40) as s:
        _launch(s)
        _hold_the_door_question(s, trace, standin)
        _wait_words(s, DOOR_WAIT_WORDS, what="the box of the door's question to git")
        held_pid = gui_owner.family_started(trace, gui_owner.DOOR_CHECK_BOX, GONE_S * 5)
        s.key(ESC, delay=0.8)
        assert wait_until(s, lambda: gui_owner.process_gone(held_pid), GONE_S, what="the held git to be stopped")
        assert wait_until(s, lambda: "agent step stopped" in _trace_text(trace), 30, what="the run to be stopped"), \
            _trace_text(trace)[-800:]
        standin.release()
        door = _doors(trace, "p.txt")
    assert (ws / "p.txt").read_text() == "one\ntwo\n", "the file was written after the user stopped the check"
    assert door and door[0][3] == 1, "the door did not say it was stopped:\n" + _trace_text(trace)[-800:]


# @scenario SC-ai-door-facts-14
def test_a_git_that_runs_past_the_tool_limit_is_not_checked_and_the_write_goes_on_with_a_copy_due(tmp_path):
    """Only the time limit makes the door answer NOT_CHECKED when git is slow: the user did not stop anything.
    The write then goes on, and since nothing is known to hold the old text it is kept in p.txt.ai-bak.

    Red on 1a04d3bb: no `old=` in the door's line.  Red under the mutation "NOT_CHECKED keeps no copy"."""
    ws, env, trace, standin = _held_door_run(tmp_path, gui_owner.product_env("XWPE_AI_TOOL_TIMEOUT", 3))
    with WpeSession(str(ws), ORIG, env_extra=env, cols=160, rows=40) as s:
        _launch(s)
        _hold_the_door_question(s, trace, standin)
        assert wait_until(s, lambda: _doors(trace, "p.txt"), 60, what="the door's answer after the limit"), \
            _trace_text(trace)[-800:]
        assert wait_until(s, lambda: (ws / "p.txt").read_text() != "one\ntwo\n", 30, what="the write after the limit"), \
            _trace_text(trace)[-800:]
        standin.release()
        door = _doors(trace, "p.txt")[0]
        kept = (ws / "p.txt.ai-bak").read_text() if (ws / "p.txt.ai-bak").exists() else None
    assert door[1] == OLD_NOT_CHECKED and door[3] == 0, door
    assert kept == "one\ntwo\n", "the old text of p.txt is in no file: p.txt.ai-bak is %r" % kept
