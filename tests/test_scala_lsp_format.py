"""Scala formatting via the LSP bridge (Metals/scalafmt), in wpe.

This exercises the buffer rebuild (e_lsp_replace_buffer) that applies the
server's edits back into the editor -- the file-mutating path shared by format
and rename.  The edit-application logic itself is unit-tested against real
Metals in tests/test_lsp_scala.c; this checks the editor side rebuilds the
buffer correctly (no corruption).  Format needs no cursor movement, so it is a
clean way to trigger the rebuild.

Requires metals + scala-cli.  Skips otherwise.  Slow (boots Metals).
"""
from host_tools import needs

from wpe_driver import WpeSession, wait_screen

# Deliberately misformatted: extra spaces scalafmt collapses.
PROG = (
    "object Factorial:\n"
    "  def main(args: Array[String]): Unit =\n"
    "    var f     =     1L\n"
    "    println(f)\n"
)

ALT_Q = "\033q"

# What the editor says in Messages once the server it started in the
# background has answered, and what the buffer shows once scalafmt ran.
SERVER_READY = "Language server ready"
FORMATTED = "var f = 1L"
# Bounds on an idle machine.  The wait owner stretches them by
# XWPE_TEST_WAIT_SCALE, so a row names the seconds it needs and never
# multiplies them itself.
SERVER_START_S = 160        # a cold Metals import and first compile
FORMAT_S = 20               # scalafmt, and the buffer rebuild that applies it

pytestmark = needs("metals", "scala-cli")


def _text(w):
    """The screen as it stands, with no drain of its own: the wait owner
    drains, one look per turn, so a second drain here is only a fixed sleep."""
    return "\n".join(w.display(drain=0))


def test_scala_lsp_format_buffer(tmp_path):
    """Alt-Q F reformats the file; the editor buffer is rebuilt with the tidy
    result (the extra spaces are gone, the buffer is intact)."""
    # a scalafmt config so Metals actually formats (no prompt, deterministic)
    (tmp_path / ".scalafmt.conf").write_text(
        'version = "3.8.1"\nrunner.dialect = scala3\n')
    with WpeSession(str(tmp_path), PROG, filename="Factorial.scala", wait=2.0,
                    answer_server_start=True) as w:
        # Boot Metals FIRST: Alt-Q F (or any Alt-Q action) is rejected with
        # "still starting" while the async handshake is in flight, so the
        # format request must follow a completed e_lsp_ensure.  Alt-Q E starts
        # the server and returns at once; what the row waits for is the line
        # Messages gets when the handshake and the first diagnostics have
        # landed, because that is the moment a format is served and not
        # refused.  On macOS the cold start is reliably under ~150s once
        # Coursier has the metals + JDK artifacts cached.
        w.key(ALT_Q)
        w.key("e")
        assert wait_screen(w, SERVER_READY, tmo=SERVER_START_S), \
            "Metals was not ready in %d s, so there was nothing to format:\n%s" \
            % (SERVER_START_S, _text(w))
        assert w.alive(), "wpe died starting Metals"
        # Now ask for the format: server is ready, e_lsp_ensure returns 0,
        # scalafmt runs and the rebuilt buffer replaces the editor's text.
        w.key(ALT_Q)
        w.key("f")
        assert wait_screen(w, FORMATTED, tmo=FORMAT_S), _text(w)
        assert w.alive(), "wpe died applying the format"
        text = _text(w)
        assert FORMATTED in text, \
            "formatted line not in the buffer after rebuild:\n%s" % text
        assert "var f     =" not in text, \
            "the misformatted spacing survived (rebuild did not apply):\n%s" % text
        assert "object Factorial" in text and "println(f)" in text, \
            "buffer looks corrupted after the rebuild:\n%s" % text
