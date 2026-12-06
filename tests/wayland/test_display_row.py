"""The Wayland suite's own use of the display cycle (tests/display_state.py).

tests/test_display_state.py proves the owner with a DisplayState of its own.
These rows prove the suite's conftest hands every row what the owner
guarantees: a compositor of its own, ended with the row, at the output size
every editor is started for, with the pointer at the home place; and a
session X server that died is replaced once, without the rows after it
erroring.

No row depends on which row ran before it: the planner runs a shard's rows
in any order.  Two rows go through the fixtures every real row uses (xwpe and
xserver, never display_row itself), so taking the cycle off the editor rows
turns them red.  The rows that need a row boundary, which is where the
owner ends what a row started, make it themselves: they run the cycle, then
end what the row started exactly as the end of every row does, then run the
cycle again.  They start no editor: what is asserted is the display."""
import signal

import gui_owner as owner_api
from conftest import WL_HEIGHT, WL_WIDTH, _ROW_DOORS
from display_state import HOME, OuterX
from test_display_state import _key_down_around_the_door

DEATH_S = 10.0


def _held_by_the_server(row):
    """What the row's X server holds now."""
    return OuterX.read(row.x_display.name)


def _end_the_row(owner, before):
    """The boundary between two rows: end every process the row started since
    @before, as the fixture that closes each row does."""
    owner.end_since(before)


def test_an_editor_row_has_the_door_of_the_cycle(xwpe, xserver):
    """The fixture every editor row uses hands it the door of the cycle that
    started its compositor.  The row leaves the output shrunk, the pointer
    away and a key down, for whatever row follows (the cycle puts it right)."""
    assert xwpe.door is _ROW_DOORS[xserver]
    xwpe.door.resize(xwpe.wid, WL_WIDTH // 2, WL_HEIGHT // 2)
    xwpe.door.pointer(300, 200)
    _key_down_around_the_door(xserver.x_display)


def test_a_row_that_asks_only_for_the_compositor_starts_from_a_proven_one(
        xserver):
    """A row that asks for the compositor alone gets one the cycle proved:
    the editors' output size, nothing held down, the pointer at home."""
    door = _ROW_DOORS[xserver]
    held = OuterX.read(xserver.x_display.name)
    assert held.idle(), held.describe()
    assert held.pointer == HOME, held.pointer
    assert door.geometry(door.weston_window()) == (WL_WIDTH, WL_HEIGHT)


def test_a_row_boundary_gives_the_next_row_another_compositor(
        x_session, gui_owner, request):
    """A row shrinks the output and leaves the pointer away and a key down,
    the way a resize row does.  After the boundary the next row has another
    compositor process, the first one is gone, and the output is back at the
    editors' size with nothing held and the pointer at home: nothing inside
    the first compositor (its output size, its pointer mapping) reaches it."""
    before = gui_owner.ledger.pids()
    with x_session.row(request) as first:
        assert first.door.geometry(first.window) == (WL_WIDTH, WL_HEIGHT)
        assert _held_by_the_server(first).pointer == HOME
        compositor = first.wayland.compositor
        pid = compositor.pid
        first.door.resize(first.window, WL_WIDTH // 2, WL_HEIGHT // 2)
        first.door.pointer(300, 200)
        _key_down_around_the_door(first.x_display)
    _end_the_row(gui_owner, before)
    with x_session.row(request) as second:
        assert second.wayland.compositor.pid != pid
        assert not compositor.running()
        assert second.door.geometry(second.window) == (WL_WIDTH, WL_HEIGHT)
        held = _held_by_the_server(second)
        assert held.idle(), held.describe()
        assert held.pointer == HOME, held.pointer


def test_a_session_server_that_dies_is_replaced_once_and_then_held(
        x_session, gui_owner, request):
    """A row ends the session's X server on purpose and says so.  The next
    row finds a new server, alive and idle, and is not blamed for the loss.
    The row after that finds the same server alive: the end of the row that
    started it did not end it."""
    before = gui_owner.ledger.pids()
    with x_session.row(request):
        dead = x_session.x_display.server
        x_session.expect_server_loss()
        dead.watch.signal(signal.SIGKILL)
        owner_api.wait_for(lambda: not dead.running(),
                           "the session's X server to end", DEATH_S)
    with x_session.row(request) as second:
        server = x_session.x_display.server
        assert server is not dead
        assert server.running()
        assert _held_by_the_server(second).idle()
    _end_the_row(gui_owner, before)
    with x_session.row(request) as third:
        assert x_session.x_display.server is server
        assert server.running()
        assert _held_by_the_server(third).pointer == HOME
