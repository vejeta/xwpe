"""Replace with Back from Cursor changes nothing below the cursor, under a real X server.

Twin of tests/test_replace_back_from_cursor.py.
"""
LINES = ("qz one", "qz two qz", "qz three ")


def test_change_all_back_from_the_cursor_changes_nothing_below_it(xwpe):
    for line in LINES[:-1]:
        xwpe.type(line)
        xwpe.key("Return")
    xwpe.type(LINES[-1])
    xwpe.key("Up")                   # the end of the second line
    for _ in " qz":
        xwpe.key("Left")
    xwpe.menu("s", "r")
    xwpe.type("qz")
    xwpe.key("alt+n")
    xwpe.type("Z")
    xwpe.key("alt+b")
    xwpe.key("alt+p")
    xwpe.key("alt+a")
    xwpe.key("Return")
    xwpe.save()
    assert xwpe.saved_text().startswith("Z one\nZ two qz\nqz three ")
