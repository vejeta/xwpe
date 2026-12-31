"""X11 copy and paste of a text over about a megabyte (INCR), both ways.

A selection over about a megabyte may be handed over not in one property but
in pieces, announced by the INCR type (the editor sends in pieces only what
one request of the server cannot carry).  The editor read the announcement as an
empty text and said "The clipboard is empty", and gave nothing to another
program for a text it held that was too big for one request.  Now a big copy
from another program is pasted whole, an owner that goes silent half way ends
the paste with nothing pasted (the status row says how much came), Esc stops
it, and a big copy in the editor arrives whole in another program.

The owners: xclip (real, big texts) and tests/x11/incr_owner.py (a stand-in
that stops after some pieces), run by the system python-xlib.
"""
import hashlib
import os
import subprocess

import pytest
from host_tools import SYSTEM_PYTHON, needs

from conftest import X_TOOL_S, launch_client, xtool, xtool_env
import gui_owner
from gui_owner import Client, wait_for

pytestmark = needs("xclip")
stand_in_programs = needs("fact:python-xlib")     # a row whose other program is one of the incr_*.py

SOURCE_BYTES = len(
    "int main(){\n  int a = 1;\n  int b = 2;\n  int c = 3;\n  int d = 4;\n"
    "  int e = 5;\n  int f = 6;\n  return 0;\n}\n")
LINE = "a line of a big text %08d\n"
PASTE_WAIT_S = 90.0
READY_WAIT_S = 10.0
SILENCE_S = 6.0             # longer than the silence the editor allows an owner
INSIDE_SILENCE_S = 1.0      # shorter than it
STAND_IN = os.path.join(os.path.dirname(__file__), "incr_owner.py")


def _text(n):
    out, i = "", 0
    while len(out) < n:
        out += LINE % i
        i += 1
    return out[:n - 1] + "x"            # not a line break last: a paste takes one off (a finding of its own)


def _saved(xwpe):
    xwpe.save()
    with open(xwpe.srcfile, "rb") as fh:
        return fh.read()


def _pasted_bytes(xwpe, want):
    """The bytes the paste added to the file, once it brought @want of them."""
    return wait_for(lambda: (lambda n: n if n >= want else None)(len(_saved(xwpe)) - SOURCE_BYTES),
                    "the paste to land", PASTE_WAIT_S)


def _selection():
    return xtool(["xclip", "-selection", "clipboard", "-o"]).stdout


@pytest.mark.parametrize("size", [600_000, 1_100_000, 10_000_000])
def test_a_big_copy_from_another_program_is_pasted_whole(xwpe, size):
    text = _text(size)
    subprocess.run(["xclip", "-selection", "clipboard"], input=text.encode(),
                   env=xtool_env(), timeout=X_TOOL_S)
    wait_for(lambda: len(_selection()) == size, "the other program to own the selection", PASTE_WAIT_S)
    xwpe.key("ctrl+v")
    got = _pasted_bytes(xwpe, size)
    assert xwpe.proc.poll() is None, "xwpe died on a big paste"
    assert got == size, "the paste brought %d bytes of %d" % (got, size)


BIG_TEXTS = [({"XWPE_TEST_SOURCE": _text(n)}, n) for n in (600_000, 1_100_000, 10_000_000, 20_000_000)]   # 20 MB: more than the largest request of the server


@pytest.mark.parametrize("xwpe,size", BIG_TEXTS, indirect=["xwpe"])
def test_a_big_copy_in_the_editor_arrives_whole_in_another_program(xwpe, size):
    xwpe.key("ctrl+k")
    xwpe.key("x")                                      # Mark Whole
    xwpe.key("ctrl+c")
    wait_for(lambda: len(_selection()) == size, "the whole copy to reach the other program", PASTE_WAIT_S)
    assert xwpe.proc.poll() is None


REQUEST_UNIT_BYTES = 4
BIG_REQUEST_HEADER_BYTES = 28   # a ChangeProperty request: 24 bytes of fields, and 4 more for the length of a big request


def _one_request_text_bytes():
    """The most text one ChangeProperty request of this row's server carries,
    from the server's own request size (XExtendedMaxRequestSize), not a number."""
    import ctypes
    import ctypes.util
    from conftest import display_name

    name = ctypes.util.find_library("X11")
    assert name, "libX11 not found"
    xlib = ctypes.CDLL(name)
    xlib.XOpenDisplay.restype = ctypes.c_void_p
    xlib.XOpenDisplay.argtypes = [ctypes.c_char_p]
    xlib.XExtendedMaxRequestSize.restype = ctypes.c_long
    xlib.XExtendedMaxRequestSize.argtypes = [ctypes.c_void_p]
    xlib.XCloseDisplay.argtypes = [ctypes.c_void_p]
    dpy = xlib.XOpenDisplay(display_name().encode())
    assert dpy, "cannot open the row's display"
    try:
        units = xlib.XExtendedMaxRequestSize(dpy)
    finally:
        xlib.XCloseDisplay(dpy)
    assert units > 0, "the row's server has no big requests extension"
    return units * REQUEST_UNIT_BYTES - BIG_REQUEST_HEADER_BYTES


EDGE_TEXTS = [({"XWPE_TEST_SOURCE": (lambda _gate, d=delta: _text(_one_request_text_bytes() + d))}, delta)
              for delta in (-1, 0, 1)]     # one below the most one request carries, at it, one above


@pytest.mark.parametrize("xwpe,delta", EDGE_TEXTS, indirect=["xwpe"])
def test_a_copy_at_the_edge_of_one_request_arrives_whole(xwpe, delta):
    size = _one_request_text_bytes() + delta
    xwpe.key("ctrl+k")
    xwpe.key("x")                                      # Mark Whole
    xwpe.key("ctrl+c")
    wait_for(lambda: len(_selection()) == size, "the whole copy to reach the other program", PASTE_WAIT_S)
    assert xwpe.proc.poll() is None


ASKER = os.path.join(os.path.dirname(__file__), "incr_asker.py")
DIES_AT_BYTES = 20_000_000


def _start_program(tmp_path, request, script, *words):
    """Start the stand-in program @script on the row's display; what Client.wait_for() watches."""
    return launch_client(request.getfixturevalue("gui_owner"), tmp_path, request,
                         [SYSTEM_PYTHON, script] + [str(word) for word in words])


@stand_in_programs
@pytest.mark.parametrize("xwpe", [{"XWPE_TEST_SOURCE": _text(DIES_AT_BYTES)}], indirect=True)
def test_a_program_that_dies_half_way_through_a_paste_does_not_end_the_editor(xwpe, tmp_path, request):
    xwpe.key("ctrl+k")
    xwpe.key("x")                                      # Mark Whole
    xwpe.key("ctrl+c")
    wait_for(lambda: len(_selection()) == DIES_AT_BYTES, "the whole copy to reach another program", PASTE_WAIT_S)
    done = tmp_path / "asker.done"
    asker = _start_program(tmp_path, request, ASKER, done)
    Client.wait_for([asker], done.exists, "the asking program to take two pieces and end", READY_WAIT_S)
    xwpe.key("z")                                      # the editor still answers its keys
    saved = wait_for(lambda: (lambda t: t if t.startswith(b"z") else None)(_saved(xwpe)),
                     "the key after the asker died to reach the buffer", PASTE_WAIT_S)
    assert xwpe.proc.poll() is None, "the editor ended when a program died in the middle of its paste"
    assert saved.startswith(b"z")


def _start_stand_in(tmp_path, request, total, piece, pieces, delay=0.0, name="incr"):
    ready = tmp_path / (name + ".ready")
    program = _start_program(tmp_path, request, STAND_IN, total, piece, pieces, ready, delay)
    Client.wait_for([program], ready.exists, "the stand-in owner to take the selection", READY_WAIT_S)


@stand_in_programs
def test_an_owner_that_stops_half_way_pastes_nothing_and_the_editor_goes_on(xwpe, tmp_path, request):
    _start_stand_in(tmp_path, request, 3_000_000, 262_144, 3)
    xwpe.key("ctrl+v")
    gui_owner.hold_for(SILENCE_S, "the owner to stay silent past the limit the editor allows")
    xwpe.key("z")
    saved = wait_for(lambda: (lambda t: t if t.startswith(b"z") else None)(_saved(xwpe)),
                     "the key after the stopped paste to reach the buffer", READY_WAIT_S)
    assert xwpe.proc.poll() is None, "xwpe died on a paste from an owner that stopped"
    assert len(saved) == SOURCE_BYTES + 1, "a half text was pasted: %d bytes" % len(saved)


@stand_in_programs
def test_esc_stops_a_paste_that_is_waiting_for_the_owner(xwpe, tmp_path, request):
    _start_stand_in(tmp_path, request, 3_000_000, 262_144, 3)
    xwpe.key("ctrl+v")
    gui_owner.hold_for(INSIDE_SILENCE_S, "the owner to be silent, inside the limit")
    xwpe.key("Escape")
    xwpe.key("z")
    saved = wait_for(lambda: (lambda t: t if t.startswith(b"z") else None)(_saved(xwpe)),
                     "the key after the stopped paste to reach the buffer", READY_WAIT_S)
    assert xwpe.proc.poll() is None
    assert len(saved) == SOURCE_BYTES + 1, "a half text was pasted: %d bytes" % len(saved)


SLOW_TEXT_BYTES = 2_000_000
SLOW_PIECE_BYTES = 65_536
SLOW_PIECE_S = 0.25
BEFORE_ESC_S = 1.2
BEFORE_PASTE_S = 1.0
SECOND_PASTE_S = 14.0       # the second owner needs about 8 s for its pieces


@stand_in_programs
def test_a_stopped_paste_never_leaves_half_a_text_in_the_next_one(xwpe, tmp_path, request):
    _start_stand_in(tmp_path, request, SLOW_TEXT_BYTES, SLOW_PIECE_BYTES, "all", SLOW_PIECE_S, "first")
    xwpe.key("ctrl+v")
    gui_owner.hold_for(BEFORE_ESC_S, "the first slow owner to give a piece or two")
    xwpe.key("Escape")                                  # the paste is stopped; its owner still watches
    _start_stand_in(tmp_path, request, SLOW_TEXT_BYTES, SLOW_PIECE_BYTES, "all", SLOW_PIECE_S, "second")
    gui_owner.hold_for(BEFORE_PASTE_S, "the second owner to hold the clipboard")
    xwpe.key("ctrl+v")
    gui_owner.hold_for(SECOND_PASTE_S, "the second slow paste to end")
    xwpe.key("z")
    saved = wait_for(lambda: (lambda t: t if b"z" in t else None)(_saved(xwpe)),
                     "the key after the paste to reach the buffer", READY_WAIT_S)
    assert xwpe.proc.poll() is None
    added = len(saved) - SOURCE_BYTES - 1
    assert added in (0, SLOW_TEXT_BYTES), "part of a text was pasted as whole: %d of %d bytes" % (added, SLOW_TEXT_BYTES)


READER = os.path.join(os.path.dirname(__file__), "incr_reader.py")
ASKED_TEXT_BYTES = 20_000_000      # more than one request of the server carries: it goes in pieces
READER_PIECE_S = 0.1
NEW_COPY_AFTER_S = 1.5


def _reader_result(path):
    """(bytes, sha1) the stand-in reader wrote once it had the whole text, or None."""
    if not path.exists():
        return None
    words = path.read_text().split()
    if len(words) != 2:
        return None                                    # the reader is writing it right now
    return int(words[0]), words[1]


def _start_reader(tmp_path, request, name, delay):
    """A program that pastes the whole text, @delay seconds a piece: (the program, the file of its result)."""
    result = tmp_path / (name + ".result")
    return _start_program(tmp_path, request, READER, result, delay), result


def _copy_whole(xwpe):
    xwpe.key("ctrl+k")
    xwpe.key("x")                                      # Mark Whole
    xwpe.key("ctrl+c")


@stand_in_programs
@pytest.mark.parametrize("xwpe", [{"XWPE_TEST_SOURCE": _text(ASKED_TEXT_BYTES)}], indirect=True)
def test_programs_that_ask_at_the_same_time_each_get_the_whole_text(xwpe, tmp_path, request):
    want = (ASKED_TEXT_BYTES, hashlib.sha1(_text(ASKED_TEXT_BYTES).encode()).hexdigest())
    _copy_whole(xwpe)
    wait_for(lambda: len(_selection()) == ASKED_TEXT_BYTES, "the whole copy to reach another program", PASTE_WAIT_S)
    programs, results = zip(*[
        _start_reader(tmp_path, request, name, delay)
        for name, delay in (("slow1", READER_PIECE_S), ("quick", 0.0), ("slow2", READER_PIECE_S))])
    Client.wait_for(programs, lambda: all(_reader_result(r) for r in results),
                    "the three programs to end their paste", PASTE_WAIT_S)
    assert [_reader_result(r) for r in results] == [want] * 3
    assert xwpe.proc.poll() is None


@stand_in_programs
@pytest.mark.parametrize("xwpe", [{"XWPE_TEST_SOURCE": _text(ASKED_TEXT_BYTES)}], indirect=True)
def test_an_asker_that_dies_does_not_cut_the_others(xwpe, tmp_path, request):
    want = (ASKED_TEXT_BYTES, hashlib.sha1(_text(ASKED_TEXT_BYTES).encode()).hexdigest())
    _copy_whole(xwpe)
    wait_for(lambda: len(_selection()) == ASKED_TEXT_BYTES, "the whole copy to reach another program", PASTE_WAIT_S)
    slow_program, slow = _start_reader(tmp_path, request, "slow", READER_PIECE_S)
    died = tmp_path / "asker.done"
    asker = _start_program(tmp_path, request, ASKER, died)
    quick_program, quick = _start_reader(tmp_path, request, "quick", 0.0)
    Client.wait_for([slow_program, asker, quick_program],
                    lambda: died.exists() and _reader_result(slow) and _reader_result(quick),
                    "the two programs that stay to end their paste", PASTE_WAIT_S)
    assert [_reader_result(slow), _reader_result(quick)] == [want] * 2
    assert xwpe.proc.poll() is None


@stand_in_programs
@pytest.mark.parametrize("xwpe", [{"XWPE_TEST_SOURCE": _text(ASKED_TEXT_BYTES)}], indirect=True)
def test_a_new_copy_does_not_cut_a_paste_that_is_under_way(xwpe, tmp_path, request):
    want = (ASKED_TEXT_BYTES, hashlib.sha1(_text(ASKED_TEXT_BYTES).encode()).hexdigest())
    _copy_whole(xwpe)
    wait_for(lambda: len(_selection()) == ASKED_TEXT_BYTES, "the whole copy to reach another program", PASTE_WAIT_S)
    program, result = _start_reader(tmp_path, request, "slow", READER_PIECE_S)
    gui_owner.hold_for(NEW_COPY_AFTER_S, "the slow program to be half way through its paste")
    assert _reader_result(result) is None, "the paste ended before the new Copy"
    xwpe.key("ctrl+k")
    xwpe.key("h")                                      # Hide Block
    xwpe.key("ctrl+Home")
    xwpe.key("shift+Down")
    xwpe.key("ctrl+c")
    wait_for(lambda: len(_selection()) < ASKED_TEXT_BYTES, "the new copy to reach another program", PASTE_WAIT_S)
    Client.wait_for([program], lambda: _reader_result(result), "the slow program to end its paste", PASTE_WAIT_S)
    assert _reader_result(result) == want, "the paste under way was cut or changed by the new Copy"
    assert xwpe.proc.poll() is None
