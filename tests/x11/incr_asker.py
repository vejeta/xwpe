"""A stand-in program that pastes from the editor and dies half way (INCR).

Run with the system python (python-xlib), not the test venv:
  python3 incr_asker.py <done-file>

It asks the owner of CLIPBOARD for UTF8_STRING, takes the first piece of the
answer, and then ends without reading the rest, so its window is gone while
the editor still has pieces to give.  It writes <done-file> just before it ends.
"""
import sys

from Xlib import X, display
from Xlib.protocol import event

DONE = sys.argv[1]


def main():
    d = display.Display()
    win = d.screen().root.create_window(0, 0, 1, 1, 0, d.screen().root_depth,
                                        event_mask=X.PropertyChangeMask)
    clip, utf8 = d.intern_atom("CLIPBOARD"), d.intern_atom("UTF8_STRING")
    incr, prop = d.intern_atom("INCR"), d.intern_atom("ASKER_PROPERTY")
    win.convert_selection(clip, utf8, prop, X.CurrentTime)
    d.flush()
    pieces = 0
    while pieces < 2:
        ev = d.next_event()
        if ev.type == X.SelectionNotify and ev.property == prop:
            got = win.get_full_property(prop, X.AnyPropertyType)      # the INCR announcement: reading it deletes it
            if got is None or got.property_type != incr:
                break
            win.delete_property(prop)
            d.flush()
        elif ev.type == X.PropertyNotify and ev.atom == prop and ev.state == X.PropertyNewValue:
            win.get_full_property(prop, X.AnyPropertyType)
            win.delete_property(prop)
            d.flush()
            pieces += 1
    open(DONE, "w").close()
    win.destroy()
    d.close()


main()
