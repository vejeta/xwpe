"""A Copy that other programs did not get gives the editor's own copy at the next Paste (native Wayland).

Another client (wl-copy) owns the selection with its own text.  The editor's
hand-over of a Copy is refused (XWPE_TEST_FAULT=clip-handover:1, as no memory
for the data source does), so the selection is still the other client's.  The
next Paste must give the text the user copied, not that client's.  The terminal
rows are in tests/test_clip_handover.py, the X11 twin in
tests/x11/test_clip_handover.py.
"""
import subprocess
import time

import pytest
from host_tools import needs

pytestmark = needs("wl-copy", "wl-paste")

REFUSED_ENV = {"XWPE_TEST_FAULT": "clip-handover:1"}
OTHER = "OTHER_CLIENTS_TEXT"


@pytest.mark.parametrize("xwpe", [REFUSED_ENV], indirect=True)
def test_a_paste_after_a_refused_copy_gives_the_own_copy_not_the_other_clients(xwpe):
    subprocess.run(["wl-copy", OTHER], env=xwpe.env, stderr=subprocess.DEVNULL, timeout=5)
    time.sleep(0.6)
    xwpe.key("ctrl+k")
    xwpe.key("x")                      # Mark Whole
    xwpe.key("ctrl+c")                 # Copy: the hand-over is refused
    time.sleep(0.6)
    xwpe.key("ctrl+v")
    xwpe.save()
    text = xwpe.saved_text()
    assert OTHER not in text, "the other client's text was pasted over the copy: %r" % text
    assert text.count("int main") == 2, "the own copy was not pasted: %r" % text
