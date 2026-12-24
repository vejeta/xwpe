"""A stand-in selection owner that hands its text over in pieces (INCR) and can stop half way.

Run with the system python (python-xlib), not the test venv:
  python3 incr_owner.py <bytes> <piece-bytes> <pieces-before-stopping|all> <ready-file> [<seconds-per-piece>]

It owns CLIPBOARD with <bytes> bytes of numbered lines, answers a request for
UTF8_STRING with the INCR protocol, sends <piece-bytes> per piece, and after
<pieces-before-stopping> pieces goes silent for good (or sends them all).  It
writes <ready-file> once it owns the selection.
"""
import select
import sys

from Xlib import X, display
from Xlib.protocol import event

TOTAL, PIECE, STOP_AFTER, READY = int(sys.argv[1]), int(sys.argv[2]), sys.argv[3], sys.argv[4]
DELAY = float(sys.argv[5]) if len(sys.argv) > 5 else 0.0   # seconds before each piece
LINE = b"line of the stand-in owner's text %08d\n"


def make_text(n):
    out, i = bytearray(), 0
    while len(out) < n:
        out += LINE % i
        i += 1
    return bytes(out[:n])


def main():
    d = display.Display()
    win = d.screen().root.create_window(0, 0, 1, 1, 0, d.screen().root_depth)
    clip, utf8, incr = d.intern_atom("CLIPBOARD"), d.intern_atom("UTF8_STRING"), d.intern_atom("INCR")
    targets = d.intern_atom("TARGETS")
    text = make_text(TOTAL)
    win.set_selection_owner(clip, X.CurrentTime)
    d.flush()
    open(READY, "w").close()
    sending = None                                  # (requestor, property, offset, pieces sent)
    while True:
        ev = d.next_event()
        if ev.type == X.SelectionRequest:
            note = event.SelectionNotify(time=ev.time, requestor=ev.requestor, selection=ev.selection,
                                         target=ev.target, property=ev.property)
            if ev.target == targets:
                ev.requestor.change_property(ev.property, d.intern_atom("ATOM"), 32, [targets, utf8])
            elif ev.target == utf8:
                ev.requestor.change_attributes(event_mask=X.PropertyChangeMask)
                ev.requestor.change_property(ev.property, incr, 32, [TOTAL])
                sending = [ev.requestor, ev.property, 0, 0]
            else:
                note.property = X.NONE
            ev.requestor.send_event(note)
            d.flush()
        elif ev.type == X.PropertyNotify and sending and ev.state == X.PropertyDelete \
                and ev.window.id == sending[0].id and ev.atom == sending[1]:
            req, prop, off, sent = sending
            if STOP_AFTER != "all" and sent >= int(STOP_AFTER):
                continue                            # the owner stops answering, half way
            chunk = text[off:off + PIECE]
            if DELAY:
                select.select([], [], [], DELAY)     # a slow program: each piece takes its time
            req.change_property(prop, utf8, 8, chunk)
            sending[2], sending[3] = off + len(chunk), sent + 1
            d.flush()


main()
