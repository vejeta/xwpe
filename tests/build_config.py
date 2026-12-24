"""What the binary under test was built with, asked of the binary.

The one reader.  `wpe --version` prints, after the version, a line

    built with: enable-ai=yes with-x=no libvterm=no ...

which configure decides and the editor compiles in (we_features.c).  The words
are configure's options without their dashes (enable-ai, with-wayland) or a
library's name (libvterm, cairo).  A test that needs one of them says so with
requires("enable-ai"); it never runs strings, ldd or otool on the binary and
never reads config.h to learn a configure answer, because those answers differ
between an in-tree, an installed and a sanitizer binary and this one does not.

requires() is lazy: it returns a pytest marker, and tests/conftest.py asks the
binary when the row is about to run, never at collection.  A tree without a
binary can therefore still be collected (the harness does that), and a binary
that prints no "built with:" line is an error of the row that needs it, not a
skip: a skip that hides a broken build is the failure this module exists to
prevent.
"""
import os

import pytest

import gui_owner

NOT_BUILT = "not built here: "     # every skip reason of this kind starts so
LINE_PREFIX = "built with:"
ASK_TIMEOUT_S = 30

_asked = {}


class BuildUnknown(RuntimeError):
    """The binary could not say what it was built with."""


def default_binary():
    """The editor the pyte suite drives: $WPE_BIN, or ../wpe beside tests/."""
    return os.environ.get("WPE_BIN") or os.path.join(os.path.dirname(__file__), "..", "wpe")


# The variables that name an editor, and the name each has when its programming layer is on.  The editor reads its
# mode from the name it is started by: under one of the plain names it is the plain editor.
EDITOR_VARIABLES = (("WPE_BIN", "wpe"), ("XWPE_BIN", "xwpe"))
PLAIN_NAMES = ("we", "xwe")


def plain_editor_named(environ):
    """One line when a variable of @environ names the plain editor for the whole suite, else None.

    Under that name Alt-Q, F9, the debugger and the assistant are off: rows about them fail for nothing, and a row
    that expects no word of theirs passes and tests nothing.  A row about the plain editor names its own path and
    asks no variable."""
    for variable, right in EDITOR_VARIABLES:
        path = environ.get(variable) or ""
        if os.path.basename(path) in PLAIN_NAMES:
            return "%s is %s: under that name the programming layer is off; use %s" % (
                variable, path, os.path.join(os.path.dirname(path), right))
    return None


def _probe_extra_env():
    """What the version probe adds to the editor's environment: a sanitizer
    build is not asked to report leaks of a process that only prints."""
    asan = os.environ.get("ASAN_OPTIONS", "")
    return {"ASAN_OPTIONS": (asan + ":" if asan else "") + "detect_leaks=0"}


def _ask(path):
    """Run `path --version` and return the words of its "built with:" line.

    The owner runs it, bounded, with the editor's environment and no
    terminal."""
    try:
        out = gui_owner.Terminal.run(gui_owner.current(), path, ["--version"],
                                     ASK_TIMEOUT_S,
                                     extra_env=_probe_extra_env()).stdout
    except (OSError, gui_owner.OwnerTimeout, gui_owner.OwnerRefused) as err:
        raise BuildUnknown("cannot ask %s what it was built with: %s" % (path, err))
    for line in out.decode("utf-8", "replace").splitlines():
        if line.startswith(LINE_PREFIX):
            words = {}
            for pair in line[len(LINE_PREFIX):].split():
                word, _, value = pair.partition("=")
                words[word] = (value == "yes")
            if words:
                return words
    raise BuildUnknown("%s printed no '%s' line from --version "
                       "(not built, or not this tree's editor)" % (path, LINE_PREFIX))


def absent_binary(binary):
    """The skip reason when a row names a build of its own (@binary, the
    graphical editor) and this job did not make it, else None.

    A job that builds only the terminal editor (the macOS console job) has no
    `xwpe` beside `wpe`: that is a fact about the job, said by name, and the
    terminal editor's own "built with" line says it has neither X nor
    Wayland.  A build that has one of them and lost its graphical editor (a
    link not made, a mistyped XWPE_BIN) is not excused: the row errors.  The
    terminal editor itself is never excused either: a row that cannot ask it
    what it was built with still fails."""
    if binary is None or os.path.exists(os.path.abspath(binary)):
        return None
    try:
        have = features()
    except BuildUnknown:
        return None
    if have.get("with-x") or have.get("with-wayland"):
        return None
    return NOT_BUILT + "no %s: this build has neither X nor Wayland" % os.path.basename(binary)


def features(binary=None):
    """{word: bool} for the binary, asked once per binary and kept.

    Raises BuildUnknown, naming the binary, when it cannot say.
    """
    path = os.path.abspath(binary or default_binary())
    if path not in _asked:
        _asked[path] = _ask(path)
    return _asked[path]


def built(word, binary=None):
    """True when the binary has `word` (for example "enable-ai")."""
    have = features(binary)
    if word not in have:
        raise BuildUnknown("%s does not say whether it has '%s'"
                           % (os.path.abspath(binary or default_binary()), word))
    return have[word]


def option_of(word):
    """What the user typed to get `word`: --enable-ai, --with-x; a library keeps its name."""
    if word.startswith(("enable-", "with-")):
        return "--" + word
    return word


def missing(words, binary=None):
    """The words of `words` the binary does not have, in order."""
    return [w for w in words if not built(w, binary)]


def skip_reason(words):
    """The reason of a skip for the words the build lacks."""
    return NOT_BUILT + ", ".join(option_of(w) for w in words)


def skip_on_a_sanitizer_build(why):
    """Skip the row when the editor under test is a sanitizer build, saying @why.

    For a row whose premise such a build cannot meet, never for a fault it
    reports.  Asked of the binary, whatever name it was given."""
    if gui_owner.is_sanitizer_build(default_binary()):
        pytest.skip("not on a sanitizer build: " + why)


def requires(*words, binary=None):
    """Mark a module, a class or a test as needing what `words` name.

    Use as `pytestmark = requires("enable-ai")` or as a decorator.  The row
    skips, by name ("not built here: --enable-ai"), on a build without it.
    `binary` names the editor to ask when it is not the terminal one.
    """
    if binary is None:
        return pytest.mark.wpe_requires(*words)
    return pytest.mark.wpe_requires(*words, binary=binary)


def gui_binary():
    """The graphical editor the X11 and Wayland suites drive: $XWPE_BIN, or
    ../xwpe beside tests/ (the same answer as those suites' conftest)."""
    return os.environ.get("XWPE_BIN") or os.path.normpath(
        os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "xwpe"))


def requires_gui(*words):
    """requires(), asked of the graphical editor.

    A graphical row that drives the assistant says `@requires_gui("enable-ai")`
    (or `pytestmark = requires_gui("enable-ai")` for a whole module), so a
    build without it skips the row at once instead of waiting for a pane that
    can never open.
    """
    return requires(*words, binary=gui_binary())
