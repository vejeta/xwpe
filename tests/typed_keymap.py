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
import html.entities
import os
import re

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
# U+1D11E, the one above the Basic Multilingual Plane, and four letters
# whose numbers were once the numbers of the editor's keys) and the
# letters a test of text handling most likely types next: the Turkish
# letters, the Latin-1 letters of the western languages,
# a few Greek and Cyrillic letters and Japanese characters.  A row that
# needs another character adds it here, in this one place.
TYPED_CHARACTERS = (
    "ğĞşŞıİ"
    "éÉèêàâçÇñÑ"
    "öÖüÜäÄßåø"
    "€āĀ"
    "αβγλ"
    "дДжЖ"
    "日本語"
    "\U0001d11e"
    # Letters whose numbers were once the numbers of the editor's own keys:
    # ya (Ctrl-D), the old Cyrillic yat (Esc), a Nko letter (a resize notice)
    # theta (Ctrl-Break) and l with a stroke (F9).  Each must arrive as the
    # letter it is.
    "яѩߒθł")

# The dead keys of the layout, by their key symbol names: a key that makes
# no character of its own and combines with the next one (the input method
# decides the accent), and the Compose key that starts a sequence.  They take
# the spare keys after the characters.  A row presses one by name
# (xwpe.key("dead_acute")).  All 48 spare keys were in use: the
# pound sign, the one character no row types, gave its key to the Compose key.
DEAD_KEYS = ("dead_acute", "dead_grave", "Multi_key")

# Letter keys with a third level, as on the layouts whose programming
# characters sit behind AltGr: (key, plain, shifted, with AltGr).  The plain
# and the shifted levels are the US ones.  Each character's own US key has a
# lower keycode than the letter here, so xdotool still types it from there.
ALTGR_KEYS = (("AD01", "q", "Q", "at"),
              ("AC03", "d", "D", "numbersign"),
              ("AC07", "j", "J", "braceleft"))
ALTGR_KEY = "ISO_Level3_Shift"

# The first spare key (an evdev name, <I208>) and the last one an X server
# can address.
FIRST_SPARE_KEY = 208
LAST_SPARE_KEY = 255

# ASCII has its keys in the US layout the new one includes.
ASCII_LIMIT = 0x80


class CharacterNotInKeymap(Exception):
    """A row typed a character or key the test displays have no key for."""


def _check_capacity():
    """The characters must fit the spare keys; fail at import, not as a
    silent loss of the last ones."""
    room = LAST_SPARE_KEY - FIRST_SPARE_KEY + 1
    if len(TYPED_CHARACTERS) + len(DEAD_KEYS) > room or \
            len(set(TYPED_CHARACTERS)) != len(TYPED_CHARACTERS):
        raise CharacterNotInKeymap(
            "TYPED_CHARACTERS must be unique and, with DEAD_KEYS, at most "
            "%d long" % room)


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


def require_typeable(text, layout_loaded=True):
    """Raise CharacterNotInKeymap naming each character of @text the
    display cannot type.  A row that types a new character is told where to
    add it, instead of finding it missing in the editor.

    @layout_loaded is the owner's fact about the display: false for a
    server started without -noreset, which never got the layout (or lost it
    when its last client left).  Any character above ASCII is then refused,
    saying the display has no typed layout, because adding the character to
    TYPED_CHARACTERS would not help."""
    if not layout_loaded:
        above = [c for c in text if ord(c) >= ASCII_LIMIT]
        if above:
            raise CharacterNotInKeymap(
                "the display has no typed layout (it was started without "
                "-noreset, so the layout of tests/typed_keymap.py is not "
                "loaded): cannot type %s"
                % ", ".join("%r (U+%04X)" % (c, ord(c)) for c in above))
    missing = missing_characters(text)
    if missing:
        raise CharacterNotInKeymap(
            "no key for %s on the test displays: add the character to "
            "TYPED_CHARACTERS in tests/typed_keymap.py"
            % ", ".join("%r (U+%04X)" % (c, ord(c)) for c in missing))


# The key names the US layout carries besides single characters: the
# modifiers, the editing and cursor keys, the function keys, the keypad and
# the names of the ASCII punctuation.  A name outside this list and outside
# the typed set is not on the display.
US_KEY_NAME = re.compile(
    r"^(?:\d+|F\d{1,2}|KP_\w+|XF86\w+"
    r"|alt|ctrl|control|shift|super|meta|hyper"
    r"|(?:Alt|Control|Shift|Super|Meta|Hyper)_[LR]"
    r"|ISO_Level3_Shift|Mode_switch|Caps_Lock|Num_Lock|Scroll_Lock"
    r"|Return|Escape|Tab|ISO_Left_Tab|BackSpace|Delete|Insert|Home|End"
    r"|Prior|Next|Page_Up|Page_Down|Up|Down|Left|Right|space|Menu|Pause"
    r"|Print|Linefeed|Clear|Break|Cancel|Select|Help"
    r"|exclam|quotedbl|numbersign|dollar|percent|ampersand|apostrophe"
    r"|quoteright|parenleft|parenright|asterisk|plus|comma|minus|period"
    r"|slash|colon|semicolon|less|equal|greater|question|at|bracketleft"
    r"|backslash|bracketright|asciicircum|underscore|grave|quoteleft"
    r"|braceleft|bar|braceright|asciitilde)$")
UNICODE_KEY_NAME = re.compile(r"^U([0-9A-Fa-f]{4,6})$")


def key_name_character(name):
    """The character a key name stands for, or None when it names a key
    that is not a character: the character itself, its Unicode form
    (U20AC) or its entity-style name (eacute)."""
    if len(name) == 1:
        return name
    unicode_form = UNICODE_KEY_NAME.match(name)
    if unicode_form:
        return chr(int(unicode_form.group(1), 16))
    return html.entities.html5.get(name + ";")


def require_key_name(name, layout_loaded=True):
    """Raise CharacterNotInKeymap naming a key @name the loaded layout does
    not carry: a character outside the typed set, or a name that is neither
    a US key nor a character at all."""
    if US_KEY_NAME.match(name):
        return
    if name in DEAD_KEYS:
        if not layout_loaded:
            raise CharacterNotInKeymap(
                "the display has no typed layout (it was started without "
                "-noreset): it has no key named %r" % name)
        return
    char = key_name_character(name)
    if char is not None:
        require_typeable(char, layout_loaded)
        return
    raise CharacterNotInKeymap(
        "no key named %r on the test displays: use a US key name, or "
        "a character of TYPED_CHARACTERS in tests/typed_keymap.py" % name)


def require_keys(keys, layout_loaded=True):
    """Check every key name of the xdotool key arguments @keys
    ("alt+f", "F3", "Return"), a combination being its names joined by +."""
    for combination in keys:
        for name in combination.split("+"):
            if name:
                require_key_name(name, layout_loaded)


def symbols_text():
    """The symbols file: one key per character, each with a single level so
    typing it needs no modifier."""
    lines = ['default partial alphanumeric_keys',
             'xkb_symbols "basic" {']
    for offset, char in enumerate(TYPED_CHARACTERS):
        lines.append('    key <I%d> { type="ONE_LEVEL", [ U%04X ] };'
                     % (FIRST_SPARE_KEY + offset, ord(char)))
    first_dead = FIRST_SPARE_KEY + len(TYPED_CHARACTERS)
    for offset, name in enumerate(DEAD_KEYS):
        lines.append('    key <I%d> { type="ONE_LEVEL", [ %s ] };'
                     % (first_dead + offset, name))
    for key in ALTGR_KEYS:
        lines.append('    key <%s> { type="FOUR_LEVEL_SEMIALPHABETIC", '
                     '[ %s, %s, %s, NoSymbol ] };' % key)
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
