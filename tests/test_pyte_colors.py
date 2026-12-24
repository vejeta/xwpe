"""The terminal the rows read says one colour one way.

A system whose terminal description makes the editor send a colour of the
16 first as 38;5;N or 48;5;N (FreeBSD's, from its termcap) draws the same
colour as one that sends 92 or 102.  The screen the rows read names both
alike, so a row that asks for "brightgreen" holds on both; a colour past the
16 first and a 24-bit one stay what was sent.
"""
import pyte
import pytest

from test_utf8_border import SafeScreen


def _cell(sequence):
    screen = SafeScreen(10, 2)
    stream = pyte.Stream(screen)
    stream.feed(sequence + "x")
    return screen.buffer[0][0]


@pytest.mark.parametrize("sent,fg,bg", [
    ("\x1b[102;31m", "red", "brightgreen"),
    ("\x1b[48;5;10;38;5;1m", "red", "brightgreen"),
    ("\x1b[48;5;4m", "default", "blue"),
    ("\x1b[38;5;8m", "brightblack", "default"),
])
def test_a_colour_of_the_first_sixteen_reads_alike_however_it_is_sent(sent, fg, bg):
    cell = _cell(sent)
    assert (cell.fg, cell.bg) == (fg, bg)


def test_a_colour_past_the_sixteen_and_a_truecolor_stay_as_sent():
    assert _cell("\x1b[48;5;200m").bg == pyte.graphics.FG_BG_256[200]
    assert _cell("\x1b[48;2;0;255;0m").bg == "00ff00"
    assert _cell("\x1b[38;2;205;0;0m").fg == "cd0000"
