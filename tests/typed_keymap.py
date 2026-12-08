"""The keyboard layout of the graphical test displays.

A row that types a character outside US ASCII (a g with a breve, an euro
sign) needs a key for it on the display.  xdotool can bind a spare key at the
moment of typing, but only the X server hears of that (a MappingNotify): on
X11 the editor races the change, and weston's x11 backend never rereads its
keymap on it, so on Wayland the character is lost.  Both displays instead
start with a layout that already holds every character the rows type, so
typing never changes the keymap.

The layout is the owner's: tests/gui_owner.py loads it into every session X
server it starts (start_x_server with noreset: a server that resets when its
last client leaves forgets it) and gives weston the variables of weston_env
(start_compositor).  tests/display_state.py refuses, before sending
anything, a character the layout does not hold, so a row that types a new
character fails with its name instead of losing it.

The layout is the US one plus one spare key per character.  The spare keys
come last in the symbols list, because the keys of the media layout (inet)
cover most of the spare key names and the last definition wins.  A rules
file of our own names that list, so the X server (compiling the keymap file
below) and weston (compiling it from the rules) build the same keymap.
"""
import os

# The names of the rules file, the symbols file, the model and the layout.
RULES = "xwpetest"
SYMBOLS = "xwpetest"
MODEL = "pc105"
LAYOUT = "us"
SYMBOLS_DIR = "symbols"
RULES_DIR = "rules"
KEYMAP_FILE = "keymap.xkb"

# The components every keymap of the suite is made of (what rules evdev
# gives for the US layout), with our spare keys last.
KEYCODES = "evdev+aliases(qwerty)"
TYPES = "complete"
COMPAT = "complete"
SYMBOLS_LIST = "pc+us+inet(evdev)+" + SYMBOLS

# The characters of the layout, one spare key each.  It holds what the rows
# type today (U+011F, U+00E9, U+20AC, U+0101, U+0130, U+0434, U+65E5,
# U+1D11E, the one above the Basic Multilingual Plane) and the
# letters a test of text handling most likely types next: the Turkish
# letters, the Latin-1 letters of the western languages, the pound sign,
# a few Greek and Cyrillic letters and Japanese characters.  A row that
# needs another character adds it here, in this one place.
TYPED_CHARACTERS = (
    "ğĞşŞıİ"
    "éÉèêàâçÇñÑ"
    "öÖüÜäÄßåø"
    "€£āĀ"
    "αβγλ"
    "дДжЖ"
    "日本語"
    "\U0001d11e")

# The first spare key (an evdev name, <I208>) and the last one an X server
# can address.
FIRST_SPARE_KEY = 208
LAST_SPARE_KEY = 255

# ASCII has its keys in the US layout the new one includes.
ASCII_LIMIT = 0x80


class CharacterNotInKeymap(Exception):
    """A row typed a character the test displays have no key for."""


def _check_capacity():
    """The characters must fit the spare keys; fail at import, not as a
    silent loss of the last ones."""
    room = LAST_SPARE_KEY - FIRST_SPARE_KEY + 1
    if len(TYPED_CHARACTERS) > room or len(set(TYPED_CHARACTERS)) != \
            len(TYPED_CHARACTERS):
        raise CharacterNotInKeymap(
            "TYPED_CHARACTERS must be unique and at most %d long" % room)


_check_capacity()


def missing_characters(text):
    """The characters of @text that need a key the layout does not have, in
    order and without repeats.  ASCII is always there."""
    missing = []
    for char in text:
        if ord(char) < ASCII_LIMIT or char in TYPED_CHARACTERS:
            continue
        if char not in missing:
            missing.append(char)
    return missing


def require_typeable(text):
    """Raise CharacterNotInKeymap naming each character of @text the
    display cannot type.  A row that types a new character is told where to
    add it, instead of finding it missing in the editor."""
    missing = missing_characters(text)
    if missing:
        raise CharacterNotInKeymap(
            "no key for %s on the test displays: add the character to "
            "TYPED_CHARACTERS in tests/typed_keymap.py"
            % ", ".join("%r (U+%04X)" % (c, ord(c)) for c in missing))


def symbols_text():
    """The symbols file: one key per character, each with a single level so
    typing it needs no modifier."""
    lines = ['default partial alphanumeric_keys',
             'xkb_symbols "basic" {']
    for offset, char in enumerate(TYPED_CHARACTERS):
        lines.append('    key <I%d> { type="ONE_LEVEL", [ U%04X ] };'
                     % (FIRST_SPARE_KEY + offset, ord(char)))
    lines.append('};')
    return "\n".join(lines) + "\n"


def rules_text():
    """The rules file: every model gets the components of the US layout with
    the spare keys last."""
    parts = (("keycodes", KEYCODES), ("types", TYPES), ("compat", COMPAT),
             ("symbols", SYMBOLS_LIST))
    lines = []
    for kind, value in parts:
        lines += ["! model = " + kind, "  * = " + value, ""]
    return "\n".join(lines)


def keymap_text():
    """The keymap the X server loads: the same components as the rules."""
    return ("xkb_keymap {\n"
            '  xkb_keycodes { include "%s" };\n'
            '  xkb_types { include "%s" };\n'
            '  xkb_compat { include "%s" };\n'
            '  xkb_symbols { include "%s" };\n'
            "};\n" % (KEYCODES, TYPES, COMPAT, SYMBOLS_LIST))


def _write(folder, sub, name, text):
    """Write @text to <folder>/<sub>/<name>."""
    path = os.path.join(folder, sub)
    os.makedirs(path, exist_ok=True)
    with open(os.path.join(path, name), "w", encoding="ascii") as out:
        out.write(text)


def write_folder(folder):
    """Write the layout's files under @folder and return it: the folder
    xkbcomp takes with -I and weston takes in XKB_CONFIG_EXTRA_PATH.
    Called by the owner with a folder it removes."""
    _write(folder, SYMBOLS_DIR, SYMBOLS, symbols_text())
    _write(folder, RULES_DIR, RULES, rules_text())
    _write(folder, ".", KEYMAP_FILE, keymap_text())
    return folder


def compile_argv(folder, display_name):
    """The command that compiles the keymap and loads it into the X server
    @display_name."""
    return ["xkbcomp", "-w", "0", "-I" + folder,
            os.path.join(folder, KEYMAP_FILE), display_name]


def names_argv():
    """The command that sets the layout names on the root window.  With the
    property there, weston's x11 backend passes no names of its own to
    libxkbcommon (measured: every field null, whatever the property holds;
    without the property it passes its own), so the defaults below apply."""
    names = ", ".join('"%s"' % n for n in
                      (RULES, MODEL, LAYOUT, "", ""))
    return ["xprop", "-root", "-f", "_XKB_RULES_NAMES", "8s", "-set",
            "_XKB_RULES_NAMES", names]


def weston_env(folder):
    """The variables that give weston this keymap: libxkbcommon takes the
    names it was given as null from them, and finds the rules file in the
    folder."""
    return {"XKB_CONFIG_EXTRA_PATH": folder, "XKB_DEFAULT_RULES": RULES,
            "XKB_DEFAULT_MODEL": MODEL, "XKB_DEFAULT_LAYOUT": LAYOUT}
