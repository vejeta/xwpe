"""The X11 suite's own use of the display cycle (tests/display_state.py).

tests/test_display_state.py proves the owner with a DisplayState of its own.
These rows prove the suite's conftest hands every row what the owner
guarantees: a server and a window manager that the session holds (so the end
of a row never ends them), the pointer at the home place and nothing held
down, and a server or window manager that died is replaced once, without the
rows after it erroring.

No row depends on which row ran before it: the planner runs a shard's rows
in any order.  Two rows go through the fixtures every real row uses (xwpe and
xserver, never display_row itself), so taking the cycle off the editor rows
turns them red.  The rows that need a row boundary, which is where the
owner ends what a row started, make it themselves: they run the cycle, then
end what the row started exactly as the end of every row does, then run the
cycle again.  The other rows start no editor: what is asserted is the
display."""
import signal

import gui_owner as owner_api
from conftest import _ROW_DOORS, _check_window_named, _wm_is_ready
from display_state import HOME, OuterX
from host_tools import needs
from test_display_state import _key_down_around_the_door

# The rows below end a window manager and wait for the next one to name
# itself with _NET_SUPPORTING_WM_CHECK on the root window, which matchbox sets
# and twm (the window manager of the macOS fallback) never does.
MATCHBOX = "matchbox-window-manager"
AWAY = (300, 200)
DEATH_S = 10.0


def _held_by_the_server(x_display):
    """What the session's X server holds now."""
    return OuterX.read(x_display.name)


def _manages_the_display(display):
    """True when the window the root names as the window manager's check
    window exists and names itself."""
    named = _check_window_named(display, "-root")
    return named is not None and _check_window_named(
        display, "-id", named) == named


def _end_the_row(owner, before):
    """The boundary between two rows: end every process the row started since
    @before, as the fixture that closes each row does."""
    owner.end_since(before)


def _kill(owned, what):
    """End @owned by a signal, the way a crash would, and wait for it."""
    owned.watch.signal(signal.SIGKILL)
    owner_api.wait_for(lambda: not owned.running(), "%s to end" % what,
                       DEATH_S)


def test_an_editor_row_has_the_door_of_the_cycle(xwpe, x_session):
    """The fixture every editor row uses hands it the door of the cycle that
    served its display, and the row leaves the display away from home with a
    key down, for whatever row follows (the cycle puts it right)."""
    assert xwpe.door is _ROW_DOORS[x_session.x_display]
    xwpe.door.pointer(*AWAY)
    _key_down_around_the_door(x_session.x_display)


def test_a_row_that_asks_only_for_the_server_starts_idle_at_home(
        xserver, x_session):
    """A row that asks for the server alone gets a display the cycle proved:
    nothing held down and the pointer at the home place, whatever the rows
    before it did."""
    held = _held_by_the_server(x_session.x_display)
    assert held.idle(), held.describe()
    assert held.pointer == HOME, held.pointer
    assert _ROW_DOORS[x_session.x_display] is not None


def test_a_row_boundary_leaves_nothing_of_the_row_before(
        x_session, gui_owner, request):
    """A row leaves the display the way a chord whose window went away does
    (the pointer away, a key down).  After the boundary the next row starts
    idle at home, on the very server and window manager the session holds:
    the end of the row did not end them."""
    before = gui_owner.ledger.pids()
    with x_session.row(request) as first:
        first.door.pointer(*AWAY)
        _key_down_around_the_door(first.x_display)
        assert _held_by_the_server(first.x_display).keys
        server, wm = x_session.x_display.server, x_session.wm
    _end_the_row(gui_owner, before)
    with x_session.row(request) as second:
        held = _held_by_the_server(second.x_display)
        assert held.idle(), held.describe()
        assert held.pointer == HOME, held.pointer
        assert x_session.x_display.server is server
        assert x_session.wm is wm
        assert wm.running() and server.running()


def test_a_session_server_that_dies_is_replaced_once_and_then_held(
        x_session, gui_owner, request):
    """A row ends the session's X server on purpose and says so.  The next
    row finds a new server and a new window manager on it, alive, idle at
    home, and is not blamed.  The row after that finds the same ones: the
    end of the row that started them did not end them."""
    before = gui_owner.ledger.pids()
    with x_session.row(request):
        dead, dead_wm = x_session.x_display.server, x_session.wm
        x_session.expect_server_loss()
        _kill(dead, "the session's X server")
    with x_session.row(request) as second:
        server, wm = x_session.x_display.server, x_session.wm
        assert server is not dead and server.running()
        assert wm is not dead_wm and wm.running()
        held = _held_by_the_server(second.x_display)
        assert held.idle() and held.pointer == HOME, held.describe()
    _end_the_row(gui_owner, before)
    with x_session.row(request) as third:
        assert x_session.x_display.server is server and server.running()
        assert x_session.wm is wm and wm.running()
        assert _held_by_the_server(third.x_display).pointer == HOME


@needs(MATCHBOX)
def test_a_window_manager_that_dies_is_replaced_once_and_then_held(
        x_session, gui_owner, request):
    """A row ends the session's window manager on purpose and says so.  The
    next row finds a new one managing the same X server, and is not blamed.
    The row after that finds the same one: the end of the row that started
    it did not end it."""
    before = gui_owner.ledger.pids()
    with x_session.row(request):
        dead, server = x_session.wm, x_session.x_display.server
        x_session.expect_server_loss()
        _kill(dead, "the session's window manager")
    with x_session.row(request) as second:
        wm = x_session.wm
        assert wm is not dead and wm.running()
        assert _manages_the_display(second.x_display)
        assert x_session.x_display.server is server
    _end_the_row(gui_owner, before)
    with x_session.row(request) as third:
        assert x_session.wm is wm and wm.running()
        assert _held_by_the_server(third.x_display).idle()


@needs(MATCHBOX)
def test_a_restarted_window_manager_is_waited_for_until_it_manages_the_display(
        x_session, display_row, gui_owner, request, tmp_path):
    """After a window manager is killed, the root window still names its old
    check window.  The wait for the next one must not be answered by that
    stale name: when it returns, the check window is on the server and names
    itself.  The session's own window manager is ended on purpose and
    replaced by the next row's cycle."""
    wm = x_session.wm
    x_session.expect_server_loss()
    _kill(wm, "the session's window manager")
    assert _check_window_named(x_session.x_display, "-root") is not None, \
        "the root window no longer names the killed manager's check window"
    assert not _wm_is_ready(x_session.x_display), \
        "a stale name on the root window was taken for a manager"
    x_session.start_wm(gui_owner, request, x_session.x_display, str(tmp_path))
    assert _manages_the_display(x_session.x_display)
