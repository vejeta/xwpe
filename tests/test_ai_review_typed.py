"""The review of a run's changes is not answered by text the user types.

A user who watches the review but types a word into it, "here" or "error",
must not revert or keep anything with the letters of the word: the first letter
that means nothing to the review makes it unarmed for good, and the files stay
as the run wrote them.  A review the user opened with Alt-A O stays armed
through a wrong letter.  (A key held down answers one question: see
tests/test_ai_net_events.py.)

Run: WPE_BIN=$PWD/wpe python3 -m pytest -q tests/test_ai_review_typed.py
"""
import os
import subprocess

import pytest
import host_git
import gui_owner
from build_config import requires
from host_tools import needs
from wpe_driver import (ALT, OwnWaySession, typed_bytes, wait_box_keys, wait_trace,
                        open_the_waiting_question)
from gui_owner import REVIEW_SETTLED

pytestmark = [requires("enable-ai"), needs("git")]

T_ORIG = "int t(void){return 0;}\n"
U_ORIG = "int u(void){return 0;}\n"
T_NEW = "int t(void){return 99;}\n"
U_NEW = "int u(void){return 9;}\n"
RETURN = "\r"
ESC = "\033"
KEY_GAP_S = 0.2
KEYS_LINE = "a = keep all, r = REVERT all, f = file by file, Esc = later"      # the bottom row at a key it does not know
REPLY_DELAY_MS = 2000      # the owner stretches it


def _read(path):
    return path.read_text() if path.exists() else ""


def _screen(s):
    return "\n".join(s.display())


def _type_on(s, keys, gap=KEY_GAP_S):
    for ch in keys:
        os.write(s.input_fd, typed_bytes(ch, s.typing_codec))
        s._read_for(gap, gap * 10)


def _workspace(work, with_git):
    (work / "t.c").write_text(T_ORIG)
    (work / "u.c").write_text(U_ORIG)
    if not with_git:
        return

    def g(*a):
        host_git.run([*host_git.IDENTITY, "-c", "commit.gpgsign=false", *a],
                     cwd=work, check=True,
                     stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    g("init", "-q")
    g("add", "t.c", "u.c")
    g("commit", "-q", "-m", "seed")


def _trace_path(work):
    return work.parent / (work.name + ".trace")


def _env(work, delay_ms=0):
    reply = "@@TURN@@".join([
        "TOOL write_file %s/t.c\n%s@@END" % (work, T_NEW),
        "TOOL write_file %s/u.c\n%s@@END" % (work, U_NEW),
        "DONE changed two files"])
    return {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock",
            "XWPE_AI_MOCK_REPLY": reply,
            **gui_owner.product_env("XWPE_AI_MOCK_DELAY_MS", delay_ms),
            "XWPE_AI_POLICY": "auto",
            "XDG_STATE_HOME": str(work.parent / (work.name + ".state")),
            "XWPE_AI_TRACE": str(_trace_path(work))}


@pytest.mark.parametrize("with_git,word", [
    (False, "here"), (False, "error"), (False, "char c"),
    (True, "here"), (True, "error"), (True, "hear c")])
# @scenario SC-ai-turn-23
def test_a_word_typed_into_the_review_answers_nothing(tmp_path, with_git, word):
    """He opened the review with its key and types a word.  The words contain r, a, f
    and c, the review's own letters.  The first letter that is none of them gives
    the review its second back, so the others are typed inside it; both files stay
    as the run wrote them and nothing is reverted or kept by the word."""
    work = tmp_path / "ws"
    work.mkdir()
    _workspace(work, with_git)
    trace = _trace_path(work)
    env = dict(_env(work), **{gui_owner.KEEP_ANSWER_SILENCE: "1"})      # the second is what this row is about
    with OwnWaySession(str(work), T_ORIG, env_extra=env, filename="t.c") as s:
        s.key(ALT.AI)
        s.key("g")
        s.key("change two files")
        s.key(RETURN, delay=1.0)
        open_the_waiting_question(s, 30)
        wait_box_keys(s, trace, REVIEW_SETTLED)
        _type_on(s, word)
        text = _read(trace)
        assert "changeset revert all" not in text, "the word reverted the run:\n" + text
        assert "changeset keep all" not in text, "the word kept the run:\n" + text
        assert (work / "t.c").read_text() == T_NEW and (work / "u.c").read_text() == U_NEW
        s.key(ESC, delay=1.0)
        assert wait_trace(s, trace, "changeset review left", 10), _read(trace)
        assert "changeset keep all" not in _read(trace), "Esc kept the run:\n" + _read(trace)


# @scenario SC-ai-turn-24
def test_a_review_the_user_opened_stays_armed_through_a_wrong_letter(tmp_path):
    """Opened with Alt-A O, the review takes a wrong letter as nothing, and an
    Enter too: only a keeps, and a after them does."""
    work = tmp_path / "ws"
    work.mkdir()
    _workspace(work, False)
    trace = _trace_path(work)
    with OwnWaySession(str(work), T_ORIG, env_extra=_env(work, REPLY_DELAY_MS), filename="t.c") as s:
        s.key(ALT.AI)
        s.key("g")
        s.key("change two files")
        s.key(RETURN, delay=0.3)
        _type_on(s, "bcdef")                       # he types on while the run goes
        open_the_waiting_question(s, 30)           # the review waits for him; Alt-A O opens it
        wait_box_keys(s, trace, REVIEW_SETTLED)
        s.key("x", delay=0.5)                      # a wrong letter: the review he opened stays armed
        s.key(RETURN, delay=1.0)
        assert "changeset keep all" not in _read(trace), "an Enter kept the run:\n" + _read(trace)
        assert KEYS_LINE in _screen(s).splitlines()[-1], "the Enter looks dead:\n" + _screen(s)
        s.key(" ", delay=1.0)
        assert "changeset keep all" not in _read(trace), "a blank kept the run:\n" + _read(trace)
        assert KEYS_LINE in _screen(s).splitlines()[-1], "the blank looks dead:\n" + _screen(s)
        s.key("a", delay=1.0)
        assert wait_trace(s, trace, "changeset keep all", 10), _read(trace) + _screen(s)
