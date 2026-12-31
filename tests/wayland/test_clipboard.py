"""Native-Wayland OS-clipboard integration (wl_data_device).

A plain Copy in xwpe owns the Wayland selection as UTF-8, so the text is
pasteable in any other Wayland client; a Paste pulls in whatever another client
put on the selection.  Unlike the X11 twin (tests/x11/test_clipboard.py, which
reads the X selections with xclip), this drives the selection with wl-clipboard
(wl-copy / wl-paste) against the same headless weston the `xwpe` fixture uses.

Skips cleanly when wl-clipboard is not installed."""
import os
import signal
import time

import pytest
from host_tools import needs

from conftest import changed_pixels, launch_client
from gui_owner import current, wait_for
from test_selection_keys import (SAME_FIELD_PIXELS, close_dialog,
                                 copy_two_lines, field_image, open_find)

pytestmark = needs("wl-copy", "wl-paste")      # the wl-clipboard package


def _wl_paste(xwpe):
    return xwpe.clipboard_tool("wl-paste", "-n").stdout.decode("utf-8", "replace")


def _wl_copy(xwpe, text):
    xwpe.clipboard_tool("wl-copy", text)


def _wl_paste_primary(xwpe):
    return xwpe.clipboard_tool("wl-paste", "--primary", "-n").stdout.decode("utf-8", "replace")


def _wl_copy_primary(xwpe, text):
    xwpe.clipboard_tool("wl-copy", "--primary", text)


def _primary_supported(xwpe):
    """True if the compositor exposes the primary selection (middle-click).
    Some compositors -- notably the headless weston used in CI -- ship without
    zwp_primary_selection_v1; xwpe degrades gracefully there (it just owns the
    CLIPBOARD), and the middle-click path is exercised on a real desktop.
    wl-copy fails where there is none."""
    return xwpe.clipboard_tool("wl-copy", "--primary", "--clear").returncode == 0


def test_copy_owns_wayland_selection(xwpe):
    """^K X (Mark Whole) + ^C makes xwpe own the wl selection with the buffer text,
    readable by any other Wayland app (wl-paste)."""
    xwpe.key("ctrl+k")
    xwpe.key("x")            # Mark Whole
    xwpe.key("ctrl+c")       # Copy -> internal clipboard + wl selection
    time.sleep(0.6)
    got = _wl_paste(xwpe)
    assert xwpe.proc.poll() is None, "xwpe died on Copy"
    assert "int main" in got, \
        "wl-paste should read xwpe's copied buffer text, got %r" % got


def test_paste_pulls_external_selection(xwpe):
    """A wl-copy from another client -> ^V inserts that text into the buffer."""
    _wl_copy(xwpe, "WL_EXTERNAL_PASTE_MARKER")
    time.sleep(0.6)
    xwpe.key("ctrl+v")       # Paste reads the external wl selection
    xwpe.save()
    assert xwpe.proc.poll() is None, "xwpe died on Paste"
    assert "WL_EXTERNAL_PASTE_MARKER" in xwpe.saved_text(), \
        "^V should insert the external wl selection, got %r" % xwpe.saved_text()


# @scenario SC-line-endings-30
def test_paste_of_windows_line_breaks_leaves_no_carriage_returns(xwpe):
    """Text another client copied with CR LF line breaks arrives as lines,
    with no stray carriage return at the end of a row."""
    _wl_copy(xwpe, "X\r\nY\r\n")
    time.sleep(0.6)
    xwpe.key("ctrl+v")
    xwpe.save()
    with open(xwpe.srcfile, "rb") as fh:
        saved = fh.read()
    assert saved.startswith(b"X\nY\nint main"), saved[:20]
    assert b"\r" not in saved[:12], saved[:20]


def test_paste_of_control_bytes_and_key_sequences_is_text(xwpe):
    """What another client copied is text: a Ctrl-U byte, the Esc of an
    Up-arrow sequence and an Alt chord go into the file as bytes, and none
    runs a command."""
    pasted = "A\x15B\x1b[AC\x1bxD"
    _wl_copy(xwpe, pasted)
    assert _wl_paste(xwpe) == pasted             # the owner answers: it holds the selection
    xwpe.key("ctrl+v")
    xwpe.save()
    with open(xwpe.srcfile, "rb") as fh:
        saved = fh.read()
    assert saved.startswith(pasted.encode()), saved[:24]


def test_copy_owns_primary_selection(xwpe):
    """^K X (Mark Whole) + ^C also makes xwpe own the PRIMARY selection, so a
    middle-click paste in a Wayland app gets the text -- matching the X11 backend
    which owns PRIMARY and CLIPBOARD together.  wl-paste --primary reads it."""
    if not _primary_supported(xwpe):
        pytest.skip("compositor lacks primary selection (zwp_primary_selection_v1)")
    xwpe.key("ctrl+k")
    xwpe.key("x")            # Mark Whole
    xwpe.key("ctrl+c")       # Copy -> internal + wl CLIPBOARD + wl PRIMARY
    time.sleep(0.6)
    got = _wl_paste_primary(xwpe)
    assert xwpe.proc.poll() is None, "xwpe died on Copy"
    assert "int main" in got, \
        "wl-paste --primary should read xwpe's copied text, got %r" % got


def test_paste_pulls_external_primary(xwpe):
    """Text placed only on the PRIMARY selection by another client is pasted by
    ^V: the reader falls back to PRIMARY after CLIPBOARD, like the X11 twin."""
    if not _primary_supported(xwpe):
        pytest.skip("compositor lacks primary selection (zwp_primary_selection_v1)")
    _wl_copy_primary(xwpe, "WL_PRIMARY_PASTE_MARKER")
    time.sleep(0.6)
    xwpe.key("ctrl+v")       # no CLIPBOARD owner -> reader falls back to PRIMARY
    xwpe.save()
    assert xwpe.proc.poll() is None, "xwpe died on Paste"
    assert "WL_PRIMARY_PASTE_MARKER" in xwpe.saved_text(), \
        "^V should fall back to the PRIMARY selection, got %r" % xwpe.saved_text()


def _mark_first_word(xwpe):
    """Mark "int", the first three characters of the first line."""
    xwpe.key("ctrl+k"); xwpe.key("b")
    xwpe.key("Right"); xwpe.key("Right"); xwpe.key("Right")
    xwpe.key("ctrl+k"); xwpe.key("k")


def _own_both(xwpe, text):
    """Make another client own the selection, and PRIMARY too where the
    compositor has one, so the editor owns neither."""
    _wl_copy(xwpe, text)
    if _primary_supported(xwpe):
        _wl_copy_primary(xwpe, text)
    time.sleep(0.4)


# @scenario SC-display-02
def test_alt_delete_owns_the_wayland_selection(xwpe):
    """Alt-Delete copies the marked block and owns the Wayland selection with
    it; the editor does not end (the key used to call a slot Wayland left
    empty)."""
    _mark_first_word(xwpe)
    xwpe.key("alt+Delete", delay=0.6)
    time.sleep(0.4)
    assert xwpe.proc.poll() is None, "xwpe died on Alt-Delete"
    assert _wl_paste(xwpe) == "int", \
        "wl-paste should read the block, got %r" % _wl_paste(xwpe)


# @scenario SC-edit-model-26
@pytest.mark.parametrize("copy", ["ctrl+Insert", "shift+Delete"], ids=["copy", "cut"])
@pytest.mark.parametrize("xwpe", [{"XWPE_TEST_SOURCE": "aa\nbb\ncc\ndd\n"}], indirect=True)
def test_the_last_line_marked_as_a_line_is_pasted_as_a_line(xwpe, copy):
    """Ctrl-K L on the last line, Ctrl-Ins or Shift-Del, Shift-Ins above another line.  Another client gets the line
    without its break, as of any other line."""
    xwpe.key("ctrl+Page_Down")
    xwpe.key("ctrl+k"); xwpe.key("l")
    xwpe.key(copy, delay=0.6)
    assert _wl_paste(xwpe) == "dd"
    xwpe.key("ctrl+Page_Up"); xwpe.key("Home"); xwpe.key("Down")
    xwpe.key("shift+Insert", delay=0.6)
    xwpe.save()
    with open(xwpe.srcfile) as fh:
        assert fh.read() == "aa\ndd\nbb\ncc\n" + ("dd\n" if copy == "ctrl+Insert" else "")


# @scenario SC-display-02
def test_alt_insert_pastes_an_external_selection(xwpe):
    """Alt-Insert pastes what another client put on the selection."""
    _own_both(xwpe, "WLALTINSERT_7")
    xwpe.key("alt+Insert", delay=0.8)
    assert xwpe.proc.poll() is None, "xwpe died on Alt-Insert"
    xwpe.save()
    assert xwpe.saved_text().startswith("WLALTINSERT_7int main"), \
        "Alt-Insert should paste the external selection, got %r" % \
        xwpe.saved_text()[:40]


# @scenario SC-display-03
def test_alt_insert_in_a_field_takes_an_external_selection_whole(xwpe):
    """The field pastes an external selection in full, whatever length the
    editor's own clipboard had."""
    external = "external text that is long"
    copy_two_lines(xwpe)               # the editor's clipboard: an 11 byte line
    _own_both(xwpe, external)
    dialog = open_find(xwpe)
    xwpe.key("alt+Insert", delay=0.8)
    assert xwpe.proc.poll() is None, "xwpe died on Alt-Insert in a field"
    pasted = field_image(xwpe, dialog)
    close_dialog(xwpe)
    open_find(xwpe)
    xwpe.type(external, delay=0.6)
    typed = field_image(xwpe, dialog)
    close_dialog(xwpe)
    assert changed_pixels(pasted, typed) < SAME_FIELD_PIXELS, \
        "the field should hold all of %r" % external


# @scenario SC-display-02
@pytest.mark.parametrize("paste_key", ["ctrl+v", "alt+Insert"])
def test_paste_ignores_another_clients_primary_while_the_editor_owns_the_clipboard(
        xwpe, paste_key):
    """The editor copies, so it owns the CLIPBOARD; another client then takes
    PRIMARY.  Paste uses the editor's own text, as it does on X11, and not
    the other client's PRIMARY."""
    if not _primary_supported(xwpe):
        pytest.skip("compositor lacks primary selection (zwp_primary_selection_v1)")
    _mark_first_word(xwpe)
    xwpe.key("ctrl+Insert", delay=0.6)       # Copy: the editor owns CLIPBOARD
    time.sleep(0.4)
    _wl_copy_primary(xwpe, "OTHERPRIMARY")
    time.sleep(0.4)
    xwpe.key("End", paste_key, delay=0.8)
    assert xwpe.proc.poll() is None, "xwpe died on the paste"
    xwpe.save()
    line = xwpe.saved_text().splitlines()[0]
    assert line == "int main(){int", \
        "paste should use the editor's text, the first line is %r" % line


# @scenario SC-display-02
@pytest.mark.parametrize("paste_key", ["ctrl+v", "alt+Insert"])
def test_paste_takes_a_copy_made_in_another_application_after_the_editors(
        xwpe, paste_key):
    """The editor copies, then a browser copies with Ctrl-C and takes
    CLIPBOARD; where the compositor has a primary selection the editor still
    owns PRIMARY.  Paste inserts the browser's text, the newest copy.  A
    compositor without a primary selection (the headless weston) cannot put
    the editor in the state that failed; running the editor under gdb with
    g_pclip_we_own set to 1 at the start of e_clip_w_get shows it there."""
    _mark_first_word(xwpe)
    xwpe.key("ctrl+Insert", delay=0.6)       # Copy: the editor owns CLIPBOARD
    time.sleep(0.4)
    _wl_copy(xwpe, "BROWSERCOPY_9")      # another client takes CLIPBOARD
    time.sleep(0.4)
    xwpe.key("End", paste_key, delay=0.8)
    assert xwpe.proc.poll() is None, "xwpe died on the paste"
    xwpe.save()
    line = xwpe.saved_text().splitlines()[0]
    assert line == "int main(){BROWSERCOPY_9", \
        "paste should insert the browser's text, the first line is %r" % line


SILENT_TEXT = "WL_SILENT_OWNER"
OFFER_WAIT_S = 10.0
# The paste of a silent owner ends at the wait's own bound (CLIP_IDLE_MS,
# 2 s); this is how long the row gives the keys queued behind it to land.
GIVE_UP_SAVE_S = 10.0


def _start_silent_owner(xwpe, request, workdir):
    """A client that owns CLIPBOARD and, stopped, never answers a request for
    its text.  wl-copy --foreground serves the selection itself, so the row
    holds the owned process and stops it: the paste then waits for an owner
    that is alive and says nothing, which is the case a headless row could
    not reach before."""
    peer = launch_client(current(), workdir, request,
                         ["wl-copy", "--foreground", SILENT_TEXT])
    wait_for(lambda: _wl_paste(xwpe) == SILENT_TEXT,
             "the peer to own the selection", OFFER_WAIT_S)
    os.kill(peer.pid, signal.SIGSTOP)
    return peer


def _let_go(peer):
    """Run the stopped peer again; the row's end ends it."""
    os.kill(peer.pid, signal.SIGCONT)


# @scenario SC-display-02
def test_paste_from_a_silent_owner_gives_up_and_the_editor_goes_on(
        xwpe, request, tmp_path):
    """An owner that never answers ends the paste at the wait's own bound:
    nothing is inserted, the editor lives, and the key typed while it waited
    reaches the buffer.  The X11 twin is
    tests/x11/test_clipboard_slow_owner.py, whose owner is a client the row
    builds; here the owner is a stopped wl-copy."""
    peer = _start_silent_owner(xwpe, request, tmp_path)
    try:
        xwpe.key_now("ctrl+v")
        xwpe.key_now("z")             # served once the paste has given up
        xwpe.save(settle=GIVE_UP_SAVE_S)
        assert xwpe.proc.poll() is None, \
            "xwpe died on a paste from a silent owner"
        saved = xwpe.saved_text()
        assert SILENT_TEXT not in saved, \
            "a silent owner's text was pasted: %r" % saved[:80]
        assert saved.startswith("z"), \
            "the key typed during the silent paste did not arrive: %r" % saved[:40]
    finally:
        _let_go(peer)


HALF_LINE = "half of a text line %04d\n"
HALF_TEXT = "".join(HALF_LINE % i for i in range(1000))
HALF_SENT = 5000
STEADY_S = 0.3             # between the pieces of the owner that never ends
# wl-copy hands its text over with the cat of its PATH: this one sends the start of it, and then nothing
# or one more line at a time, for as long as the gate file is there.
HALF_CAT = """#!/bin/sh
[ -e '{gate}' ] || exec /bin/cat "$@"
/usr/bin/head -c {sent} "$@"    # gnu-ok: FreeBSD's head has -c too, and Wayland runs nowhere else
while [ -e '{gate}' ]; do {then}sleep {pause}; done
"""
THEN = {"silent": "", "steady": "echo one more line; "}


def _start_half_owner(xwpe, request, workdir, then):
    """A client that owns CLIPBOARD and, once the returned gate file is made, never sends its text whole."""
    gate, text, tools = workdir / "gate", workdir / "whole.txt", workdir / "tools"
    tools.mkdir()
    text.write_text(HALF_TEXT)
    cat = tools / "cat"
    cat.write_text(HALF_CAT.format(gate=gate, sent=HALF_SENT, then=THEN[then], pause=STEADY_S))
    cat.chmod(0o755)
    launch_client(current(), workdir, request,
                  ["sh", "-c", 'PATH="$1:$PATH" exec wl-copy --foreground --type text/plain\\;charset=utf-8 < "$2"',
                   "sh", str(tools), str(text)])
    wait_for(lambda: _wl_paste(xwpe).strip() == HALF_TEXT.strip(), "the peer to own the selection", OFFER_WAIT_S)
    gate.touch()
    return gate


def _said(xwpe, start):
    """The lines of the editor's trace that begin with @start: "say " is what the status row told."""
    with open(xwpe.ui_trace, encoding="utf-8", errors="replace") as f:
        return "".join(line for line in f if line.startswith(start))


# @scenario SC-display-02
@pytest.mark.parametrize("xwpe", [{"XWPE_TEST_UI_TRACE": True}], indirect=True)
@pytest.mark.parametrize("then,says", [
    ("silent", "stopped sending after %d bytes of the clipboard: nothing pasted" % HALF_SENT),
    ("steady", "The paste was stopped after"),
])
def test_a_paste_that_did_not_come_whole_is_told_and_leaves_nothing(xwpe, request, tmp_path, then, says):
    """The owner sends the start of its text and falls silent, or never comes to an end and Esc stops the
    paste: half a text is not pasted as if it were the whole one, and the status row says why.  The X11 twin
    is tests/x11/test_clipboard_incr.py."""
    gate = _start_half_owner(xwpe, request, tmp_path, then)
    try:
        xwpe.key_now("ctrl+v")
        if then == "steady":
            wait_for(lambda: "have=%d" % HALF_SENT in _said(xwpe, "clip pieces"),
                     "the start of the text to come", OFFER_WAIT_S)
            xwpe.key_now("Escape")
        wait_for(lambda: says in _said(xwpe, "say "), "the status row to say %r" % says, OFFER_WAIT_S)
        xwpe.key_now("z")
        xwpe.save(settle=GIVE_UP_SAVE_S)
        saved = xwpe.saved_text()
        assert "half of a text" not in saved, "half a text was pasted: %r" % saved[:80]
        assert saved.startswith("z"), "the key after the paste did not arrive: %r" % saved[:40]
    finally:
        gate.unlink()
