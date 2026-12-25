"""AI assistant -- how long a checkpoint's folder below the state folder lives.

The checkpoint keeps copies of the user's files in <state>/xwpe/checkpoints/<time>-<pid>.  The editor deletes
only what the user has answered.  A review that was answered leaves no folder after the editor ends; one that
was not (or whose revert failed) leaves it, and no clock ever removes it: the next start counts such folders
in the assistant's pane and /runs lets the user keep or drop each.  The folder of an editor that is gone with
nothing unreviewed is removed at a start; the folder of an editor that still runs is never touched.  An owner
is gone only when this machine can know it: the same machine and another boot is gone for sure; another
machine, or one with no id, is not known, and what is not known is told apart and never dropped.

Every row uses a state folder of its own, made beside the workspace.  The user's own state folder is never
read or listed.
"""
import os

import pytest

import gui_owner
import procinfo
from build_config import requires
from host_tools import needs
from wpe_driver import (WpeSession, ALT, wait_trace, wait_until, wait_screen, wait_box_keys,
                        pane_text_with_history, pane_logical_lines, pane_rows_if_drawn)
from gui_owner import REVERT_ALL_DONE, REVIEW_SETTLED
from test_ai_changeset import (_git_repo, NOT_HIS_FILE, ORIG, REVIEW_KEY_ROW, REVIEW_OPEN_S, _review_missing,
                               _trace_text)

ROW_BUDGET_S = 300     # a row here runs a review or several questions: many git reads on a busy machine

pytestmark = [
    requires("enable-ai"),
    needs("git"),
    pytest.mark.wpe_row_budget(ROW_BUDGET_S),
    # The rows write the record of an editor that is gone in the form this system's readers take:
    # Linux's boot id, process start ticks, pid namespace and /etc/machine-id.  Another system gives
    # these in its own words (a sysctl, a kernel start time), which the C unit test_ai_ckfolder
    # writes through the editor's own readers on every system.
    pytest.mark.skipif(not procinfo.IS_LINUX,
                       reason="the rows write Linux's boot id, start ticks and machine id by hand"),
]

NO_SUCH_PID = 2147483646
RECORD = "owner.rec"
INDEX = "index"
DAY_S = 86400
VERSION = 3
KEEP_ALL_DONE = "changeset keep all"
# The review's git reads can take long on a machine that is busy: the wait is a ceiling, not a delay.
REVIEW_UP_S = 3 * REVIEW_OPEN_S
# The pane's line of a start comes after the task's checkpoint, and a box after a pane: ceilings, not delays.
WORDS_UP_S = 90
MACHINE_ID_FILE = "/etc/machine-id"
BORDER = " x│"


def _machine():
    """This machine's id as the editor reads it; the rows need one, as the editor writes no record without."""
    try:
        with open(MACHINE_ID_FILE) as f:
            word = f.read().strip()
    except OSError:
        word = ""
    assert word, "this machine gives no id, so these rows have no machine to stand for"
    return word


def _state(tmp_path):
    """The state folder of the row: beside the workspace, never the user's."""
    return tmp_path.parent / (tmp_path.name + ".state")


def _checkpoints(tmp_path):
    return _state(tmp_path) / "xwpe" / "checkpoints"


def _env(tmp_path, reply):
    trace = tmp_path.parent / (tmp_path.name + ".trace")
    return {
        "XWPE_AI_ENABLE": "1",
        "XWPE_AI_BACKEND": "mock",
        "XWPE_AI_MOCK_REPLY": reply,
        "XWPE_AI_POLICY": "auto",
        "XWPE_AI_TRACE": str(trace),
        "XDG_STATE_HOME": str(_state(tmp_path)),
    }


def _trace(tmp_path):
    return tmp_path.parent / (tmp_path.name + ".trace")


def _rewrite_reply(tmp_path):
    return "TOOL write_file %s\nint main(void){return 99;}\n@@END@@TURN@@DONE rewrote it" % (tmp_path / "t.c")


def _boot_word():
    with open("/proc/sys/kernel/random/boot_id") as f:
        return f.read().strip()


def _start_ticks(pid):
    with open("/proc/%d/stat" % pid) as f:
        return int(f.read().rsplit(")", 1)[1].split()[19])


def _pidns():
    return os.readlink("/proc/self/ns/pid")


def _record(name, owner_line, state, machine=None, pidns=None, named=None, version=VERSION):
    return ("XWPE-JOURNAL ckdir %d\n%s\nmachine %s\npidns %s\nfolder %s\nstate %s\n"
            % (version, owner_line, machine or _machine(), pidns or _pidns(), named or name, state))


def _folder(tmp_path, name, record, files=None):
    """A checkpoint folder as an editor leaves it: a copy, a read-only subfolder, its record and its index."""
    d = _checkpoints(tmp_path) / name
    d.mkdir(parents=True, mode=0o700)
    (d / "0").write_text("copy\n")
    sub = d / "ro"
    sub.mkdir()
    (sub / "1").write_text("copy\n")
    sub.chmod(0o555)
    rec = d / RECORD
    rec.write_text(record)
    rec.chmod(0o600)
    if files:
        (d / INDEX).write_text("".join(f + "\n" for f in files))
        (d / INDEX).chmod(0o600)
    return d


def _dead(tmp_path, name, state, boot=None, files=None, **bend):
    owner = "owner %d 1 %s" % (NO_SUCH_PID, boot or _boot_word())
    return _folder(tmp_path, name, _record(name, owner, state, **bend), files)


def _open_up(tmp_path):
    """Give the read-only subfolders their bits back, so the scratch folder can go."""
    for p in _checkpoints(tmp_path).glob("*/ro"):
        p.chmod(0o755)


NO_MACHINE_ID = {"XWPE_TEST_FAULT": "procid-machine-unknown:1"}


def _session(tmp_path, reply="DONE nothing", more=None):
    env = _env(tmp_path, reply)
    env.update(more or {})
    return WpeSession(str(tmp_path), ORIG, env_extra=env)


def _box_words(s):
    """The words of the message box on the screen, whatever the width wrapped them over: the columns inside
    its border, row by row, joined by one space.  "" when no box is up."""
    rows = s.display(drain=0)
    for top, row in enumerate(rows):
        at = row.find(" Message ")
        if at < 0:
            continue
        left = row.rfind("l", 0, at)
        right = row.find("qk", at)
        if left < 0 or right < 0:
            continue
        right += 1
        inner = []
        for below in rows[top + 1:]:
            if len(below) <= right or below[left] == "m":
                break
            inner.append(below[left + 1:right].strip(BORDER))
        return " ".join(" ".join(inner).split())
    return ""


def _pane_words(s):
    """The assistant pane's words in reading order, whatever the width wrapped them over."""
    rows = pane_rows_if_drawn(s.display(drain=0), "AI")
    if rows is None:                # no pane, or a box over its frame: its words are not readable now
        return ""
    return " ".join(pane_logical_lines(rows))


def _wait_box(s, needle, tmo=WORDS_UP_S):
    assert wait_until(s, lambda: needle in _box_words(s), tmo, what=needle), _box_words(s)[-1500:]


def _wait_pane(s, needle, tmo=WORDS_UP_S):
    assert wait_until(s, lambda: needle in _pane_words(s), tmo, what=needle), _pane_words(s)[-1500:]


def _run_and_answer(tmp_path, key, done, more=None):
    """Run the assistant, answer the review with @key (None: leave it open), wait for the editor's own line
    @done that the answer was carried out, and end the editor."""
    _git_repo(tmp_path)
    with _session(tmp_path, _rewrite_reply(tmp_path), more) as s:
        s.key(ALT.AI)
        s.key("g")
        s.key("rewrite it")
        s.key("\r", delay=2.0)
        assert wait_screen(s, REVIEW_KEY_ROW, REVIEW_UP_S), _review_missing(s)
        if key:
            s.key(key, delay=0.5)
            assert wait_trace(s, _trace(tmp_path), done, 60), _trace_text(_trace(tmp_path))
    return _checkpoints(tmp_path)


def _entries(folder):
    return sorted(p.name for p in folder.iterdir()) if folder.exists() else []


def _open_pane(s, said):
    """Open the assistant's pane with a first task, wait until the pane has said @said (the line of the
    start about the folders) and go to the pane (a task's end leaves the user in his file), so what is typed
    next goes to the pane's input."""
    s.key(ALT.AI)
    s.key("g")
    s.key("hello", delay=0.3)
    s.key("\r", delay=0.5)
    _wait_pane(s, said)
    s._drain(1.0)
    s.key(ALT.AI, delay=0.3)
    s.key("a", delay=0.8)


def test_a_review_that_was_answered_leaves_no_folder_after_the_end(tmp_path):
    """Keep all, then the end of the editor: nothing is left below checkpoints/.

    Red before: the <time>-<pid> folder stayed after every end."""
    folder = _run_and_answer(tmp_path, "a", KEEP_ALL_DONE)
    assert _entries(folder) == [], _entries(folder)


def test_a_revert_that_was_answered_leaves_no_folder_after_the_end(tmp_path):
    folder = _run_and_answer(tmp_path, "r", REVERT_ALL_DONE)
    assert _entries(folder) == [], _entries(folder)


def test_a_review_nobody_answered_keeps_its_folder_and_marks_it_unreviewed(tmp_path):
    folder = _run_and_answer(tmp_path, None, "")
    names = _entries(folder)
    assert len(names) == 1, names
    record = (folder / names[0] / RECORD).read_text()
    assert record.splitlines()[0] == "XWPE-JOURNAL ckdir %d" % VERSION, record
    assert "\nfolder %s\n" % names[0] in record and record.endswith("state unreviewed\n"), record
    assert "\nmachine %s\n" % _machine() in record, record


def test_the_folder_lists_the_files_it_holds_copies_of(tmp_path):
    """The folder's index names the user's file the copy is of, so a question can say what a drop removes.
    A workspace that git does not keep takes snapshot copies, which are the files the index lists."""
    (tmp_path / "t.c").write_text(ORIG)
    trace = _trace(tmp_path)
    with _session(tmp_path, _rewrite_reply(tmp_path)) as s:
        s.key(ALT.AI)
        s.key("g")
        s.key("rewrite it")
        s.key("\r", delay=2.0)
        wait_box_keys(s, trace, REVIEW_SETTLED)
    names = _entries(_checkpoints(tmp_path))
    assert len(names) == 1, names
    text = (_checkpoints(tmp_path) / names[0] / INDEX).read_text()
    assert str(tmp_path / "t.c") in text.splitlines(), text


def test_a_revert_that_failed_is_not_an_answer_and_the_folder_stays_unreviewed(tmp_path):
    """The file is another user's and read-only once the review waits: r cannot restore it, the change
    stays, and the folder still says unreviewed after the editor ends.

    Red before: a failed revert settled the folder, and it went."""
    (tmp_path / "t.c").write_text(ORIG)
    trace = _trace(tmp_path)
    with _session(tmp_path, _rewrite_reply(tmp_path), NOT_HIS_FILE) as s:
        s.key(ALT.AI)
        s.key("g")
        s.key("rewrite it")
        s.key("\r", delay=2.0)
        wait_box_keys(s, trace, REVIEW_SETTLED)
        (tmp_path / "t.c").chmod(0o444)
        s.key("r", delay=1.0)
        assert wait_trace(s, trace, REVERT_ALL_DONE, 30), _trace_text(trace)
    names = _entries(_checkpoints(tmp_path))
    assert len(names) == 1, names
    assert (_checkpoints(tmp_path) / names[0] / RECORD).read_text().endswith("state unreviewed\n")
    assert "return 99" in (tmp_path / "t.c").read_text()


def test_a_start_removes_what_an_editor_that_is_gone_left_with_nothing_unreviewed(tmp_path):
    """A settled folder of a dead editor goes at a start, a read-only subfolder in it too; an unreviewed one
    stays, so does a folder with no record, and a link is not followed.

    Red before: nothing removed any of them."""
    _git_repo(tmp_path)
    _dead(tmp_path, "100-1", "settled")
    _dead(tmp_path, "200-2", "unreviewed")
    bare = _checkpoints(tmp_path) / "300-3"
    bare.mkdir()
    (bare / "0").write_text("copy\n")
    target = tmp_path / "linked-target"
    target.mkdir()
    (target / "keep").write_text("x\n")
    (_checkpoints(tmp_path) / "400-4").symlink_to(target)
    with _session(tmp_path) as s:
        s.key(ALT.AI)
        s._drain(1.0)
    left = _entries(_checkpoints(tmp_path))
    assert "100-1" not in left, left
    assert {"200-2", "300-3", "400-4"} <= set(left), left
    assert (target / "keep").exists()
    _open_up(tmp_path)


def test_another_boot_of_this_machine_is_gone_whatever_the_namespace_number_says(tmp_path):
    """The pid namespace's number differs from one boot to the next, so a record of an earlier boot is
    judged by the boot: a settled one goes, an unreviewed one stays."""
    _git_repo(tmp_path)
    _dead(tmp_path, "100-1", "settled", boot="00000000-0000-0000-0000-000000000001", pidns="pid:[1]")
    _dead(tmp_path, "200-2", "unreviewed", boot="00000000-0000-0000-0000-000000000001", pidns="pid:[1]")
    with _session(tmp_path) as s:
        s.key(ALT.AI)
        s._drain(1.0)
    assert _entries(_checkpoints(tmp_path)) == ["200-2"]
    _open_up(tmp_path)


def test_no_clock_removes_an_unreviewed_folder(tmp_path):
    """An unreviewed folder 400 days old is still there after a start: only the user's answer removes it."""
    _git_repo(tmp_path)
    old = _dead(tmp_path, "100-1", "unreviewed")
    then = (old / RECORD).stat().st_mtime - 400 * DAY_S
    os.utime(old / RECORD, (then, then))
    with _session(tmp_path) as s:
        s.key(ALT.AI)
        s._drain(1.0)
    assert "100-1" in _entries(_checkpoints(tmp_path))
    _open_up(tmp_path)


def test_what_this_machine_cannot_tell_is_gone_stays(tmp_path):
    """A settled record of another machine (the same host name would not tell), of this boot in another pid
    namespace, of another version, of another folder, or in a folder copied by hand under a name the editor
    does not give: none of them is removed."""
    _git_repo(tmp_path)
    _dead(tmp_path, "100-1", "settled", machine="0123456789abcdef0123456789abcdef")
    _dead(tmp_path, "200-2", "settled", pidns="pid:[4026539999]")
    _dead(tmp_path, "300-3", "settled", version=1)
    _dead(tmp_path, "400-4", "settled", named="999-9")
    _dead(tmp_path, "copy-of-500-5", "settled")
    with _session(tmp_path) as s:
        s.key(ALT.AI)
        s._drain(1.0)
    assert set(_entries(_checkpoints(tmp_path))) == {"100-1", "200-2", "300-3", "400-4", "copy-of-500-5"}
    _open_up(tmp_path)


LIVE_SECONDS = "600"


def _live_process(folder):
    """A process that runs until it is ended, standing for an editor that is still alive: the owner
    starts it, so the row's end finds it ended."""
    owner = gui_owner.current()
    return owner.launch(["sleep", LIVE_SECONDS], gui_owner.tool_env(), str(folder), str(folder),
                        "stand-in", "live editor").proc


def test_the_folder_of_an_editor_that_still_runs_is_never_touched(tmp_path):
    """The owner is a live process told apart by pid, start time and boot: its settled folder stays."""
    _git_repo(tmp_path)
    live = _live_process(tmp_path)
    try:
        owner = "owner %d %d %s" % (live.pid, _start_ticks(live.pid), _boot_word())
        name = "100-%d" % live.pid
        _folder(tmp_path, name, _record(name, owner, "settled"))
        with _session(tmp_path) as s:
            s.key(ALT.AI)
            s._drain(1.0)
        assert name in _entries(_checkpoints(tmp_path))
    finally:
        live.terminate()
        live.wait()
        _open_up(tmp_path)


def test_the_pane_counts_the_unreviewed_runs_once_and_names_the_command(tmp_path):
    """Two unreviewed folders: the pane says how many, how old the oldest is, what they take and /runs, once."""
    _git_repo(tmp_path)
    old = _dead(tmp_path, "200-2", "unreviewed")
    _dead(tmp_path, "300-3", "unreviewed")
    then = (old / RECORD).stat().st_mtime - 3 * DAY_S
    os.utime(old / RECORD, (then, then))
    with _session(tmp_path) as s:
        _open_pane(s, "nothing is removed by itself")
        s.key("again", delay=0.3)
        s.key("\r", delay=1.5)
        s._drain(1.0)
        text = " ".join(pane_text_with_history(
            s, ["2 earlier runs", "oldest is 3 days old", "/runs", "nothing is removed by itself"]))
    assert text.count("2 earlier runs") == 1, text
    assert "oldest is 3 days old" in text and "/runs" in text, text
    assert "nothing is removed by itself" in text, text
    _open_up(tmp_path)


def test_the_pane_counts_what_it_cannot_judge_apart_with_the_folders_place(tmp_path):
    """A folder of another machine is counted apart from the unanswered runs, with its place, and /runs
    lists it and offers no drop for it."""
    _git_repo(tmp_path)
    _dead(tmp_path, "100-1", "settled", machine="0123456789abcdef0123456789abcdef")
    with _session(tmp_path) as s:
        _open_pane(s, "the editor never drops them")
        text = " ".join(pane_text_with_history(
            s, ["1 folder from another machine or without a record", "100-1"]))
        assert "1 folder from another machine or without a record" in text, text
        assert "100-1" in text, text
        s.key("/runs", delay=0.3)
        s.key("\r", delay=1.5)
        text = " ".join(pane_text_with_history(s, ["not judged, left as it is", "100-1"]))
        assert "not judged, left as it is" in text and "100-1" in text, text
    assert _entries(_checkpoints(tmp_path)) == ["100-1"]
    _open_up(tmp_path)


def test_runs_keeps_the_folder_the_user_keeps_and_drops_the_one_the_user_drops(tmp_path):
    """/runs asks about the oldest folder first and names the first of the files a drop removes: Y keeps it,
    N drops its copies; nothing else goes.  The words are read whatever width wrapped them."""
    _git_repo(tmp_path)
    files = ["/w/a.c", "/w/b.c", "/w/c.c", "/w/d.c", "/w/e.c"]
    old = _dead(tmp_path, "200-2", "unreviewed", files=files)
    _dead(tmp_path, "300-3", "unreviewed")
    then = (old / RECORD).stat().st_mtime - 3 * DAY_S
    os.utime(old / RECORD, (then, then))
    with _session(tmp_path) as s:
        _open_pane(s, "nothing is removed by itself")
        s.key("/runs", delay=0.3)
        s.key("\r", delay=1.0)
        _wait_box(s, "N removes the copies of: /w/a.c, /w/b.c, /w/c.c and 2 more")
        s.key("y", delay=1.0)
        _wait_box(s, "no list of its files")
        s.key("n", delay=1.5)
        _wait_pane(s, "1 kept, 1 dropped")
    assert _entries(_checkpoints(tmp_path)) == ["200-2"]
    _open_up(tmp_path)


def test_runs_goes_on_past_the_eight_it_asks_about_and_remembers_what_was_kept(tmp_path):
    """Ten unanswered folders: /runs asks about eight, the user keeps them, and /runs again shows the
    other two."""
    _git_repo(tmp_path)
    for i in range(10):
        folder = _dead(tmp_path, "%d-%d" % (200 + i, i), "unreviewed")
        then = folder.joinpath(RECORD).stat().st_mtime - (20 - i) * DAY_S
        os.utime(folder / RECORD, (then, then))
    with _session(tmp_path) as s:
        _open_pane(s, "nothing is removed by itself")
        s.key("/runs", delay=0.3)
        s.key("\r", delay=1.0)
        for _ in range(8):
            _wait_box(s, "Y keeps it, N drops it")
            s.key("y", delay=0.8)
        _wait_pane(s, "8 kept, 0 dropped. More wait: type /runs again")
        s.key("/runs", delay=0.3)
        s.key("\r", delay=1.0)
        _wait_box(s, "208-8")
        s.key("n", delay=1.0)
        _wait_box(s, "209-9")
        s.key("n", delay=1.0)
        _wait_pane(s, "0 kept, 2 dropped")
    assert len(_entries(_checkpoints(tmp_path))) == 8
    _open_up(tmp_path)


def test_a_question_with_names_longer_than_any_buffer_is_always_asked(tmp_path):
    """Three files with names of 300 bytes: the question is still asked, with the names shortened by their
    middle, and a drop is carried out.

    Red before: a question that did not fit 440 bytes was skipped and said "0 kept, 0 dropped"."""
    _git_repo(tmp_path)
    long_names = ["/w/" + ("d%d" % i) * 100 + "/file%d.c" % i for i in range(3)]
    _dead(tmp_path, "200-2", "unreviewed", files=long_names + ["/w/x.c", "/w/y.c"])
    with _session(tmp_path) as s:
        _open_pane(s, "nothing is removed by itself")
        s.key("/runs", delay=0.3)
        s.key("\r", delay=1.0)
        _wait_box(s, "N removes the copies of:")
        assert "and 2 more" in _box_words(s), _box_words(s)
        assert long_names[0] not in _box_words(s), "the name was not shortened"
        s.key("n", delay=1.5)
        _wait_pane(s, "0 kept, 1 dropped")
    assert _entries(_checkpoints(tmp_path)) == []


def test_after_sixty_four_kept_folders_the_next_ones_still_come(tmp_path):
    """66 unanswered folders, the first 64 kept eight at a time: the next /runs asks about the other two."""
    _git_repo(tmp_path)
    total = 66
    for i in range(total):
        folder = _dead(tmp_path, "%d-%d" % (1000 + i, i), "unreviewed")
        then = (folder / RECORD).stat().st_mtime - (500 - i) * DAY_S
        os.utime(folder / RECORD, (then, then))
    with _session(tmp_path) as s:
        _open_pane(s, "nothing is removed by itself")
        for _ in range(8):
            s.key("/runs", delay=0.3)
            s.key("\r", delay=0.8)
            for _ in range(8):
                _wait_box(s, "Y keeps it, N drops it")
                s.key("y", delay=0.5)
            _wait_pane(s, "8 kept, 0 dropped")
        s.key("/runs", delay=0.3)
        s.key("\r", delay=0.8)
        _wait_box(s, "1064-64")
        s.key("n", delay=0.8)
        _wait_box(s, "1065-65")
        s.key("n", delay=0.8)
        _wait_pane(s, "0 kept, 2 dropped")
    assert len(_entries(_checkpoints(tmp_path))) == 64
    _open_up(tmp_path)


def test_a_machine_with_no_id_removes_what_the_user_answered_and_asks_about_the_rest(tmp_path):
    """No machine id: the editor's own answered folder is still removed at the end, a folder of an earlier
    editor is told as one this machine cannot judge (never "another machine"), offered in /runs with a plain
    question and the default to keep, and removed only when the user says N.

    Red before: without an id the editor wrote no record, so its own folder stayed."""
    folder = _run_and_answer(tmp_path, "a", KEEP_ALL_DONE, NO_MACHINE_ID)
    assert _entries(folder) == [], _entries(folder)
    _dead(tmp_path, "100-1", "settled", machine="0123456789abcdef0123456789abcdef")
    with _session(tmp_path, more=NO_MACHINE_ID) as s:
        _open_pane(s, "nothing is removed unless you say so")
        text = " ".join(pane_text_with_history(s, ["from earlier runs that this machine cannot judge"]))
        assert "from earlier runs that this machine cannot judge" in text, text
        assert "another machine" not in text, text
        s.key("/runs", delay=0.3)
        s.key("\r", delay=1.0)
        _wait_box(s, "Cannot tell if its editor still runs: Y keeps it (the default)")
        s.key("y", delay=1.0)
        _wait_pane(s, "1 kept, 0 dropped")
        assert _entries(folder) == ["100-1"]
        s.key("/runs", delay=0.3)
        s.key("\r", delay=1.0)
        _wait_pane(s, "no earlier run waits for your answer")
    _open_up(tmp_path)


def test_a_folder_in_use_is_never_offered_even_without_an_id(tmp_path):
    """No machine id, a live editor's folder and a dead one's: /runs asks only about the dead one's.

    Red before: without an id every whole record was offered, a running editor's too."""
    _git_repo(tmp_path)
    live = _live_process(tmp_path)
    try:
        owner = "owner %d %d %s" % (live.pid, _start_ticks(live.pid), _boot_word())
        name = "100-%d" % live.pid
        _folder(tmp_path, name, _record(name, owner, "unreviewed", machine="-"))
        _dead(tmp_path, "300-3", "unreviewed", machine="-")
        with _session(tmp_path, more=NO_MACHINE_ID) as s:
            _open_pane(s, "nothing is removed unless you say so")
            s.key("/runs", delay=0.3)
            s.key("\r", delay=1.0)
            _wait_box(s, "Cannot tell if its editor still runs")
            assert "300-3" in _box_words(s) and name not in _box_words(s), _box_words(s)
            s.key("y", delay=1.0)
            _wait_pane(s, "1 kept, 0 dropped")
        assert name in _entries(_checkpoints(tmp_path))
    finally:
        live.terminate()
        live.wait()
        _open_up(tmp_path)


def test_an_id_two_machines_share_is_no_id(tmp_path):
    """The system's id reads as 32 zeros: this machine has no id, so a folder another stand-in machine wrote
    ("-", the word of a machine with none) is told as one this machine cannot judge, never "another machine".

    Red before: zeros were taken for an id, and the folder was said to be from another machine."""
    _git_repo(tmp_path)
    _dead(tmp_path, "100-1", "settled", machine="-")
    with _session(tmp_path, more={"XWPE_TEST_FAULT": "procid-machine-zeros:1"}) as s:
        _open_pane(s, "nothing is removed unless you say so")
        text = " ".join(pane_text_with_history(s, ["from earlier runs that this machine cannot judge"]))
        assert "from earlier runs that this machine cannot judge" in text, text
        assert "another machine" not in text, text
    assert _entries(_checkpoints(tmp_path)) == ["100-1"]
    _open_up(tmp_path)


def test_names_that_differ_only_in_the_middle_and_names_of_thousands_of_bytes_read_whole_enough(tmp_path):
    """Two files whose paths differ only in a folder in the middle read differently in the question, and a
    file 3,000 bytes down still shows its own name.

    Red before: the names were cut at 511 bytes and shortened alike."""
    _git_repo(tmp_path)
    middle = "p" * 90
    files = ["/w/" + middle + "/dirA/" + middle + "/f.c", "/w/" + middle + "/dirB/" + middle + "/f.c",
             "/w/" + "x" * 3000 + "/leaf.c"]
    _dead(tmp_path, "200-2", "unreviewed", files=files)
    with _session(tmp_path) as s:
        _open_pane(s, "nothing is removed by itself")
        s.key("/runs", delay=0.3)
        s.key("\r", delay=1.0)
        _wait_box(s, "N removes the copies of:")
        words = _box_words(s)
        assert "dirA" in words and "dirB" in words, words
        assert "leaf.c" in words, words
        s.key("y", delay=1.0)
    _open_up(tmp_path)
