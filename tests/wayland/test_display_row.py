"""The Wayland suite's own use of the display cycle (tests/display_state.py).

tests/test_display_state.py proves the owner with a DisplayState of its own.
These rows prove the suite's conftest hands every row what the owner
guarantees, between separate tests: a compositor of its own, ended with the
row, at the output size every editor is started for, with the pointer at the
home place; and a session X server that died is replaced once, without the
rows after it erroring.

Each pair or triple depends on the order of its rows inside this file (the
second row asserts against what the first left), and skips when it runs
alone.  They start no editor: what is asserted is the display."""
import signal

import pytest

import gui_owner as owner_api
from conftest import WL_HEIGHT, WL_WIDTH, _ROW_DOORS
from display_state import HOME, OuterX
from test_display_state import _key_down_around_the_door

_COMPOSITOR = {}
_SERVER = {}
DEATH_S = 10.0


def _pointer_and_buttons(row):
    """What the row's X server holds now."""
    return OuterX.read(row.x_display.name)


def test_an_editor_row_has_the_door_of_the_cycle(xwpe, xserver):
    """The fixture every editor row uses hands it the door of the cycle that
    started its compositor.  The row leaves the output shrunk, the pointer
    away and a key down, for the row after it (which asks for another
    fixture)."""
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


def test_a_row_starts_with_a_compositor_at_the_editors_output_size(display_row):
    """The first row of the pair: it shrinks the output and leaves it so, the
    way a resize row does, and records what it had."""
    row = display_row
    assert row.door.geometry(row.window) == (WL_WIDTH, WL_HEIGHT)
    assert _pointer_and_buttons(row).pointer == HOME
    _COMPOSITOR["first"] = row.wayland.compositor
    _COMPOSITOR["pid"] = row.wayland.compositor.pid
    row.door.resize(row.window, WL_WIDTH // 2, WL_HEIGHT // 2)


def test_the_next_row_has_another_compositor_and_the_first_one_is_gone(
        display_row):
    """Nothing inside the first row's compositor (its output size, its
    pointer mapping) reaches this row: it is another process, the first
    ended with its row, and the output is back at the editors' size."""
    if "first" not in _COMPOSITOR:
        pytest.skip("runs after the row that records the first compositor")
    row = display_row
    assert row.wayland.compositor.pid != _COMPOSITOR["pid"]
    assert not _COMPOSITOR["first"].running()
    assert row.door.geometry(row.window) == (WL_WIDTH, WL_HEIGHT)
    assert _pointer_and_buttons(row).pointer == HOME
    assert _pointer_and_buttons(row).idle()


def test_a_row_that_ends_the_session_server_is_the_only_one_that_notices(
        x_session, display_row):
    """The first row of the triple: it ends the session's X server on
    purpose and says so.  The cycle starts a new one for the rows after."""
    server = x_session.x_display.server
    _SERVER["dead"] = server
    x_session.expect_server_loss()
    server.watch.signal(signal.SIGKILL)
    owner_api.wait_for(lambda: not server.running(),
                       "the session's X server to end", DEATH_S)


def test_the_row_after_it_runs_on_a_new_server(x_session, display_row):
    """It finds a new server, alive and idle, and is not blamed for the loss."""
    if "dead" not in _SERVER:
        pytest.skip("runs after the row that ends the session server")
    server = x_session.x_display.server
    assert server is not _SERVER["dead"]
    assert server.running()
    assert _pointer_and_buttons(display_row).idle()
    _SERVER["second"] = server


def test_and_the_one_after_that_finds_the_same_server_alive(
        x_session, display_row):
    """The server the row before started is the session's, not that row's:
    ending that row's processes must not end it."""
    if "second" not in _SERVER:
        pytest.skip("runs after the row that finds the new server")
    server = x_session.x_display.server
    assert server is _SERVER["second"]
    assert server.running()
    assert _pointer_and_buttons(display_row).pointer == HOME
