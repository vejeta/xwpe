"""Typing (not just displaying) UTF-8 characters into the editor buffer.

test_utf8_border.py covers DISPLAY -- it opens files that already contain
accented / Cyrillic / CJK / emoji text and checks the screen.  This covers the
other half: characters TYPED (and pasted) at the keyboard.

xwpe's own key codes lie above Unicode (the Alt-<letter> keys were once the
numbers 271..305 and the synthetic notices 2000..2006, the same as letters), so
a typed character never has the number of a key and character insertion reads
a code as text by its number alone.  These type one character of each script --
including U+0130, whose codepoint (304) was exactly Alt-N's key number -- and
assert the bytes reached disk.
"""
import os
import re
import sys

import pytest
import gui_owner
import wpe_driver
from host_tools import needs
from wpe_driver import WpeSession, wait_until

HERE = os.path.dirname(os.path.abspath(__file__))
BUILD_S = 60

TYPEABLE = [
    ("latin1_eacute",    "é"),      # 233    - control, always worked
    ("latinext_amacron", "ā"),      # 257    - just above the old ceiling
    ("dotted_capital_I", "İ"),      # 304    - collides EXACTLY with Alt-N
    ("greek_alpha",      "α"),      # 945
    ("cyrillic_de",      "д"),      # 1076
    ("hebrew_alef",      "א"),      # 1488
    ("arabic_beh",       "ب"),      # 1576
    ("cjk_ri",           "日"),      # 26085  - above the key-code band
    ("emoji_grin",       "\U0001F600"),  # 128512 - 4-byte
]


@pytest.mark.parametrize("label,ch", TYPEABLE, ids=[c[0] for c in TYPEABLE])
def test_type_utf8_into_editor(tmp_path, label, ch):
    with WpeSession(str(tmp_path), "", filename="t.txt") as s:
        s.key("A" + ch + "B", delay=0.25)   # type around it so a drop is visible
        s.save()
        disk = s.text()
    assert disk.startswith("A" + ch + "B"), (
        "typed char %r (U+%04X) did not reach the buffer -- disk=%r"
        % (ch, ord(ch), disk))


def test_paste_wide_chars_into_editor(tmp_path):
    # Bracketed paste (ESC[200~ ... ESC[201~) of characters across the range must
    # land in the buffer just like typing them -- each pasted char goes through
    # the same UTF-8 assembly and is-char flag.
    ESC = "\033"
    text = "AāдB日\U0001F600C"     # Latin-ext, Cyrillic, CJK, emoji
    with WpeSession(str(tmp_path), "", filename="t.txt") as s:
        s.key(ESC + "[200~" + text + ESC + "[201~", delay=0.5)
        s.save()
        disk = s.text()
    assert disk.startswith(text), \
        "pasted characters did not reach the buffer -- disk=%r" % disk


# Each locale and a letter its terminal sends: in a one-byte locale the one
# byte of the letter in that codeset (the euro sign is A4 in ISO-8859-15 and
# a different letter in ISO-8859-1), in C and in a locale the machine lacks
# (the editor stays in C) its UTF-8 bytes.
MISSING_LOCALE = "xx_YY.iso885915"
LOCALES_IN_C = ("C", MISSING_LOCALE)
LOCALE_LETTERS = [
    ("de_DE", "é", "iso8859-1"),     # named without its codeset
    ("en_US.iso885915", "€", None),
    ("ru_RU", "ж", "iso8859-5"),
    ("ru_RU.koi8r", "ж", None),
    ("C", "é", None),
    (MISSING_LOCALE, "é", None),     # not on any machine: the editor is in C
]


def _env_of_locale(locale, bare_codec=None):
    """LC_ALL for @locale as this system spells it; skips where the system has none."""
    try:
        return wpe_driver.system_locale_env({"LC_ALL": locale}, bare_codec,
                                            missing=(MISSING_LOCALE,))
    except wpe_driver.LocaleNotHere as gone:
        pytest.skip(str(gone))


@pytest.mark.parametrize("locale,ch,bare_codec", LOCALE_LETTERS,
                         ids=[row[0] for row in LOCALE_LETTERS])
def test_a_letter_typed_in_the_sessions_locale_is_one_letter(tmp_path, locale, ch,
                                                             bare_codec):
    """A terminal sends a letter in its locale's codeset, and the driver
    types it so: the editor holds exactly that one letter, never the
    letters of its UTF-8 bytes read one by one.  The locale is spelled as
    the system spells it (macOS: de_DE.ISO8859-1), asked by its codeset."""
    named = _env_of_locale(locale, bare_codec)
    locale = named["LC_ALL"]
    codeset = wpe_driver.editor_codeset(named)
    with WpeSession(str(tmp_path), "", filename="t.txt",
                    env_extra={"LC_ALL": locale}) as s:
        s.key("A" + ch + "B", delay=0.25)
        s.save()
        disk = s.disk()
    assert disk.startswith(("A" + ch + "B").encode("utf-8")), (
        "typed %r in %s (codeset %s) -- disk=%r" % (ch, locale, codeset, disk))


# The byte D6 is the Cyrillic zhe in KOI8-R and in ISO-8859-5 and the O with
# two dots in Latin-1, whose number it has in Unicode.  Each locale, a letter
# of its set, its byte, and a letter the set lacks.
SHOWN_IN_A_BYTE = [
    ("en_US.iso885915", "€", b"\xa4", "¤"),
    ("ru_RU.koi8r", "ж", b"\xd6", "Ö"),
]


@pytest.fixture(scope="module")
def byte_wchars(tmp_path_factory):
    """A library that gives the editor the wide characters of macOS and the BSDs."""
    lib = str(tmp_path_factory.mktemp("shim") / "byte_wchar_shim.so")
    gui_owner.run_tool(["cc", "-D_GNU_SOURCE", "-shared", "-fPIC", "-I", HERE, "-o", lib,
                        os.path.join(HERE, "byte_wchar_shim.c"), "-ldl"], BUILD_S, check=True)
    return lib


SHOWN_S = 10


def _typed_and_shown(tmp_path, locale, letter, byte, stranger, preload=None):
    """In @locale the file's @letter is written to the terminal as @byte, the
    @stranger the set lacks as a question mark and not as the letter that has
    its number, and @letter typed reaches the file as itself."""
    env = _env_of_locale(locale)
    if preload:
        env["LD_PRELOAD"] = preload
    seed = "C" + letter + "D" + stranger + "E\n"
    with WpeSession(str(tmp_path), seed, filename="t.txt", env_extra=env) as s:
        row = b"C" + byte + b"D?E"
        assert wait_until(s, lambda: row in bytes(s.raw), SHOWN_S, what="the file's row"), \
            "%r was not written in %s; what stands between a C and an E: %r\n%s" \
            % (row, env, re.findall(rb"C[^E\n]{0,40}E", bytes(s.raw)), "\n".join(s.display()))
        s.key("A" + letter + "B", delay=0.25)
        s.save()
        disk = s.disk()
    assert disk == ("A" + letter + "B" + seed).encode("utf-8"), disk


@pytest.mark.parametrize("locale,letter,byte,stranger", SHOWN_IN_A_BYTE,
                         ids=[row[0] for row in SHOWN_IN_A_BYTE])
def test_an_8_bit_terminal_shows_the_letters_of_its_set(tmp_path, locale, letter, byte, stranger):
    _typed_and_shown(tmp_path, locale, letter, byte, stranger)


@needs("cc", "fact:ld-preload")
@pytest.mark.skipif(sys.platform != "linux",
                    reason="the library imitates the other systems on Linux; there the row above asks the real one")
@pytest.mark.skipif(gui_owner.is_sanitizer_build(wpe_driver.WPE_BIN),
                    reason="a sanitizer wants to be the first library")
@pytest.mark.parametrize("locale,letter,byte,stranger", SHOWN_IN_A_BYTE,
                         ids=[row[0] for row in SHOWN_IN_A_BYTE])
def test_the_same_where_a_wide_character_is_the_byte(tmp_path, byte_wchars, locale, letter, byte,
                                                     stranger):
    """macOS and the BSDs: a wchar_t of an 8-bit locale is not Unicode."""
    _typed_and_shown(tmp_path, locale, letter, byte, stranger, preload=byte_wchars)
