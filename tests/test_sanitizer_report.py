"""What a sanitizer says of the editor reaches the row that ran it.

An editor paints over what is written to its terminal, and gcc's checker of
undefined behaviour writes there and nowhere else.  So a row used to learn
that the editor "exited with code 1" and not why, or, in a build that goes on
after such a fault, nothing at all.  The rows here build a small program with
the flags of the sanitizer build and tests/sanitizer_defaults.c, start it as
the editor on a terminal, and read what the owner says of its end.
"""
import os
import pty

import pytest

import gui_owner
from host_tools import SANITIZER_FLAGS, needs

HERE = os.path.dirname(os.path.abspath(__file__))
BUILD_S = 60
PROGRAM = """
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static void *volatile kept;
int main(int argc, char **argv)
{
 const char *what = argv[1];
 (void)argc;
 printf("painted\\n");
 if (!strcmp(what, "undefined"))
  printf("%d\\n", 1 << (strlen(what) + 32));
 if (!strcmp(what, "address")) {
  char *p;
  kept = malloc(4);
  p = kept;
  printf("%d\\n", p[strlen(what)]);
 }
 if (!strcmp(what, "leak")) {
  kept = malloc(4321);
  kept = NULL;
 }
 return 0;
}
"""
READY_S = 20


@pytest.fixture(scope="module")
def program(tmp_path_factory):
    """The small program, built as the sanitizer build of the editor is."""
    folder = tmp_path_factory.mktemp("sanitized")
    source = folder / "small.c"
    source.write_text(PROGRAM)
    built = folder / "wpe-small"
    gui_owner.run_tool(["gcc", *SANITIZER_FLAGS, "-o", str(built), str(source),
                        os.path.join(HERE, "sanitizer_defaults.c")], BUILD_S, check=True)
    return str(built)


def _end_of(program, folder, what, **more):
    """Run program as the editor on a terminal until it ends, with @more in its
    environment; the owner's word on its end."""
    owner = gui_owner.current()
    env = dict(gui_owner.tool_env(), **more)
    master, slave = pty.openpty()
    try:
        owned = owner.launch([program, what], env, str(folder), str(folder), "wpe", "small " + what, stdio=slave)
        os.close(slave)
        slave = None
        owned.proc.wait(READY_S)
        return owned.end_and_judge()[1]
    finally:
        os.close(master)
        if slave is not None:
            os.close(slave)


@needs("gcc", "fact:sanitizers")
@pytest.mark.parametrize("what,words", [
    ("undefined", ["hift exponent 41 is too large", "small.c:12", "in main"]),
    pytest.param("address", ["heap-buffer-overflow", "small.c:17"], marks=needs("fact:sanitizer-lines")),
    pytest.param("leak", ["4321 byte(s) leaked"], marks=needs("fact:sanitizer-leaks")),
])
def test_the_row_reads_what_the_sanitizer_reported(program, tmp_path, what, words):
    error = _end_of(program, tmp_path, what)
    assert isinstance(error, gui_owner.SanitizerReport), "the owner said %r" % (error,)
    for word in words:
        assert word in str(error), "%r is not in what the row reads:\n%s" % (word, error)


@needs("gcc", "fact:sanitizers")
def test_a_run_with_no_fault_is_no_error(program, tmp_path):
    assert _end_of(program, tmp_path, "nothing") is None


@needs("gcc", "fact:sanitizers")
def test_a_row_that_names_its_own_report_file_keeps_it(program, tmp_path):
    """Undefined behaviour is written beside the address reports of the file the row named."""
    mine = tmp_path / "mine"
    error = _end_of(program, tmp_path, "undefined", ASAN_OPTIONS="detect_leaks=0:log_path=%s" % mine)
    assert "hift exponent" in str(error), error
    assert [p for p in os.listdir(tmp_path) if p.startswith("mine.")], os.listdir(tmp_path)


@needs("gcc", "fact:sanitizers", "fact:ld-preload")
def test_a_library_in_front_of_the_editor_does_not_keep_it_from_starting(program, tmp_path):
    """A row that interposes a library: the program runs, and a fault in it is still reported."""
    source, library = tmp_path / "front.c", tmp_path / "front.so"
    source.write_text("int in_front;\n")
    gui_owner.run_tool(["gcc", "-shared", "-fPIC", "-o", str(library), str(source)], BUILD_S, check=True)
    assert _end_of(program, tmp_path, "nothing", LD_PRELOAD=str(library)) is None
    assert "heap-buffer-overflow" in str(_end_of(program, tmp_path, "address", LD_PRELOAD=str(library)))


@needs("gcc", "fact:sanitizers")
def test_a_row_in_a_folder_too_deep_for_the_sanitizer_still_gets_the_report(program, tmp_path):
    """The sanitizer ends a program at once when the path of its reports is too long."""
    deep = "/".join(["d" * 200] * 20)
    env = gui_owner.sanitizer_report_env({}, "wpe", program, "/%s/wpe.log" % deep, lambda: str(tmp_path))
    place = gui_owner.sanitizer_report_path(env)
    assert os.path.dirname(place) == str(tmp_path), place
    assert "heap-buffer-overflow" in str(_end_of(program, tmp_path, "address", **env))


def test_a_build_with_no_sanitizer_keeps_its_environment(tmp_path):
    env = {"HOME": "/x"}
    assert gui_owner.sanitizer_report_env(env, "wpe", "/bin/true", str(tmp_path / "wpe.log"), None) is env
