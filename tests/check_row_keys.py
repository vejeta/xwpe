#!/usr/bin/env python3
"""The scan of tests/check-row-keys.sh: who says a line on the bottom row, names a key in it, and gives none.

A function says a line when it calls one of the row's doors (SAYS), or a function that hands its own parameter to
one.  It names a key when a string it holds does, or a macro, a table of strings or a function returning words that
it uses does, or when it asks for a key's name (NAMES).  It gives the key when it calls e_row_keys, or a function
that does.
"""
import argparse
import os
import re
import sys
import tempfile

SAYS = {"e_status_say", "e_status_say_until_key", "e_status_say_when_free", "e_status_say_at_start", "e_status_hold",
        "e_status_keep_until_free", "e_status_over", "e_status_stand", "e_status_stand_while", "e_status_stand_words",
        "wpe_ai_flash", "notice"}
NAMES = {"wpe_binding_key_name", "ai_live_key_label"}
GIVES = {"e_row_keys"}
OWNERS = {"we_hfkt.c", "we_rowkey.c"}          # the row's own doors
NO_TEXT = {"f", "cn", "self", "data", "io"}    # parameters that are no words
KEY = re.compile(r"\b(?:Alt|Ctrl|Shift)-\S|\^[A-Z]|\bF\d{1,2}\b|\b(?:Enter|Tab|PgUp|PgDn|Backspace|Del|Ins)\b")
STRING = r'"(?:[^"\\\n]|\\.)*"'
STRINGS = re.compile(STRING)
TOKEN = re.compile(STRING + r"|'(?:[^'\\\n]|\\.)*'|/\*.*?\*/|//[^\n]*", re.S)
WORD = re.compile(r"\b[A-Za-z_]\w*\b")
CALL = re.compile(r"\b([A-Za-z_]\w*)\s*\(")
HEADER = re.compile(r"^([A-Za-z_][^;{}=\"#()]*?)\b([A-Za-z_]\w*)[ \t]*\(([^;{}\"]*)\)\s*"
                    r"\{([^\n]*(?=\}[ \t]*$)|.*?(?=^\}))", re.S | re.M)
TABLE = re.compile(r"^(?:static )?(?:const )?char\s*\*?\s*(?:const )?(\w+)\s*\[[^=;]*=\s*(\{.*?\}|" + STRING + r"[^;]*);",
                   re.S | re.M)


def without_comments(text):
    """@text with its comments blanked and its strings kept."""
    return TOKEN.sub(lambda m: " " if m.group().startswith("/") else m.group(), text)


class Function:
    def __init__(self, path, match):
        self.file, self.name, self.body = os.path.basename(path), match.group(2), match.group(4)
        self.gives_words = "char" in match.group(1)
        self.params = {words[-1] for words in (WORD.findall(p) for p in match.group(3).split(",")) if words} - NO_TEXT
        bare = STRINGS.sub('""', self.body)
        self.calls = set(CALL.findall(bare))
        self.words = set(WORD.findall(bare))
        self.bare = bare

    def hands_a_parameter_to(self, doors):
        """Is a parameter of the function, alone, an argument of a call of one of @doors?"""
        for door in self.calls & doors:
            for handed in re.findall(r"\b%s\s*\(([^;]*)\)" % door, self.bare):
                if any(a.strip(" ()") in self.params for a in handed.split(",")):
                    return True
        return False


class Tree:
    """The functions of the editor's sources, and the strings that stand under a name."""

    def __init__(self, sources, headers):
        self.functions, self.texts = [], {}
        for path in headers + sources:
            with open(path, encoding="utf-8", errors="replace") as fh:
                text = without_comments(fh.read())
            joined = text.replace("\\\n", " ")
            for name, value in re.findall(r"^[ \t]*#[ \t]*define[ \t]+(\w+)[ \t]+(.*)$", joined, re.M):
                if '"' in value:
                    self.texts[name] = self.texts.get(name, "") + " " + value
            for name, value in TABLE.findall(text):
                self.texts[name] = self.texts.get(name, "") + " " + value
            if path in sources:
                self.functions += [Function(path, m) for m in HEADER.finditer(text)]
        self.words_of = {f.name: f for f in self.functions if f.gives_words}

    def doors(self):
        """The row's doors, and every function that hands a parameter of its own to one of them."""
        doors, grew = set(SAYS), True
        while grew:
            more = {f.name for f in self.functions if f.name not in doors and f.hands_a_parameter_to(doors)}
            grew = bool(more)
            doors |= more
        return doors

    def strings_under(self, words):
        return [s for w in words for s in STRINGS.findall(self.texts.get(w, ""))]

    def key_named(self, f):
        """The string of @f that names a key, or the function that asks for one's name; None for neither."""
        asks = f.calls & NAMES
        if asks:
            return sorted(asks)[0] + "()"
        texts = STRINGS.findall(f.body) + self.strings_under(f.words)
        for name in f.words & set(self.words_of) - {f.name}:
            other = self.words_of[name]
            texts += STRINGS.findall(other.body) + self.strings_under(other.words)
        return next((t for t in texts if KEY.search(t)), None)

    def offenders(self):
        doors = self.doors()
        gives = GIVES | {f.name for f in self.functions if f.calls & GIVES}
        found = []
        for f in self.functions:
            if f.file in OWNERS or f.name in SAYS or f.calls & gives or not f.calls & doors:
                continue
            named = self.key_named(f)
            if named:
                found.append((f.file, f.name, named))
        return found


def read_allowed(path):
    allowed = {}
    with open(path, encoding="utf-8") as fh:
        for number, line in enumerate(fh, 1):
            if line.startswith("#") or not line.strip():
                continue
            parts = [p.strip() for p in line.split("|")]
            if len(parts) != 3 or not all(parts):
                sys.exit("check-row-keys: %s:%d is not FILE | FUNCTION | REASON" % (path, number))
            allowed[parts[0], parts[1]] = parts[2]
    return allowed


FIXTURE = r'''
#define GO_LINE "stopped: F8 goes on"
static const char *const ENDED[] = { "ended; %s", "Alt-1: your file" };
/** says_it - "Alt-A O" in a comment names nothing. */
static int clean_short(FENSTER *f) { (void)f; return 0; }
#define NOT_MINE "Enter opens it"
static void clean_plain(FENSTER *f)
{
 e_status_say(f, "nothing to do");
}
static void clean_esc(FENSTER *f)
{
 e_status_say(f, "building (Esc cancels)");
}
static void clean_given(FENSTER *f)
{
 e_row_keys(GO_LINE, keys, 1);
 e_status_say(f, GO_LINE);
}
static void gives_for_me(const char *line)
{
 e_row_keys(line, keys, 1);
}
static void clean_by_helper(FENSTER *f)
{
 gives_for_me(GO_LINE);
 e_status_say(f, GO_LINE);
}
static const char *which_line(void)
{
 return(GO_LINE);
}
static void hands_on(FENSTER *f, const char *words)
{
 e_status_say(f, words);
}
static void bad_literal(FENSTER *f)
{
 e_status_say(f, "Enter sends it");
}
static void bad_macro(FENSTER *f)
{
 e_status_say_until_key(f, GO_LINE);
}
static void bad_table(FENSTER *f)
{
 e_status_say(f, ENDED[1]);
}
static void bad_function(FENSTER *f)
{
 e_status_say(f, which_line());
}
static void bad_wrapper(FENSTER *f)
{
 hands_on(f, "^F2 quits");
}
static void bad_label(FENSTER *f)
{
 WPE_FMT_SHOWN(line, "%s goes there", wpe_binding_key_name(WPE_ACT_SAVE, style));
 wpe_ai_flash(f, line);
}
'''


def prove(folder):
    """The scan finds each bad function of the fixture and none of the others."""
    path = os.path.join(folder, "we_fixture.c")
    with open(path, "w", encoding="utf-8") as fh:
        fh.write(FIXTURE)
    found = {name for _, name, _ in Tree([path], []).offenders()}
    wanted = set(re.findall(r"\bbad_\w+", FIXTURE))
    if found != wanted:
        sys.exit("check-row-keys: the scan is blind: found %s of the fixture, wanted %s" % (sorted(found), sorted(wanted)))
    return len(wanted)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--srcdir", default=".")
    srcdir = parser.parse_args().srcdir
    with tempfile.TemporaryDirectory() as folder:
        canaries = prove(folder)
    names = sorted(os.listdir(srcdir))
    sources = [os.path.join(srcdir, n) for n in names if re.fullmatch(r"[Ww][Ee]\w*\.c", n)]
    headers = [os.path.join(srcdir, n) for n in names if n.endswith(".h") and n != "config.h"]
    found = Tree(sources, headers).offenders()
    allowed = read_allowed(os.path.join(srcdir, "tests", "row-keys.allow"))
    bad = 0
    for file, name, named in found:
        if allowed.pop((file, name), None) is None:
            print("check-row-keys: %s: %s says a line on the bottom row, names a key (%s) and does not give it: "
                  "call e_row_keys before the line is said" % (file, name, named))
            bad = 1
    for file, name in allowed:
        print("check-row-keys: tests/row-keys.allow excuses %s in %s, which needs no excuse: take the line out"
              % (name, file))
        bad = 1
    if bad:
        sys.exit(1)
    print("check-row-keys: ok (%d sources, %d canaries)" % (len(sources), canaries))


if __name__ == "__main__":
    main()
