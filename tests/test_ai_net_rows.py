"""What a key does at a question of the assistant, pressed in the terminal (we_askkey.h).

A question of a command, a write and a hosted engine, asleep, just shown, shown for more than a second, and
opened with Alt-A O.  The unit test_askkey walks every cell of the function; these rows press the keys.

Run: WPE_BIN=$PWD/wpe python3 -m pytest -q tests/test_ai_net_rows.py
"""
import pytest

import gui_owner
from build_config import requires
from test_ai_host_review_turn import in_his_file, shown
from test_ai_question_two_keys import QUESTIONS, Asked
from test_ai_review_kept import Ws
from wpe_driver import ALT, QUIET_SECOND_S, wait_until

ESC = "\x1b"
PGDN = "\x1b[6~"
SECOND_S = 1.4                      # more than the second a question waits for
PRODUCT = {gui_owner.KEEP_ANSWER_SILENCE: "1"}
OPENS = "Alt-A O"
KEYS = {"y": "y", "n": "n", "Enter": "\r", "x": "x", "PgDn": PGDN, "Esc": ESC}
SAYS = {                            # what the question took the key for; the others leave it open
    "asleep": {"Esc": "no"},
    "new": {"n": "no", "Esc": "no"},
    "quiet": {"y": "yes", "n": "no", "Esc": "no"},
    "own": {"y": "yes", "n": "no", "Enter": "yes", "Esc": "no"},
}

pytestmark = [requires("enable-ai"), pytest.mark.wpe_row_budget(150)]


def _opens_it(s):
    s.key_at_his_pace(ALT.AI, pace=0.3)
    s.key_at_his_pace("o", pace=0.6)


def _stands(q, s, state):
    """Bring the question to @state."""
    if state == "asleep":
        s.key_at_his_pace("x", pace=0.5)     # a letter it does not know
    elif state == "new":
        s.key_at_his_pace("y", pace=0.2)     # its second runs again from here
    elif state == "own":
        _opens_it(s)


# @scenario SC-ai-net-01
@pytest.mark.parametrize("kind", QUESTIONS)
@pytest.mark.parametrize("state", sorted(SAYS))
@pytest.mark.parametrize("key", sorted(KEYS))
def test_a_key_at_a_question(tmp_path, kind, state, key):
    """The key answers, or it changes nothing and Alt-A O and y still answer."""
    q = Asked(tmp_path, kind, **PRODUCT)
    with q.ws.start() as s:
        q.opens(s)
        s._drain(SECOND_S)
        if state == "new":                   # typed where nothing waits long enough: y y, and then the key
            _opens_it(s)
            s.key_at_his_pace("x", pace=0.3)     # his own question gets its second back, and stays awake
        _stands(q, s, state)
        assert q.answer() is None, q.ws.trace()[-800:]
        s.key_at_his_pace(KEYS[key], pace=0.6)
        want = SAYS[state].get(key)
        if state == "new" and key == "n":
            want = None                      # he was typing: the n of a word is no answer
        if want:
            q.says(s, want)
            return
        s._drain(1.0)
        assert q.answer() is None, "%s answered %s:\n" % (key, q.answer()) + q.ws.trace()[-1200:]
        if state == "asleep" or (state == "quiet" and key == "x"):
            assert OPENS in shown(s), "nothing says which key opens it:\n" + shown(s)
        _opens_it(s)
        s.key_at_his_pace("y")
        q.says(s, "yes")


# @scenario SC-ai-net-02
@pytest.mark.parametrize("kind", QUESTIONS)
def test_enter_answers_once_he_moved_in_it(tmp_path, kind):
    """Enter may be the key that sent the request, still held: it answers a question that came by itself only
    after PgDn, and then like y."""
    q = Asked(tmp_path, kind, **PRODUCT)
    with q.ws.start() as s:
        q.opens(s)
        s._drain(3.0)
        s.key("\r", delay=SECOND_S)
        assert q.answer() is None, q.ws.trace()[-800:]
        s.key(PGDN, delay=SECOND_S)
        assert q.answer() is None, q.ws.trace()[-800:]
        s.key_at_his_pace("\r")
        q.says(s, "yes")


# @scenario SC-ai-net-03
@pytest.mark.parametrize("kind", QUESTIONS)
@pytest.mark.parametrize("his", [False, True], ids=["by-itself", "Alt-A-O"])
def test_why_not_is_no_no(tmp_path, kind, his):
    """He types "why not" and a line end, letter by letter: neither its y nor its n is an answer."""
    q = Asked(tmp_path, kind, **PRODUCT)
    with q.ws.start() as s:
        q.opens(s)
        s._drain(SECOND_S)
        if his:
            _opens_it(s)
        s.key_at_his_pace(*"why not\r", pace=0.15)
        s._drain(SECOND_S)
        assert q.answer() is None, "it answered %s:\n" % q.answer() + q.ws.trace()[-1200:]
        if not his:
            _opens_it(s)
        s.key_at_his_pace("n")
        q.says(s, "no")


def _two_commands(tmp_path):
    ws = Ws(tmp_path, builtin="TOOL run_command touch one.now@@TURN@@TOOL run_command touch two.now@@TURN@@DONE ok",
            **PRODUCT)
    ws.env["XWPE_AI_POLICY"] = "ask"
    return ws


def _first_asked(ws, s):
    s.key_at_his_pace(ALT.AI, pace=0.4)
    s.key("a", delay=1.0)
    ws.ask()
    assert wait_until(s, lambda: "question settled" in ws.trace(), 60, what="the question"), ws.trace()[-1200:]
    s._drain(SECOND_S)


# @scenario SC-ai-net-04
def test_a_held_key_answers_one_question(tmp_path):
    """He holds y down: it runs the first command, and the second waits for him, whether it opens or not."""
    ws = _two_commands(tmp_path)
    with ws.start() as s:
        _first_asked(ws, s)

        def held_until_the_second():
            s.key_at_his_pace("y", pace=0.04)
            return "agent question waits" in ws.trace() or ws.trace().count("question settled") == 2
        assert wait_until(s, held_until_the_second, 60, what="the second command to be asked"), ws.trace()[-1200:]
        s.key_at_his_pace(*"y" * 40, pace=0.04)
        s._drain(SECOND_S)
        assert (ws.dir / "one.now").exists() and not (ws.dir / "two.now").exists(), ws.trace()[-1200:]
        _opens_it(s)
        s.key_at_his_pace("y")
        assert wait_until(s, (ws.dir / "two.now").exists, 30, what="the second command"), shown(s) + ws.trace()[-1200:]


# @scenario SC-ai-net-05
@pytest.mark.parametrize("after", [0.0, 0.3, SECOND_S])
def test_a_second_y_right_behind_the_first_question(tmp_path, after):
    """The next question comes by itself behind his answer: a y pressed at once is no answer to it, one after a
    second is."""
    ws = _two_commands(tmp_path)
    with ws.start() as s:
        _first_asked(ws, s)
        s.key_at_his_pace("y", pace=0)
        assert wait_until(s, lambda: ws.trace().count("question settled") == 2, 60, what="the second question"), \
            ws.trace()[-1200:]
        at_once = after < QUIET_SECOND_S
        if at_once:
            s.pause_at_his_pace(after)
        else:
            s._drain(after)
        s.key_at_his_pace("y", pace=0.8)
        two = ws.dir / "two.now"
        if at_once:
            s._drain(SECOND_S)               # a slow machine runs what was answered a moment later
            assert not two.exists(), "the y ran a command that had just come:\n" + ws.trace()[-1200:]
            s.key_at_his_pace("y")
        assert wait_until(s, two.exists, 30, what="the second command"), shown(s) + ws.trace()[-1200:]


# @scenario SC-ai-net-06
def test_y_at_a_text_not_seen_to_its_end(tmp_path):
    """A write of ninety lines: y writes nothing before the last line was on the screen, and then only a second
    after it."""
    text = "\n".join("line %d" % i for i in range(90))
    ws = Ws(tmp_path, builtin="TOOL write_file long.txt\n%s\n@@END@@@@TURN@@DONE ok" % text, **PRODUCT)
    ws.env["XWPE_AI_POLICY"] = "ask"
    long = ws.dir / "long.txt"
    with ws.start() as s:
        _first_asked(ws, s)
        s.key_at_his_pace("y", pace=0.6)
        assert not long.exists(), ws.trace()[-800:]

        def the_last_page():
            if "question last page shown" not in ws.trace():
                s.key_at_his_pace(PGDN, pace=0.2)
            return "question last page shown" in ws.trace()
        assert wait_until(s, the_last_page, 20, what="the last page"), shown(s)
        s.key_at_his_pace("y", pace=0.6)
        s._drain(SECOND_S)
        assert not long.exists(), "the last page had just come:\n" + ws.trace()[-800:]
        s.key_at_his_pace("y")
        assert wait_until(s, long.exists, 30, what="the write"), shown(s) + ws.trace()[-800:]


RUNS = "TOOL write_file one.txt\nrun\n@@END@@@@TURN@@TOOL write_file two.txt\nrun\n@@END@@@@TURN@@DONE ok"


# @scenario SC-ai-net-10
def test_a_piece_typed_at_one_file_is_not_waiting_at_the_next(tmp_path):
    """f, then "zz" in one piece at the first file, and n.  The second file's question is awake with its own
    second and says its keys, an n reverts it, and no letter of the piece is in the file he edits."""
    ws = Ws(tmp_path, builtin=RUNS, **PRODUCT)
    with ws.start() as s:
        ws.ask()
        ws.owed()
        in_his_file(s)
        before = shown(s)
        ws.open_it()
        s.key("f", delay=SECOND_S)
        s.key("zz", delay=SECOND_S)
        assert "keep one.txt ?" in shown(s), shown(s)
        s.key("n", delay=SECOND_S)
        assert "keep two.txt ?" in shown(s), shown(s)
        assert "Alt-A O" not in shown(s).splitlines()[-1], "the second question sleeps:\n" + shown(s)
        s.key_at_his_pace("n")
        assert wait_until(s, lambda: "file-by-file" in ws.trace(), 30, what="the end of the review"), shown(s)
        assert [(ws.dir / n).exists() for n in ("one.txt", "two.txt")] == [False, False]
        in_his_file(s)
        assert "z" not in "".join(r for r in shown(s).splitlines()[1:6] if r not in before), shown(s)


# @scenario SC-ai-net-07
@pytest.mark.parametrize("key,gone", [("n", True), ("y", False)])
def test_every_file_of_a_review_has_its_own_second(tmp_path, key, gone):
    """f, then the key held down: it answers one file.  n takes the change away, so it waits like y."""
    ws = Ws(tmp_path, builtin=RUNS, **PRODUCT)
    with ws.start() as s:
        ws.ask()
        ws.owed()
        in_his_file(s)
        ws.open_it()
        s.key_at_his_pace("f")
        s.key_at_his_pace(*key * 12, pace=0.05)
        assert "answered" not in ws.trace().rpartition("changeset file-by-file")[2]
        left = [(ws.dir / n).exists() for n in ("one.txt", "two.txt")]
        assert left == [True, True], "a held %s reverted a file he had just been asked about" % key
        for name in ("one.txt", "two.txt"):
            assert "keep %s ?" % name in shown(s), shown(s)
            s.key("z", delay=SECOND_S)        # a slip: he opened this himself, so it goes on waiting for y or n
            assert "y = keep, n = revert" in shown(s).splitlines()[-1], shown(s)
            s.key(key, delay=SECOND_S)
        assert wait_until(s, lambda: "file-by-file" in ws.trace(), 30, what="the end of the review"), shown(s)
        assert [(ws.dir / n).exists() for n in ("one.txt", "two.txt")] == [not gone, not gone]
