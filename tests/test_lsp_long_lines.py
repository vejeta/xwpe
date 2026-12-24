"""A language server's rename or format in a file with lines longer than Max. Columns.

The text the server gets has one line for each row on the screen, so its
answer cannot be put back into such a file: every wrap would become a line
break in the file, on lines the change never touched too.  The editor refuses
it and says so, and with Max. Columns raised the same rename is made.
"""
import pytest

pytest.importorskip("pyte")

import test_lsp_late_answer as late  # noqa: E402
from program_gate import widen_options  # noqa: E402
from wpe_driver import WpeSession, wait_screen  # noqa: E402

LONG = "int a = 1; /* " + " ".join("w%03d" % i for i in range(60)) + " */"
SEED = LONG + "\n" + LONG.replace(" a ", " b ") + "\nint c;\n"
RENAMED = SEED.replace("int a", "long a", 1)
NOT_APPLIED = "Not applied"
HOME = "\033[H"
ALT_O, ALT_M = "\033o", "\033m"
CTRL_W, F3 = "\x17", "\033OR"
CLEAR_FIELD = "\x15"


def answered(w, tmp_path, keys, kind):
    """Ask with Alt-Q @keys and let the server answer."""
    w.key(late.ALT_Q, *keys)
    late.release_the_server(tmp_path)
    assert late.wait_trace(w, tmp_path, late.decided(kind)), late.ui_trace(tmp_path)


def session(tmp_path):
    return WpeSession(str(tmp_path), SEED, filename=late.FILENAME, env_extra=late.install_server(tmp_path))


def rename(w, tmp_path):
    answered(w, tmp_path, ["n", late.ENTER], late.KIND_RENAME)


def reformat(w, tmp_path):
    answered(w, tmp_path, ["f"], late.KIND_FORMAT)


@pytest.mark.parametrize("ask", [rename, reformat])
def test_a_server_change_is_not_written_into_a_file_with_wrapped_lines(tmp_path, ask):
    with session(tmp_path) as w:
        late.started(w)
        ask(w, tmp_path)
        assert wait_screen(w, NOT_APPLIED, tmo=late.SAID_S), late.screen(w)
        for word in ("a.c", "Max. Columns", "repeat"):      # the whole sentence is on the screen
            assert word in late.screen(w), late.screen(w)
        w.key(late.ENTER, HOME, delay=0.3)
        w.save()
        assert w.text().split("\n") == SEED.split("\n")
        assert w.alive()


def test_the_words_of_the_refusal_lead_to_the_rename(tmp_path):
    """What the box tells the user to do, key by key: Max. Columns raised in
    the options, the file closed and opened again, the same rename asked."""
    with session(tmp_path) as w:
        late.started(w)
        rename(w, tmp_path)
        assert wait_screen(w, NOT_APPLIED, tmo=late.SAID_S), late.screen(w)
        w.key(late.ENTER, ALT_O, "e", delay=0.4)
        w.key(ALT_M, CLEAR_FIELD, *"500", late.ENTER, delay=0.3)
        w.key(CTRL_W, delay=0.5)
        w.key(F3, delay=0.6)
        w.key(*late.FILENAME, late.ENTER, delay=0.2)
        assert wait_screen(w, "int a = 1;", tmo=late.SAID_S), late.screen(w)
        w.key(late.ALT_Q, "n", late.ENTER, delay=0.4)
        late.release_the_server(tmp_path)
        assert wait_screen(w, "long a = 1;", tmo=late.SAID_S), late.screen(w)
        w.key(HOME, delay=0.3)
        w.save()
        assert w.text().split("\n") == RENAMED.split("\n")


def test_the_rename_is_made_once_max_columns_holds_the_lines(tmp_path):
    widen_options(tmp_path)
    with session(tmp_path) as w:
        late.started(w)
        rename(w, tmp_path)
        w.key(HOME, delay=0.3)
        w.save()
        assert w.text().split("\n") == RENAMED.split("\n")
