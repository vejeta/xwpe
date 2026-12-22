"""The cursor, page, home and end keys, with Shift, Ctrl and both, as the
terminal decoder reads them under each terminfo a user has.

The model's key table writes these keys as an xterm sends them.  A terminal
whose terminfo names them differently (tmux, screen, the Linux console) must
give the same key, so the editor's cursor and block marks after each key are
what the model says, under every one of them and in both key styles.
"""
import pytest

pytest.importorskip("pyte")

import terminfo  # noqa: E402
from edit_model import keymap, model  # noqa: E402
from edit_model.oracle import DOWN, EditSession, RIGHT  # noqa: E402

TERMS = ["xterm-256color", "tmux-256color", "screen-256color", "linux"]
ACTIONS = ["left", "right", "up", "down", "home", "end", "page_up", "page_down",
           "word_left", "word_right", "file_start", "file_end",
           "window_top", "window_bottom", "file_start_primary", "file_end_primary",
           "window_top_primary", "window_bottom_primary",
           "shift_left", "shift_right", "shift_up", "shift_down", "shift_home",
           "shift_end", "shift_page_up", "shift_page_down", "shift_word_left",
           "shift_word_right", "shift_file_start", "shift_file_end",
           "shift_window_top", "shift_window_bottom"]
TEXT = "".join("line %02d of the text\n" % i for i in range(60))
START_DOWN, START_RIGHT = 20, 5


def _cases():
    return [(t, s, a) for t in TERMS for s in keymap.STYLES for a in ACTIONS
            if keymap.available(s, a)]


@pytest.mark.parametrize("term,style,action", _cases(),
                         ids=["%s-%s-%s" % c for c in _cases()])
def test_a_movement_key_does_what_the_model_says_under_every_terminfo(
        tmp_path, term, style, action):
    if not terminfo.has_entry(term):
        pytest.skip("no terminfo entry for %s" % term)
    rc = keymap.xwperc_for(style)
    with EditSession(str(tmp_path), TEXT, filename="t.txt", xwperc=rc,
                     env_extra={"TERM": term}) as s:
        w = s.send([DOWN] * START_DOWN + [RIGHT] * START_RIGHT).win
        st = model.state_from_window(w, model.Options.from_xwperc(rc))
        st.view = w.view
        want = model.apply(st, model.Action(keymap.model_action(action)))
        got = s.send(keymap.keys_for(style, action)).win
    base = action.replace("shift_", "")
    if base in model.VERTICAL_MOVES:
        # the column a vertical key keeps is the key loop's own memory,
        # which the dump does not carry: the row decides
        assert got.y == want.y, "%s under %s: row" % (action, term)
        return
    assert got.cursor == (want.y, want.x), "%s under %s: cursor" % (action, term)
    assert (got.mb, got.me) == (want.mb, want.me), "%s under %s: marks" % (action, term)
