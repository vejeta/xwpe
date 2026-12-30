"""The program gets the same Arguments when it is debugged as with Ctrl-F9.

Each program writes the words it got to a file, "[one][two]".  The user's own
Arguments are his shell text; a folder's are asked about first and are only
cut at their blanks.
"""
import pytest
from host_tools import needs
from wpe_driver import WpeSession, pane_rows_drawn, wait_screen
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
PROGRAMS["rust-lldb"] = (PROGRAMS["rust"][0], ("rustc", "lldb-dap"), PROGRAMS["rust"][2])
PROGRAMS["rust"] = (PROGRAMS["rust"][0], ("rustc", "gdb"), PROGRAMS["rust"][2])
PROGRAMS["gdb-cli"] = PROGRAMS["gdb"]
# Each of the two adapters for Rust, and each of the two ways to talk to gdb.
ENV = {"rust": {"XWPE_DAP_ADAPTER": "gdb"}, "rust-lldb": {"XWPE_DAP_ADAPTER": "lldb"},
       "gdb": {"XWPE_GDB_INTERFACE": "mi"}, "gdb-cli": {"XWPE_GDB_INTERFACE": "cli"}}
DEBUGGERS = [pytest.param(name, marks=needs(*PROGRAMS[name][1])) for name in sorted(PROGRAMS)]
INTERPRETERS = [d for d in DEBUGGERS if d.values[0] in ("pdb", "a68g")]


class Program:
    """A folder with one program that writes its words to a file."""

    def __init__(self, tmp_path, debugger):
        self.name, _tools, seed = PROGRAMS[debugger]
        self.env = ENV.get(debugger, {})
        self.debugger = debugger
        self.folder = Folder(tmp_path)
        self.out = tmp_path / "words.out"
        self.seed = seed % self.out
        for name in ("a.txt", "b.txt"):
            (self.folder.ws / name).write_text("")
        if debugger == "dlv":
            (self.folder.ws / "go.mod").write_text("module t\n\ngo 1.21\n")

    def session(self, **size):
        env = {"HOME": str(self.folder.home), "XWPE_UI_TRACE": str(self.folder.trace)}
        env.update(self.env)
        return WpeSession(str(self.folder.ws), self.seed, filename=self.name, env_extra=env,
                          **size)

    def label(self):
        """The debugger's name as the editor says it."""
        return {"rust": "gdb", "rust-lldb": "lldb-dap"}.get(self.debugger, self.debugger)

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


HOSTILE = ("-c !open('hit','w') -h --help -m os -ex --version -- ; touch hit $(touch hit) "
           "`touch hit` | touch hit & touch hit < a.txt > hit @a.txt ;; $x it's \"open end\\")


@pytest.mark.parametrize("debugger", DEBUGGERS)
def test_a_folders_words_are_words_and_nothing_else(tmp_path, debugger):
    """No debugger, no runner and no shell takes one of them for its own."""
    p = Program(tmp_path, debugger)
    p.folder.xwperc("[Programming]\nArguments : %s\n" % HOSTILE)
    with p.session() as s:
        s.key(CTRL_G, "r", delay=1.0)
        assert wait_screen(s, "Command from ./xwperc", tmo=START_WAIT), _screen(s)
        s.key(RUN_IT, delay=1.0)
        got = p.words() if _wait(s, lambda: p.words() is not None, 10) else p.run_on(s)
        screen = _screen(s)
    assert got == "".join("[%s]" % w for w in HOSTILE.split()), "%s\n%s" % (got, screen)
    assert not (p.folder.ws / "hit").exists(), "a word of the folder was run"


NEXT_PAGE = "\033[6~"
PRESSES_MAX = 60
LONG = ["word%04d" % i for i in range(700)]       # longer than the longest path
VERY_LONG = ["word%04d" % i for i in range(3700)]  # over 32 KB


@pytest.mark.parametrize("debugger", DEBUGGERS)
def test_long_arguments_are_shown_and_handed_over_whole(tmp_path, debugger):
    """The last word of a long line is asked about and reaches the program."""
    p = Program(tmp_path, debugger)
    words = LONG
    p.folder.xwperc("[Programming]\nArguments : %s\n" % " ".join(words))
    with p.session() as s:
        s.key(CTRL_G, "r", delay=1.0)
        assert wait_screen(s, "Command from ./xwperc", tmo=START_WAIT), _screen(s)
        shown = _screen(s)
        page = 2
        for _ in range(PRESSES_MAX):             # Run it is offered on the last page
            if any("Run it" in row and "Cancel" in row for row in _screen(s).split("\n")):
                break                            # the button: the first page names it in a sentence too
            s.key(NEXT_PAGE, delay=0.4)          # too early a press is asked for again
            if wait_screen(s, "Page %d of" % page, tmo=1):
                shown += _screen(s)
                page += 1
        assert not [w for w in words if w not in shown], shown[-2000:]
        s.key(RUN_IT, delay=1.0)
        got = p.words() if _wait(s, lambda: p.words() is not None, 10) else p.run_on(s)
        screen = _screen(s)
    assert got == "".join("[%s]" % w for w in words),"%s\n%s" % (got, screen)


@pytest.mark.parametrize("byte", ["\r", "\n", "\0"], ids=["return", "newline", "zero"])
@pytest.mark.parametrize("debugger", DEBUGGERS)
def test_a_line_break_in_a_folders_arguments_runs_nothing(tmp_path, debugger, byte):
    """What stands behind it is no second command, whatever the user answers."""
    p = Program(tmp_path, debugger)
    text = "[Programming]\nArguments : one%sshell touch hit\n" % byte
    (p.folder.ws / "xwperc").write_bytes(text.encode())
    with p.session() as s:
        for _ in range(2):
            s.key(CTRL_G, "r", delay=1.5)
            if "Command from" in _screen(s):
                s.key(RUN_IT, delay=1.0)
        _wait(s, lambda: p.words() is not None, 5)
        screen = _screen(s)
    assert not (p.folder.ws / "hit").exists(), screen
    assert p.words() in (None, "", "[one]"), "%s\n%s" % (p.words(), screen)
    if byte == "\r":
        assert p.words() is None, screen
        assert "the Arguments" in screen or "was not run" in screen, screen


@pytest.mark.parametrize("debugger", [d for d in DEBUGGERS if d.values[0].startswith("gdb")])
def test_gdb_hands_over_thirty_thousand_bytes_of_arguments(tmp_path, debugger):
    """gdb's run command carries what the kernel takes, whole."""
    p = Program(tmp_path, debugger)
    p.folder.own_config("[Programming]\nArguments : %s\n" % " ".join(VERY_LONG))
    with p.session() as s:
        got = p.run_on(s)
        screen = _screen(s)
    assert got == "".join("[%s]" % w for w in VERY_LONG), \
        "%d words\n%s" % (got.count("[") if got else 0, screen)


@pytest.mark.parametrize("debugger", DEBUGGERS)
def test_the_users_command_in_his_arguments_runs_once(tmp_path, debugger):
    """Not before he answers, not after Esc, and once at a start."""
    p = Program(tmp_path, debugger)
    count = tmp_path / "count"
    p.folder.own_config("[Programming]\nArguments : $(echo x >> %s; echo mine)\n" % count)
    p.folder.xwperc("[Programming]\nArguments : theirs\n")
    with p.session() as s:
        s.key(CTRL_G, "r", delay=1.0)
        assert wait_screen(s, "Command from ./xwperc", tmo=START_WAIT), _screen(s)
        s.key(ESC, delay=2.0)
        assert not count.exists(), "his command ran though nothing started"
        s.key(CTRL_G, "r", delay=1.0)
        assert wait_screen(s, "Command from ./xwperc", tmo=START_WAIT), _screen(s)
        s.key(USE_MINE, delay=1.0)
        got = p.words() if _wait(s, lambda: p.words() is not None, 10) else p.run_on(s)
        screen = _screen(s)
    assert got == "[mine]", "%s\n%s" % (got, screen)
    assert count.read_text() == "x\n", "his command ran %d times" % len(count.read_text().split())


@pytest.mark.parametrize("debugger", DEBUGGERS)
def test_the_users_command_runs_once_with_no_folder(tmp_path, debugger):
    """The same start with no question at all."""
    p = Program(tmp_path, debugger)
    count = tmp_path / "count"
    p.folder.own_config("[Programming]\nArguments : $(echo x >> %s; echo mine)\n" % count)
    with p.session() as s:
        got = p.run_on(s)
        screen = _screen(s)
    assert got == "[mine]", "%s\n%s" % (got, screen)
    assert count.read_text() == "x\n", "his command ran %d times" % len(count.read_text().split())


@pytest.mark.parametrize("args", ["", "   "], ids=["none", "blanks"])
@pytest.mark.parametrize("debugger", DEBUGGERS)
def test_empty_arguments_ask_nothing_and_add_no_word(tmp_path, debugger, args):
    p = Program(tmp_path, debugger)
    p.folder.xwperc("[Programming]\nArguments : %s\n" % args)
    with p.session() as s:
        got = p.run_on(s)
        screen = _screen(s)
    assert got == "", "%s\n%s" % (got, screen)
    assert "startcmd answer" not in p.folder.traced(), p.folder.traced()[-1500:]


@needs("a68g")
def test_a68g_takes_no_word_that_begins_with_its_mark(tmp_path):
    """One word "-- x" is the program's, not the "--" the editor writes."""
    p = Program(tmp_path, "a68g")
    p.folder.own_config("[Programming]\nArguments : '-- x' --version\n")
    with p.session() as s:
        got = p.run_on(s)
        screen = _screen(s)
    assert got == "[-- x][--version]", "%s\n%s" % (got, screen)


@needs("gcc", "gdb")
def test_the_users_redirection_reaches_the_program_under_gdb(tmp_path):
    """His text goes on gdb's run command as he wrote it."""
    p = Program(tmp_path, "gdb")
    p.seed = p.seed.replace('  fprintf(f, ".");',
                            '  char b[9] = ""; scanf("%8s", b); fprintf(f, "<%s>.", b);')
    (p.folder.ws / "in.txt").write_text("given\n")
    p.folder.own_config("[Programming]\nArguments : 'one two' *.txt < in.txt\n")
    with p.session() as s:
        got = p.run_on(s)
        screen = _screen(s)
    assert got == "[one two][a.txt][b.txt][in.txt]<given>", "%s\n%s" % (got, screen)


HANDED_WORDS = [d for d in DEBUGGERS if not d.values[0].startswith("gdb")]
# His text, the words that are left, what Messages says of the redirections.
WRITES, READS = "writes to Messages", "reads what you type"
REDIRECTED = "one > new.txt two", ["one", "two"], ('"> new.txt"', WRITES)
REDIRECTIONS = {
    "append": ("one >> old.txt two", ["one", "two"], ('">> old.txt"', WRITES)),
    "errors-unblanked": ("one 2>old.txt two", ["one", "two"], ('"2>old.txt"', WRITES)),
    "errors": ("2> old.txt one 2>&1", ["one"], ('"2> old.txt" "2>&1"', WRITES)),
    "read": ("one <gone.txt two", ["one", "two"], ('"<gone.txt"', READS)),
    "both": ('one < old.txt > "new file.txt" two', ["one", "two"],
             ('"< old.txt" "> "new file.txt""', READS + " and writes to Messages")),
    "command-as-name": ("one > $(echo x >> old.txt).txt two", ["one", "two"],
                        ('"> $(echo x >> old.txt).txt"', WRITES)),
    "comment": ("one > new.txt # two > old.txt", ["one"], ('"> new.txt"', WRITES)),
    "quoted": ("one \">\" 'a<b' \\> $((2>1))", ["one", ">", "a<b", ">", "1"], None),
}
SAID = "skips"
INSIDE_80 = 78                        # the cells of a Messages line at 80 columns
WIDE = 160
TALL = 60                             # Messages shows a start's every line


def _messages_text(s):
    """What Messages shows, blanks aside."""
    return "".join("".join(pane_rows_drawn(s, "Messages")).split())


def _two_starts(tmp_path, debugger, case):
    args, words, said = case
    p = Program(tmp_path, debugger)
    old = p.folder.ws / "old.txt"
    old.write_text("kept\n")
    p.folder.own_config("[Programming]\nArguments : %s\n" % args)
    before = sorted(f.name for f in p.folder.ws.glob("*.txt"))
    want = "".join("[%s]" % w for w in words)
    with p.session(cols=WIDE, rows=TALL) as s:     # Messages' lines are read whole
        for start in (1, 2):
            got = p.run_on(s)
            assert got == want, "start %d: %s\n%s" % (start, got, _screen(s))
            s._drain(2.0)
            p.out.unlink()
            assert sorted(f.name for f in p.folder.ws.glob("*.txt")) == before
            assert old.read_text() == "kept\n"
            _said_once(s, p, said)


def _said_once(s, p, said):
    """This start's Messages name the redirections once, or nothing."""
    text, screen = _messages_text(s), _screen(s)
    if said is None:
        assert SAID.replace(" ", "") not in text, screen
        return
    lines = _said_lines(p, said)
    assert text.count("".join(lines[-1].split())) == 1, "%s\n%s" % (lines, screen)
    assert text.count("".join("".join(lines).split())) == 1, "%s\n%s" % (lines, screen)


def _said_lines(p, said):
    """One line while it fits at 80 columns, else two, the redirections last."""
    redirections, instead = said
    one = "Arguments: %s %s %s; the program %s" % (p.label(), SAID, redirections, instead)
    if len(one) <= INSIDE_80:
        return [one]
    return ["The program %s:" % instead,
            "Arguments: %s %s %s" % (p.label(), SAID, redirections)]


@pytest.mark.parametrize("debugger", HANDED_WORDS)
def test_the_users_redirection_is_not_carried_out_and_is_said(tmp_path, debugger):
    """No file is made or changed, at the first start or the second."""
    _two_starts(tmp_path, debugger, REDIRECTED)


@pytest.mark.parametrize("case", ["append", "both"])
@pytest.mark.parametrize("debugger", HANDED_WORDS)
def test_the_redirections_are_read_whole_at_80_columns(tmp_path, debugger, case):
    """The line that names them is on the screen to its end."""
    args, _, said = REDIRECTIONS[case]
    p = Program(tmp_path, debugger)
    p.folder.own_config("[Programming]\nArguments : %s\n" % args)
    (p.folder.ws / "old.txt").write_text("kept\n")
    with p.session(cols=80) as s:
        p.run_on(s)
        s._drain(2.0)
        line = _said_lines(p, said)[-1]
        assert "".join(line.split()) in _messages_text(s), "%s\n%s" % (line, _screen(s))


@pytest.mark.parametrize("case", list(REDIRECTIONS))
@pytest.mark.parametrize("debugger", [d for d in HANDED_WORDS if d.values[0] in ("pdb", "dlv")])
def test_every_redirection_is_left_out(tmp_path, debugger, case):
    _two_starts(tmp_path, debugger, REDIRECTIONS[case])


@pytest.mark.parametrize("args", ["one; echo x > new.txt", "one | tee new.txt",
                                  "one & touch new.txt", "one 'two > new.txt"],
                         ids=["list", "pipe", "background", "open-quote"])
@pytest.mark.parametrize("debugger", [d for d in HANDED_WORDS if d.values[0] == "pdb"])
def test_more_than_words_starts_nothing_and_makes_nothing(tmp_path, debugger, args):
    """The refusal is said before anything of the line has run."""
    p = Program(tmp_path, debugger)
    p.folder.own_config("[Programming]\nArguments : %s\n" % args)
    with p.session() as s:
        s.key(CTRL_G, "r", delay=1.0)
        assert wait_screen(s, "cannot be read (; | & ( )", tmo=START_WAIT), _screen(s)
        s._drain(1.0)
        screen = _screen(s)
    assert p.words() is None, screen
    assert not (p.folder.ws / "new.txt").exists(), screen


PROJECT = "CMP=\tgcc\nCMPFLAGS=\t-g\nEXENAME=\tdemo\nFILES=\tt.c\nARGUMENTS=\tprj\n"


@needs("gcc", "gdb")
def test_a_projects_program_asks_about_the_folders_arguments(tmp_path):
    """A program built by a project file asks as one of a single file does."""
    p = Program(tmp_path, "gdb")
    (p.folder.ws / "demo.prj").write_text(PROJECT)
    p.folder.xwperc("[Programming]\nArguments : %s\n" % FOLDER_ARGS)
    with p.session() as s:
        s.key("\033p", "p", delay=0.6)
        s.key("\r", delay=0.6)
        s.key("\r", delay=0.8)
        shown = []
        for _ in range(PRESSES):
            s.key(CTRL_G, "r", delay=1.5)
            for _again in range(2):
                if _wait(s, lambda: "Command from" in _screen(s), 4):
                    shown.append(_screen(s))
                    assert p.words() is None, "it ran before the answer"
                    s.key(RUN_IT, delay=1.0)
            if _wait(s, lambda: p.words() is not None, 5):
                break
        screen = _screen(s)
    assert "Arguments = %s" % FOLDER_ARGS in p.folder.traced(), p.folder.traced()[-1500:]
    assert shown and p.words() == FOLDER_WORDS, "%s\n%s" % (p.words(), screen)
