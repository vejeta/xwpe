"""A Copy that other programs did not get gives the editor's own copy at the next Paste (X11, and Wayland).

Another program (xclip) owns the CLIPBOARD with its own text.  The editor's
hand-over of a Copy is refused (XWPE_TEST_FAULT=clip-handover:1, as no memory
for the selection does), so the selection is still the other program's.  The
next Paste must give the text the user copied, not that program's, and the row
must say that other programs did not get the copy.  The rows of the terminal
are in tests/test_clip_handover.py; this module also runs under the native
Wayland backend through tests/wayland/test_clip_handover.py.
"""
import subprocess
import time

import pytest
from host_tools import needs

from conftest import X_TOOL_S, xtool_env

pytestmark = needs("xclip")

REFUSED_ENV = {"XWPE_TEST_FAULT": "clip-handover:1"}
OTHER = "OTHER_PROGRAMS_TEXT"
NOT_HANDED = "Other programs did not get the copy"


def _other_program_owns_the_clipboard():
    subprocess.run(["xclip", "-selection", "clipboard"], input=OTHER.encode(),
                   env=xtool_env(), timeout=X_TOOL_S)
    time.sleep(0.3)


def _mark_whole_and_copy(xwpe):
    xwpe.key("ctrl+k")
    xwpe.key("x")
    xwpe.key("ctrl+c", delay=0.6)


@pytest.mark.parametrize("xwpe", [REFUSED_ENV], indirect=True)
def test_a_paste_after_a_refused_copy_gives_the_own_copy_not_the_other_programs(xwpe):
    _other_program_owns_the_clipboard()
    _mark_whole_and_copy(xwpe)
    xwpe.key("ctrl+v", delay=0.6)
    xwpe.save()
    with open(xwpe.srcfile, "rb") as fh:
        text = fh.read().decode("utf-8", "replace")
    assert OTHER not in text, "the other program's text was pasted over the copy: %r" % text
    assert text.count("int main") == 2, "the own copy was not pasted: %r" % text
