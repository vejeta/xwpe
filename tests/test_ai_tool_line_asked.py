"""What the user is asked to allow was shown to them to its last byte.

Under the `ask` dial a command the pane cannot hold whole is asked in the
paging box: its title says how many bytes the request has, PgUp and PgDn move
through it, and y (or Enter) is taken only after the last row has been on the
screen.  n, Esc and the close glyph deny at any page.  A request that fits the
pane is asked in the pane, whole, as before.  The rows drive `wpe` with the
mock backend and read the screen the way a user does.
"""

import pytest
from build_config import requires
from wpe_driver import WpeSession, ALT, expect_until, wait_until

SEED = "int main(void){return 0;}\n"
TURN_POLL_S = 20
SETTLE_S = 0.8
AGENT_KEY = "g"
BIG_SCREEN = (200, 60)
SMALL_SCREEN = (80, 30)
PGDN = "\033[6~"
MAX_PAGES = 12            # a 3000-byte command needs two pages at 80x30
Y_BURST = 50              # a held key repeats this often within a second
TAIL = "ZQXTAIL"
HEAD = "HEADWORD"
BOX_SETTLED = "box approve settled"


pytestmark = requires("enable-ai")


def _trace(tmp_path):
    t = tmp_path / "ai.trace"
    return t.read_text(errors="replace") if t.exists() else ""


def _env(tmp_path, reply, **more):
    env = {
        "XWPE_AI_ENABLE": "1",
        "XWPE_AI_BACKEND": "mock",
        "XWPE_AI_MOCK_REPLY": reply,
        "XWPE_AI_POLICY": "ask",
        "XWPE_AI_TRACE": str(tmp_path / "ai.trace"),
        "XWPE_UI_TRACE": str(tmp_path / "ui.trace"),
    }
    env.update(more)
    return env


def _strays(tmp_path):
    """The lines the screen's owner wrote for a paint that reached the screen
    from under the question box."""
    t = tmp_path / "ui.trace"
    text = t.read_text(errors="replace") if t.exists() else ""
    return [line for line in text.splitlines() if "paint stray" in line]


def _command(tmp_path, total):
    """A shell line of `total` bytes: HEADWORD first, ZQXTAIL written last."""
    head = "printf A > %s/%s" % (tmp_path, HEAD)
    tail = "; printf B > %s/%s" % (tmp_path, TAIL)
    return head + "; true" * ((total - len(head) - len(tail)) // 6) + tail


BOX_LEFT_EDGE = "x"       # the terminal's line-drawing vertical bar, as the emulator spells it
BOX_RIGHT_EDGE_COLS = 4   # the border and the scrollbar column with its space

def _letters(screen):
    """The screen with everything but letters and digits dropped: a word the
    box wrapped across two rows (a continuation mark and the borders between
    the halves) still reads as one.  The borders of a box row are cut off
    first, since the emulator draws them with letters."""
    kept = []
    for line in screen.split("\n"):
        if line.startswith(BOX_LEFT_EDGE):
            line = line[1:-BOX_RIGHT_EDGE_COLS]
        kept.append(line)
    return "".join(ch for ch in "".join(kept) if ch.isalnum())


def _screen(s):
    return "\n".join(s.display(drain=0))


def _asked(tmp_path, s, cmd):
    s.key(ALT.AI)
    s.key(AGENT_KEY, delay=0.6)
    s.key("go")
    s.key("\r", delay=1.0)
    expect_until(s, lambda: "APPROVE?" in _screen(s) or BOX_SETTLED in _trace(tmp_path),
                 TURN_POLL_S, "the question")


def _session(tmp_path, cmd, size, **more):
    reply = "TOOL run_command %s@@TURN@@DONE ok" % cmd
    return WpeSession(str(tmp_path), SEED, env_extra=_env(tmp_path, reply, **more),
                      cols=size[0], rows=size[1])


def _finish(tmp_path, s):
    expect_until(s, lambda: "agent done" in _trace(tmp_path), TURN_POLL_S, "agent done")
    s._drain(SETTLE_S)


def _page_to_tail(s):
    """PgDn until the tail word is on the screen; return how many pages it took."""
    for pages in range(MAX_PAGES):
        if TAIL in _letters(_screen(s)):
            return pages
        s.key(PGDN, delay=0.5)
    return MAX_PAGES


# @scenario SC-ai-tool-line-A1
def test_A1_the_tail_of_a_784_byte_command_is_on_the_screen_before_y(tmp_path):
    cmd = _command(tmp_path, 784)
    with _session(tmp_path, cmd, BIG_SCREEN) as s:
        _asked(tmp_path, s, cmd)
        screen = _letters(_screen(s))
        s.key("y")
        _finish(tmp_path, s)
    assert HEAD in screen and TAIL in screen, \
        "asked with part of the command off screen (head %s, tail %s)" % (HEAD in screen, TAIL in screen)
    assert (tmp_path / TAIL).exists(), "y did not run the command that was shown whole"


READ_FIRST = "Read to the end first: PgDn"
KEY_ROW_CLOSED = "not shown: PgDn"       # the box's bottom row while a part of the command is not shown


def _without_key_row(screen):
    """The screen without the box's bottom row, which may answer a key with a word."""
    return [row for row in screen.splitlines() if KEY_ROW_CLOSED not in row]


# @scenario SC-ai-tool-line-A2
def test_A2_y_before_the_last_page_runs_nothing_and_y_after_it_runs_all(tmp_path):
    cmd = _command(tmp_path, 3000)
    with _session(tmp_path, cmd, SMALL_SCREEN) as s:
        _asked(tmp_path, s, cmd)
        expect_until(s, lambda: BOX_SETTLED in _trace(tmp_path), TURN_POLL_S, BOX_SETTLED)
        first = _screen(s)
        assert "Allow this command? (%d bytes)" % len(cmd) in first, \
            "the box title lacks the byte count:\n" + first
        assert "not shown: PgDn" in first, "the key row does not say the end is not shown:\n" + first
        assert TAIL not in _letters(first), "the whole command fits one page; the row proves nothing"
        s.key("y" * Y_BURST, delay=0.8)
        s.key("\r", delay=0.8)
        after = _screen(s)
        assert READ_FIRST in after, "the key row does not say what helps:\n" + after
        assert "in a second" not in after, "another y in a second would not help:\n" + after
        assert _without_key_row(after) == _without_key_row(first), \
            "a y before the last page moved the box or closed it:\n" + after
        assert KEY_ROW_CLOSED in after, "the key row no longer says that the end is not shown:\n" + after
        assert not (tmp_path / HEAD).exists() and not (tmp_path / TAIL).exists(), "y ran an unread command"
        pages = _page_to_tail(s)
        assert pages < MAX_PAGES, "PgDn never reached the tail:\n" + _screen(s)
        s.key("y")
        _finish(tmp_path, s)
    assert (tmp_path / HEAD).exists() and (tmp_path / TAIL).exists(), "y at the end did not run the command"
    assert _strays(tmp_path) == [], "something painted under the question box"


# @scenario SC-ai-tool-line-A2
def test_A2_a_page_turns_right_behind_a_key_the_box_does_not_know(tmp_path):
    """Ctrl-T says nothing to the box; the PgDn right behind it answers nothing either, so it turns the page."""
    cmd = _command(tmp_path, 3000)
    with _session(tmp_path, cmd, SMALL_SCREEN) as s:
        _asked(tmp_path, s, cmd)
        expect_until(s, lambda: BOX_SETTLED in _trace(tmp_path), TURN_POLL_S, BOX_SETTLED)
        first = _without_key_row(_screen(s))
        s.key("\x14", delay=0.05)
        s.key(PGDN, delay=0.4)
        assert _without_key_row(_screen(s)) != first, "the PgDn was lost:\n" + _screen(s)
        s.key("n", delay=0.8)
        _finish(tmp_path, s)
    assert not (tmp_path / HEAD).exists(), "a denied command ran"


HELD_PGDN = 4           # a held PgDn arrives as several presses in one write


# @scenario SC-ai-tool-line-A2
def test_A2_a_held_pgdn_leaves_the_box_whole_when_the_gate_opens(tmp_path):
    cmd = _command(tmp_path, 3000)
    with _session(tmp_path, cmd, SMALL_SCREEN) as s:
        _asked(tmp_path, s, cmd)
        expect_until(s, lambda: BOX_SETTLED in _trace(tmp_path), TURN_POLL_S, BOX_SETTLED)
        s.burst(PGDN * HELD_PGDN, delay=SETTLE_S)
        before_y = _screen(s)
        ran_before_y = (tmp_path / TAIL).exists()
        s.key("y")
        _finish(tmp_path, s)
    assert TAIL in _letters(before_y), \
        "the last page was repainted away by a pane line before y:\n" + before_y
    assert "Allow this command?" in before_y, "the box was painted over:\n" + before_y
    assert KEY_ROW_CLOSED not in before_y, "the key row is not the open one:\n" + before_y
    assert not ran_before_y, "the command ran before y"
    assert (tmp_path / TAIL).exists(), "y did not run the command shown"


# @scenario SC-ai-tool-line-A2
@pytest.mark.parametrize("answer", ["n", "\033"], ids=["n", "esc"])
@pytest.mark.parametrize("pages", [0, 1], ids=["first-page", "last-page"])
def test_A2_n_and_esc_deny_at_any_page(tmp_path, answer, pages):
    cmd = _command(tmp_path, 3000)
    with _session(tmp_path, cmd, SMALL_SCREEN) as s:
        _asked(tmp_path, s, cmd)
        expect_until(s, lambda: BOX_SETTLED in _trace(tmp_path), TURN_POLL_S, BOX_SETTLED)
        if pages:
            assert _page_to_tail(s) < MAX_PAGES
        s.key(answer, delay=0.8)
        _finish(tmp_path, s)
    assert not (tmp_path / HEAD).exists() and not (tmp_path / TAIL).exists(), "a denied command ran"


# @scenario SC-ai-tool-line-A2
def test_A2_a_resize_keeps_what_was_seen_and_y_waits_for_the_rest(tmp_path):
    cmd = _command(tmp_path, 3000)
    with _session(tmp_path, cmd, SMALL_SCREEN) as s:
        _asked(tmp_path, s, cmd)
        expect_until(s, lambda: BOX_SETTLED in _trace(tmp_path), TURN_POLL_S, BOX_SETTLED)
        s.resize(SMALL_SCREEN[0] - 6, SMALL_SCREEN[1])
        s.key("y", delay=0.8)
        assert not (tmp_path / TAIL).exists(), "y after a resize ran a command whose end was never shown"
        assert _page_to_tail(s) < MAX_PAGES
        s.key("n", delay=0.5)
        _finish(tmp_path, s)


# @scenario SC-ai-tool-line-A5
def test_A5_a_600_byte_web_query_is_whole_before_y(tmp_path):
    query = "HEADWORD " + "alpha " * 95 + "ZQXTAIL"
    reply = "TOOL web_search %s@@TURN@@DONE ok" % query
    with WpeSession(str(tmp_path), SEED,
                    env_extra=_env(tmp_path, reply, XWPE_AI_WEB="1"),
                    cols=BIG_SCREEN[0], rows=BIG_SCREEN[1]) as s:
        _asked(tmp_path, s, query)
        screen = _letters(_screen(s))
        s.key("n", delay=0.8)
        _finish(tmp_path, s)
    assert "HEADWORD" in screen and "ZQXTAIL" in screen, \
        "the query was asked about with part of it off screen"


# @scenario SC-ai-tool-line-A6
def test_A6_the_box_draws_the_characters_above_ascii_the_command_holds(tmp_path):
    cmd = "printf A > %s/%s; echo café 中文 end; %s" % (tmp_path, HEAD, "true; " * 500)
    with _session(tmp_path, cmd, SMALL_SCREEN) as s:
        _asked(tmp_path, s, cmd)
        expect_until(s, lambda: BOX_SETTLED in _trace(tmp_path), TURN_POLL_S, BOX_SETTLED)
        screen = _screen(s)
        s.key("n", delay=0.8)
        _finish(tmp_path, s)
    assert "café 中文 end" in screen, \
        "the box counted a row as shown with its non-ASCII characters left blank:\n" + screen


# @scenario SC-ai-tool-line-A3
@requires("enable-ai-agent-host")
def test_A3_a_hosted_engine_command_is_read_to_its_end_before_y_allows_it(tmp_path):
    from test_ai_host_dial_and_interrupt import MOCK_PERM, _perm_env
    cmd = _command(tmp_path, 3000)
    mock =tmp_path / "mock_perm.py"
    mock.write_text(MOCK_PERM % {"tool": "Bash", "input": '{"command": %r}' % cmd})
    trace = tmp_path / "h.trace"
    env = _perm_env(tmp_path, mock, trace, policy="ask")
    env["XWPE_AI_TRACE"] = str(tmp_path / "ai.trace")
    with WpeSession(str(tmp_path), SEED, env_extra=env, filename="t.c",
                    cols=SMALL_SCREEN[0], rows=SMALL_SCREEN[1]) as s:
        s._drain(0.5)
        s.key(ALT.AI)
        s.key(AGENT_KEY)
        s._drain(0.5)
        s.key("use the tool")
        s.key("\r", delay=0.8)
        expect_until(s, lambda: BOX_SETTLED in _trace(tmp_path), TURN_POLL_S, BOX_SETTLED)
        first = _screen(s)
        s.key("y" * Y_BURST, delay=0.8)
        assert not (tmp_path / "perm_resp.txt").exists(), "y answered before the end of the command was shown"
        assert _page_to_tail(s) < MAX_PAGES, "PgDn never reached the end of the command:\n" + _screen(s)
        s.key("y", delay=1.0)
        expect_until(s, lambda: (tmp_path / "perm_resp.txt").exists(), TURN_POLL_S, "the engine's answer")
    assert "Allow this request?" in first, first
    resp = (tmp_path / "perm_resp.txt").read_text().replace(" ", "")
    assert '"behavior":"allow"' in resp, resp
