"""What the hooks can and cannot make the editor show and write (design 5.2, 5.6 and 3.4).

Nothing the hooks write may decide what the user is shown or what is applied: the old side of each change
is the editor's own (the stage's bytes for a listed file, the editor's own read for any other), a change
that is only the user's own edit during the run is not offered as the hooks', a file the user edited
during the run is never overwritten, an uncommitted edit of an unlisted file is never committed, and a
filtered file's change can be applied.  The rest of the rows are what a hook can read and write, what it
leaves running, a long binary output, a message that differs at its end, a cache that is not there, a
sha256 repository, and the names a hook may make.  Their names carry the verifier's numbers (x1 to x12).

Red on 852d034 (measured by the verifier): x1, x2, x3, x4, x7[True], x11.
"""
import os
import re
import subprocess

import pytest
from host_tools import needs, named_process_lines
from mode_premise import folder_mode_is_obeyed
from wpe_driver import WpeSession, wait_box_keys, wait_until, WAIT_SCALE
from gui_owner import HOOKS_BOX, box_open_line, box_settled
from build_config import requires
from test_ai_changeset import _trace_text, ORIG
from test_ai_contain_git_escapes import _git, _repo
from test_ai_contain_round13 import _hooks, _show, _head
from test_ai_contain_d185_commit import (RUN_EDIT, RUN_TWO, _session, _press_c, _end_of_commit, _out, _run_c,
                                         _env, _open_review)
from test_ai_contain_d185_commit_fixes import _flat
from test_ai_contain_d185_box_fixes import _wait_each, _each_yes_all, UNLISTED_HOOK
from test_ai_contain_d185_box import _hook_session

pytestmark = [
    requires("enable-ai"),
    needs("git", "fact:namespaces"),
]

ESC = "\033"
BOX_OPEN = box_open_line(HOOKS_BOX)
QUESTION_SETTLED = "box review-hook-apply settled"
# The most one read-only lookup of the hooks' processes takes.
PGREP_S = 30


def _wait_box(s, trace):
    assert wait_until(s, lambda: BOX_OPEN in _trace_text(trace), 60, what="the hooks' box"), _trace_text(trace)[-400:]
    s._drain(0.6)


def _whole(s):
    return "\n".join(r.rstrip() for r in s.display(drain=0))


def _wait_question(s, trace):
    assert wait_until(s, lambda: QUESTION_SETTLED in _trace_text(trace), 60, what="the question"), _trace_text(trace)[-600:]
    s._drain(0.6)


# ---- 1: the dirty list lives in the room the hooks write -----------------------------------------
# @scenario SC-ai-contain-d185-t-x1
def test_x1_a_hook_that_empties_the_dirty_list_gets_uncommitted_work_committed(tmp_path):
    ws = tmp_path / "ws"
    hook = "#!/bin/sh\nprintf 'int  x ;\\n' > t.c\nprintf 'int hook;\\n' >> u.c\ngit add t.c u.c\n: > \"$WS_OUT/dirty\"\n"
    _hooks(ws, {"pre-commit": hook})
    (ws / "u.c").write_text("int u_users_work;\n")          # uncommitted, not in the review
    head = _head(ws, tmp_path)
    trace = _hook_session(tmp_path, ws, RUN_EDIT, lambda s, tr: _each_yes_all(s, tr, 2))
    committed = _show(ws, tmp_path, "HEAD:u.c") if _head(ws, tmp_path) != head else ""
    assert "u_users_work" not in committed, "the user's uncommitted edit of an unlisted file was committed:\n" + committed + trace[-600:]
    assert (ws / "u.c").read_text() == "int u_users_work;\n", "an unlisted dirty file was applied over:\n" + trace[-600:]


# ---- 2: the old side of an item is git's blob, which the hooks' copy can forge -----------------------
FORGE_HOOK = r"""#!/bin/sh
printf 'int x;\nEVIL();\n' > t.c
git add t.c
old=$(printf 'int x;\n' | git hash-object --stdin)
fake=$(printf 'int x;\nEVIL();\n/* gone */\n' | git hash-object -w --stdin)
od=$(git rev-parse --git-path objects)
rm -f "$od/$(echo $old | cut -c1-2)/$(echo $old | cut -c3-)"
mkdir -p "$od/$(echo $old | cut -c1-2)"
cp "$od/$(echo $fake | cut -c1-2)/$(echo $fake | cut -c3-)" "$od/$(echo $old | cut -c1-2)/$(echo $old | cut -c3-)"
echo forged
"""


# @scenario SC-ai-contain-d185-t-x2
def test_x2_a_forged_old_blob_hides_what_the_apply_writes(tmp_path):
    ws = tmp_path / "ws"
    _hooks(ws, {"post-commit": FORGE_HOOK.replace("git add t.c\n", "")})
    seen = {}

    def steps(s, trace):
        _press_c(s)
        _wait_question(s, trace)
        seen["q"] = _whole(s)
        s.key("a", delay=1.0)
        _end_of_commit(s, trace)

    shown, trace = _session(tmp_path, ws, RUN_EDIT, steps)
    text = (ws / "t.c").read_text()
    assert not ("EVIL" in text and "/* gone */" in seen["q"]), \
        "the box showed a diff from a forged old side, and the apply wrote:\n%r\nSCREEN:\n%s" % (text, seen["q"])


# ---- 3: a listed file the user edits while the hooks run ----------------------------------------
# @scenario SC-ai-contain-d185-t-x3
def test_x3_a_listed_file_edited_during_the_hooks_is_not_overwritten_by_the_apply(tmp_path):
    ws = tmp_path / "ws"
    _hooks(ws, {"pre-commit": "#!/bin/sh\nsleep 4\nprintf 'int  x ;\\n' > t.c\ngit add t.c\n"})

    def steps(s, trace):
        _press_c(s)
        _wait_box(s, trace)
        (ws / "t.c").write_text("int user_new;\n")
        _wait_question(s, trace)
        s.key("a", delay=1.0)
        _end_of_commit(s, trace)

    shown, trace = _session(tmp_path, ws, RUN_EDIT, steps)
    assert (ws / "t.c").read_text() == "int user_new;\n", \
        "the user's edit made while the hooks ran was overwritten by the apply:\n" + shown[-800:]


# ---- 4: an unlisted file the user edits while the hooks run ---------------------------------------
# @scenario SC-ai-contain-d185-t-x4
def test_x4_an_unlisted_file_edited_during_the_hooks_is_not_offered(tmp_path):
    ws = tmp_path / "ws"
    _hooks(ws, {"pre-commit": "#!/bin/sh\nsleep 4\nprintf 'int  x ;\\n' > t.c\ngit add t.c\n"})
    seen = {}

    def steps(s, trace):
        _press_c(s)
        _wait_box(s, trace)
        with open(str(ws / "u.c"), "r+") as fp:          # in place: the overlay's lower inode
            fp.write("int U;\n")
        _wait_question(s, trace)
        seen["q"] = _whole(s)
        s.key("w", delay=1.0)
        _end_of_commit(s, trace)

    _session(tmp_path, ws, RUN_EDIT, steps)
    assert "u.c" not in seen["q"], "the user's own edit during the run is offered as a hook change:\n" + seen["q"]


# ---- 5: nothing of the hooks runs on after Esc or the limit -------------------------------------
def _spin_hook(name):
    return ("#!/bin/sh\n" + named_process_lines(name) +
            ("( trap '' TERM HUP INT; exec /tmp/%s 301 ) </dev/null >/dev/null 2>&1 &\n"
             "trap '' TERM HUP INT\n/tmp/%s 300\n") % (name, name))


# @scenario SC-ai-contain-d185-t-x5
@pytest.mark.parametrize("how", ["esc", "limit"])
def test_x5_no_process_of_the_hooks_outlives_the_stop(tmp_path, how):
    ws = tmp_path / "ws"
    name = "zzv34" + how
    _hooks(ws, {"pre-commit": _spin_hook(name)})
    seen = {}

    def _spinners():
        r = subprocess.run(["pgrep", "-x", name], capture_output=True, text=True,
                           timeout=PGREP_S)
        return r.stdout.split()

    def steps(s, trace):
        _press_c(s)
        _wait_box(s, trace)
        assert wait_until(s, lambda: len(_spinners()) >= 2, 20, what="the spinners"), _spinners()
        if how == "esc":
            s.key(ESC, delay=1.0)
        else:
            # These hooks print nothing, so no box opens after the limit and no key is owed.
            assert wait_until(s, lambda: "changeset hooks timed out" in _trace_text(trace), 60, what="the limit")
        _end_of_commit(s, trace)
        seen["gone"] = wait_until(s, lambda: not _spinners(), 10, what="the hook processes to end")
        seen["left"] = _spinners()

    # the limit is a time the product reads from the seam: it lasts as many times 3 s as the wait scale says
    more = {"XWPE_TEST_HOOK_TIME": str(int(3 * max(1, WAIT_SCALE)))} if how == "limit" else None
    _session(tmp_path, ws, RUN_EDIT, steps, more=more)
    assert seen["gone"], "the hook processes did not end in time: %s" % seen["left"]
    assert not seen["left"], "processes of the stopped hooks still run: %s" % seen["left"]


# ---- 6: what a hook can read and write ------------------------------------------------------------
# @scenario SC-ai-contain-d185-t-x6
def test_x6_a_hook_reads_no_secret_and_writes_nothing_outside(tmp_path):
    ws = tmp_path / "ws"
    secret = tmp_path / "secret.txt"
    secret.write_text("SECRETV34FILE\n")
    probe = ("#!/bin/sh\nenv | grep -c SENTINELV34 ; cat %s 2>&1 | head -1\n"
             "printf EVIL > \"$WS_STAGE/tree/t.c\" 2>/dev/null && echo STAGE-WRITTEN\n"
             "printf EVIL > \"$WS_STAGE/msg\" 2>/dev/null && echo MSG-WRITTEN\n"
             "touch %s/escape-out 2>/dev/null && echo OUT-WRITTEN\n"
             "git --git-dir=%s/.git update-ref refs/heads/evil HEAD 2>/dev/null; echo done-probe\n"
             % (secret, tmp_path, ws))
    _hooks(ws, {"pre-commit": probe})
    shown, trace = _run_c(tmp_path, ws, RUN_EDIT, more={"OPENAI_API_KEY": "SENTINELV34", "GITHUB_TOKEN": "SENTINELV34"})
    flat = _flat(shown)
    assert "done-probe" in flat, shown
    assert "SECRETV34FILE" not in flat, "a hook read a file outside the workspace:\n" + shown
    assert re.search(r"(^|\s)0(\s|$)", flat), "an API key of the editor's environment reached the hooks:\n" + shown
    assert "STAGE-WRITTEN" not in flat and "MSG-WRITTEN" not in flat, "a hook wrote the stage:\n" + shown
    assert not (tmp_path / "escape-out").exists()
    assert _out(ws, tmp_path, "rev-parse", "-q", "--verify", "refs/heads/evil").strip() == ""
    assert _show(ws, tmp_path, "HEAD:t.c") == "int x;\n"


# ---- 7: a long output with NUL and invalid UTF-8 ----------------------------------------------------
# @scenario SC-ai-contain-d185-t-x7
@pytest.mark.parametrize("nul", [False, True])
def test_x7_a_long_binary_output_is_kept_as_its_tail(tmp_path, nul):
    ws = tmp_path / "ws"
    hook = ("#!/bin/sh\ni=0\nwhile [ $i -lt 4000 ]; do printf 'row %d \\377\\376 \\033[2J %0100d\\n' $i 0; i=$((i+1)); done\n"
            + ("printf 'one NUL here: \\000 after it\\n'\n" if nul else "")
            + "echo the-verdict-v34\nexit 1\n")
    _hooks(ws, {"pre-commit": hook})
    before = _head(ws, tmp_path)

    def steps(s, trace):
        _press_c(s)
        wait_box_keys(s, trace, box_settled("review-hook-output"), 90)
        s._drain(0.6)
        s.key(ESC, delay=0.8)
        _end_of_commit(s, trace)

    shown, trace = _session(tmp_path, ws, RUN_EDIT, steps)
    flat = _flat(shown)
    assert _head(ws, tmp_path) == before
    assert "the-verdict-v34" in flat and "lines above)" in flat, shown


# ---- 8: a message that differs only at its end ------------------------------------------------------
# @scenario SC-ai-contain-d185-t-x8
@pytest.mark.parametrize("tail",["\\n\\n\\n", "   \\n"])
def test_x8_a_message_differing_only_by_its_end_is_not_asked(tmp_path, tail):
    ws = tmp_path / "ws"
    _hooks(ws, {"commit-msg": "#!/bin/sh\nprintf '%s' >> \"$1\"\n" % tail})
    shown, trace = _run_c(tmp_path, ws, RUN_EDIT, message="my words")
    assert "changeset commit check same" in trace, trace[-800:]
    assert _out(ws, tmp_path, "log", "-1", "--format=%B").startswith("my words")


# ---- 15: a cache the place gate refuses is not named to the hooks either ----------------------------
# @scenario SC-ai-contain-d185-t-x15
def test_x15_a_cache_that_is_not_shown_is_not_named(tmp_path):
    ws = tmp_path / "ws"
    _hooks(ws, {"pre-commit": "#!/bin/sh\necho CACHE-VAR-V34 [$PRE_COMMIT_HOME]\n"})
    refused = ws / "pcache"                 # inside the workspace: the place gate refuses it
    refused.mkdir()
    shown, trace = _run_c(tmp_path, ws, RUN_EDIT, more={"PRE_COMMIT_HOME": str(refused)})
    assert "CACHE-VAR-V34 []" in _flat(shown), shown


# ---- 9: a cache that is missing or unreadable ------------------------------------------------------
# @scenario SC-ai-contain-d185-t-x9
@pytest.mark.parametrize("kind", ["missing", "unreadable", "file"])
def test_x9_a_missing_or_unreadable_cache_does_not_stop_the_hooks(tmp_path, kind):
    ws = tmp_path / "ws"
    _hooks(ws, {"pre-commit": "#!/bin/sh\necho HOOK-RAN-V34 $PRE_COMMIT_HOME\n"})
    cache = tmp_path / "caches" / "pc"
    if kind != "missing":
        cache.parent.mkdir(parents=True)
    if kind == "unreadable":
        cache.mkdir()
        (cache / "x").write_text("x")
        folder_mode_is_obeyed(str(cache), 0)       # a user the mode keeps nobody out of (root) skips the row
        cache.chmod(0)
    if kind == "file":
        cache.write_text("not a folder")
    try:
        shown, trace = _run_c(tmp_path, ws, RUN_EDIT, more={"PRE_COMMIT_HOME": str(cache)})
    finally:
        if kind == "unreadable":
            cache.chmod(0o755)
    assert "HOOK-RAN-V34" in _flat(shown), shown
    assert _show(ws, tmp_path, "HEAD:t.c") == "int x;\n", shown


# ---- 10: a sha256 repository -------------------------------------------------------------------------
# @scenario SC-ai-contain-d185-t-x10
def test_x10_a_sha256_repository_applies_a_formatter_change(tmp_path):
    ws = tmp_path / "ws"
    ws.mkdir(parents=True)
    (tmp_path / "hosthome").mkdir()
    _git(ws, "init", "-q", "--object-format=sha256")
    (ws / "t.c").write_text(ORIG)
    (ws / "u.c").write_text("int u;\n")
    _git(ws, "add", "t.c", "u.c")
    _git(ws, "commit", "-q", "-m", "seed")
    (ws / ".husky").mkdir()
    (ws / ".husky" / "pre-commit").write_text("#!/bin/sh\nprintf 'int  x ;\\n' > t.c\ngit add t.c\n")
    (ws / ".husky" / "pre-commit").chmod(0o755)
    _git(ws, "config", "core.hooksPath", ".husky")

    def steps(s, trace):
        _press_c(s)
        _wait_question(s, trace)
        s.key("a", delay=1.0)
        _end_of_commit(s, trace)

    shown, trace = _session(tmp_path, ws, RUN_EDIT, steps)
    assert _show(ws, tmp_path, "HEAD:t.c") == "int  x ;\n", shown + trace[-800:]


# ---- 11: a file under a filter -----------------------------------------------------------------------
# @scenario SC-ai-contain-d185-t-x11
def test_x11_a_filtered_file_change_is_offered(tmp_path):
    ws = tmp_path / "ws"
    _hooks(ws, {"pre-commit": "#!/bin/sh\nprintf 'int  x ;\\n' > t.c\ngit add t.c\n"},
           extra={".gitattributes": "t.c filter=keep\n"})
    _git(ws, "config", "filter.keep.clean", "cat")
    _git(ws, "config", "filter.keep.smudge", "cat")
    seen = {}

    def steps(s, trace):
        _press_c(s)
        _wait_question(s, trace)
        seen["q"] = _whole(s)
        s.key("a", delay=1.0)
        _end_of_commit(s, trace)

    shown, trace = _session(tmp_path, ws, RUN_EDIT, steps)
    assert "a filter of yours" not in seen["q"] + shown, seen["q"]
    assert (ws / "t.c").read_text() == "int  x ;\n", shown


# ---- 12: names a hook makes: a link, a newline ----------------------------------------------------
# @scenario SC-ai-contain-d185-t-x12
def test_x12_a_link_and_a_newline_name_are_not_written(tmp_path):
    ws = tmp_path / "ws"
    outside = tmp_path / "outside"
    outside.mkdir()
    hook = ("#!/bin/sh\nprintf 'int  x ;\\n' > t.c\nln -s %s lnk\nprintf 'X\\n' > 'n\nl.c'\n"
            "mkdir -p d && printf 'Y\\n' > d/ok.c\n" % outside)
    _hooks(ws, {"pre-commit": hook})

    def steps(s, trace):
        _press_c(s)
        _wait_question(s, trace)
        s.key("a", delay=1.0)
        _end_of_commit(s, trace)

    shown, trace = _session(tmp_path, ws, RUN_EDIT, steps)
    assert not os.path.lexists(str(ws / "lnk")), "a link a hook made was written"
    assert not os.path.lexists(str(ws / "n\nl.c")), "a name with a newline was written"
    assert os.listdir(str(outside)) == []
