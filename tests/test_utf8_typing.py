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
import pytest
import wpe_driver
from wpe_driver import WpeSession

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


@pytest.mark.parametrize("locale,ch,bare_codec", LOCALE_LETTERS,
                         ids=[row[0] for row in LOCALE_LETTERS])
def test_a_letter_typed_in_the_sessions_locale_is_one_letter(tmp_path, locale, ch,
                                                             bare_codec):
    """A terminal sends a letter in its locale's codeset, and the driver
    types it so: the editor holds exactly that one letter, never the
    letters of its UTF-8 bytes read one by one.  The locale is spelled as
    the system spells it (macOS: de_DE.ISO8859-1), asked by its codeset."""
    try:
        named = wpe_driver.system_locale_env({"LC_ALL": locale}, bare_codec,
                                             missing=(MISSING_LOCALE,))
    except wpe_driver.LocaleNotHere as gone:
        pytest.skip(str(gone))
    locale = named["LC_ALL"]
    codeset = wpe_driver.editor_codeset(named)
    with WpeSession(str(tmp_path), "", filename="t.txt",
                    env_extra={"LC_ALL": locale}) as s:
        s.key("A" + ch + "B", delay=0.25)
        s.save()
        disk = s.disk()
    assert disk.startswith(("A" + ch + "B").encode("utf-8")), (
        "typed %r in %s (codeset %s) -- disk=%r" % (ch, locale, codeset, disk))
