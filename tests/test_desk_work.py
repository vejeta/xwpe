"""Work that needs no text window is served with no key pressed.

A notice a background task reported, or work asked for every key loop's turn,
must reach the user whatever is in front: a text window, the File Manager, a
list window or the empty desk.  Those loops wait inside a key read, so the
screen's owner serves the work there, between two keys.  The rows ask the work
through the desk-work seam (XWPE_TEST_FAULT=desk-work:N): the editor holds a
fifo (XWPE_UI_HOLD=desk-work-quiet=<fifo>) and the row writes to it once the
window it wants is in front, so no clock decides the moment.

  N=1 keeps the notice "desk work notice"; N=2 asks work without a text
  window; N=3 asks work with one and then N=2; N=4 asks work that ends the
  window on top; N=5 asks work that raises the first window; N=7 asks the
  assistant's one-line flash on the bar (rows: tests/test_flash_owner.py).

Run: WPE_BIN=$PWD/wpe python3 -m pytest -q tests/test_desk_work.py
"""
import contextlib
import os

import pytest

from desk_work_rig import Desk
from wpe_driver import ALT, WpeSession, typed_bytes, wait_screen, wait_trace, wait_until

F3 = "\033OR"                  # the File Manager
ALT_0 = "\0330"                # the window list
CTRL_W = "\x17"                # close this window
CTRL_K = "\x0b"                # a prefix key waiting for its letter
CTRL_F5 = "\033[15;5~"         # Size/Move
RIGHT = "\033[C"
DOWN = "\033[B"
ESC = "\033"
RETURN = "\r"
TAB = "\t"

SEED = "int main(void) { return 0; }\n"
NOTICE = "desk work notice"
WORK_RAN = "test desk work ran"
TEXT_WORK_RAN = "test desk text work ran"
QUIET_OVER = "notice quiet over"
WAIT_NOTICE = "wait notice"
FM_TITLE = "File-Manager"
LIST_TITLE = "Windows"
PROJECT_TITLE = "Project: demo.prj"
KEEPS, ASKS, ASKS_TEXT, ENDS_TOP, RAISES, DIALOG = 1, 2, 3, 4, 5, 6
# A letter that is no glyph of the frames (the terminal draws a vertical line as x).
TYPED = "Z"
KEY_GAP_S = 0.1               # one letter every 100 ms
LOOK_S = 1.0                   # how long a row looks for something that must not happen


@contextlib.contextmanager
def editor(tmp_path, work):
    """A session on a C file with the desk-work seam armed; yields (s, desk)."""
    (tmp_path / "main.c").write_text("int main(void){return 0;}\n")
    (tmp_path / "demo.prj").write_text("CMP=\tgcc\nEXENAME=\tdemo\nFILES=\tmain.c\n")
    desk = Desk(tmp_path)
    with WpeSession(str(tmp_path), SEED, env_extra=desk.env(work)) as s:
        yield s, desk


def shown(s):
    return "\n".join(s.display(drain=0.3))


QUIET = "a second of silence is over"
ERROR_BOX = "an error box"


def close_notice(s, desk):
    """Return closes a box nobody asked for only after its second with no key:
    wait for the editor's line that says so, then press it."""
    def box_is_quiet():
        text = desk.text()
        at = text.rfind(ERROR_BOX)
        return at >= 0 and QUIET in text[at:]
    assert wait_until(s, box_is_quiet, 20, what="the notice's second"), desk.text()
    s.key(RETURN)


def put_in_front(s, where):
    """Bring the window the row is about to the front; return its title."""
    if where == "file-manager":
        s.key(F3)
        assert wait_screen(s, FM_TITLE), shown(s)
        return FM_TITLE
    if where == "window-list":
        s.key(ALT_0)
        assert wait_screen(s, LIST_TITLE), shown(s)
        return LIST_TITLE
    if where == "project-list":
        s.key(ALT.PROJECT, "p", RETURN, RETURN)
        assert wait_screen(s, PROJECT_TITLE), shown(s)
        return PROJECT_TITLE
    if where == "empty-desk":
        s.key(CTRL_W)
        assert "t.c" not in shown(s), shown(s)
        return None
    return "t.c"


def bar_row(s):
    return s.display(drain=0)[0]


@pytest.mark.parametrize("where", ["file-manager", "window-list", "project-list",
                                   "empty-desk", "text"])
def test_a_notice_opens_in_the_window_in_front(tmp_path, where):
    """With no key pressed, the notice's box opens over whatever is in front,
    Esc closes it (Return would not: it was the last key typed before the box
    when the window was brought in front), and that window is in front again,
    whole."""
    with editor(tmp_path, KEEPS) as (s, desk):
        title = put_in_front(s, where)
        desk.ask()
        assert wait_screen(s, NOTICE), "no box opened:\n%s" % shown(s)
        s.key(ESC)
        disp = shown(s)
        assert NOTICE not in disp, disp
        if title:
            assert title in disp, "the window is not back:\n%s" % disp
        assert s.alive()


@pytest.mark.parametrize("where", ["file-manager", "window-list", "empty-desk"])
def test_work_without_text_runs_with_no_key(tmp_path, where):
    """Work asked for every key loop runs where there is no text window."""
    with editor(tmp_path, ASKS) as (s, desk):
        title = put_in_front(s, where)
        desk.ask()
        assert wait_trace(s, desk.trace, WORK_RAN), desk.text()
        if title:
            assert title in shown(s), shown(s)


def test_text_work_does_not_hold_work_without_text(tmp_path):
    """Text work that cannot run behind the File Manager does not hold the work
    asked after it; it runs once the manager is closed."""
    with editor(tmp_path, ASKS_TEXT) as (s, desk):
        put_in_front(s, "file-manager")
        desk.ask()
        assert wait_trace(s, desk.trace, WORK_RAN), desk.text()
        assert TEXT_WORK_RAN not in desk.text(), desk.text()
        s.key(ESC)
        assert wait_trace(s, desk.trace, TEXT_WORK_RAN), desk.text()


def type_slowly(s, text, desk=None, ask_after=None):
    """One letter every KEY_GAP_S, whatever the wait scale: the gap is the
    product's pause that must not pass between two letters, so it is not
    stretched."""
    for i, ch in enumerate(text):
        os.write(s.input_fd, typed_bytes(ch, s.typing_codec))
        s._read_for(KEY_GAP_S, KEY_GAP_S * 10)
        if desk is not None and i + 1 == ask_after:
            desk.ask()


@pytest.mark.parametrize("where", ["text", "file-manager"])
def test_a_notice_waits_for_a_pause_in_the_typing(tmp_path, where):
    """One letter every 100 ms: the notice, asked in the middle, opens after
    the last letter with no other key, and no letter was lost to it."""
    # The File Manager's Name field shows only a few characters of a text.
    typed = "abcdefghijklmnopqrstuvwx" if where == "text" else "abc"
    with editor(tmp_path, KEEPS) as (s, desk):
        put_in_front(s, where)
        type_slowly(s, typed, desk, ask_after=len(typed) // 2)
        assert wait_screen(s, NOTICE), "the notice never opened:\n%s" % shown(s)
        close_notice(s, desk)
        disp = shown(s)
        assert typed in disp, "a letter was lost:\n%s" % disp


def field_row(s, needle):
    for line in s.display(drain=0):
        if needle in line:
            return line
    return None


def test_a_half_typed_name_goes_on_after_a_notice(tmp_path):
    with editor(tmp_path, KEEPS) as (s, desk):
        put_in_front(s, "file-manager")
        s.key("a", "b", "c")
        desk.ask()
        assert wait_screen(s, NOTICE), shown(s)
        close_notice(s, desk)
        s.key("d")
        assert field_row(s, "abcd") is not None, shown(s)


def test_a_prefilled_name_is_still_replaced_after_a_notice(tmp_path):
    with editor(tmp_path, KEEPS) as (s, desk):
        put_in_front(s, "file-manager")
        desk.ask()
        assert wait_screen(s, NOTICE), shown(s)
        close_notice(s, desk)
        s.key("d")
        assert field_row(s, "d") is not None
        disp = shown(s)
        assert "*d" not in disp.replace(" ", ""), disp


def test_keys_typed_with_desk_work_waiting_keep_their_order(tmp_path):
    """Tab, Shift-Tab and eight letters in one write, with work asked: the Name
    field reads the letters whole and in order, and the work ran."""
    with editor(tmp_path, ASKS) as (s, desk):
        put_in_front(s, "file-manager")
        desk.ask()
        s.burst(TAB, "\033[Z", "abcdefgh")
        assert wait_trace(s, desk.trace, WORK_RAN), desk.text()
        assert field_row(s, "abcdefgh") is not None, shown(s)


def open_box(s, kind):
    if kind == "find-dialog":
        s.menu(ALT.SEARCH, "f")
        assert wait_screen(s, "Find"), shown(s)
    elif kind == "open-dropdown":
        s.key(ALT.FILE)
        assert wait_screen(s, "Open"), shown(s)
    elif kind == "prefix-letter":
        s.key(CTRL_K)
    else:
        s.key(CTRL_F5)


def use_box(s, kind):
    """A key the box takes, and what shows it did."""
    if kind == "find-dialog":
        s.key(TYPED)
        assert TYPED in shown(s)
    elif kind == "open-dropdown":
        s.key(DOWN)
    elif kind == "prefix-letter":
        s.key("b")
    else:
        s.key(RIGHT)


@pytest.mark.parametrize("kind", ["find-dialog", "open-dropdown", "prefix-letter",
                                  "size-move"])
def test_a_box_keeps_desk_work_behind_it(tmp_path, kind):
    """The notice never opens over a box or a wait that takes the keys; it opens
    after the box is closed."""
    with editor(tmp_path, KEEPS) as (s, desk):
        open_box(s, kind)
        desk.ask()
        assert NOTICE not in "\n".join(s.display(drain=LOOK_S)), shown(s)
        use_box(s, kind)
        if kind != "prefix-letter":      # the letter ends that wait by itself
            s.key(ESC)
        assert wait_screen(s, NOTICE), "the notice did not open after the box:\n%s" % shown(s)
        close_notice(s, desk)


def lit_columns(s):
    """The columns of the menu row that are not in the row's usual colour."""
    cells = s.screen.buffer[0]
    colours = [cells[x].bg for x in range(len(cells))]
    usual = max(set(colours), key=colours.count)
    return [x for x, c in enumerate(colours) if c != usual]


def test_the_bar_keeps_its_entry(tmp_path):
    """On the empty desk the bar's lit entry is the same one after the notice,
    and no dropdown is open."""
    with editor(tmp_path, KEEPS) as (s, desk):
        put_in_front(s, "empty-desk")
        s.key(RIGHT, RIGHT)
        before = lit_columns(s)
        assert before, shown(s)
        desk.ask()
        assert wait_screen(s, NOTICE), shown(s)
        close_notice(s, desk)
        disp = shown(s)
        assert NOTICE not in disp, disp
        assert lit_columns(s) == before, "the bar moved:\n%s" % disp


def click(s, col, row):
    """A left click at 0-based (col, row): press, a short hold, release."""
    s.key("\033[<0;%d;%dM" % (col + 1, row + 1), delay=0.2)
    s.key("\033[<0;%d;%dm" % (col + 1, row + 1), delay=0.5)


def position_of(s, text):
    """0-based (col, row) of the first place @text is on the screen."""
    for y, line in enumerate(s.display(drain=0)):
        x = line.find(text)
        if x >= 0:
            return x, y
    raise AssertionError("%r is not on the screen:\n%s" % (text, shown(s)))


def test_a_click_below_the_last_file_then_enter_opens_it(tmp_path):
    """A click on a blank row under the last file selects that file, as it did:
    Enter opens it, and the editor is there."""
    with editor(tmp_path, KEEPS) as (s, desk):
        (tmp_path / "zz.c").write_text("int zz;\n")
        put_in_front(s, "file-manager")
        s.key(TAB)                           # the Files list takes the keys
        col, row = position_of(s, "Files:")
        click(s, col + 3, row + 8)
        s.key(RETURN, delay=1.0)
        assert s.alive(), "the editor ended"
        assert "zz.c" in shown(s), shown(s)


def test_a_click_below_the_last_window_then_enter_goes_to_it(tmp_path):
    """The same in the Window list: Enter goes to the last window."""
    with editor(tmp_path, KEEPS) as (s, desk):
        put_in_front(s, "file-manager")        # a second window to list
        put_in_front(s, "window-list")
        col, row = position_of(s, LIST_TITLE)
        click(s, col - 8, row + 7)
        s.key(RETURN, delay=1.0)
        disp = shown(s)
        assert "No entry in this list" not in disp, disp
        assert LIST_TITLE not in disp, disp


def selected_rows(s, names):
    """How many of the rows named @names are drawn in the selection colour."""
    colours = {}
    for y, line in enumerate(s.display(drain=0)):
        for name in names:
            x = line.find(name)
            if x >= 0 and y not in colours:
                colours[y] = s.cell_bg(y, x)
    return len(set(colours.values())) > 1


def test_clicks_on_the_scroll_bar_track_keep_the_entry_in_view(tmp_path):
    """Three clicks on the Files list's scroll bar track page the view, and the
    selected entry stays inside it."""
    for i in range(40):
        (tmp_path / ("f%02d.txt" % i)).write_text("x\n")
    with editor(tmp_path, KEEPS) as (s, desk):
        put_in_front(s, "file-manager")
        col, row = position_of(s, "Files:")
        lines = s.display(drain=0)
        bar = next(x for x in range(col, len(lines[row + 1]))
                   if lines[row + 1][x] == "^")
        bottom = next(y for y in range(row + 2, len(lines)) if lines[y][bar] == "v")
        for _ in range(3):
            click(s, bar, bottom - 2)
        assert s.alive()
        assert selected_rows(s, ["f%02d.txt" % i for i in range(40)]), shown(s)


def test_a_resize_under_the_notice_keeps_the_field(tmp_path):
    """The screen takes a new size while the notice is up: the field's text is
    kept and drawn where the field now is."""
    with editor(tmp_path, KEEPS) as (s, desk):
        put_in_front(s, "file-manager")
        s.key("a", "b", "c")
        desk.ask()
        assert wait_screen(s, NOTICE), shown(s)
        s.resize(120, 40)
        close_notice(s, desk)
        assert wait_until(s, lambda: NOTICE not in shown(s), 10, what="the notice to close"), shown(s)
        col, row = position_of(s, "Name:")
        below = s.display(drain=0)[row + 1][col:col + 12]
        assert "abc" in below, shown(s)


@pytest.mark.parametrize("where", ["text", "file-manager"])
def test_a_paste_that_stalls_is_not_cut_by_a_notice(tmp_path, where):
    """A paste stops after three letters for longer than the pause: the notice
    does not open inside it, and the rest arrives whole.  The row sends the
    rest when the editor says the pause is over, not after a time."""
    with editor(tmp_path, KEEPS) as (s, desk):
        put_in_front(s, where)
        s.key("\033[200~hel", delay=0.3)
        desk.ask()
        assert wait_trace(s, desk.trace, "notice waits for a paste"), desk.text()
        assert NOTICE not in shown(s), shown(s)
        s.key("lo\033[201~", delay=0.3)
        assert wait_screen(s, NOTICE), shown(s)
        close_notice(s, desk)
        assert "hello" in shown(s), shown(s)


@pytest.mark.parametrize("where", ["text", "file-manager", "window-list",
                                   "empty-desk"])
def test_work_asked_around_a_paste_runs_when_the_paste_ends(tmp_path, where):
    """Work asked while a paste arrives runs when the paste ends, with no
    other key: the end of a paste gives the reader no key, so the owner brings
    the loop round for it."""
    with editor(tmp_path, ASKS) as (s, desk):
        put_in_front(s, where)
        desk.ask()
        s.key("\033[200~hello\033[201~")
        assert wait_trace(s, desk.trace, WORK_RAN), desk.text()


def test_a_dialog_opened_by_desk_work_keeps_what_is_typed(tmp_path):
    """Work opens a dialog over the empty desk and keeps a notice while it is
    open: the letters typed in its field are its answer."""
    with editor(tmp_path, DIALOG) as (s, desk):
        put_in_front(s, "empty-desk")
        desk.ask()
        assert wait_screen(s, "Desk work dialog"), shown(s)
        s.key("a", "b", "c")
        s.key(RETURN)
        assert wait_trace(s, desk.trace, "test desk dialog answered abc"), desk.text()


@pytest.mark.parametrize("where", ["file-manager", "window-list"])
def test_work_that_ends_the_window_leaves_its_loop(tmp_path, where):
    """Work that ends the window on top: no crash, the source is in front and
    takes the next key."""
    with editor(tmp_path, ENDS_TOP) as (s, desk):
        title = put_in_front(s, where)
        desk.ask()
        assert wait_trace(s, desk.trace, "ends the window on top"), desk.text()
        s.key(TYPED)
        assert s.alive()
        disp = shown(s)
        assert title not in disp, disp
        assert TYPED + "int main" in disp, disp


@pytest.mark.parametrize("where", ["file-manager", "window-list"])
def test_work_that_raises_the_source_gives_it_the_keys(tmp_path, where):
    """Work that raises the first window: it is in front with no panel painted
    over it, and takes the next key."""
    with editor(tmp_path, RAISES) as (s, desk):
        title = put_in_front(s, where)
        desk.ask()
        assert wait_trace(s, desk.trace, "raises the source window"), desk.text()
        s.key(TYPED)
        assert s.alive()
        disp = shown(s)
        assert TYPED + "int main" in disp, disp
        assert title not in disp, disp


def test_an_idle_editor_is_woken_once_for_a_kept_notice(tmp_path):
    """A notice kept under an open dialog costs one wake, not a wake every few
    milliseconds."""
    with editor(tmp_path, KEEPS) as (s, desk):
        open_box(s, "find-dialog")
        before = len(desk.text())
        desk.ask()
        s.display(drain=LOOK_S)
        after = desk.text()[before:]
        assert after.count(QUIET_OVER) == 1, after
        assert WAIT_NOTICE not in after, after
