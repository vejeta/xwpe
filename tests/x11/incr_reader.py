"""A stand-in program that pastes the editor's copy in full, slowly if told (INCR).

Run with the system python (python-xlib), not the test venv:
  python3 incr_reader.py <result-file> [<seconds-per-piece>]

It asks the owner of CLIPBOARD for UTF8_STRING, takes every piece of the
answer (waiting <seconds-per-piece> before it deletes each one, which is what
asks the owner for the next), and writes <result-file> with the number of
bytes and the SHA-1 of the text it got: "<bytes> <sha1>".
"""
import hashlib
import signal
import sys

from Xlib import X, display

RESULT = sys.argv[1]
DELAY = float(sys.argv[2]) if len(sys.argv) > 2 else 0.0


def hold_for(seconds):
    """Keep the piece for a while before deleting it: a slow program."""
    signal.signal(signal.SIGALRM, lambda *_: None)
    signal.setitimer(signal.ITIMER_REAL, seconds)
    signal.pause()


def main():
    d = display.Display()
    win = d.screen().root.create_window(0, 0, 1, 1, 0, d.screen().root_depth,
                                        event_mask=X.PropertyChangeMask)
    clip, utf8 = d.intern_atom("CLIPBOARD"), d.intern_atom("UTF8_STRING")
    incr, prop = d.intern_atom("INCR"), d.intern_atom("READER_PROPERTY")
    win.convert_selection(clip, utf8, prop, X.CurrentTime)
    d.flush()
    got, incremental = bytearray(), False
    while True:
        ev = d.next_event()
        if ev.type == X.SelectionNotify and ev.property == prop:
            data = win.get_full_property(prop, X.AnyPropertyType)
            if data is None:
                break
            incremental = data.property_type == incr
            if not incremental:
                got += bytes(data.value)
                break
            win.delete_property(prop)
            d.flush()
        elif incremental and ev.type == X.PropertyNotify and ev.atom == prop and ev.state == X.PropertyNewValue:
            data = win.get_full_property(prop, X.AnyPropertyType)
            if data is None:
                continue
            if len(data.value) == 0:
                win.delete_property(prop)
                d.flush()
                break
            got += bytes(data.value)
            if DELAY:
                hold_for(DELAY)
            win.delete_property(prop)
            d.flush()
    with open(RESULT, "w") as fh:
        fh.write("%d %s" % (len(got), hashlib.sha1(bytes(got)).hexdigest()))
    win.destroy()
    d.close()


main()
