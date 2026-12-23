"""X11 GUI test: a marker (Ctrl-K n) follows its text.

The terminal row is tests/test_editing_commands.py::
test_a_marker_follows_its_text_when_lines_are_put_in_above; this is the same
row through the X11 input path.  The file is the fixture's C file; marker 1 is
set on column 2 of its fourth line, two lines are put in above it, and Ctrl-O 1
must take the cursor to the same character of the same line, where X is typed:
the saved file is the ground truth.
"""

# @scenario SC-markers-follow-01


def test_a_marker_follows_its_text_when_lines_are_put_in_above(xwpe):
    """Two lines put in at the top: Ctrl-O 1 goes to the character marker 1
    was set on, not to the row number it had."""
    for _ in range(3):
        xwpe.key("Down", delay=0.2)
    xwpe.key("Home", delay=0.2)
    xwpe.key("Right", delay=0.2)
    xwpe.key("Right", delay=0.2)
    xwpe.key("ctrl+k", delay=0.2)
    xwpe.key("1", delay=0.3)                       # marker 1 on column 2 of "  int c = 3;"
    for _ in range(3):
        xwpe.key("Up", delay=0.2)
    xwpe.key("Home", delay=0.2)
    xwpe.key("Return", delay=0.3)
    xwpe.key("Return", delay=0.3)                  # two empty lines above everything
    xwpe.key("ctrl+o", delay=0.2)
    xwpe.key("1", delay=0.4)
    xwpe.key("X", delay=0.3)
    xwpe.save()
    assert xwpe.proc.poll() is None, "xwpe died on Ctrl-O 1"
    assert xwpe.saved_text() == ("\n\nint main(){\n  int a = 1;\n  int b = 2;\n"
                                 "  Xint c = 3;\n  int d = 4;\n  int e = 5;\n"
                                 "  int f = 6;\n  return 0;\n}\n"), \
        "marker 1 stayed on its row number: %r" % xwpe.saved_text()
