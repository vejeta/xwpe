"""A y approves only a question that is whole on the screen when it is taken.

The fit test before the question is put is not enough: a line written under
the keys line (the note that keys typed ahead were ignored), a pane made
narrower while the question waits, a wide character that takes two columns,
and a chat pane held where the user scrolled each push the first rows of the
question out of sight.  The y then ran text nobody could read.  Each row here
fails on the build that tested the fit only once.
"""
import os
import subprocess

import pytest
from build_config import requires
from wcwidth import wcwidth

pytest.importorskip("pyte")

import gui_owner  # noqa: E402
from test_question_typeahead import Held  # noqa: E402
from wpe_driver import (WpeSession, WPE_BIN, wait_screen, wait_settled_screen, wait_until,  # noqa: E402
                        read_pane)

SEED = "int main(void){return 0;}\n"
TURN_S = 12
# The most the 80x30 pane asks about when nothing is written under the
# question: its first row is then the pane's first row.
LARGEST_ASKED_BYTES = 610
# The reply to the chat's second question comes late, so the row can page up
# before the question that follows it is put.
MOCK_DELAY_MS = 4000
KEYS = "y = allow"
# A command shown whole is asked in a box that carries its keys on its own border.
BOX_KEYS = "y allow  n / Esc deny"
BOX_TITLE = "Allow this command?"
FIRST_ROWS = "printf A > seen"          # what _command's text begins with
LAST_WORDS = "ZQXTAIL"                  # ... and a word of its last part


def _keys_shown(screen):
    """The question's keys are on the screen: its line in the pane, or the border of its box."""
    return KEYS in screen or BOX_KEYS in screen


def _question_in_view(screen):
    """The question is in view: its line in the pane, or the box that shows the command's first rows."""
    return "APPROVE?" in screen or (BOX_TITLE in screen and FIRST_ROWS in screen)


def _end_in_view(screen):
    """The command's last words are on the screen too: a box that has them on a later page does not show the command."""
    return LAST_WORDS in screen


SENTENCE_START = "more than the question can show"


pytestmark = requires("enable-ai")


def screen_cells(row):
    """The cells a captured row covers: a mark of no column is drawn in a cell
    with the character before it, so it adds no cell of its own."""
    return len("".join(ch for ch in row if wcwidth(ch) != 0))


def _command(size, seen, tail, middle=None):
    """A shell command of exactly `size` bytes: one file first, one last."""
    head = "printf A > %s;" % seen
    end = " printf ZQXTAIL > %s" % tail
    if middle is not None:
        return head + " echo " + middle + ";" + end
    filler = size - len(head) - len(end)
    return head + (" true;" * (filler // 6)) + (" " * (filler % 6)) + end


def _env(tmp_path, reply):
    return {
        "XWPE_AI_ENABLE": "1",
        "XWPE_AI_BACKEND": "mock",
        "XWPE_AI_MOCK_REPLY": reply,
        "XWPE_AI_POLICY": "ask",
        "XWPE_AI_TRACE": str(tmp_path / "ai.trace"),
    }


def _trace(tmp_path):
    t = tmp_path / "ai.trace"
    return t.read_text() if t.exists() else ""


def _start(s, task="go"):
    s.key("\033a"); s.key("g")
    s.key(task); s.key("\r", delay=1.0)


# @scenario SC-ai-agent-17
def test_keys_typed_ahead_do_not_push_the_question_out_before_y(tmp_path):
    cmd = _command(LARGEST_ASKED_BYTES, "seen", "tail")
    reply = "TOOL run_command %s@@TURN@@DONE ok" % cmd
    with Held(tmp_path, reply, "approve", policy="ask") as h:
        h.start_run("go")
        h.type_ahead("zz")
        h.release()
        h.wait(lambda: _keys_shown(h.screen()) or SENTENCE_START in h.ai(),
               "the question or the refusal")
        screen = h.screen()
        h.press("y")
        h.wait(lambda: "agent done" in h.ai(), "the run to end")
    shown = _question_in_view(screen)
    assert not (tmp_path / "seen").exists() or shown, \
        "y ran a command whose first rows were off the screen:\n" + screen
    assert not (tmp_path / "tail").exists() or (shown and _end_in_view(screen)), \
        "y ran a command whose end was off the screen:\n" + screen


# @scenario SC-ai-agent-17
def test_a_wide_character_command_is_counted_by_columns(tmp_path):
    words = " ".join(["中" * 70] * 4)
    cmd = _command(0, "seen", "tail", middle=words)
    with WpeSession(str(tmp_path), SEED, env_extra=_env(
            tmp_path, "TOOL run_command %s@@TURN@@DONE ok" % cmd)) as s:
        _start(s)
        wait_settled_screen(s, KEYS, tmo=TURN_S)    # the row reads whether the question came whole
        screen = "\n".join(s.display(drain=0))
        asked_whole = "APPROVE?" in screen
        in_box = "Allow this command?" in screen and "中" in screen
        s.key("y", delay=1.0)
        s._drain(1.5)
    ran = (tmp_path / "seen").exists() or (tmp_path / "tail").exists()
    assert not ran or asked_whole or in_box, \
        "y ran a command whose first rows were off the screen:\n" + screen


# @scenario SC-ai-agent-17
def test_a_resize_that_pushes_the_question_out_ends_it_unanswered(tmp_path):
    cmd = _command(LARGEST_ASKED_BYTES, "seen", "tail")
    with WpeSession(str(tmp_path), SEED, env_extra=_env(
            tmp_path, "TOOL run_command %s@@TURN@@DONE ok" % cmd)) as s:
        _start(s)
        assert wait_screen(s, BOX_KEYS, tmo=TURN_S), "\n".join(s.display(drain=0))
        s.resize(60, 30)
        screen = "\n".join(s.display(drain=0))
        s.key("y", delay=1.0)
        s._drain(1.5)
    shown = _question_in_view(screen)
    assert not (tmp_path / "seen").exists() or shown, \
        "y ran a command whose first rows were off the screen:\n" + screen
    assert not (tmp_path / "tail").exists() or (shown and _end_in_view(screen)), \
        "y ran a command whose end was off the screen:\n" + screen
    assert shown or SENTENCE_START in _trace(tmp_path), _trace(tmp_path)


# @scenario SC-ai-agent-17
def test_a_browsed_chat_pane_is_brought_back_to_a_question(tmp_path):
    answer = "\n".join("answer line %d" % i for i in range(40))
    url = "https://example.invalid/HEADMARK/" + "p" * 200 + "/TAILMARK"
    env = _env(tmp_path, "%s@@TURN@@TOOL web_fetch %s@@TURN@@fine" % (answer, url))
    env["XWPE_AI_WEB"] = "1"
    env["XWPE_AI_MOCK_DELAY_MS"] = str(int(MOCK_DELAY_MS * gui_owner.wait_scale()))
    with WpeSession(str(tmp_path), SEED, env_extra=env) as s:
        s.key("\033a"); s.key("a")
        s.key("first"); s.key("\r", delay=0.5)
        assert wait_screen(s, "answer line 39", tmo=TURN_S + 8), "\n".join(s.display(drain=0))
        s.key("next"); s.key("\r", delay=0.5)
        s.key("\033[5~", delay=0.4)
        s.key("\033[5~", delay=0.4)
        assert wait_until(s, lambda: _keys_shown("\n".join(s.display(drain=0))), TURN_S + 8,
                          what="the question's keys"), "\n".join(s.display(drain=0))
        screen = "\n".join(s.display(drain=0))
        s.key("y", delay=1.0)
        s._drain(2.0)
    assert _question_in_view(screen), \
        "the question is not on the screen when y is taken:\n" + screen


def _asked_then_y(tmp_path, command):
    """Ask `command` under ask at 80x30, take y when the keys line shows.
    Return (asked, screen_at_y)."""
    with WpeSession(str(tmp_path), SEED, env_extra=_env(
            tmp_path, "TOOL run_command %s@@TURN@@DONE ok" % command)) as s:
        _start(s)
        asked = wait_screen(s, KEYS, tmo=TURN_S)
        screen = "\n".join(s.display(drain=0))
        s.key("y", delay=1.0)
        s._drain(1.5)
    return asked, screen


# @scenario SC-ai-agent-17
def test_a_command_holding_the_question_words_is_not_taken_for_the_question(tmp_path):
    """The command carries the words that open a question, placed where the
    buffer's own byte limit would cut a row: the question's first row is the
    one the approval wrote, never one found by its text."""
    fake = "\U0001d400"
    # 21 and 138: with the pane at 77 columns and a buffer row of 120 bytes,
    # the buffer's own cut leaves a row that starts with the question's words
    # one row below the real head, and only the last 9 rows are in view.
    cmd = ("printf A > seen; echo " + fake * 21 + " >> APPROVE?  " + fake * 138 +
           "; printf Z > tail")
    asked, screen = _asked_then_y(tmp_path, cmd)
    ran = (tmp_path / "seen").exists()
    assert not ran or "printf A > seen" in screen, \
        "y ran a command whose head was off the screen:\n" + screen


# @scenario SC-ai-agent-17
def test_a_two_byte_character_command_is_asked_whole_and_runs(tmp_path):
    """The rows counted are the rows kept: a command of two-byte characters
    that fits is asked whole, not written longer than it was counted."""
    # Six words of 55 characters: counted by columns the question and its
    # keys line take 9 rows, the most the pane shows; written by the old
    # wrapper each long row was cut again by the buffer, 10 rows.
    word = "é" * 55
    cmd = "printf A > seen; echo " + " ".join([word] * 6) + "; printf ZQXTAIL > tail"
    asked, screen = _asked_then_y(tmp_path, cmd)
    assert asked, screen
    assert "APPROVE?" in screen and "ZQXTAIL" in screen, screen
    assert (tmp_path / "seen").exists() and (tmp_path / "tail").exists()
    assert "approval refused" not in _trace(tmp_path), _trace(tmp_path)


# @scenario SC-ai-agent-17
def test_a_wide_character_command_that_fits_is_drawn_whole(tmp_path):
    """Counted by columns, a command of wide characters that fits shows all of
    it inside the border; counted by glyphs its end was drawn past it."""
    # 14 characters of two columns: by glyphs the question is one row of 74,
    # by columns it is 88 wide and wraps; the end must be on the screen.
    cmd = "printf A > seen; echo " + "中" * 14 + "; printf ZQXTAIL > tail"
    asked, screen = _asked_then_y(tmp_path, cmd)
    assert asked, screen
    assert "APPROVE?" in screen and "printf A > seen" in screen, screen
    assert "ZQXTAIL" in screen, screen
    assert (tmp_path / "seen").exists() and (tmp_path / "tail").exists()


# @scenario SC-ai-agent-17
def test_a_pane_made_narrower_and_wider_again_still_shows_the_question(tmp_path):
    """The view is read, not assumed: after the pane has been narrower and then
    wider while the question waits, the view is brought back so the question
    is whole, or y does not run it."""
    cmd = _command(300, "seen", "tail")
    with WpeSession(str(tmp_path), SEED, env_extra=_env(
            tmp_path, "TOOL run_command %s@@TURN@@DONE ok" % cmd)) as s:
        _start(s)
        assert wait_until(s, lambda: _keys_shown("\n".join(s.display(drain=0))), TURN_S,
                          what="the question's keys"), "\n".join(s.display(drain=0))
        s.resize(60, 30)
        s.resize(80, 30)
        screen = "\n".join(s.display(drain=0))
        s.key("y", delay=1.0)
        s._drain(1.5)
    assert "printf A > seen" in screen, \
        "the head of the command is off the screen after the round trip:\n" + screen
    assert (tmp_path / "seen").exists() and (tmp_path / "tail").exists(), \
        "the question was shown whole, yet y did not run it"


# @scenario SC-ai-agent-17
def test_combining_marks_in_a_command_are_written_out_in_the_question(tmp_path):
    """A character that takes no column is drawn on the cell before it: the
    editor counted a column for it and the pane came apart.  The question
    writes it out, so what is counted is what is drawn."""
    cmd = ("printf A > seen; echo " + "á" * 50 +
           "; rm -f GONE; printf ZQXTAIL > tail")
    asked, screen = _asked_then_y(tmp_path, cmd)
    assert asked, screen
    assert "\\u0301" in screen, screen
    assert "ZQXTAIL" in screen and "printf A > seen" in screen, screen
    for row in screen.split("\n"):
        assert screen_cells(row) <= 80, "a row runs past the border: " + row


CYRILLIC_WORD = "привет"


def _reply_rows(s):
    rows = [r.rstrip() for r in read_pane(s)]
    return [r for r in rows if CYRILLIC_WORD in r]


# @scenario SC-ai-agent-17
def test_text_in_a_script_of_long_characters_keeps_its_rows_across_a_resize(tmp_path):
    """One wrapper makes the rows, as the reply streams and when the pane is
    laid out again: a Cyrillic reply has the same rows after a narrower and a
    wider pane as it had streamed."""
    reply = " ".join([CYRILLIC_WORD] * 60)
    env = _env(tmp_path, reply)
    with WpeSession(str(tmp_path), SEED, env_extra=env) as s:
        s.key("\033a"); s.key("a")
        s.key("hi"); s.key("\r", delay=0.5)
        assert wait_screen(s, CYRILLIC_WORD, tmo=TURN_S), "\n".join(s.display(drain=0))
        s._drain(1.5)
        streamed = _reply_rows(s)
        s.resize(70, 30)
        s.resize(80, 30)
        s._drain(1.0)
        relaid = _reply_rows(s)
    assert streamed, "no reply rows"
    assert relaid == streamed, "\n".join(streamed) + "\n----\n" + "\n".join(relaid)
    # The pane's width, not the buffer's row size, decides the rows: a row of
    # six-letter words keeps its ten or eleven words (77 columns).
    for row in streamed[1:-1]:
        assert len(row.split()) >= 10, "a row is narrower than the pane: " + row


# @scenario SC-ai-agent-17
def test_a_streamed_row_of_wide_characters_never_ends_inside_one(tmp_path):
    """The reply arrives a byte at a time; a row is cut only on a whole
    character, so no row holds half of one."""
    reply = "中" * 120
    with WpeSession(str(tmp_path), SEED, env_extra=_env(tmp_path, reply)) as s:
        s.key("\033a"); s.key("a")
        s.key("hi"); s.key("\r", delay=0.5)
        assert wait_screen(s, "中", tmo=TURN_S), "\n".join(s.display(drain=0))
        s._drain(1.5)
        rows = [r.rstrip() for r in read_pane(s)]
    wide = [r for r in rows if "中" in r]
    assert wide, rows
    for row in wide:
        # The pane's scroll bar draws one more character at the row's end, and a row that is not
        # the editor's begins with the pane's mark.
        assert set(row.replace("AI: ", "").replace(" ", "")) <= {"中", "a", "^", "v", "▮", "|"}, row
        assert "�" not in row, row
