"""A setting longer than its field's old room survives its dialog whole.

The Compiler dialog, Project-Options, Editor-Options and Run > Arguments copied
a value into a field of 128 or 256 bytes when they opened, and Ok wrote the
fields back: a long loader line lost its end without a word.  A field now holds
what it opens with, and has room for more.  Each row reads the settings file
after the editor ended.
"""
import pytest
import test_ai_options_persist as persist
from wpe_driver import WpeSession

SEED = "int main(void){return 0;}\n"
END = "\033[F"
ENTER = "\r"
ESC = "\033"
LONG = 2000                     # letters of a line that some build tools really write
OLD_ROOM = 128                  # what the fields took
ADDED = "Z"


def _flags(prefix, size):
    """Words "-lprefix0001 ..." of @size letters in all, no blank at the end."""
    text = " ".join("-l%s%04d" % (prefix, i) for i in range(size // 6))
    return text[:size - 1] + "x"


LANGUAGE = {
    "Compiler": "/opt/" + "deep/" * 40 + "gcc",
    "CompilerOptions": _flags("opt", 600),
    "Libraries": _flags("lib", LONG),
    "Executable": "prog",
    "StartSymbol": "main_" + "s" * 200,
    "MessageString": "${FILE}:${LINE}:" + " words" * 60 + "$*",
}
EXTENSIONS = [".x%03d" % i for i in range(60)]


def _seed(home):
    persist.write_xwperc(home, [])
    text = "[General]\nAutosave : 1\nPrintCmd : lp %s\n[Programming]\nArguments : %s\n[Language/C]\n" % (
        _flags("print", 300), _flags("arg", LONG))
    text += "".join("%s : %s\n" % kv for kv in LANGUAGE.items())
    text += "".join("FileExtension : %s\n" % e for e in [".c"] + EXTENSIONS)
    with open(persist.xwperc_path(home), "w") as fh:
        fh.write(text)


def _saved(home):
    """The settings file as {(section, key): [values]}."""
    out, section = {}, None
    for line in persist.read_xwperc(home).splitlines():
        if line.startswith("["):
            section = line
        elif " :" in line:
            key, value = line.split(" :", 1)
            out.setdefault((section, key), []).append(value.strip())
    return out


def _screen(s):
    return "\n".join(s.display())


def _run(tmp_path, steps):
    """Start on the seeded settings, do @steps(s), quit (Autosave writes the file); the file before and after."""
    home = str(tmp_path / "home")
    _seed(home)
    with persist.session(tmp_path, home) as s:
        s.key("\033x", delay=1.0)
    before = _saved(home)
    assert before[("[Language/C]", "Libraries")] == [LANGUAGE["Libraries"]], "the file reader cut the value"
    with persist.session(tmp_path, home) as s:
        steps(s)
        s.key("\033x", delay=1.0)
    return before, _saved(home)


def _compiler_dialog(s):
    s.key("\033o", delay=0.6)
    s.key("c", delay=0.8)
    s.key("C", delay=0.8)
    assert "Compiler-Options" in _screen(s), _screen(s)


# @scenario SC-settings-long-01
def test_ok_on_an_untouched_compiler_dialog_changes_nothing(tmp_path):
    def steps(s):
        _compiler_dialog(s)
        s.key(ENTER, delay=1.0)
        assert "Compiler-Options" not in _screen(s), _screen(s)

    before, after = _run(tmp_path, steps)
    # the extensions are a set: the writer lists them in the other order each time
    ext = ("[Language/C]", "FileExtension")
    assert sorted(after.pop(ext)) == sorted(before.pop(ext)), "Ok lost file extensions"
    changed = {k: (before.get(k), after.get(k)) for k in set(before) | set(after) if before.get(k) != after.get(k)}
    assert not changed, changed


# @scenario SC-settings-long-02
@pytest.mark.parametrize("key,name", [("\033l", "Libraries"), ("\033p", "CompilerOptions"), ("\033c", "Compiler"),
                                      ("\033y", "StartSymbol"), ("\033m", "MessageString")])
def test_a_letter_added_to_a_long_value_is_all_that_changes(tmp_path, key, name):
    def steps(s):
        _compiler_dialog(s)
        s.key(key, delay=0.4)
        s.key(END, delay=0.3)
        s.key(ADDED, delay=0.3)
        s.key(ENTER, delay=1.0)

    before, after = _run(tmp_path, steps)
    assert after[("[Language/C]", name)] == [before[("[Language/C]", name)][0] + ADDED]
    for other in LANGUAGE:
        if other != name:
            assert after[("[Language/C]", other)] == before[("[Language/C]", other)], other


# @scenario SC-settings-long-03
def test_a_long_value_can_be_typed(tmp_path):
    """More than the 128 letters the field took, as a paste brings them."""
    typed = _flags("new", 3 * OLD_ROOM)

    def steps(s):
        _compiler_dialog(s)
        s.key("\033l", delay=0.4)
        s.key("\033[200~" + typed + "\033[201~", delay=0.6)
        s.key(ENTER, delay=1.0)

    _, after = _run(tmp_path, steps)
    assert after[("[Language/C]", "Libraries")][0].endswith(typed), after[("[Language/C]", "Libraries")][0][-400:]


# @scenario SC-settings-long-04
@pytest.mark.parametrize("letter", ["", ADDED], ids=["untouched", "one-letter"])
def test_the_arguments_box_keeps_a_long_line(tmp_path, letter):
    def steps(s):
        s.key("\033r", delay=0.6)
        s.key("a", delay=0.8)
        assert "Arguments" in _screen(s), _screen(s)
        if letter:
            s.key(END, delay=0.3)
            s.key(letter, delay=0.3)
        s.key(ENTER, delay=0.8)

    before, after = _run(tmp_path, steps)
    where = ("[Programming]", "Arguments")
    assert after[where] == [before[where][0] + letter]


# @scenario SC-settings-long-05
@pytest.mark.parametrize("letter", ["", ADDED], ids=["untouched", "one-letter"])
def test_the_editor_options_keep_a_long_print_command(tmp_path, letter):
    def steps(s):
        s.key("\033o", delay=0.6)
        s.key("e", delay=0.8)
        assert "Editor-Options" in _screen(s), _screen(s)
        if letter:
            s.key("\033r", delay=0.4)
            s.key(END, delay=0.3)
            s.key(letter, delay=0.3)
        s.key("\033o", delay=0.8)

    before, after = _run(tmp_path, steps)
    where = ("[General]", "PrintCmd")
    assert after[where] == [before[where][0] + letter]


# @scenario SC-settings-long-06
@pytest.mark.parametrize("size,letter", [(LONG, ""), (LONG, ADDED), (4095, ADDED), (4096, ADDED), (4097, ADDED)])
def test_project_options_keep_a_long_loader_line(tmp_path, size, letter):
    loader = _flags("lib", size)
    prj = tmp_path / "p.prj"
    prj.write_text("#\n# xwpe - project-file: p.prj\n#\n\nCMP=\tgcc\nCMPFLAGS=\t-g\nLDFLAGS=\t%s\nEXENAME=\tp\n"
                   "CMPSWTCH=\tgnu\n\nFILES=\tt.c \n" % loader)
    (tmp_path / "xwperc").write_text("[Programming]\nProject : p.prj\n")
    with WpeSession(str(tmp_path), SEED, filename="t.c", cols=120, rows=40) as s:
        s.key("\033p", delay=1.0)
        s.key("o", delay=1.5)
        assert "Project-Options" in _screen(s), _screen(s)
        if letter:
            s.key("\033l", delay=0.4)
            s.key(END, delay=0.3)
            s.key(letter, delay=0.3)
        s.key("\033s", delay=1.5)
    saved = [l.split("=", 1)[1].strip() for l in prj.read_text().splitlines() if l.startswith("LDFLAGS=")]
    assert saved == [loader + letter]
