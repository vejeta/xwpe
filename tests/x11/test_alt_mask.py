"""Which X modifier the graphical editor takes as Alt.

At start the editor asks the server's modifier map which modifier carries
Alt_L, Alt_R, Meta_L or Meta_R and takes that one, so the Alt menus and the
Alt-Q / Alt-F5 prefixes work on any X server (Xvfb, XQuartz, libx11-compat)
without a resource.  The xwpe.altMask resource, when set, still wins.  Each row
reads the editor's own word for the choice in $XWPE_UI_TRACE
("x11 alt mask <name> (<how>)") and then uses the key: Alt-F opens File, whose
Save (S) is seen on disk.  The Wayland backend has no modifier map and is not
affected.
"""
import pytest
from host_tools import needs

import gui_owner as owner_api

pytestmark = needs("xmodmap")

NO_RESOURCE = {"XWPE_TEST_ALT_RESOURCE": "", "XWPE_TEST_UI_TRACE": True}
RESOURCE_MOD3 = {"XWPE_TEST_ALT_RESOURCE": "mod3", "XWPE_TEST_UI_TRACE": True}
XMODMAP_S = 10
ALT_KEYSYM = "Alt_L"


def _xmodmap(display, *expressions):
    """Run xmodmap on the row's display with the given -e expressions."""
    argv = ["xmodmap"]
    for expression in expressions:
        argv += ["-e", expression]
    owner_api.run_tool(argv, XMODMAP_S, display=display, check=True)


def _modifier_of_alt(display):
    """The modifier ("mod1" .. "mod5") the display carries Alt_L on, or None."""
    out = owner_api.run_tool(["xmodmap", "-pm"], XMODMAP_S,
                             display=display).stdout.decode()
    for line in out.splitlines():
        words = line.split()
        if words and words[0].startswith("mod") and ALT_KEYSYM in line:
            return words[0]
    return None


@pytest.fixture
def alt_on_mod4(display_row):
    """The row's display with Alt_L moved from Mod1 to Mod4, put back after.
    The editor of the row starts after this fixture, so it sees the move."""
    display = display_row.x_display
    if _modifier_of_alt(display) != "mod1":
        pytest.skip("Alt_L is not on mod1 on this display to start with")
    try:
        _xmodmap(display, "remove mod1 = " + ALT_KEYSYM,
                 "add mod4 = " + ALT_KEYSYM)
        yield
    finally:
        _xmodmap(display, "remove mod4 = " + ALT_KEYSYM,
                 "add mod1 = " + ALT_KEYSYM)


def _alt_f_saves(xwpe, letter):
    """Type @letter, then File -> Save by its keys; True when it is on disk.
    Without a working Alt the keys are text and nothing is saved."""
    xwpe.type(letter)
    xwpe.menu("f", "s")
    return xwpe.saved_text().startswith(letter)


# @scenario SC-x11-alt-mask-01
@pytest.mark.parametrize("xwpe", [NO_RESOURCE], indirect=True)
def test_alt_is_found_on_mod1_from_the_server(xwpe):
    """No resource, Alt_L on Mod1: the editor names mod1 as found from the
    server, and Alt-F opens File."""
    line = owner_trace(xwpe, "x11 alt mask")
    assert line.endswith("x11 alt mask mod1 (server)"), line
    assert _alt_f_saves(xwpe, "X"), "Alt-F did not open the File menu"


# @scenario SC-x11-alt-mask-02
@pytest.mark.parametrize("xwpe", [NO_RESOURCE], indirect=True)
def test_alt_follows_the_server_to_mod4(alt_on_mod4, xwpe):
    """No resource, Alt_L moved to Mod4: the mask follows it and Alt-F still
    opens File.  On the old fixed Mod1 (Linux) this row is red."""
    line = owner_trace(xwpe, "x11 alt mask")
    assert line.endswith("x11 alt mask mod4 (server)"), line
    assert _alt_f_saves(xwpe, "Y"), "Alt-F did not open the File menu"


# @scenario SC-x11-alt-mask-03
@pytest.mark.parametrize("xwpe", [RESOURCE_MOD3], indirect=True)
def test_the_resource_wins_over_the_server(xwpe):
    """xwpe.altMask: mod3 is taken though the server carries Alt on Mod1."""
    line = owner_trace(xwpe, "x11 alt mask")
    assert line.endswith("x11 alt mask mod3 (resource)"), line


# @scenario SC-x11-alt-mask-04
@pytest.mark.parametrize("xwpe", [NO_RESOURCE], indirect=True)
def test_a_server_that_is_not_xquartz_never_gets_the_option_hint(xwpe):
    """The hint that explains the Option key is for XQuartz with no Alt key
    bound; the row's server is neither, so the editor says it is off.  The
    other cases (XQuartz with and without an Alt key, the two ways of naming
    XQuartz, said once) are the C unit tests/test_xim.c: no server of the
    harness gives XQuartz's vendor string."""
    line = owner_trace(xwpe, "x11 option hint")
    assert line.endswith("x11 option hint off"), line


def owner_trace(xwpe, needle):
    """The first line of the editor's trace holding @needle ("" if none)."""
    return owner_api.trace_line(xwpe.ui_trace, needle)
