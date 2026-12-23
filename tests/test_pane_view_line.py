"""AI pane -- the pane says where its view is, so a reader pages by it.

Each paging key (PgUp, PgDn, the arrows, the wheel) ends in one line of the
editor's UI trace, `pane view top=N bottom=M`, written after the paint was
asked: N is the transcript row on the view's first line (0 is the top of the
transcript) and M the offset that pins the input.  A row that pages back reads
that line instead of taking two equal pages for the top.

Red on a tree whose pane writes no such line: the wait for it times out.
"""
import gui_owner
from build_config import requires
from wpe_driver import WpeSession, ALT, KEY_PGUP, KEY_PGDN, pane_views, wait_screen

SEED = "int main(void){return 0;}\n"
LONG = "\n".join("line%02d" % i for i in range(30))
REPLY_S = 20
PAGES_AT_MOST = 20

pytestmark = requires("enable-ai")


def _session(tmp_path):
    env = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock", "XWPE_AI_MOCK_REPLY": LONG,
           "XWPE_AI_POLICY": "ask", "XWPE_AI_TRACE": str(tmp_path / "ai.trace"),
           "XWPE_UI_TRACE": str(tmp_path / "ui.trace")}
    return WpeSession(str(tmp_path), SEED, env_extra=env)


def _long_transcript(s):
    s.key(ALT.AI)
    s.key("a", delay=0.6)
    s.key("one")
    s.key("\r", delay=0.3)
    assert wait_screen(s, "line29", REPLY_S), "\n".join(s.display(drain=0))


def _page(s, key):
    """Send @key and wait for the pane to say where its view is; its
    (top, bottom)."""
    said = len(pane_views(s))
    s.key(key, delay=0.0)
    gui_owner.wait_for(lambda: len(pane_views(s)) > said,
                       "the pane to say where its view is", REPLY_S)
    return pane_views(s)[-1]


# @scenario SC-rows-observe-c3-1
def test_pgup_says_where_the_view_is_and_zero_is_the_top(tmp_path):
    with _session(tmp_path) as s:
        _long_transcript(s)
        tops = []
        for _ in range(PAGES_AT_MOST):
            top, bottom = _page(s, KEY_PGUP)
            tops.append(top)
            if top == 0:
                break
        again = _page(s, KEY_PGUP)
    assert tops[-1] == 0, "the pane never said it reached the top: %r" % tops
    assert tops == sorted(tops, reverse=True) and len(set(tops)) == len(tops), tops
    assert again[0] == 0, "PgUp at the top moved the view: %r" % (again,)
    assert tops[0] < bottom, "the first page up still pins the input: %r of %d" % (tops, bottom)


# @scenario SC-rows-observe-c3-1
def test_pgdn_back_to_the_input_says_the_view_is_pinned_again(tmp_path):
    with _session(tmp_path) as s:
        _long_transcript(s)
        _page(s, KEY_PGUP)
        _page(s, KEY_PGUP)
        for _ in range(PAGES_AT_MOST):
            top, bottom = _page(s, KEY_PGDN)
            if top >= bottom:
                break
    assert top >= bottom, "the pane never said it was pinned to its input: %r" % ((top, bottom),)
