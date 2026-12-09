"""The palette's '@' mode, on the graphical display.

The terminal rows (tests/test_palette_symbols.py) read the box from the
screen.  A graphical display has no text screen, so these rows press the keys
on an X11 keyboard and read what the box did: the editor's own trace says the
list was made, and a letter typed after Enter and saved shows on disk where
the cursor landed.  The Wayland twin runs this body under its own fixture.
"""
import os

import pytest

import gui_owner

TRACE = "trace.txt"
MODERN = {"XWPE_KEYS": "modern", "XWPE_UI_TRACE": TRACE}
WAIT_S = 8

# The row of gamma_fn starts with a tab and holds a two-byte letter before the
# name: a jump by display column would land on the wrong byte of it.
GAMMA_ROW = "\t/* é */ int gamma_fn(void) { return 3; }\n"
C_SEED = ("int alpha(void)\n{\n\treturn 1;\n}\n\n"
          "static int beta_one(int x)\n{\n\treturn x;\n}\n\n"
          + GAMMA_ROW + "\n"
          "int delta(void)\n{\n\treturn 4;\n}\n")
SEEDED = {"XWPE_TEST_SOURCE": C_SEED}
MODERN_SEEDED = dict(MODERN, **SEEDED)


def _workdir(xwpe):
    return os.path.dirname(xwpe.srcfile)


def _trace(xwpe):
    path = os.path.join(_workdir(xwpe), TRACE)
    if not os.path.exists(path):
        return ""
    with open(path) as fh:
        return fh.read()


def _trace_line(xwpe, start):
    """The newest trace line that starts with @start, or None."""
    lines = [l for l in _trace(xwpe).splitlines() if l.startswith(start)]
    return lines[-1] if lines else None


def _disk(xwpe):
    with open(xwpe.srcfile, encoding="utf-8") as fh:
        return fh.read()


def _saved_with(xwpe, text):
    return text in _disk(xwpe)


# @scenario SC-palsym-20
@pytest.mark.parametrize("xwpe", [MODERN_SEEDED], indirect=True)
def test_at_lists_the_symbols_filters_and_jumps_to_the_name(xwpe):
    """Ctrl-P, '@': the four functions are listed; 'gam' narrows the list to
    gamma_fn; Enter puts the cursor on its name by byte, so the letter typed
    next stands right before it."""
    xwpe.key("ctrl+p")
    xwpe.type("@")
    gui_owner.wait_for(lambda: _trace_line(xwpe, "palette symbols: 4 listed"),
                       "the palette to list the four functions", WAIT_S)
    xwpe.type("gam")
    xwpe.key("Return")
    xwpe.type("Z")
    xwpe.key("ctrl+s")
    gui_owner.wait_for(lambda: _saved_with(xwpe, "int Zgamma_fn(void)"),
                       "the letter to land before gamma_fn", WAIT_S)
    assert _disk(xwpe).count("Z") == 1, _disk(xwpe)
    assert xwpe.proc.poll() is None, "xwpe died in the palette"


# @scenario SC-palsym-21
@pytest.mark.parametrize("xwpe", [MODERN_SEEDED], indirect=True)
def test_escape_closes_the_symbols_and_the_cursor_does_not_move(xwpe):
    xwpe.key("ctrl+p")
    xwpe.type("@")
    gui_owner.wait_for(lambda: _trace_line(xwpe, "palette symbols: 4 listed"),
                       "the palette to list the four functions", WAIT_S)
    xwpe.key("Down", "Down")
    xwpe.key("Escape")
    gui_owner.wait_for(lambda: _trace_line(xwpe, "palette closed: cancelled"),
                       "the palette to close unchosen", WAIT_S)
    xwpe.type("Q")
    xwpe.key("ctrl+s")
    gui_owner.wait_for(lambda: _saved_with(xwpe, "Q"),
                       "the letter to land where the cursor was", WAIT_S)
    assert _disk(xwpe) == "Q" + C_SEED, _disk(xwpe)


# @scenario SC-palsym-22
@pytest.mark.parametrize("xwpe", [MODERN_SEEDED], indirect=True)
def test_alt_q_o_opens_the_symbols_and_enter_goes_to_one(xwpe):
    """Alt-Q O opens the same box on '@' with no language server; 'delt' and
    Enter put the cursor on delta."""
    xwpe.key("alt+q", delay=0.5)
    xwpe.key("o")
    gui_owner.wait_for(lambda: _trace_line(xwpe, "palette symbols: 4 listed"),
                       "Alt-Q O to list the four functions", WAIT_S)
    xwpe.type("delt")
    xwpe.key("Return")
    xwpe.type("Z")
    xwpe.key("ctrl+s")
    gui_owner.wait_for(lambda: _saved_with(xwpe, "int Zdelta(void)"),
                       "the letter to land before delta", WAIT_S)
