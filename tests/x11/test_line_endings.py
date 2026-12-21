"""Line endings of a saved file, in xwpe (X11/Xft): twin of
tests/test_line_endings.py for wpe.

The reader and the writer are shared by every display, but the file is
opened and saved through xwpe's own window code, so the rows that matter
most are held to the same bytes here: a CRLF file saved CRLF, a mixed file
with the lines the user did not touch as they were, a lone carriage return
kept.  The file is read with "rb": saved_text() reads in text mode and
turns CR LF into LF.
"""
import pytest

CRLF = {"XWPE_TEST_SOURCE": "a\r\nb\r\n"}
MIXED = {"XWPE_TEST_SOURCE": "a\r\nb\nc\r\n"}
LONE_CR = {"XWPE_TEST_SOURCE": "a\rb\n"}


def _saved_bytes(xwpe):
    with open(xwpe.srcfile, "rb") as fh:
        return fh.read()


# @scenario SC-line-endings-19
@pytest.mark.parametrize("xwpe", [CRLF], indirect=True)
def test_a_crlf_file_is_saved_crlf(xwpe):
    xwpe.type("X")
    xwpe.key("F2")
    assert xwpe.proc.poll() is None, "xwpe died on F2 (Save)"
    assert _saved_bytes(xwpe) == b"Xa\r\nb\r\n", _saved_bytes(xwpe)


# @scenario SC-line-endings-19
@pytest.mark.parametrize("xwpe", [MIXED], indirect=True)
def test_a_mixed_file_keeps_each_line_as_it_was(xwpe):
    xwpe.type("X")
    xwpe.key("F2")
    assert xwpe.proc.poll() is None, "xwpe died on F2 (Save)"
    assert _saved_bytes(xwpe) == b"Xa\r\nb\nc\r\n", _saved_bytes(xwpe)


LETTER_BOX_MAX_PX = 60         # the changed cell of the frame, well under a few cells
DIFF_THRESHOLD = 40            # grey levels, as changed_pixels counts


def _letter_box(before, after):
    """The box of the pixels that differ between two screens of the same
    text, or None when none do: the frame letter is all that changes."""
    from PIL import ImageChops
    diff = ImageChops.difference(before, after).convert("L")
    return diff.point(lambda p: 255 if p > DIFF_THRESHOLD else 0).getbbox()


# @scenario SC-line-endings-40
@pytest.mark.parametrize("xwpe", [CRLF], indirect=True)
def test_the_frame_letter_and_the_command_follow_the_line_endings(xwpe):
    """The letter in the bottom frame is painted by the shared screen, so
    X11 and Wayland show it alike: File > Line Breaks changes only that cell
    (the text is the same either way), saves LF, and a click on the cell
    gives CR LF back."""
    crlf_screen = xwpe.screenshot()
    xwpe.menu("f", "b")
    xwpe.save()
    assert _saved_bytes(xwpe) == b"a\nb\n", _saved_bytes(xwpe)
    box = _letter_box(crlf_screen, xwpe.screenshot())
    assert box is not None, "the frame letter did not change"
    assert box[2] - box[0] < LETTER_BOX_MAX_PX and box[3] - box[1] < LETTER_BOX_MAX_PX, box
    xwpe.click((box[0] + box[2]) // 2, (box[1] + box[3]) // 2)
    xwpe.save()
    assert _saved_bytes(xwpe) == b"a\r\nb\r\n", _saved_bytes(xwpe)
    again = xwpe.screenshot()
    assert _letter_box(crlf_screen.crop(box), again.crop(box)) is None, \
        "the letter did not come back"


BOM_FILE = {"XWPE_TEST_SOURCE": "\ufeffa\nb\n"}


@pytest.mark.parametrize("xwpe", [BOM_FILE], indirect=True)
def test_the_frame_mark_and_the_command_follow_the_byte_order_mark(xwpe):
    """The B beside the line-ending letter is painted by the shared screen:
    File > UTF-8 BOM changes only that cell, and the save has no mark; the
    command again brings the cell and the mark back."""
    with_mark = xwpe.screenshot()
    xwpe.menu("f", "u")
    xwpe.save()
    assert _saved_bytes(xwpe) == b"a\nb\n", _saved_bytes(xwpe)
    box = _letter_box(with_mark, xwpe.screenshot())
    assert box is not None, "the frame mark did not change"
    assert box[2] - box[0] < LETTER_BOX_MAX_PX and box[3] - box[1] < LETTER_BOX_MAX_PX, box
    xwpe.menu("f", "u")
    xwpe.save()
    assert _saved_bytes(xwpe) == b"\xef\xbb\xbfa\nb\n", _saved_bytes(xwpe)
    assert _letter_box(with_mark.crop(box), xwpe.screenshot().crop(box)) is None, \
        "the mark did not come back"


# @scenario SC-line-endings-19
@pytest.mark.parametrize("xwpe", [LONE_CR], indirect=True)
def test_a_lone_carriage_return_is_kept_as_text(xwpe):
    xwpe.type("X")
    xwpe.key("F2")
    assert xwpe.proc.poll() is None, "xwpe died on F2 (Save)"
    assert _saved_bytes(xwpe) == b"Xa\rb\n", _saved_bytes(xwpe)
