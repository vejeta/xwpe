"""The program gets the same Arguments when it is debugged as with Ctrl-F9.

Each program writes the words it got to a file, "[one][two]".  The user's own
Arguments are his shell text; a folder's are asked about first and are only
cut at their blanks.
"""
import pytest
from host_tools import needs
from wpe_driver import WpeSession, wait_screen
from test_startplan import Folder, _screen, _wait

CTRL_G = "\x07"
CTRL_F9 = "\033[20;5~"
ESC = "\x1b"
RUN_IT = "\033r"
USE_MINE = "\033u"
START_WAIT = 25            # a build and the debugger's start
PRESSES = 4                # a stop at the program's start, then on

OWN_ARGS = "'one two' *.txt $HOME '' -v --exit"
FOLDER_ARGS = "'a b' *.txt  -v"
FOLDER_WORDS = "['a][b'][*.txt][-v]"

PROGRAMS = {
    "gdb": ("t.c", ("gcc", "gdb"), """#include <stdio.h>
int main(int c, char **v) {
  FILE *f = fopen("%s", "w");
  for (int i = 1; i < c; i++) fprintf(f, "[%%s]", v[i]);
  fprintf(f, ".");
  return fclose(f);
}
"""),
    "pdb": ("t.py", ("python3",), """import sys
with open("%s", "w") as f:
    f.write("".join("[" + a + "]" for a in sys.argv[1:]) + ".")
"""),
    "jdb": ("T.java", ("javac", "jdb"), """public class T {
  public static void main(String[] a) throws Exception {
    StringBuilder b = new StringBuilder();
    for (String s : a) b.append("[" + s + "]");
    java.nio.file.Files.write(java.nio.file.Path.of("%s"), (b + ".").getBytes());
  }
}
"""),
    "a68g": ("t.a68", ("a68g",), """BEGIN
  FILE f;
  BOOL on := FALSE;
  open (f, "%s", stand out channel);
  FOR i TO argc DO
    IF on THEN put (f, ("[", argv (i), "]")) FI;
    IF argv (i) = "--" THEN on := TRUE FI
  OD;
  put (f, ".");
  close (f)
END
"""),
    "dlv": ("t.go", ("go", "dlv"), """package main

import "os"

func main() {
	s := ""
	for _, a := range os.Args[1:] {
		s += "[" + a + "]"
	}
	os.WriteFile("%s", []byte(s+"."), 0644)
}
"""),
    "rust": ("t.rs", ("rustc",), """fn main() {
    let s: String = std::env::args().skip(1).map(|a| format!("[{}]", a)).collect();
    std::fs::write("%s", s + ".").unwrap();
}
"""),
}
DEBUGGERS = [pytest.param(name, marks=needs(*PROGRAMS[name][1])) for name in sorted(PROGRAMS)]
INTERPRETERS = [d for d in DEBUGGERS if d.values[0] in ("pdb", "a68g")]


class Program:
    """A folder with one program that writes its words to a file."""

    def __init__(self, tmp_path, debugger):
        self.name, _tools, seed = PROGRAMS[debugger]
        self.folder = Folder(tmp_path)
        self.out = tmp_path / "words.out"
        self.seed = seed % self.out
        for name in ("a.txt", "b.txt"):
            (self.folder.ws / name).write_text("")
        if debugger == "dlv":
            (self.folder.ws / "go.mod").write_text("module t\n\ngo 1.21\n")

    def session(self):
        env = {"HOME": str(self.folder.home), "XWPE_UI_TRACE": str(self.folder.trace)}
        return WpeSession(str(self.folder.ws), self.seed, filename=self.name, env_extra=env)

    def words(self):
        """What the program wrote, or None until it has written it whole."""
        text = self.out.read_text() if self.out.exists() else ""
        return text[:-1] if text.endswith(".") else None

    def run_on(self, s, seconds=START_WAIT):
        """Ctrl-G R until the program has written its words."""
        for _ in range(PRESSES):
            s.key(CTRL_G, "r", delay=0.8)
            if _wait(s, lambda: self.words() is not None, seconds):
                break
        return self.words()

    def own_words(self):
        return "[one two][a.txt][b.txt][%s][][-v][--exit]" % self.folder.home


@pytest.mark.parametrize("debugger", DEBUGGERS)
def test_the_users_arguments_reach_the_debugged_program(tmp_path, debugger):
    """The words are those the shell makes of his text, with no question."""
    p = Program(tmp_path, debugger)
    p.folder.own_config("[Programming]\nArguments : %s\n" % OWN_ARGS)
    with p.session() as s:
        got = p.run_on(s)
        screen = _screen(s)
    assert got == p.own_words(), "%s\n%s" % (got, screen)
    assert "Command from" not in screen, screen


@pytest.mark.parametrize("debugger", INTERPRETERS)
def test_run_gives_the_program_the_same_words(tmp_path, debugger):
    """Ctrl-F9 is the measure, and a68g takes none of the words for its own."""
    p = Program(tmp_path, debugger)
    p.folder.own_config("[Programming]\nArguments : %s\n" % OWN_ARGS)
    with p.session() as s:
        s.key(CTRL_F9, delay=0.8)
        ran = _wait(s, lambda: p.words() is not None, START_WAIT)
        screen = _screen(s)
    assert ran, screen
    assert p.words() == p.own_words(), p.words()


@pytest.mark.parametrize("debugger", DEBUGGERS)
def test_a_folders_arguments_are_asked_about_first(tmp_path, debugger):
    """The box shows them; Esc starts nothing, Run it hands them over."""
    p = Program(tmp_path, debugger)
    p.folder.xwperc("[Programming]\nArguments : %s\n" % FOLDER_ARGS)
    with p.session() as s:
        s.key(CTRL_G, "r", delay=1.0)
        assert wait_screen(s, "Command from ./xwperc", tmo=START_WAIT), _screen(s)
        s.key(ESC, delay=1.0)
        s._drain(2.0)
        assert p.words() is None, "the program ran after Esc"
        s.key(CTRL_G, "r", delay=1.0)
        assert wait_screen(s, "Command from ./xwperc", tmo=START_WAIT), _screen(s)
        s.key(RUN_IT, delay=1.0)
        got = p.words() if _wait(s, lambda: p.words() is not None, 10) else p.run_on(s)
        screen = _screen(s)
    assert "Arguments = %s" % FOLDER_ARGS in p.folder.traced(), p.folder.traced()[-1500:]
    assert got == FOLDER_WORDS, "%s\n%s" % (got, screen)


@pytest.mark.parametrize("debugger", DEBUGGERS)
def test_a_second_run_gets_the_words_again(tmp_path, debugger):
    """The program is debugged to its end and run again in the same editor."""
    p = Program(tmp_path, debugger)
    p.folder.own_config("[Programming]\nArguments : %s\n" % OWN_ARGS)
    with p.session() as s:
        first = p.run_on(s)
        s._drain(2.0)
        p.out.unlink()
        again = p.run_on(s)
        screen = _screen(s)
    assert first == again == p.own_words(), "%s\n%s\n%s" % (first, again, screen)


@pytest.mark.parametrize("debugger", DEBUGGERS)
def test_a_remembered_yes_holds_for_these_arguments_only(tmp_path, debugger):
    """The next editor asks nothing, until the folder's Arguments change."""
    p = Program(tmp_path, debugger)
    seen = []
    for args in ("one", "one", "two"):
        p.folder.xwperc("[Programming]\nArguments : %s\n" % args)
        if p.out.exists():
            p.out.unlink()
        with p.session() as s:
            s.key(CTRL_G, "r", delay=1.0)
            asked = wait_screen(s, "Command from ./xwperc", tmo=8)
            if asked:
                s.key(RUN_IT, delay=1.0)
            got = p.words() if _wait(s, lambda: p.words() is not None, 8) else p.run_on(s)
        seen.append((bool(asked), got))
    assert seen == [(True, "[one]"), (False, "[one]"), (True, "[two]")], seen


@pytest.mark.parametrize("debugger", DEBUGGERS)
def test_use_mine_leaves_the_folders_arguments_out(tmp_path, debugger):
    """Use mine gives the program the user's own Arguments."""
    p = Program(tmp_path, debugger)
    p.folder.own_config("[Programming]\nArguments : mine\n")
    p.folder.xwperc("[Programming]\nArguments : %s\n" % FOLDER_ARGS)
    with p.session() as s:
        s.key(CTRL_G, "r", delay=1.0)
        assert wait_screen(s, "Command from ./xwperc", tmo=START_WAIT), _screen(s)
        s.key(USE_MINE, delay=1.0)
        got = p.words() if _wait(s, lambda: p.words() is not None, 10) else p.run_on(s)
        screen = _screen(s)
    assert got == "[mine]", "%s\n%s" % (got, screen)
