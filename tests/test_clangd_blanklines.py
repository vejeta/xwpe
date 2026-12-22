"""Regression: an LSP edit must NOT collapse the file's blank lines (wpe).

Applying a code action / format / rename rebuilds the whole editor buffer via
e_lsp_replace_buffer -> e_buffer_replace_all.  That rebuild used to delegate
each split line to an output appender, which DELIBERATELY dropped blank lines
(the right thing for compiler-output appends, the wrong thing for a rebuild):
every empty line in the user's file vanished, and because whole-buffer Undo
rebuilds through the same path, Ctrl-U did not bring them back.

This drives the real editor through clangd's formatter (fast, no JVM): the input
is misindented so clang-format rewrites it -- forcing the rebuild -- while the
single blank line between the two functions is preserved by clang-format
(MaxEmptyLinesToKeep defaults to 1).  After the format, that blank line must
still be there.

The buffer-rebuild logic is shared with rename/code-action (the user hit it via
Alt-Q A on Scala); clangd's format is just the cheapest deterministic trigger.

Skips only when clangd is absent.  Alt-Q F on a server that is not running
starts it and does nothing else (the action is served on a later call), so the
row starts clangd with Alt-Q E, waits for the editor's own "ready" line, and only
then asks for the format.  A format that does not arrive in time fails: it is
never read as a skip.
"""
from host_tools import needs

from wpe_driver import WpeSession, wait_screen

# Misindented on purpose (the `return`s sit in column 0) so clang-format changes
# the text and the buffer is rebuilt; the ONE blank line between alpha and beta
# is preserved by clang-format, so it is a clean probe for the drop-blank bug.
PROG = (
    "int alpha(void) {\n"
    "return 11;\n"
    "}\n"
    "\n"
    "int beta(void) {\n"
    "return 22;\n"
    "}\n"
)

ALT_Q = "\033q"     # the LSP prefix (Alt-Q)

# What Messages says once the server has answered, and the line the format
# writes.  Bounds on an idle machine: the wait owner stretches them.
SERVER_READY = "Language server ready"
FORMATTED = "  return 11;"
CLANG_FORMAT_STYLE = "BasedOnStyle: LLVM\nAllowShortFunctionsOnASingleLine: None\n"
SERVER_START_S = 30
FORMAT_S = 20

pytestmark = needs("clangd")


def _editor_rows(lines):
    """The editor text columns, stripped of the window frame (left border in
    column 0, scrollbar in the last column), so a blank editor line reads as ''."""
    return [l[1:-1].rstrip() if len(l) > 2 else "" for l in lines]


def test_clangd_format_keeps_blank_lines(tmp_path):
    """Alt-Q F reformats via clangd; the rebuilt buffer keeps the blank line
    between the two functions instead of collapsing them together."""
    # The style is named, not left to clangd's default (a recent clangd joins a
    # short function onto one line, so no `return` line would be left to find).
    (tmp_path / ".clang-format").write_text(CLANG_FORMAT_STYLE)
    with WpeSession(str(tmp_path), PROG, filename="blanks.c", wait=2.0) as w:
        w.key(ALT_Q)
        w.key("e")                        # start clangd; it answers in the background
        assert wait_screen(w, SERVER_READY, tmo=SERVER_START_S), \
            "clangd was not ready in %d s, so there was nothing to format:\n%s" \
            % (SERVER_START_S, "\n".join(w.display(drain=0)))
        w.key(ALT_Q)
        w.key("f")                        # clangd format + buffer rebuild
        assert wait_screen(w, FORMATTED, tmo=FORMAT_S), \
            "the format did not rewrite the buffer in %d s:\n%s" \
            % (FORMAT_S, "\n".join(w.display(drain=0)))
        assert w.alive(), "wpe died applying the format"

        rows = _editor_rows(w.display(drain=0))
        body = [i for i, r in enumerate(rows) if r == "  return 11;"]
        beta = [i for i, r in enumerate(rows) if r.startswith("int beta")]
        assert body and beta, "both functions should be in the rebuilt buffer"
        between = rows[body[0] + 1:beta[0]]
        assert any(r == "" for r in between), \
            "the blank line between the two functions was collapsed by the " \
            "buffer rebuild: %r" % rows
