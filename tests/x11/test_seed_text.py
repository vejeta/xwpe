"""A row that types a seed waits for the editor's word, not for a time.

The owner (tests/gui_owner.py) reads the editor's state dump when a row asks
for it (the XWPE_TEST_STATE_DUMP parameter of the xwpe fixture).  The editor
writes, each time it is about to read a key, how many keys it has taken and
the text of its windows, so a row that typed a seed returns the moment the
window holds the seed, and a row that held the editor still returns the
moment its display socket holds the keys it typed.  The Wayland twin
(tests/wayland/test_seed_text.py) runs these bodies.

test_seed_text_returns_when_the_editor_shows_the_seed
    The call returns with the editor's top window holding the seed, and the
    file saved from it is the seed.
test_keys_taken_returns_when_the_editor_counts_the_keys
    Cursor keys, which change no text, are waited for by the editor's count.
test_a_burst_typed_while_held_is_queued_and_then_all_taken
    The held editor's socket reaches the bytes of the keys typed; once
    continued, the editor shows the whole burst.
test_held_continues_the_editor_when_the_body_fails
    A body that fails never leaves the editor stopped.
test_the_editor_is_never_held_in_a_dump_write_on_the_smallest_pipe
    A row that types a long burst and calls no helper of the dump still has
    every key taken, on a dump pipe of one page.
"""
import pytest

import gui_owner as owner_api

LINES = 12
KEYS_PER_LINE = 5          # "kNNx" and a Return
SEED = "".join("k%02dx\n" % i for i in range(LINES))
SEED_KEYS = LINES * KEYS_PER_LINE
CURSOR_KEYS = 7
STATE_ROW = {"XWPE_TEST_SOURCE": "", "XWPE_TEST_STATE_DUMP": True}
STOPPED = "T"
EDITOR_WAIT_S = 10.0
ONE_PAGE = 4096
BURST_KEYS = 300
SMALL_PIPE_ROW = dict(STATE_ROW, XWPE_TEST_STATE_PIPE_BYTES=ONE_PAGE)


@pytest.mark.parametrize("xwpe", [STATE_ROW], indirect=True)
def test_seed_text_returns_when_the_editor_shows_the_seed(xwpe):
    """The editor's own state shows the seed the moment the call returns (no
    further look), and what it saves is the same text."""
    taken = owner_api.seed_text(xwpe, SEED)
    state = xwpe.owned.state
    shown = (SEED + owner_api.LAST_LINE_BREAK).encode()
    assert state.text == shown, "the call returned before the seed: %r" % state.text
    assert taken == state.keys and taken >= SEED_KEYS, (
        "the editor counted %d keys, %d were sent" % (taken, SEED_KEYS))
    xwpe.save()
    assert xwpe.saved_text().encode() == shown


@pytest.mark.parametrize("xwpe", [STATE_ROW], indirect=True)
def test_keys_taken_returns_when_the_editor_counts_the_keys(xwpe):
    """Keys that change no text are waited for by the editor's count."""
    base = owner_api.seed_text(xwpe, SEED)
    for _ in range(CURSOR_KEYS):
        xwpe.key_now("Left")
    taken = owner_api.keys_taken(xwpe, base + CURSOR_KEYS)
    assert taken == xwpe.owned.state.keys and taken >= base + CURSOR_KEYS, (
        "the call returned at %d, before the %d keys sent" % (taken, base + CURSOR_KEYS))


@pytest.mark.parametrize("xwpe", [STATE_ROW], indirect=True)
def test_a_burst_typed_while_held_is_queued_and_then_all_taken(xwpe):
    """The held editor reads nothing, so its socket gathers the events of
    every key typed (the event the hold waits for), and the continued editor
    shows the whole burst."""
    per_key = owner_api.KEY_BYTES[xwpe.owned.backend]
    with owner_api.skipping_when_refused():
        with owner_api.held(xwpe) as hold:
            for i in range(LINES):
                xwpe.type_now("k%02dx" % i)
                xwpe.key_now("Return")
            hold.wait_queued(SEED_KEYS)
            queued = hold.queued_bytes()
    assert queued >= SEED_KEYS * per_key, "%d bytes queued for %d keys" % (queued, SEED_KEYS)
    owner_api.wait_text(xwpe, SEED + owner_api.LAST_LINE_BREAK, "the burst", SEED_KEYS)


@pytest.mark.parametrize("xwpe", [STATE_ROW], indirect=True)
def test_held_continues_the_editor_when_the_body_fails(xwpe):
    """The editor is stopped inside the body and running after a body that
    raised."""
    pid = xwpe.owned.pid

    def state():
        fields = owner_api._stat_fields(pid)
        return fields[owner_api.STAT_STATE] if fields else None

    with pytest.raises(RuntimeError, match="the body failed"):
        with owner_api.held(xwpe):
            owner_api.wait_for(lambda: state() == STOPPED, "the editor to stop",
                               EDITOR_WAIT_S, state_fn=state)
            raise RuntimeError("the body failed")
    owner_api.wait_for(lambda: state() not in (STOPPED, None),
                       "the editor to run again", EDITOR_WAIT_S, state_fn=state)


@pytest.mark.parametrize("xwpe", [SMALL_PIPE_ROW], indirect=True)
def test_the_editor_is_never_held_in_a_dump_write_on_the_smallest_pipe(xwpe):
    """The row types a burst far larger than one pipe page of dumps and then
    one more key, and calls no helper of the state dump between its start and
    its save.  The editor takes every key in order, so the saved file holds
    the whole burst and the last key after it."""
    assert xwpe.owned.state.pipe_bytes == ONE_PAGE, (
        "the dump pipe holds %d bytes, not the one page asked for"
        % xwpe.owned.state.pipe_bytes)
    xwpe.type_now("H" * BURST_KEYS)
    xwpe.type_now("Z")
    xwpe.key_now("alt+f")              # File -> Save, with no settle after the keys
    xwpe.key_now("s")
    want = "H" * BURST_KEYS + "Z" + owner_api.LAST_LINE_BREAK
    owner_api.wait_for(lambda: xwpe.saved_text() == want,
                       "the saved file to hold the burst, in order",
                       owner_api.SEED_WAIT_S,
                       state_fn=lambda: owner_api.first_difference(
                           xwpe.saved_text().encode(), want.encode()))
