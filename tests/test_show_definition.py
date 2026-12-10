"""Show Definition (Ctrl-O S) and Show NeXt Definition (Ctrl-O N) read the
definitions of a file from the one symbol scan, the same list the palette
shows for `@`.

A row asks for a name, types a marker where the cursor landed, saves, and
reads the marker on disk: the row and the column are read from the file, not
from a screen whose cursor is invisible.  The cursor lands right after the
name, as it always did.

Parity rows (P1, P6, P7, P8) say what a C file gives today and must be green
before and after the change.  The rows of the added kinds and of the three
bugs (P2-P5) are red on the old hand-written scanner.

Run: WPE_BIN=$PWD/wpe tests/.venv/bin/python -m pytest -q tests/test_show_definition.py
(under a sanitizer build, launch it as wpe-asan)
"""
import os

import pytest

pytest.importorskip("pyte")

from wpe_driver import WpeSession, wait_until   # noqa: E402

CTRL_O = "\x0f"
MARK = "@@"
FOUND_WAIT_S = 2.5          # the editor shows the definition, or says "not found"
COLS_ROWS = dict(cols=120, rows=40)
ASAN_ENV = {"ASAN_OPTIONS": "detect_leaks=0:abort_on_error=1"}

C_FIXTURE = """#define MAXN 10
#define SQ(x) ((x)*(x))
typedef struct pt { int x; } pt_t;
struct node { int v; };
union u_val { int i; float f; };
int counter = 0;
int table[4];
char *dup_str(const char *s)
{
  return (char *) s;
}
int run(int a)
{
  return a + counter + MAXN;
}
"""

# name -> row of its definition in C_FIXTURE: every kind the old scanner found.
C_PARITY = [
    ("MAXN", 0), ("SQ", 1), ("pt", 2), ("pt_t", 2), ("node", 3),
    ("u_val", 4), ("counter", 5), ("table", 6), ("dup_str", 7), ("run", 11),
]


def _screen(w):
    return [r.rstrip() for r in w.display() if r.strip()]


def _not_found(w):
    return any("not found" in r for r in _screen(w))


def _ask(w, word, key="s"):
    """Ctrl-O S (or N) with @word typed into the box, Enter, and the editor's
    answer drawn."""
    w.key(CTRL_O, delay=0.6)
    w.key(key, delay=FOUND_WAIT_S if key == "n" else 1.2)
    if key == "s":
        w.key(word, delay=0.6)
        w.key("\r", delay=FOUND_WAIT_S)


def _landing(w, path):
    """Where the cursor is: type the marker, save the window, read the marker
    off the disk.  Return (row, col) of the marker, or None.  The marker is
    taken out again in the editor's buffer by the session's end."""
    w.key(MARK, delay=0.5)
    rows = w.saved_text(path=path).split("\n")
    for y, text in enumerate(rows):
        if MARK in text:
            return y, text.index(MARK)
    return None


def _lands_after(w, path, text, row, name):
    """The cursor is on @row of the file text, right after the last @name."""
    at = _landing(w, path)
    line = text.split("\n")[row]
    want = (row, line.index(name) + len(name))
    assert at == want, "marker at %s, wanted %s after %r in %r\n%s" % (
        at, want, name, line, "\n".join(_screen(w)))


def _session(tmp_path, text, filename="t.c", **kw):
    return WpeSession(str(tmp_path), text, filename=filename, wait=2.0,
                      env_extra=ASAN_ENV, **COLS_ROWS, **kw)


# @scenario SC-palette-symbols-P1
@pytest.mark.parametrize("name,row", C_PARITY)
def test_show_definition_lands_after_each_kind_the_old_scan_found(tmp_path, name, row):
    """P1: every kind Ctrl-O S found in a C file still lands on its row,
    right after its name."""
    with _session(tmp_path, C_FIXTURE) as w:
        _ask(w, name)
        assert not _not_found(w), "\n".join(_screen(w))
        _lands_after(w, str(tmp_path / "t.c"), C_FIXTURE, row, name)


ADDED_C = """enum color { RED, GREEN };
static int helper(int a)
{
  return a;
}
const int limit = 3;
typedef int (*cb_t)(int);
int knr(a, b)
int a;
int b;
{
  return a + b;
}
"""

ADDED_C_KINDS = [("color", 0), ("GREEN", 0), ("helper", 1), ("limit", 5),
                 ("cb_t", 6), ("knr", 7)]


# @scenario SC-palette-symbols-P2
@pytest.mark.parametrize("name,row", ADDED_C_KINDS)
def test_show_definition_finds_the_kinds_the_old_scan_missed(tmp_path, name, row):
    """P2: an enum, its members, a static function, a const global, a
    function-pointer typedef and a K&R definition are found."""
    with _session(tmp_path, ADDED_C) as w:
        _ask(w, name)
        assert not _not_found(w), "\n".join(_screen(w))
        _lands_after(w, str(tmp_path / "t.c"), ADDED_C, row, name)


PY_TEXT = """import os

def greet(who):
    return who

class Box:
    def open(self):
        return 1
"""


# @scenario SC-palette-symbols-P2
@pytest.mark.parametrize("name,row", [("greet", 2), ("Box", 5), ("open", 6)])
def test_show_definition_finds_a_python_definition(tmp_path, name, row):
    """P2: a def and a class of a Python file are found; the old scan read
    every file as C and found neither."""
    with _session(tmp_path, PY_TEXT, filename="t.py") as w:
        _ask(w, name)
        assert not _not_found(w), "\n".join(_screen(w))
        _lands_after(w, str(tmp_path / "t.py"), PY_TEXT, row, name)


CPP_TEXT = """class K
{
public:
  int get();
};
int K::get()
{
  return 1;
}
"""


# @scenario SC-palette-symbols-P2
@pytest.mark.parametrize("asked", ["get", "K::get"])
def test_show_definition_finds_a_method_by_its_last_part_or_whole(tmp_path, asked):
    """P2: the definition of a method outside its class is found by the
    method's name and by the qualified name, and the cursor is after the name
    the user typed's last part."""
    with _session(tmp_path, CPP_TEXT, filename="t.cpp") as w:
        _ask(w, asked)
        assert not _not_found(w), "\n".join(_screen(w))
        _lands_after(w, str(tmp_path / "t.cpp"), CPP_TEXT, 5, "get")


Q1_TEXT = """typedef int (*cb_t)(int);
struct holder { int v; };
static int after_both(int a)
{
  return a;
}
"""


# @scenario SC-palette-symbols-P3
@pytest.mark.parametrize("name,row", [("cb_t", 0), ("holder", 1), ("after_both", 2)])
def test_a_function_pointer_typedef_does_not_hide_what_follows(tmp_path, name, row):
    """P3: a function-pointer typedef, then a struct with a body, then a
    static function: all three are found (the old scan lost the walk after
    the typedef)."""
    with _session(tmp_path, Q1_TEXT) as w:
        _ask(w, name)
        assert not _not_found(w), "\n".join(_screen(w))
        _lands_after(w, str(tmp_path / "t.c"), Q1_TEXT, row, name)


Q2_TEXT = "typedef struct foo foo_t;\nint x;\n"


# @scenario SC-palette-symbols-P4
def test_a_name_that_is_the_start_of_another_is_not_found(tmp_path):
    """P4: Ctrl-O S foo on `typedef struct foo foo_t;` says "foo not found!";
    the old scan took foo_t for foo, because it compared a prefix."""
    with _session(tmp_path, Q2_TEXT) as w:
        _ask(w, "foo")
        assert _not_found(w), "\n".join(_screen(w))


KNR_TEXT = "int knr(a, b)\nint a;\nint b;\n{\n  return a + b;\n}\n"


# @scenario SC-palette-symbols-P5
def test_a_k_and_r_parameter_is_not_a_global(tmp_path):
    """P5: the parameter `a` of a K&R definition is not found as a global."""
    with _session(tmp_path, KNR_TEXT) as w:
        _ask(w, "a")
        assert _not_found(w), "\n".join(_screen(w))


NOT_FOUND_TEXT = """struct fwd_s;
int proto(int);
extern int ext_var;
/* only_in_comment is mentioned here */
int body(void)
{
  int local_var = 1;
  return local_var;
}
"""


# @scenario SC-palette-symbols-P6
@pytest.mark.parametrize("name", ["fwd_s", "proto", "ext_var", "only_in_comment",
                                  "local_var"])
def test_what_is_not_a_definition_is_still_not_found(tmp_path, name):
    """P6: a forward declaration, a prototype, an extern, a name in a comment
    and a local are not definitions."""
    with _session(tmp_path, NOT_FOUND_TEXT) as w:
        _ask(w, name)
        assert _not_found(w), "\n".join(_screen(w))


CLASS_IN_C = "class Foo { int x; };\nint y;\n"


# @scenario SC-palette-symbols-P6
def test_class_is_not_a_definition_in_a_file_read_as_c(tmp_path):
    """P6: `class` is a word of the C++ rule, not of the C rule: in a file
    read as C, Foo is not found.  This is the one old find the change gives
    up, and compatibility.texi says so."""
    with _session(tmp_path, CLASS_IN_C) as w:
        _ask(w, "Foo")
        assert _not_found(w), "\n".join(_screen(w))


# @scenario SC-palette-symbols-P7
def test_a_definition_in_an_included_header_with_no_extension(tmp_path):
    """P7: a header with no extension has no rule of its own, so it is read
    with the rule of the file that included it."""
    (tmp_path / "hdr").write_text("int from_hdr(void)\n{\n  return 1;\n}\n")
    text = '#include "hdr"\nint x;\n'
    with _session(tmp_path, text) as w:
        _ask(w, "from_hdr")
        assert not _not_found(w), "\n".join(_screen(w))
        assert _landing(w, str(tmp_path / "hdr")) == (0, len("int from_hdr")), \
            "\n".join(_screen(w))


# @scenario SC-palette-symbols-P7
def test_a_definition_in_an_included_header_with_its_own_rule(tmp_path):
    """P7: a .h header is read with its own rule, found at its row."""
    (tmp_path / "h.h").write_text("\n#define IN_HEADER 7\n")
    text = '#include "h.h"\nint x;\n'
    with _session(tmp_path, text) as w:
        _ask(w, "IN_HEADER")
        assert not _not_found(w), "\n".join(_screen(w))
        assert _landing(w, str(tmp_path / "h.h")) == (1, len("#define IN_HEADER")), \
            "\n".join(_screen(w))


# @scenario SC-palette-symbols-P7
def test_a_definition_above_the_include_is_found_first(tmp_path):
    """P7: a definition above the #include is found before the header's."""
    (tmp_path / "h.h").write_text("#define TWICE 2\n")
    text = '#define TWICE 1\n#include "h.h"\n'
    with _session(tmp_path, text) as w:
        _ask(w, "TWICE")
        _lands_after(w, str(tmp_path / "t.c"), text, 0, "TWICE")


# @scenario SC-palette-symbols-P7
def test_the_header_is_read_where_its_include_stands(tmp_path):
    """P7: the header named above a definition is searched before it."""
    (tmp_path / "h.h").write_text("#define TWICE 2\n")
    text = '#include "h.h"\n#define TWICE 1\n'
    with _session(tmp_path, text) as w:
        _ask(w, "TWICE")
        _lands_after(w, str(tmp_path / "h.h"), "#define TWICE 2\n", 0, "TWICE")


# The text above an #include that holds a block comment opener which opens
# nothing, as the colours read it: inside a line comment (a C++ file, or a
# header: the plain .c rule has no line comment), and inside a string.
NOT_A_COMMENT_ABOVE = [
    ("line_comment", "// see /* note\n", "t.cpp"),
    ("string", 'const char *open_mark = "/*";\n', "t.c"),
    ("line_comment_and_string", '// see /* note\nchar *s = "/*";\n', "t.cpp"),
]


# @scenario SC-palette-symbols-P7
@pytest.mark.parametrize("above,filename",
                         [(a, f) for _, a, f in NOT_A_COMMENT_ABOVE],
                         ids=[n for n, _, _ in NOT_A_COMMENT_ABOVE])
def test_an_include_below_a_comment_opener_that_opens_nothing_is_followed(
        tmp_path, above, filename):
    """An opener inside a // comment or a string is no comment, so the
    #include rows below it are read, as the colours read them."""
    (tmp_path / "b.h").write_text("int from_b(void)\n{\n  return 1;\n}\n")
    text = above + '#include "b.h"\nint x;\n'
    with _session(tmp_path, text, filename=filename) as w:
        _ask(w, "from_b")
        assert not _not_found(w), "\n".join(_screen(w))
        assert _landing(w, str(tmp_path / "b.h")) == (0, len("int from_b")), \
            "\n".join(_screen(w))


# @scenario SC-palette-symbols-P7
def test_in_a_c_file_a_double_slash_is_no_comment_so_its_opener_opens_one(tmp_path):
    """The language decides: the plain C rule has no line comment, so the
    opener after // opens a block comment, the colours show the rows below
    it as comment, and the #include in it is not followed."""
    (tmp_path / "b.h").write_text("int from_b(void)\n{\n}\n")
    text = '// see /* note\n#include "b.h"\nint x;\n'
    with _session(tmp_path, text) as w:
        _ask(w, "from_b")
        assert _not_found(w), "\n".join(_screen(w))


# @scenario SC-palette-symbols-P7
def test_an_include_inside_a_real_block_comment_is_not_followed(tmp_path):
    """The other side: a block comment that really opens hides its rows, and
    the #include after it closes is read."""
    (tmp_path / "b.h").write_text("int from_b(void)\n{\n}\n")
    (tmp_path / "c.h").write_text("int from_c(void)\n{\n}\n")
    text = '/* start\n#include "b.h"\n*/\n#include "c.h"\n'
    with _session(tmp_path, text) as w:
        _ask(w, "from_b")
        assert _not_found(w), "\n".join(_screen(w))
        _ask(w, "from_c")
        assert not _not_found(w), "\n".join(_screen(w))


TWICE_TEXT = "#define dup 1\nint pad;\nint dup(void)\n{\n  return 2;\n}\n"


# @scenario SC-palette-symbols-P8
def test_next_definition_walks_the_same_rows(tmp_path):
    """P8: Ctrl-O S dup lands on the define, Ctrl-O N on the function."""
    path = str(tmp_path / "t.c")
    with _session(tmp_path, TWICE_TEXT) as w:
        _ask(w, "dup")
        assert not _not_found(w), "\n".join(_screen(w))
        _ask(w, "", key="n")
        assert not _not_found(w), "\n".join(_screen(w))
        _lands_after(w, path, TWICE_TEXT, 2, "dup")


WIDE_ROW = "/* " + "w" * 124 + " */\n"       # 131 bytes: wider than the window
WIDE_TEXT = WIDE_ROW * 3 + "int target(void) {\n  return 1;\n}\n"


# @scenario SC-palette-symbols-P9
def test_a_definition_after_lines_wider_than_the_window(tmp_path):
    """P9: three lines wider than the window come before the definition; the
    cursor lands on the definition's row and column, not on a row that a
    file line count would give."""
    with _session(tmp_path, WIDE_TEXT) as w:
        _ask(w, "target")
        assert not _not_found(w), "\n".join(_screen(w))
        _lands_after(w, str(tmp_path / "t.c"), WIDE_TEXT, 3, "target")


# @scenario SC-palette-symbols-P9
def test_a_definition_in_a_header_read_from_disk_after_wide_lines(tmp_path):
    """P9: the same, in an #included file read from disk: it is read as a
    window, so its row is the row the cursor goes to."""
    (tmp_path / "wide.h").write_text(WIDE_TEXT)
    text = '#include "wide.h"\nint x;\n'
    with _session(tmp_path, text) as w:
        _ask(w, "target")
        assert not _not_found(w), "\n".join(_screen(w))
        _lands_after(w, str(tmp_path / "wide.h"), WIDE_TEXT, 3, "target")


SOURCE_OF_THE_EDITOR = os.path.join(os.path.dirname(os.path.dirname(
    os.path.abspath(__file__))), "we_edit.c")
EDITOR_NAMES = ["e_edit_drop_fresh_line", "e_say_nomem_until_key",
                "e_window_open", "e_edit_outcome", "e_window_pane_open"]


def _definition_row(text, name):
    """The row of the line that defines @name: it starts at column 0 and does
    not end in a semicolon (a prototype does)."""
    rows = text.split("\n")
    for y, row in enumerate(rows):
        if row[:1].isalpha() and (name + "(") in row and not row.endswith(";"):
            return y
    raise AssertionError("no definition of %s in the source" % name)


# @scenario SC-palette-symbols-P9
@pytest.mark.parametrize("name", EDITOR_NAMES)
def test_definitions_of_a_long_source_at_120_columns(tmp_path, name):
    """P9: a source with lines wider than the window (the editor's own
    we_edit.c, 120 columns) gives the right row for definitions far below
    the first wide line."""
    with open(SOURCE_OF_THE_EDITOR, newline="") as fh:
        text = fh.read()
    with _session(tmp_path, text) as w:
        _ask(w, name)
        assert not _not_found(w), "\n".join(_screen(w))
        _lands_after(w, str(tmp_path / "t.c"), text, _definition_row(text, name),
                     name)


C_ONLY_TEXT = "int from_c(int a)\n{\n  return a;\n}\n"


# @scenario SC-palette-symbols-P10
@pytest.mark.parametrize("filename", ["g.y", "g.ino", "README"])
def test_a_file_with_no_rule_is_read_as_c(tmp_path, filename):
    """P10: a file whose name no syntax rule lists is read with the C rule,
    as the old search read every file, so its C definitions are found."""
    with _session(tmp_path, C_ONLY_TEXT, filename=filename) as w:
        _ask(w, "from_c")
        assert not _not_found(w), "\n".join(_screen(w))
        _lands_after(w, str(tmp_path / filename), C_ONLY_TEXT, 0, "from_c")


# @scenario SC-palette-symbols-P12
def test_a_header_read_for_nothing_is_not_left_open(tmp_path):
    """P12: a header the search read and found nothing in does not stay open
    as a window; only the window of a definition does."""
    (tmp_path / "h.h").write_text("#define OTHER 2\n")
    (tmp_path / "g.h").write_text("#define WANTED 3\n")
    text = '#include "h.h"\n#include "g.h"\nint x;\n'
    with _session(tmp_path, text) as w:
        _ask(w, "WANTED")
        assert not _not_found(w), "\n".join(_screen(w))
        shown = "\n".join(_screen(w))
        assert "g.h" in shown and "h.h" not in shown.replace("g.h", ""), shown


STUB_LOG = "lsp-stub.log"
STUB_WAIT_S = 3          # long enough for a started stand-in to have logged
STUB_SCRIPT = "#!/bin/sh\necho started >> '%s'\nexec cat > /dev/null\n"
CHAIN_DEPTH = 40         # more headers than the desk has windows
MAX_WINDOWS_SAID = "More Than"


def _stub_clangd_env(tmp_path):
    """A stand-in clangd first on PATH that logs each start; return its env."""
    bindir = tmp_path / "bin"
    bindir.mkdir()
    stub = bindir / "clangd"
    stub.write_text(STUB_SCRIPT % (tmp_path / STUB_LOG))
    stub.chmod(0o755)
    return {"PATH": "%s:%s" % (bindir, os.environ.get("PATH", "")),
            "XWPE_LSP_NO_EAGER": None}      # opening a .h file starts its server


def _stub_starts(tmp_path):
    try:
        return (tmp_path / STUB_LOG).read_text().count("started")
    except OSError:
        return 0


# @scenario SC-palette-symbols-P13
def test_a_header_read_by_the_search_starts_no_language_server(tmp_path):
    """P13: the search reads a header with no window, so no language server is
    started for it (a window of a .h file starts one)."""
    (tmp_path / "a.h").write_text("int a_fn(void)\n{\n}\n")
    env = dict(ASAN_ENV, **_stub_clangd_env(tmp_path))
    with WpeSession(str(tmp_path), '#include "a.h"\n', filename="README",
                    wait=2.0, env_extra=env, **COLS_ROWS) as w:
        _ask(w, "missing_name")
        assert _not_found(w), "\n".join(_screen(w))
        assert not wait_until(w, lambda: _stub_starts(tmp_path) > 0,
                              STUB_WAIT_S, what="a language server start"), \
            "the stand-in clangd was started %d time(s)" % _stub_starts(tmp_path)


# @scenario SC-palette-symbols-P13
def test_a_chain_of_headers_longer_than_the_window_limit(tmp_path):
    """P13: a definition at the end of a chain of 40 includes is found, and the
    desk is never asked for a window per header (no window-limit box)."""
    for i in range(CHAIN_DEPTH - 1):
        (tmp_path / ("h%d.h" % i)).write_text('#include "h%d.h"\n' % (i + 1))
    last = "h%d.h" % (CHAIN_DEPTH - 1)
    (tmp_path / last).write_text("int deep_fn(void)\n{\n}\n")
    with _session(tmp_path, '#include "h0.h"\n') as w:
        _ask(w, "deep_fn")
        shown = "\n".join(_screen(w))
        assert MAX_WINDOWS_SAID not in shown, shown
        assert not _not_found(w), shown
        assert _landing(w, str(tmp_path / last)) == (0, len("int deep_fn")), shown


ALT_PROJECT = "\033p"
PROJECT_TEXT = "CMP=\tgcc\nEXENAME=\tp\nFILES=\tmain.c util.c\n"


# @scenario SC-palette-symbols-P14
def test_show_definition_from_the_project_window_lands_after_the_name(tmp_path):
    """P14: with a project loaded (its window closed), Show Definition puts
    the cursor right after the name in the project file that holds it.  The
    Project window itself takes no Ctrl-O: a name typed there only moves its
    list selection and Enter opens the file at its first row."""
    (tmp_path / "main.c").write_text("int x;\n")
    (tmp_path / "util.c").write_text("int y;\nint helper(void)\n{\n}\n")
    (tmp_path / "p.prj").write_text(PROJECT_TEXT)
    with _session(tmp_path, "int x;\n", filename="main.c") as w:
        w.key(ALT_PROJECT, "p", delay=0.8)
        w.key("\r", delay=0.8)
        w.key("\r", delay=1.3)
        assert any("Project: p.prj" in r for r in w.display()), \
            "\n".join(_screen(w))
        w.key("\x17", delay=0.8)            # the project stays loaded
        _ask(w, "helper")
        assert not _not_found(w), "\n".join(_screen(w))
        _lands_after(w, str(tmp_path / "util.c"),
                     "int y;\nint helper(void)\n{\n}\n", 1, "helper")


CUT_AT = 200000


# @scenario SC-palette-symbols-P11
def test_a_list_cut_at_the_most_says_so(tmp_path):
    """P11: a file with one definition more than the search lists is not
    answered with "not found": the box says the list stopped, and a name
    inside the list is still found."""
    text = "".join("#define M%d 1\n" % i for i in range(CUT_AT + 1))
    with _session(tmp_path, text) as w:
        _ask(w, "M7")
        assert not _not_found(w), "\n".join(_screen(w))
        _ask(w, "NOT_THERE")
        assert any("first %d definitions" % CUT_AT in r for r in _screen(w)), \
            "\n".join(_screen(w))
