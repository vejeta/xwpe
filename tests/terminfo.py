"""One terminfo database for the editor and for the test that reads it.

The editor writes the strings its terminal database gives (the ones that
leave the alternate screen, the keypad and so on), and a row that checks
those bytes asks the host's database for them.  On a host whose database the
editor does not read (macOS, where Homebrew's ncurses has its own, newer
entries than the system's) the two disagree about the same terminal and the
row fails on a comparison between two databases, not on the editor.

A row gets one database, builds the editor's environment from it
(TERMINFO=<database>) and asks for the strings from the same one, so what is
compared is a database with itself.  The database is the host's own entry
for the terminal, copied with infocmp and compiled with tic into the row's
folder, optionally changed by a function on its source (a row about a
terminal whose Backspace is ^H changes that one capability).
"""
import os
import re
import shutil
import sys

import pytest

import gui_owner

TERM_NAME = "xterm-256color"       # the terminal every row runs under
DATABASE_VARIABLE = "TERMINFO"     # where the editor and the tools look first
LEAVES_ALTERNATE_SCREEN = "rmcup="
SOURCE_FILE = "entry.ti"
DATABASE_FOLDER = "terminfo"
TOOL_TIMEOUT_S = 30
# Run in a process of its own: curses reads one terminal for each process.
ASK_CAPABILITY = """import curses, sys
curses.setupterm(sys.argv[1], sys.stdout.fileno())
said = curses.tigetstr(sys.argv[2])
if said is None:
    sys.exit("no such capability: " + sys.argv[2])
sys.stdout.buffer.write(said)
"""
# FreeBSD's own entries of the xterm family leave the alternate screen out on
# purpose.  The rows are about giving the terminal back, so theirs has it.
ALTERNATE_SCREEN = "\n\tsmcup=\\E[?1049h, rmcup=\\E[?1049l,\n"
PADDING = re.compile(rb"\$<[0-9.]+[*/]*>")


def has_entry(term):
    """True when this host has a terminfo entry for @term.

    A row about a terminal the host may not know (rxvt-unicode) asks first
    and skips by name instead of failing on an editor that fell back to
    another terminal."""
    found = gui_owner.run_tool(["infocmp", term], TOOL_TIMEOUT_S)
    return found.returncode == 0


def _source_of(term, database=None):
    """The source text infocmp prints for @term, from @database when given,
    else from the host's own."""
    found = gui_owner.run_tool(["infocmp", "-x", term], TOOL_TIMEOUT_S,
                               check=True, extra_env=_database_env(database))
    return found.stdout.decode()


def _database_env(database):
    """The extra environment that points a tool at @database, or, for the
    host's own, at the one the row's editors get (alternate_screen)."""
    if database is None:
        database = gui_owner.current().merged_env(None).get(DATABASE_VARIABLE)
    return environment(database) if database else None


@pytest.fixture(autouse=True)
def alternate_screen(request, tmp_path_factory):
    """Every editor of the row runs on a terminal with an alternate screen.

    A file of rows that look for the switch to it and back imports this
    fixture, and that is all: where the host's entry has the switch nothing
    changes, and where it has none (FreeBSD) the row's editors, and the
    strings the row asks for, come from a private copy that has it."""
    if shutil.which("infocmp") is None or LEAVES_ALTERNATE_SCREEN in _source_of(TERM_NAME):
        return
    database = private_database(tmp_path_factory.mktemp(DATABASE_FOLDER))
    gui_owner.current().row_env(request)[DATABASE_VARIABLE] = database


def _capabilities(source):
    """The capability words of a terminfo source, without its comments."""
    words = set()
    for line in source.splitlines():
        if line.startswith("#"):
            continue
        words.update(word.strip() for word in line.split(",") if word.strip())
    return words


def private_database(base, term=TERM_NAME, edit=None):
    """Build a terminfo database for @term under the folder @base and return
    the folder to give as TERMINFO.

    @edit, when given, is a function that takes the entry's source text and
    returns the changed text; the rows that need a terminal the host does not
    have ask for it here.  The entry is read back through the new database,
    so a database the editor and tput would not pick up is an error of the
    row, not a silent fallback to the host's."""
    source = _source_of(term)
    if LEAVES_ALTERNATE_SCREEN not in source:
        source = source.rstrip() + ALTERNATE_SCREEN
    if edit is not None:
        source = edit(source)
    base = str(base)
    os.makedirs(base, exist_ok=True)
    source_file = os.path.join(base, SOURCE_FILE)
    with open(source_file, "w") as fh:
        fh.write(source)
    database = os.path.join(base, DATABASE_FOLDER)
    os.makedirs(database, exist_ok=True)
    gui_owner.run_tool(["tic", "-x", "-o", database, source_file],
                       TOOL_TIMEOUT_S, check=True)
    shown = _source_of(term, database)
    assert _capabilities(source) <= _capabilities(shown), \
        "the private terminfo entry was not picked up: %s" % sorted(
            _capabilities(source) - _capabilities(shown))
    return database


def environment(database):
    """The environment entry that makes the editor read @database: the
    row's env_extra, built from the same database its strings come from."""
    return {DATABASE_VARIABLE: database}


def string(cap, term=TERM_NAME, database=None):
    """The bytes of the string capability @cap of @term, from @database when
    given, else from the host's own.

    A row that checks what the editor wrote at its end compares it with
    these, so the database must be the one the editor was started with.  The
    database is asked through curses, as the editor asks it: the `tput` of a
    system need not know a capability by its terminfo name (FreeBSD's takes
    termcap names).  Python's curses may be another library than the editor's
    (NetBSD's own, beside ncurses from the packages) and not read a database
    of ncurses' tic: the tput that came with that tic reads it then, by the
    terminfo name.  A capability the entry lacks fails the row."""
    extra = _database_env(database)
    asked = gui_owner.run_tool([sys.executable, "-I", "-c", ASK_CAPABILITY, term, cap], TOOL_TIMEOUT_S,
                               extra_env=extra)
    if asked.returncode != 0:
        beside_tic = os.path.join(os.path.dirname(shutil.which("tic") or ""), "tput")
        asked = gui_owner.run_tool([beside_tic, "-T", term, cap], TOOL_TIMEOUT_S, check=True, extra_env=extra)
    return PADDING.sub(b"", asked.stdout)       # a delay the terminal gets as time, not as bytes
