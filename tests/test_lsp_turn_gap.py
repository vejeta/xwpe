"""The language server is read while an answer's box is up, and a key typed
between an answer and its turn is handled first.

Both rows use the stand-in `clangd` of test_lsp_on_the_loop.py (imported, not
copied).  The editor's own wire trace (XWPE_LSP_TRACE) says when a message
of the server was read: a line `id=<n> method=-` is a response read, and
`SEND id=<n>] <method>` names the request it answers.
"""
import re

import pytest

import gui_owner
from wpe_driver import ALT, WpeSession
import test_ai_stall_keys as A
import test_lsp_on_the_loop as L
from test_lsp_on_the_loop import lsp_modal_stray_guard  # noqa: F401 (autouse: every row)

REFS = "textDocument/references"
HOVER = "textDocument/hover"
WIRE = "lsp-wire.trace"
TIP_UP_S = 10
READ_SETTLE_S = 3.0               # an idle editor reads a ready answer sooner
PLAIN_MARK = "zq"


def _env(tmp_path, hold):
    env = L._server_env(tmp_path, hold)
    env["XWPE_LSP_TRACE"] = str(tmp_path / WIRE)
    env["XWPE_UI_TRACE"] = str(tmp_path / UI_TRACE)
    return env


UI_TRACE = "ui.trace"


def _ui_trace(tmp_path):
    return L._read(str(tmp_path / UI_TRACE))


def _wire(tmp_path):
    return L._read(str(tmp_path / WIRE))


def _id_of(tmp_path, method):
    """The id the editor gave its request for `method`, or None."""
    found = re.search(r"SEND id=(\d+)\] %s " % re.escape(method),
                      _wire(tmp_path))
    return int(found.group(1)) if found else None


def _response_read(tmp_path, method):
    """Has the editor read the server's response to its `method` request?"""
    ident = _id_of(tmp_path, method)
    if ident is None:
        return False
    return re.search(r"id=%d method=-" % ident, _wire(tmp_path)) is not None


GAVE_UP_HOVER = "%s to answer `%s`" % (L.GAVE_UP, HOVER)


PREFIX_CLOSER = "e"               # Alt-Q E with the server up: no box, no text


def _hover_answer_behind_the_prefix(w, tmp_path):
    """The hover is held and the Alt-Q prefix is up, waiting for its letter;
    the hover is released and the stand-in has answered.  The prefix is the
    box the answer waits behind: the next write closes it with a letter
    (PREFIX_CLOSER) and types the gap key behind it."""
    assert L._started(w, tmp_path), \
        "Alt-Q E should start the server:\n%s" % L._screen(w)
    assert L._ask(w, tmp_path, "h", HOVER), \
        "Alt-Q H should ask for the hover:\n%s" % L._screen(w)
    w.key(L.ALT_Q, delay=0.4)
    L._release_the_stub(tmp_path)
    assert L._answered(w, tmp_path, HOVER), \
        "the stand-in should answer once released"
    w._drain(L.SETTLE_S)
    assert L.HOVER_TEXT not in L._screen(w), \
        "the hover must wait behind the prefix:\n%s" % L._screen(w)


# @scenario SC-lsp-turn-04
def test_a_key_typed_in_the_gap_is_handled_before_the_answer(tmp_path):
    """The hover's answer waits behind the Alt-Q prefix.  One write closes
    the prefix (the letter `e`) and types two more letters (`zq`).  The
    letters reach the file (the answer, for the text before them, is dropped
    as stale) and no tooltip opens."""
    try:
        with WpeSession(str(tmp_path), L.SEED, filename="a.c", wait=1.5,
                        env_extra=_env(tmp_path, [HOVER])) as w:
            _hover_answer_behind_the_prefix(w, tmp_path)
            w.burst(PREFIX_CLOSER, PLAIN_MARK, delay=1.0)
            w._drain(L.SETTLE_S)
            w.save()
            assert PLAIN_MARK in w.text(), \
                "both letters typed in the gap should reach the file:\n%r" \
                "\n%s" % (w.text(), L._screen(w))
            assert L.HOVER_TEXT not in L._screen(w), \
                "a hover for the text before the keys must not open:\n%s" \
                % L._screen(w)
            assert w.alive(), "the editor ended"
    finally:
        L._release_the_stub(tmp_path)
        L._end_the_stub(tmp_path)


# @scenario SC-lsp-turn-05
def test_esc_in_the_gap_gives_the_ready_answer_up(tmp_path):
    """The hover's answer waits behind the prefix.  One write closes the
    prefix and types Esc.  Esc gives the ready answer up: the status row
    says so and no tooltip opens.  On the unfixed tree the answer is shown
    and Esc only dismisses its tooltip, and nothing says it was given up."""
    try:
        with WpeSession(str(tmp_path), L.SEED, filename="a.c", wait=1.5,
                        env_extra=_env(tmp_path, [HOVER])) as w:
            _hover_answer_behind_the_prefix(w, tmp_path)
            w.burst(PREFIX_CLOSER, L.ESC, delay=1.0)
            w._drain(L.SETTLE_S)
            assert L.GAVE_UP in L._screen(w), \
                "Esc should give the ready answer up and say so:\n%s" \
                % L._screen(w)
            assert GAVE_UP_HOVER in L._screen(w), \
                "the line should name the request given up:\n%s" \
                % L._screen(w)
            assert L.HOVER_TEXT not in L._screen(w), \
                "no tooltip should open:\n%s" % L._screen(w)
            assert w.alive(), "the editor ended"
    finally:
        L._release_the_stub(tmp_path)
        L._end_the_stub(tmp_path)


# @scenario SC-lsp-turn-01
def test_the_answer_behind_a_prefix_shows_when_it_closes(tmp_path):
    """Control, green on the unfixed tree: the prefix is closed with no key
    behind it and the answer that waited behind it opens its tooltip."""
    try:
        with WpeSession(str(tmp_path), L.SEED, filename="a.c", wait=1.5,
                        env_extra=_env(tmp_path, [HOVER])) as w:
            _hover_answer_behind_the_prefix(w, tmp_path)
            w.key(PREFIX_CLOSER, delay=0.6)
            assert L._wait_for(w, lambda: L.HOVER_TEXT in L._screen(w),
                               L.SAID_S), \
                "the answer kept behind the prefix should show:\n%s" \
                % L._screen(w)
            assert w.alive(), "the editor ended"
    finally:
        L._release_the_stub(tmp_path)
        L._end_the_stub(tmp_path)


# @scenario SC-lsp-turn-02
def test_the_server_is_read_once_the_tooltip_closes(tmp_path):
    """Control, green on the unfixed tree: the same run as the next row, but
    the wire trace is read after the tooltip is closed: the response is read
    then, and the list opens."""
    try:
        with WpeSession(str(tmp_path), L.SEED, filename="a.c", wait=1.5,
                        env_extra=_env(tmp_path, [REFS])) as w:
            assert L._started(w, tmp_path), \
                "Alt-Q E should start the server:\n%s" % L._screen(w)
            assert L._ask(w, tmp_path, "r", REFS), \
                "Alt-Q R should ask for the references:\n%s" % L._screen(w)
            assert L._ask(w, tmp_path, "h", HOVER), \
                "Alt-Q H should ask for the hover:\n%s" % L._screen(w)
            assert L._wait_for(w, lambda: L.HOVER_TEXT in L._screen(w),
                               TIP_UP_S), \
                "the hover's tooltip should be up:\n%s" % L._screen(w)
            L._release_the_stub(tmp_path)
            assert L._answered(w, tmp_path, REFS), \
                "the stand-in should answer once released"
            w.key(L.ESC, delay=0.6)
            assert L._wait_for(w, lambda: "2 reference(s)" in L._screen(w),
                               L.SAID_S), \
                "the list should open once the tooltip is closed:\n%s" \
                % L._screen(w)
            assert _response_read(tmp_path, REFS), \
                "the response should be read by now:\n%s" % _wire(tmp_path)
    finally:
        L._release_the_stub(tmp_path)
        L._end_the_stub(tmp_path)


TURN_LINE = "paint turn a language server's answer"
CLOSE_WINDOW = "\x17"             # ^W Close
WHEEL_DOWN = "\x1b[<65;10;10M"    # an SGR wheel step down
LONG_SEED = L.SEED + "".join("int filler_%d;\n" % n for n in range(80))
TOP_LINE = "int add(int a, int b)"


# @scenario SC-lsp-turn-01
def test_an_answer_for_an_idle_editor_is_shown_at_the_turn(tmp_path):
    """The hover is answered while the editor is idle: its tooltip opens with
    no key pressed, and the trace says the key loop's turn showed it, before
    the tooltip.  On the tree where the reader shows it there is no such
    line."""
    try:
        with WpeSession(str(tmp_path), L.SEED, filename="a.c", wait=1.5,
                        env_extra=_env(tmp_path, [])) as w:
            assert L._started(w, tmp_path), \
                "Alt-Q E should start the server:\n%s" % L._screen(w)
            assert L._ask(w, tmp_path, "h", HOVER), \
                "Alt-Q H should ask for the hover:\n%s" % L._screen(w)
            assert L._wait_for(w, lambda: L.HOVER_TEXT in L._screen(w),
                               TIP_UP_S), \
                "the tooltip should open with no key:\n%s" % L._screen(w)
            assert TURN_LINE in _ui_trace(tmp_path), \
                "the key loop's turn should have shown the answer:\n%s" \
                % _ui_trace(tmp_path)
            assert w.alive(), "the editor ended"
    finally:
        L._release_the_stub(tmp_path)
        L._end_the_stub(tmp_path)


# @scenario SC-lsp-turn-06
def test_the_window_closed_in_the_gap_opens_no_tooltip(tmp_path):
    """The hover's answer waits behind the prefix.  One write closes the
    prefix and the window (^W).  The answer is dropped, no tooltip opens and
    the editor goes on."""
    try:
        with WpeSession(str(tmp_path), L.SEED, filename="a.c", wait=1.5,
                        env_extra=_env(tmp_path, [HOVER])) as w:
            _hover_answer_behind_the_prefix(w, tmp_path)
            w.burst(PREFIX_CLOSER, CLOSE_WINDOW, delay=1.0)
            w._drain(L.SETTLE_S)
            assert L.HOVER_TEXT not in L._screen(w), \
                "no tooltip may open for a closed window:\n%s" % L._screen(w)
            assert w.alive(), "the editor ended"
    finally:
        L._release_the_stub(tmp_path)
        L._end_the_stub(tmp_path)


# @scenario SC-lsp-turn-07
def test_a_wheel_step_typed_in_the_gap_is_kept(tmp_path):
    """The hover's answer waits behind the prefix.  One write closes the
    prefix and rolls the wheel down.  The wheel step is the user's: it is
    handled first and the view scrolls; the turn's work does not drop it."""
    try:
        with WpeSession(str(tmp_path), LONG_SEED, filename="a.c", wait=1.5,
                        env_extra=_env(tmp_path, [HOVER])) as w:
            _hover_answer_behind_the_prefix(w, tmp_path)
            assert TOP_LINE in L._screen(w), \
                "the file should start at the top:\n%s" % L._screen(w)
            w.burst(PREFIX_CLOSER, WHEEL_DOWN, delay=1.0)
            w._drain(L.SETTLE_S)
            assert TOP_LINE not in L._screen(w), \
                "the wheel step typed in the gap should scroll the view:\n%s" \
                % L._screen(w)
            assert w.alive(), "the editor ended"
    finally:
        L._release_the_stub(tmp_path)
        L._end_the_stub(tmp_path)


REFUSED_ANSWER = "paint refused a language server's answer"
SHOWN_ANSWER = "lsp show kind=1"          # shown, or dropped as stale
REFUSE_FAULT = "paint-refuse"
STRAY_KEY = "z"
# The answer's arrival asks for the turn twice (the request's own told call,
# then the fd loop's read): both are refused, the key's ask is not.
ASKS_REFUSED = 2


# @scenario SC-lsp-turn-09
def test_an_answer_the_queue_refused_is_asked_again_after_a_key(tmp_path):
    """The queue refuses the first turn entry (the test knob).  The hover's
    answer is read by the fd loop and its turn is refused, so nothing shows
    it while the editor is idle.  One typed key makes the editor ask for the
    turn again, and the answer is then shown or dropped as stale, not left
    ready for ever."""
    env = _env(tmp_path, [HOVER])
    env["XWPE_TEST_FAULT"] = "%s:%d" % (REFUSE_FAULT, ASKS_REFUSED)
    try:
        with WpeSession(str(tmp_path), L.SEED, filename="a.c", wait=1.5,
                        env_extra=env) as w:
            assert L._started(w, tmp_path), \
                "Alt-Q E should start the server:\n%s" % L._screen(w)
            assert L._ask(w, tmp_path, "h", HOVER), \
                "Alt-Q H should ask for the hover:\n%s" % L._screen(w)
            L._release_the_stub(tmp_path)
            assert L._answered(w, tmp_path, HOVER), \
                "the stand-in should answer once released"
            w._drain(L.SETTLE_S)
            assert REFUSED_ANSWER in _ui_trace(tmp_path), \
                "the queue should have refused the first turn entry:\n%s" \
                % _ui_trace(tmp_path)
            assert SHOWN_ANSWER not in _ui_trace(tmp_path), \
                "nothing should show the answer before a key:\n%s" \
                % _ui_trace(tmp_path)
            w.key(STRAY_KEY, delay=0.6)
            assert L._wait_for(w, lambda: SHOWN_ANSWER in _ui_trace(tmp_path),
                               L.SAID_S), \
                "the answer should be shown or dropped after the key:\n%s" \
                % _ui_trace(tmp_path)
            assert w.alive(), "the editor ended"
    finally:
        L._release_the_stub(tmp_path)
        L._end_the_stub(tmp_path)


KEPT_FOR_TURN = "paint at turn kept the assistant keeps waiting"
POLICY_AT_TURN = "agent policy at turn keep"
KEPT_BY_KEY = "agent wait keep=1 by=key"
NOTICE_WAIT_S = 20
NOTICE_S = 3                      # the notice time at scale 1; handed scaled
NEXT_NOTICE = "agent wait notice="


def _between_keep_and_next_notice(ai):
    """The trace from the typed keep to the next notice line (a later, fair
    notice may follow it and be acted on): the stretch in which the turn
    must not act on the notice the keep answered."""
    start = ai.find(KEPT_BY_KEY)
    if start < 0:
        return ""
    stop = ai.find(NEXT_NOTICE, start)
    if stop < 0:
        return ai[start:]
    return ai[start:stop]


# @scenario SC-lsp-turn-08
@pytest.mark.skipif(not A._ai_build(), reason="wpe built without --enable-ai")
def test_a_notice_answered_in_the_gap_is_not_acted_on_at_the_turn(tmp_path):
    """The assistant's stall policy ("wait") asks for the turn while the
    Alt-Q prefix is up.  One write closes the prefix and types Alt-G W (keep
    waiting), which is handled first.  The turn then finds the notice gone
    and does nothing: no second keep by the policy at that turn."""
    srv = A._Script([("DONE ok", gui_owner.scaled(60))])
    srv.start()
    try:
        env = A._env(tmp_path, srv, XWPE_AI_STALL_POLICY="wait")
        env.update(gui_owner.product_env("XWPE_AI_STALL_NOTICE", NOTICE_S))
        env.update(L._server_env(tmp_path, []))
        env["XWPE_UI_TRACE"] = str(tmp_path / UI_TRACE)
        with WpeSession(str(tmp_path), L.SEED, filename="a.c", wait=1.5,
                        cols=A.WIDE, env_extra=env) as w:
            assert L._started(w, tmp_path), \
                "Alt-Q E should start the server:\n%s" % L._screen(w)
            A._agent(w, "go")
            w.key(L.ALT_Q, delay=0.4)
            assert L._wait_for(w, lambda: KEPT_FOR_TURN in _ui_trace(tmp_path),
                               NOTICE_WAIT_S), \
                "the policy should ask for the turn under the prefix:\n%s" \
                % _ui_trace(tmp_path)
            w.burst(PREFIX_CLOSER, ALT.AI + "w", delay=1.0)
            w._drain(L.SETTLE_S)
            ai = A._trace(tmp_path)
            assert KEPT_BY_KEY in ai, \
                "the typed Alt-G W should be handled first:\n%s" % ai
            assert POLICY_AT_TURN not in _between_keep_and_next_notice(ai), \
                "the turn must not act on a notice the user answered:\n%s" % ai
            assert w.alive(), "the editor ended"
    finally:
        srv.stop()
        L._end_the_stub(tmp_path)


# @scenario SC-lsp-turn-02
def test_the_server_is_read_while_a_tooltip_is_up(tmp_path):
    """References are held, the hover is answered and its tooltip is up; the
    references are released.  The editor reads the server's answer while the
    tooltip is up (the wire trace shows the response read), and the list
    opens once the tooltip is closed.  On the unfixed tree nothing is read
    until the tooltip closes."""
    try:
        with WpeSession(str(tmp_path), L.SEED, filename="a.c", wait=1.5,
                        env_extra=_env(tmp_path, [REFS])) as w:
            assert L._started(w, tmp_path), \
                "Alt-Q E should start the server:\n%s" % L._screen(w)
            assert L._ask(w, tmp_path, "r", REFS), \
                "Alt-Q R should ask for the references:\n%s" % L._screen(w)
            assert L._ask(w, tmp_path, "h", HOVER), \
                "Alt-Q H should ask for the hover:\n%s" % L._screen(w)
            assert L._wait_for(w, lambda: L.HOVER_TEXT in L._screen(w),
                               TIP_UP_S), \
                "the hover's tooltip should be up:\n%s" % L._screen(w)
            L._release_the_stub(tmp_path)
            assert L._answered(w, tmp_path, REFS), \
                "the stand-in should answer once released"
            w._drain(READ_SETTLE_S)
            assert L.HOVER_TEXT in L._screen(w), \
                "the tooltip should still be up:\n%s" % L._screen(w)
            assert _response_read(tmp_path, REFS), \
                "the editor should read the server while the tooltip is up:" \
                "\n%s" % _wire(tmp_path)
            w.key(L.ESC, delay=0.6)
            assert L._wait_for(w, lambda: "2 reference(s)" in L._screen(w),
                               L.SAID_S), \
                "the list should open once the tooltip is closed:\n%s" \
                % L._screen(w)
            assert w.alive(), "the editor ended"
    finally:
        L._release_the_stub(tmp_path)
        L._end_the_stub(tmp_path)
