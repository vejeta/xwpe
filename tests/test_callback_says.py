"""An error told by a callback is shown at the key loop's turn.

A background job that reports an error must not open its box on top of what
the user is typing or reading.  e_error keeps the text when a callback, a
paint replay or a paint tells it, and shows the same box between two keys; a
serious error still ends the editor at once.  The rows ask the piece through
the callback-says seam (XWPE_TEST_FAULT=callback-says:N@k, see we_testseam.h):
the editor holds a fifo (XWPE_UI_HOLD=callback-says-quiet=<fifo>) and the row
writes to it once the window it wants is in front, so no clock decides the
moment.  k is the number of slots that own the screen plus one: 1 on the key
loop, 3 under a dialog (the box and its key read).

  N=1 e_error(text, 0); 4 e_error(text, 1); 5 the same from a paint replay.

Run: WPE_BIN=$PWD/wpe python3 -m pytest -q tests/test_callback_says.py
"""
import os
import re
import signal

import pytest

import gui_owner
from desk_work_rig import Desk
from wpe_driver import (ALT, WpeSession, pane_says, typed_bytes, wait_screen, wait_trace,
                        wait_until)
from test_desk_work import put_in_front, shown, TAB

SEED = "int main(void) { return 0; }\n"
SAID = "said by a callback"
SAID_AGAIN = "said again by a callback"
ESV_SAVED = "ESV saved!"
KEPT = "notice kept for the turn"
TURN_NOTICE = "paint turn notice"
BOX = "modal enter depth=1 an error box"
UNDER_CALLBACK = "modal under a callback"
UNDER_REPLAY = "modal under a paint replay"
SEAM_ERROR = "test callback says kind=1 answer=0"
RETURN = "\r"
ESC = "\033"
ALT_X = "\033x"
F4 = "\033OS"                  # Search > Find
SAVE_QUESTION = "Do you want to save"
SIGTERM_END_S = 20
MOST_BOXES_AT_QUIT = 12        # the store holds eight, and a count line follows
END_S = 30


class Says(Desk):
    """The fifo and the trace of a callback-says row."""

    def env(self, fault, text=None):
        env = {"XWPE_UI_TRACE": self.trace,
               "XWPE_UI_HOLD": "callback-says-quiet=%s" % self.fifo,
               "XWPE_TEST_FAULT": fault}
        if text is not None:
            env["XWPE_UI_SAYS_TEXT"] = text
        return env


def editor(tmp_path, fault, text=None, cols=None, rows=None):
    (tmp_path / "main.c").write_text("int main(void){return 0;}\n")
    (tmp_path / "demo.prj").write_text("CMP=\tgcc\nEXENAME=\tdemo\nFILES=\tmain.c\n")
    desk = Says(tmp_path)
    size = {}
    if cols is not None:
        size["cols"] = cols
    if rows is not None:
        size["rows"] = rows
    return WpeSession(str(tmp_path), SEED, env_extra=desk.env(fault, text), **size), desk


QUIET = "a second of silence is over"
KEPT_SHUT = "notice box kept open for an Enter inside its second"


STEPPED_ASIDE = "notice box stepped aside for a key"


def box_is_quiet(desk):
    """The box on the screen has had its second with no key: the editor says so."""
    text = desk.text()
    at = text.rfind(BOX)
    return at >= 0 and QUIET in text[at:]


def close_box(s, desk):
    """Return closes a box nobody asked for only after its second: wait for the editor's line, then press."""
    assert wait_until(s, lambda: box_is_quiet(desk), 20, what="the box's second"), desk.text()
    s.key(RETURN)


TIMERS_DUE_S = 0.1             # the seam's timer runs every 20 ms


def type_as_the_notice_is_said(s, desk, *keys):
    """The keys wait in the terminal when the notice is said.  Told and typed one after the other, a loaded machine
    gave the editor the keys alone first: an Alt-X then ended it before there was any notice.  It is stopped until
    both are there, and a round of its loop runs the timers that are due before it reads a key."""
    os.kill(s.proc.pid, signal.SIGSTOP)
    desk.ask()
    s.burst(*keys, delay=0)
    gui_owner.hold_for(TIMERS_DUE_S, "the notice's timer is due when the stopped editor goes on")
    os.kill(s.proc.pid, signal.SIGCONT)


def in_order(text, *needles):
    """True when each needle is in the text after the one before it."""
    at = 0
    for needle in needles:
        found = text.find(needle, at)
        if found < 0:
            return False
        at = found + len(needle)
    return True


def check_opens_at_the_turn(s, desk):
    assert wait_screen(s, SAID), "no box opened:\n%s" % shown(s)
    trace = desk.text()
    assert in_order(trace, KEPT, SEAM_ERROR, TURN_NOTICE, BOX), trace
    assert UNDER_CALLBACK not in trace and UNDER_REPLAY not in trace, trace


def test_an_error_said_by_a_callback_opens_at_the_turn(tmp_path):
    """T-err-1: no key pressed, the box opens; the seam's call came back with
    its own 0 before the box, and no box opened inside the callback."""
    s, desk = editor(tmp_path, "callback-says:1@1")
    with s:
        desk.ask()
        check_opens_at_the_turn(s, desk)
        close_box(s, desk)
        assert wait_until(s, lambda: SAID not in shown(s), 10, what="the box to close"), shown(s)


BAR_WORDS = "F1 Help"         # the window's own bar, which names keys that do nothing under a box
BOX_KEYS = "Esc Close"        # what the row names under an error box: the keys the box takes


def bottom_row(s):
    return s.display(drain=0.3)[-1]


def test_the_row_under_a_box_from_a_callback_names_the_boxs_keys_and_the_bar_is_back_after_it(tmp_path):
    """T-row-1: a box a callback told opens at the turn; while it is up the bottom row names the keys the box
    takes and none of the window behind it, and once it is closed the bar of the state the user is in is back
    at once."""
    s, desk = editor(tmp_path, "callback-says:1@1")
    with s:
        assert BAR_WORDS in bottom_row(s), "the bar should show before the box:\n" + shown(s)
        desk.ask()
        check_opens_at_the_turn(s, desk)
        row = bottom_row(s)
        assert BOX_KEYS in row and BAR_WORDS not in row, "under the box the row says %r" % row
        close_box(s, desk)
        assert wait_until(s, lambda: BAR_WORDS in bottom_row(s), 10, what="the bar to come back"), shown(s)


def test_the_row_under_a_box_from_the_users_key_names_no_key_of_the_window_and_the_bar_is_back(tmp_path):
    """T-row-2: the question Alt-X asks over a changed file is a box from his own key: the row under it names
    no key of the window behind it, and Esc brings the bar back at once."""
    s, desk = editor(tmp_path, "callback-says:1@1")
    with s:
        s.key("x", delay=0.5)
        assert BAR_WORDS in bottom_row(s), shown(s)
        s.key(ALT_X, delay=1.0)
        assert wait_screen(s, SAVE_QUESTION), shown(s)
        assert BAR_WORDS not in bottom_row(s), "under the question the row names keys: %r" % bottom_row(s)
        s.key(ESC, delay=1.0)
        assert wait_until(s, lambda: BAR_WORDS in bottom_row(s), 10, what="the bar to come back"), shown(s)


def test_the_row_under_a_box_still_names_the_boxs_keys_after_the_screen_changed_size(tmp_path):
    """T-row-5: the screen changes size while an error box is up and while the question of Alt-X is up: the
    repaint of the row names the keys of the box, not the window's."""
    s, desk = editor(tmp_path, "callback-says:1@1", cols=100, rows=30)
    with s:
        desk.ask()
        check_opens_at_the_turn(s, desk)
        s.resize(80, 24, delay=1.0)
        row = bottom_row(s)
        assert BOX_KEYS in row and BAR_WORDS not in row, "after the resize the row says %r" % row
        close_box(s, desk)
        s.key("x", delay=0.5)
        s.key(ALT_X, delay=1.0)
        assert wait_screen(s, SAVE_QUESTION), shown(s)
        s.resize(100, 30, delay=1.0)
        assert BAR_WORDS not in bottom_row(s), "after the resize the question's row says %r" % bottom_row(s)
        s.key(ESC, delay=1.0)


def test_a_question_box_with_one_button_names_no_tab_on_the_row(tmp_path):
    """T-row-6: the box of a search that found nothing has only Ok: its row names Enter and Esc and no Tab,
    which has nowhere to go there."""
    s, desk = editor(tmp_path, "callback-says:1@1")
    with s:
        s.key(F4)
        assert wait_screen(s, "Find"), shown(s)
        s.key("zzqq")
        s.key("\r", delay=1.0)
        assert wait_until(s, lambda: "Enter Ok" in bottom_row(s), 10, what="the box's own keys"), shown(s)
        assert "Tab" not in bottom_row(s), "the row says %r" % bottom_row(s)
        s.key(ESC)


def test_a_question_opened_from_a_menu_names_its_keys_through_a_resize(tmp_path):
    """T-row-7: File > Quit over a changed file asks to save; the row names the question's keys, also after
    the screen changed size, and the window's keys are back once it is answered."""
    s, desk = editor(tmp_path, "callback-says:1@1", cols=80, rows=24)
    with s:
        s.key("x", delay=0.5)
        s.menu("\033f", "q", delay=1.0)
        assert wait_screen(s, SAVE_QUESTION), shown(s)
        assert "Esc Cancel" in bottom_row(s), "under the question the row says %r" % bottom_row(s)
        s.resize(100, 30, delay=1.0)
        row = bottom_row(s)
        assert "Esc Cancel" in row and BAR_WORDS not in row, "after the resize the row says %r" % row
        s.key(ESC, delay=1.0)
        assert wait_until(s, lambda: BAR_WORDS in bottom_row(s), 10, what="the bar to come back"), shown(s)


def test_the_bar_is_back_after_a_notice_shown_when_a_quit_was_cancelled(tmp_path):
    """T-row-3: Alt-X typed in the burst of a kept notice asks to save, Esc cancels the quit and the notice's
    box opens; once it is closed the bar of the state the user is in is back at once."""
    s, desk = editor(tmp_path, "callback-says:1@1")
    with s:
        s.key("x")
        type_as_the_notice_is_said(s, desk, ALT_X)
        assert wait_screen(s, SAVE_QUESTION), shown(s)
        s.key(ESC)
        assert wait_screen(s, SAID), shown(s)
        assert BAR_WORDS not in bottom_row(s), "under the notice the row names keys: %r" % bottom_row(s)
        s.key(ESC)
        assert wait_until(s, lambda: BAR_WORDS in bottom_row(s), 10, what="the bar to come back"), shown(s)


def test_an_error_said_under_a_dialog_waits_for_it_to_close(tmp_path):
    """T-err-2: no box over the dialog, a letter typed in its field is in it,
    and the box opens when the dialog is closed."""
    s, desk = editor(tmp_path, "callback-says:1@3")
    with s:
        s.key(F4)
        assert wait_screen(s, "Find"), shown(s)
        desk.ask()
        assert wait_trace(s, desk.trace, KEPT), desk.text()
        assert SAID not in "\n".join(s.display(drain=1.0)), shown(s)
        s.key("Z")
        assert "Z" in shown(s), shown(s)
        s.key(ESC)
        assert wait_screen(s, SAID), "the box did not open after the dialog:\n%s" % shown(s)
        assert UNDER_CALLBACK not in desk.text(), desk.text()
        close_box(s, desk)


def test_text_typed_as_a_notice_arrives_is_kept_whole(tmp_path):
    """T-err-3: text typed in one write as the notice is said is in the window
    whole.  The box opens after it, or, when the machine was slow to hand the
    text over, opened before it and gave way to its first letter."""
    s, desk = editor(tmp_path, "callback-says:1@1")
    with s:
        desk.ask()
        s.burst("foo boo")
        assert wait_until(s, lambda: box_is_quiet(desk) or STEPPED_ASIDE in desk.text(), 20,
                          what="the box after the text, or out of its way"), desk.text()
        if STEPPED_ASIDE not in desk.text():
            assert SAID in shown(s), shown(s)
            close_box(s, desk)
        assert "foo boo" in shown(s), shown(s)


PASTE_START = "\033[200~"
PASTE_END = "\033[201~"


def test_a_paste_that_begins_with_a_line_break_is_given_back_whole(tmp_path):
    """A paste arriving as the box is up begins with a line break: the break is
    part of the paste, not the Enter that closes the box.  The box closes and
    the whole paste goes into the text, so the first row of the file is blank
    and the pasted word stands on the second."""
    s, desk = editor(tmp_path, "callback-says:1@1")
    with s:
        desk.ask()
        assert wait_screen(s, SAID), shown(s)
        s.burst(PASTE_START + "\nabc" + PASTE_END)
        assert wait_until(s, lambda: "abcint main" in shown(s), 10, what="the pasted word"), shown(s)
        rows = shown(s).split("\n")
        title = next(y for y, line in enumerate(rows) if " t.c " in line)
        assert "abcint main" in rows[title + 2], "the line break of the paste was lost:\n" + "\n".join(rows[:8])


def test_an_error_said_by_a_paint_replay_opens_at_the_turn(tmp_path):
    """T-err-4: the same from a paint replay."""
    s, desk = editor(tmp_path, "callback-says:5@1")
    with s:
        desk.ask()
        assert wait_screen(s, SAID), "no box opened:\n%s" % shown(s)
        trace = desk.text()
        assert in_order(trace, KEPT, TURN_NOTICE, BOX), trace
        assert UNDER_REPLAY not in trace and UNDER_CALLBACK not in trace, trace
        close_box(s, desk)


SEAM_MESSAGE = "test callback says kind=2 answer=89"       # the Ok box said from a callback answered 'Y' at once


def close_message(s, desk):
    """A kept notice is the box nobody asked for: Return closes it after its second."""
    close_box(s, desk)


def test_slow_typing_through_a_kept_notice_keeps_every_letter_of_kind_2(tmp_path):
    """T-msg-3: a notice told after the second letter of "go ok now", typed a
    key every 0.4 s: the "o" of "ok" must not close it unread, and the file
    holds every letter."""
    s, desk = editor(tmp_path, "callback-says:2@1")
    with s:
        s.key("go", delay=0.1)
        desk.ask()
        for letter in " ok now":
            s.key(letter, delay=0.4)
        assert wait_until(s, lambda: "go ok now" in shown(s), 20, what="the whole text"), shown(s)


def test_an_enter_as_soon_as_a_kept_notice_is_up_does_not_close_it(tmp_path):
    """T-msg-4: the Return typed at once is the user's, not the answer."""
    s, desk = editor(tmp_path, "callback-says:2@1")
    with s:
        desk.ask()
        assert wait_screen(s, SAID), shown(s)
        s.key(RETURN, delay=0.1)
        assert SAID in shown(s), "an Enter at once closed the notice unread:\n" + shown(s)


def test_a_notice_said_by_a_callback_opens_at_the_turn(tmp_path):
    """T-msg-1: e_message(0, ...) told by a timer is kept and shown at the
    turn, as the wrapped box it is; the seam's call came back with its own
    'Y' before the box, and no box opened inside the callback."""
    s, desk = editor(tmp_path, "callback-says:2@1")
    with s:
        desk.ask()
        assert wait_screen(s, SAID), "no box opened:\n%s" % shown(s)
        trace = desk.text()
        assert in_order(trace, KEPT, SEAM_MESSAGE, TURN_NOTICE), trace
        assert UNDER_CALLBACK not in trace and UNDER_REPLAY not in trace, trace
        close_message(s, desk)
        assert wait_until(s, lambda: SAID not in shown(s), 10, what="the box to close"), shown(s)


def test_a_notice_said_under_a_dialog_waits_for_it_to_close(tmp_path):
    """T-msg-2: no box over the Find dialog, a letter typed in its field is in
    it, and the notice opens when the dialog is closed."""
    s, desk = editor(tmp_path, "callback-says:2@3")
    with s:
        s.key(F4)
        assert wait_screen(s, "Find"), shown(s)
        desk.ask()
        assert wait_trace(s, desk.trace, KEPT), desk.text()
        assert SAID not in "\n".join(s.display(drain=1.0)), shown(s)
        s.key("Z")
        assert "Z" in shown(s), shown(s)
        s.key(ESC)
        assert wait_screen(s, SAID), "the box did not open after the dialog:\n%s" % shown(s)
        assert UNDER_CALLBACK not in desk.text(), desk.text()
        close_message(s, desk)


@pytest.mark.parametrize("answer", ["y", "n", ESC])
def test_a_serious_error_in_a_callback_still_ends_the_editor(tmp_path, answer):
    """T-err-5: "Serious Error" opens at once, the save question of an edited
    window is asked, and the editor exits with code 1 whatever is answered
    (Yes, No or Cancel); what was answered is still done.  It is told under
    a dialog (4@3), where an error sent through the gate would stay kept: the
    box must open at once."""
    s, desk = editor(tmp_path, "callback-says:4@3")
    with s:
        s.key("x")
        s.key(F4)
        assert wait_screen(s, "Find"), shown(s)
        desk.ask()
        assert wait_screen(s, "Serious"), shown(s)
        assert "an error box" in desk.text() and KEPT not in desk.text(), desk.text()
        s.key(RETURN)
        assert wait_screen(s, SAVE_QUESTION), "no save question:\n%s" % shown(s)
        s.key(answer)
        assert s.ended_within(END_S) == 1, shown(s)
        saved = (tmp_path / "t.c").read_text().startswith("x")
        assert saved == (answer == "y"), "the answer was not done"


def test_a_serious_error_with_nothing_unsaved_still_exits_with_1(tmp_path):
    """Nothing changed: no save question, and the editor still leaves with 1."""
    s, desk = editor(tmp_path, "callback-says:4@1")
    with s:
        desk.ask()
        assert wait_screen(s, "Serious"), shown(s)
        s.key(RETURN)
        assert s.ended_within(END_S) == 1, shown(s)


def test_a_kept_notice_is_printed_when_a_signal_ends_the_editor(tmp_path):
    """T-err-6: a notice kept under an open dialog, then SIGTERM: its text is
    on the terminal after the editor is gone."""
    s, desk = editor(tmp_path, "callback-says:1@3")
    with s:
        s.key(F4)
        assert wait_screen(s, "Find"), shown(s)
        desk.ask()
        assert wait_trace(s, desk.trace, KEPT), desk.text()
        os.kill(s.proc.pid, signal.SIGTERM)
        s.ended_within(SIGTERM_END_S)
        assert SAID in shown(s), shown(s)


def test_quitting_in_the_burst_of_a_kept_notice_asks_the_save_question_at_once(tmp_path):
    """T-err-6b: Alt-X typed in the same burst as the notice is the user's
    key: the save question comes first, at once, and the notice is not lost:
    its box opens when the question is answered."""
    s, desk = editor(tmp_path, "callback-says:1@1")
    with s:
        s.key("x")
        type_as_the_notice_is_said(s, desk, ALT_X)
        assert wait_screen(s, SAVE_QUESTION), shown(s)
        s.key(ESC)
        assert wait_screen(s, SAID), shown(s)
        s.key(ESC)


def test_a_second_serious_error_ends_without_a_second_box(tmp_path):
    """T-err-7: one "Serious Error" box; a second one told while it is up
    exits with both causes, the first first, the .ESV file on the disk, and
    opens no second box.  The two errors have different words, and the row
    reads what the terminal was given after the editor left."""
    s, desk = editor(tmp_path, "callback-says:4@1,callback-says-again:4@3")
    with s:
        s.key("x")
        desk.ask()
        assert s.ended_within(END_S) == 1, desk.text()
        assert desk.text().count(BOX) == 1, desk.text()
        out = printed_after_exit(s)
        assert SAID in out and SAID_AGAIN in out, out
        assert out.index(SAID) < out.index(SAID_AGAIN), out
        assert (tmp_path / "t.c.ESV").exists(), "the window was not saved"


TITLE_SEIZED = "OWNED"
HOSTILE_NAME = "a \033]0;%s\007\033[31m b.c" % TITLE_SEIZED


def test_a_file_name_with_control_bytes_is_told_without_them_when_a_signal_ends_the_editor(tmp_path):
    """A signal ends the editor with a changed file open: the line that says
    the file was saved names it, and a name that holds a title-setting
    sequence must not act on the user's terminal.  The title stays what it
    was and the escape is shown, not obeyed."""
    with WpeSession(str(tmp_path), SEED, filename=HOSTILE_NAME) as s:
        s.key("x")
        os.kill(s.proc.pid, signal.SIGTERM)
        s.ended_within(SIGTERM_END_S)
        assert s.screen.title != TITLE_SEIZED, "the file's name set the terminal's title"
        out = printed_after_exit(s)
        # the folder's length says where the terminal cuts the line, also inside a word
        assert pane_says(out, "saved!") and pane_says(out, "^["), out


def test_sigterm_under_a_serious_error_prints_its_reason(tmp_path):
    """The serious box is up and SIGTERM ends the editor: the reason is on the
    terminal, and the window was saved."""
    s, desk = editor(tmp_path, "callback-says:4@1")
    with s:
        s.key("x")
        desk.ask()
        assert wait_screen(s, "Serious"), shown(s)
        os.kill(s.proc.pid, signal.SIGTERM)
        s.ended_within(SIGTERM_END_S)
        assert SAID in printed_after_exit(s), shown(s)
        assert (tmp_path / "t.c.ESV").exists(), "the window was not saved"


def test_a_kept_text_with_control_bytes_reaches_the_terminal_as_escapes(tmp_path):
    """An error's text holds an OSC title and a colour sequence; it is printed
    when SIGTERM ends the editor: the terminal's title and colour are not
    touched, and the text is shown with the bytes written out."""
    s, desk = editor(tmp_path, "callback-says:6@3")
    with s:
        s.key(F4)
        assert wait_screen(s, "Find"), shown(s)
        desk.ask()
        assert wait_trace(s, desk.trace, KEPT), desk.text()
        os.kill(s.proc.pid, signal.SIGTERM)
        s.ended_within(SIGTERM_END_S)
        assert "OWNED" not in (s.screen.title or ""), s.screen.title
        assert "^[" in shown(s), shown(s)


@pytest.mark.parametrize("where", ["file-manager", "project-list", "empty-desk"])
def test_a_notice_opens_with_a_panel_in_front(tmp_path, where):
    """The box opens over the File Manager, a project list and the empty desk
    with no key pressed.  Each reads its keys in a slot of its own, so the
    seam speaks at k = 2 (k = 3 on the empty desk: the bar's highlight and
    its key read)."""
    s, desk = editor(tmp_path, "callback-says:1@3" if where == "empty-desk"
                     else "callback-says:1@2")
    with s:
        put_in_front(s, where)
        desk.ask()
        assert wait_screen(s, SAID), "no box opened:\n%s\n%s" % (shown(s), desk.text())
        s.key(ESC)


KEY_GAP_S = 0.4                 # one letter every 400 ms: longer than the pause
HINT = "Esc closes this; Enter, after a second"
F2 = "\033OQ"                   # save
CTRL_K = "\x0b"                 # a prefix key: its letter comes next
RIGHT = "\033[C"


def type_slowly(s, text, desk=None, ask_after=None):
    """One letter every KEY_GAP_S, whatever the wait scale; the notice is told
    after the letter number @ask_after."""
    for i, ch in enumerate(text):
        os.write(s.input_fd, typed_bytes(ch, s.typing_codec))
        s._read_for(KEY_GAP_S, KEY_GAP_S * 10)
        if desk is not None and i + 1 == ask_after:
            desk.ask()


def row_text(s, needle):
    """The first screen row that holds @needle, or None."""
    for line in s.display(drain=0):
        if needle in line:
            return line
    return None


def test_slow_typing_through_a_notice_keeps_every_letter(tmp_path):
    """Typing at one letter every 400 ms with an error told after the third:
    the box opens in a pause, the next letter closes it and goes into the
    text, and the window holds every letter in order.  The error is still
    readable: Messages has its line."""
    s, desk = editor(tmp_path, "callback-says:1@1")
    with s:
        type_slowly(s, "go now", desk, ask_after=3)
        assert wait_screen(s, "go now"), "letters were lost:\n%s\n%s" % (shown(s), desk.text())
        assert "notice box stepped aside for a key" in desk.text(), desk.text()
        assert SAID in shown(s), "the error is not readable:\n%s" % shown(s)


def test_the_box_says_what_closes_it(tmp_path):
    """The words are true from the first moment: Esc closes the box at once and
    Enter only after its second, which the next row shows."""
    s, desk = editor(tmp_path, "callback-says:1@1")
    with s:
        desk.ask()
        assert wait_screen(s, HINT), shown(s)
        assert "Any key" not in shown(s), shown(s)
        s.key(ESC)
        assert wait_until(s, lambda: SAID not in shown(s), 20, what="Esc to close the box"), shown(s)


@pytest.mark.parametrize("key", ["o", "Z"])
def test_a_letter_closes_the_box_and_is_typed(tmp_path, key):
    """A letter that comes after the box opened (a held key) closes it and
    goes into the text, whatever the letter is; the error is in Messages."""
    s, desk = editor(tmp_path, "callback-says:1@1")
    with s:
        desk.ask()
        assert wait_screen(s, SAID), shown(s)
        s.key(key)
        assert wait_screen(s, key + "int main"), shown(s)
        assert "notice box stepped aside for a key" in desk.text(), desk.text()


def test_a_return_inside_the_boxs_second_does_not_close_it_and_one_after_does(tmp_path):
    """A box nobody asked for does not take an Enter from a user who had it on
    the screen for less than a second with no key (a held Return, a double press,
    a key typed as it opened): the box stays and the Enter is not given to the
    text.  After the second with no key, Return closes it and is used up."""
    s, desk = editor(tmp_path, "callback-says:1@1")
    with s:
        desk.ask()
        assert wait_screen(s, SAID), shown(s)
        s.key(RETURN)                                   # the box is just up: inside its second
        assert wait_until(s, lambda: KEPT_SHUT in desk.text(), 20, what="the editor's line"), desk.text()
        assert SAID in shown(s), "a Return inside the second closed the box:\n" + shown(s)
        assert wait_until(s, lambda: box_is_quiet(desk), 20, what="the second with no key"), desk.text()
        s.key(RETURN)
        assert row_text(s, "int main") is not None and SAID not in "\n".join(
            line for line in s.display(drain=0.5)[:5]), shown(s)
        assert "stepped aside" not in desk.text(), desk.text()


def test_f2_under_the_box_saves(tmp_path):
    """F2 closes the box and does what it does without the box: the file is
    saved."""
    s, desk = editor(tmp_path, "callback-says:1@1")
    with s:
        s.key("x")
        desk.ask()
        assert wait_screen(s, SAID), shown(s)
        assert not on_disk(tmp_path / "t.c", "x"), "saved before F2"
        s.key(F2)
        assert wait_until(s, lambda: on_disk(tmp_path / "t.c", "x"),
                          what="F2 to save the file"), "F2 did not save"


def test_alt_x_under_the_box_asks_to_save(tmp_path):
    """Alt-X closes the box and quits: the editor asks to save, and the error
    is not lost."""
    s, desk = editor(tmp_path, "callback-says:1@1")
    with s:
        s.key("x")
        desk.ask()
        assert wait_screen(s, SAID), shown(s)
        s.key(ALT_X)
        assert wait_screen(s, SAVE_QUESTION), shown(s)
        s.key(ESC)


def test_a_prefix_under_the_box_is_a_prefix(tmp_path):
    """Ctrl-K closes the box and starts its prefix: the letter after it is
    the prefix's, not typed into the text."""
    s, desk = editor(tmp_path, "callback-says:1@1")
    with s:
        desk.ask()
        assert wait_screen(s, SAID), shown(s)
        s.key(CTRL_K)
        s.key("b")
        assert row_text(s, "int main") is not None, shown(s)
        assert row_text(s, "bint main") is None, shown(s)


def test_an_arrow_under_the_box_moves_the_cursor(tmp_path):
    """An arrow closes the box and moves the cursor as it would have."""
    s, desk = editor(tmp_path, "callback-says:1@1")
    with s:
        before = cursor_column(s)
        desk.ask()
        assert wait_screen(s, SAID), shown(s)
        s.key(RIGHT)
        assert cursor_column(s) == before + 1, (before, shown(s))


def cursor_column(s):
    """The column the status row of the window shows, as an int."""
    for line in s.display(drain=0.3):
        found = re.search(r"\b\d+:(\d+)\b", line)
        if found:
            return int(found.group(1))
    return -1


def on_disk(path, text):
    """Does the file start with @text now?"""
    try:
        return path.read_text().startswith(text)
    except OSError:
        return False


def test_a_burst_of_errors_gives_one_box_and_the_rest_go_to_messages(tmp_path):
    """Four errors told at once and a key typed: one box, closed by the key,
    which goes into the text; the other three are in Messages and the status
    row counts them, with no further box."""
    s, desk = editor(tmp_path, "callback-says:7@1")
    with s:
        desk.ask()
        assert wait_screen(s, "said burst 1"), shown(s)
        s.key("z")
        assert wait_screen(s, "(and 3 more, in Messages)"), shown(s)
        assert wait_screen(s, "zint main"), shown(s)
        disp = "\n".join(s.display(drain=1.0))
        assert "said burst 2" in disp and "said burst 4" in disp, disp
        assert desk.text().count(BOX) == 1, desk.text()


def test_a_burst_of_errors_and_ok_notices_gives_one_box_and_the_rest_go_to_messages(tmp_path):
    """An error, a notice, an error and a notice told at once and a key typed:
    one box, the one path of both kinds, closed by the key which goes into the
    text; the other three are in Messages and the status row counts them."""
    s, desk = editor(tmp_path, "callback-says:10@1")
    with s:
        desk.ask()
        assert wait_screen(s, "said burst 1"), shown(s)
        s.key("z")
        assert wait_screen(s, "(and 3 more, in Messages)"), shown(s)
        assert wait_screen(s, "zint main"), shown(s)
        disp = "\n".join(s.display(drain=1.0))
        assert "said burst 2" in disp and "said burst 101" in disp and "said burst 102" in disp, disp
        assert desk.text().count(BOX) == 1, desk.text()


def test_quitting_in_the_burst_of_a_kept_ok_notice_asks_the_save_question_at_once(tmp_path):
    """The Alt-X typed in the same burst as an Ok notice is the user's key:
    the save question comes first, and the notice opens when it is answered."""
    s, desk = editor(tmp_path, "callback-says:2@1")
    with s:
        s.key("x")
        type_as_the_notice_is_said(s, desk, ALT_X)
        assert wait_screen(s, SAVE_QUESTION), shown(s)
        s.key(ESC)
        assert wait_screen(s, SAID), shown(s)
        s.key(ESC)


LONG_START = "The project file"
LONG_REASON = "Permission denied"


@pytest.mark.parametrize("cols", [80, 40])
def test_a_kept_ok_notice_too_wide_for_the_screen_is_shown_whole_wrapped_by_words(tmp_path, cols):
    """A notice that ends in its reason, wider than the screen, is wrapped over
    the rows of its box as a message is: the start, the end of the path and the
    reason are all on the screen, at 80 and at 40 columns."""
    s, desk = editor(tmp_path, "callback-says:11@1", cols=cols)
    with s:
        desk.ask()
        assert wait_screen(s, LONG_START), shown(s)
        box = shown(s)
        assert LONG_REASON in box, "the reason at the end of the notice was cut off:\n" + box
        assert "demo.prj" in box, "the end of the path was left out:\n" + box
        assert "..." not in box, "words were left out of a notice the screen has rows for:\n" + box
        close_box(s, desk)


def test_quitting_in_the_burst_of_a_wide_ok_notice_keeps_its_reason(tmp_path):
    """Alt-X typed in the burst of an Ok notice too wide for the screen, with
    nothing unsaved: the editor is left with the notice in its box, wrapped, so
    the reason at its end is read."""
    s, desk = editor(tmp_path, "callback-says:11@1")
    with s:
        type_as_the_notice_is_said(s, desk, ALT_X)
        assert wait_screen(s, LONG_START), shown(s)
        assert LONG_REASON in shown(s), "the reason was cut off at quit:\n" + shown(s)


def _ok_is_inside_the_frame(rows):
    """The OK button's row is followed by the box's bottom border before the bottom row (the last one,
    which under a box names the box's own keys and no key of the window behind it)."""
    ok = [i for i, r in enumerate(rows) if " OK " in r]
    if not ok:
        return False
    border = [i for i, r in enumerate(rows) if i > ok[0] and "mqq" in r]
    return bool(border) and border[0] < len(rows) - 1


# The editor's grid is never narrower than 30 columns (a terminal of 20 gets a grid of 30, clipped by the
# terminal), so 30x6 is the smallest screen a box can be read on.
@pytest.mark.parametrize("size", [(40, 10), (30, 10), (30, 6)], ids=lambda z: "%dx%d" % z)
def test_a_kept_ok_notice_on_a_small_screen_keeps_both_ends_and_its_buttons_inside(tmp_path, size):
    """With room for one or two rows of words the start and the end stay (the
    reason is at the end), the OK button and the hint are inside the frame, and
    Esc leaves the whole notice in Messages."""
    s, desk = editor(tmp_path, "callback-says:11@1", cols=size[0], rows=size[1])
    with s:
        desk.ask()
        assert wait_until(s, lambda: BOX in desk.text(), 20, what="the box"), desk.text()
        s._drain(0.6)
        box = shown(s)
        assert "The" in box and "denied" in box, "both ends are not shown:\n" + box
        if size[1] >= 10:
            assert _ok_is_inside_the_frame(s.display()), "OK is not inside the frame:\n" + box
        s.key(ESC)
        def messages_written_after_the_box():
            text = desk.text()
            return 'paint written "Messages"' in text[text.rfind("modal leave depth=0"):]
        assert wait_until(s, messages_written_after_the_box, 10, what="the whole notice in Messages"), \
            desk.text()[-900:]


def test_a_kept_ok_notice_with_a_line_break_is_one_line_in_messages(tmp_path):
    """A line break in a notice is a break of the box's rows; what the status row
    and Messages keep is one line."""
    s, desk = editor(tmp_path, "callback-says:13@1")
    with s:
        desk.ask()
        assert wait_screen(s, "first line of a notice"), shown(s)
        s.key("z")
        assert wait_until(s, lambda: "first line of a notice second line of it" in shown(s), 20,
                          what="the notice as one line"), shown(s)


def test_a_kept_ok_notice_closed_by_a_letter_is_whole_in_messages(tmp_path):
    """A letter closes the box unread and goes into the text: Messages holds the
    notice whole, the reason included."""
    s, desk = editor(tmp_path, "callback-says:11@1")
    with s:
        desk.ask()
        assert wait_screen(s, LONG_START), shown(s)
        s.key("z")
        assert wait_until(s, lambda: LONG_REASON in shown(s) and LONG_START in shown(s), 20,
                          what="the whole notice in Messages"), shown(s)
        assert "Messages" in shown(s), shown(s)


def test_a_burst_past_the_store_says_how_many_were_left_out(tmp_path):
    """Twelve errors told at once: the store keeps eight and says "4 more
    messages could not be kept" in a box of its own after the last of them."""
    s, desk = editor(tmp_path, "callback-says:8@1")
    with s:
        desk.ask()
        for _ in range(12):
            if wait_screen(s, "could not be kept", 3):
                break
            s.key(ESC)
        assert "4 more messages could not be kept" in shown(s), shown(s)
        s.key(ESC)


def test_alt_x_under_a_stream_of_errors_reaches_the_save_question(tmp_path):
    """A different error every round of the loop and Alt-X: the editor shows
    only what was kept when Alt-X was pressed, then asks to save."""
    s, desk = editor(tmp_path, "callback-says:9@1")
    with s:
        s.key("x")
        desk.ask()
        assert wait_screen(s, "said burst"), shown(s)
        s.key(ALT_X)
        for _ in range(MOST_BOXES_AT_QUIT):
            if SAVE_QUESTION in shown(s):
                break
            s.key(RETURN)
        assert SAVE_QUESTION in shown(s), shown(s)
        s.key(ESC)


def printed_after_exit(s):
    """What the editor wrote to the terminal after it gave the screen back:
    the rows below the last window frame, never the box left on the screen."""
    lines = s.display(drain=0)
    frames = [i for i, line in enumerate(lines) if "mqq" in line]
    start = frames[-1] + 1 if frames else 0
    return " ".join(" ".join(lines[start:]).split())
