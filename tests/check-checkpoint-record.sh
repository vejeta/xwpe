#!/bin/sh
# check-checkpoint-record.sh -- what the assistant's checkpoint knows about each
# path has one owner (we_ai_ckrec.c).
#
# A name that is missing from a list has four causes: it was not there, the
# walk was refused, the walk was cut, or the object is there under another
# name.  The record keeps every cause; the checkpoint's code (we_ai_ws.c) asks
# it, and nothing else says a path is new, removed or moved.  This script keeps
# the code from going around the owner.
#
#   check-checkpoint-record.sh [--srcdir DIR] [--allow FILE] [--nm NM] [--selftest] [OBJECT...]
#
# Clauses (the source half reads we_ai*.c and we_ai*.h at the top of DIR):
#
#  a  Removing or renaming.  In we_ai_ws.c, we_ai_ckrec.c and the we_ai headers:
#     unlink, unlinkat, remove, rmdir, rename, renameat, renameat2, system and
#     popen are not named (a call, a function pointer, or a #define alias), and
#     no string holds a shell removal (rm, mv, find -delete, git clean/rm/mv/
#     reset/restore, xargs, shred, rsync) or names a git verb outside the set of
#     reads and the revert's own (ls-files, ls-tree, show, checkout, diff, stash,
#     add, commit, rev-parse, check-ignore, update-index).  Adjacent string
#     literals are one string.  A function of another we_ai*.c file that does
#     one of these, and every function that calls it (the closure), is named
#     when we_ai_ws.c or we_ai_ckrec.c calls it.  What a later pass still moves
#     is in tests/checkpoint-record.allow (file|clause:function|count|pass|reason;
#     a count that is exceeded, or a line that is no longer needed, fails).
#  b  Moving by the names owner.  Any wpe_fileop_ name in the same files (the
#     calls the revert actions will make are listed per function in the allow
#     file when they land).
#  c  No list of names of its own.  The token is_new; the names ck_before, ck_met,
#     ck_listed, ck_unwatched, ck_untracked, ck_ignored, ck_files; a struct ws_change
#     with other members than its four; the member kind written anywhere but
#     ws_add_change.  And, default deny, in we_ai_ws.c: a file-scope object that is a
#     pointer, an array of more than one dimension, or of a type that is not a plain
#     number or character (a struct scalar, an enum, a typedef, an anonymous struct
#     object) is an offender unless FILE_SCOPE_ALLOWED names it with its reason.
#  d  One place a row is made.  ws_add_change is called only by ws_rows_of_verdict,
#     ws_rows_of_edit, ws_changes_from_gitdiff and ws_row_of_unread_git_edit, and
#     is never named without a call or aliased by a #define.
#  e  One walk.  In we_ai_ws.c: readdir, opendir, fdopendir, scandir, nftw, ftw,
#     fts_open, glob, wpe_read_folder, wpe_read_entry_look and wpe_read_entry_kind
#     are named only by the functions the allow file lists (the closure of a
#     helper in another file applies as in a).
#  f  The words are the owner's.  The row words, the pane sentences and the last
#     lines of a revert are string literals only of we_ai_ckrec.c (checked in
#     we_ai_ws.c and the we_ai headers).
#  g  No result of the owner thrown away: no (void) cast of a wpe_ckrec_ call
#     in any we_ai*.c.
#  h  A state with no words or no test.  Every enumerator of WpeCkVerdictKind has
#     a case in wpe_ckrec_row_text, wpe_ckrec_sentence and wpe_ckrec_kind_is_kept;
#     every enumerator of WpeCkWhy has one in ck_why_words, ck_why_word and
#     wpe_ckrec_note_sentence; every enumerator of WpeCkOld has one in wpe_ckrec_kept_sentence
#     (the answers that keep no copy return no words, but have their case); none of the
#     seven has a default:; every enumerator
#     is named in tests/test_ai_ckrec.c (WPE_CK_WHY_NONE excepted: it is "reached");
#     we_ai_ckrec.c compiles with -Wswitch-enum.
#  i  Identity is not decided here.  In we_ai_ckrec.c a comparison of two strings
#     (strcmp and its kin) is named only by the functions that order and look up
#     paths, wpe_seen_size only by ck_maybe_copy, and wpe_seen_nlink only by
#     ck_has_more_names, which tells whether a file has a name elsewhere, not which it is.
#  n  A quiet name skipped without asking whether it was written.  In we_ai_ckrec.c
#     ck_emit_present and ck_emit_then_names read neither member `ignored` nor
#     `hidden`: they ask ck_is_own_name (the editor's own names, never a row) and
#     ck_is_quiet (a file git ignores, unless the editor was told of a write to it,
#     which makes it a row), and both must name ck_is_quiet.
#  k1 The door.  In the we_ai*.c files wpe_ai_checkpoint_before_write( is named only by
#     wpe_ai_write_judged_file and by wpe_ai_hosted_write_allowed (the hosted engine's
#     permission step, which keeps the old text as the write owner does and refuses
#     what it cannot keep), and wpe_ai_write_judged_file names it before its first
#     wpe_write_save_text.  With the one place the write owner saves (check-write-owner.sh)
#     no tool of the assistant can write a user's file around the door.
#  w  The write acts on the door's answer in one place.  wpe_ai_write_judged_file names
#     ws_write_plan and no write flag of its own (WPE_WRITE_NOFOLLOW, _OLD_TEXT_HELD,
#     _BACKUP_WHOLE_NAME, _BACKUP_REQUIRED); ws_write_plan names all of them and asks the
#     record whether the name is a copy the run kept (wpe_ckrec_kept_is).
#  k2 A yes to a hosted request.  host_ev_permission takes its answer from
#     host_permission_answer (`ok = host_permission_answer(`) before it ends the guard
#     (`g_host_in_prompt = 0`: git's question at the permission step runs the loop, and the
#     timers of the turn must not touch the session meanwhile) and hands back only 0 or ok,
#     never an ok before that call; host_permission_answer hands back 0 or what
#     host_cover_allowed_write gives, so no yes leaves without the copy;
#     host_cover_allowed_write hands back ok (0 only after a refusal) and takes the answer of
#     wpe_ai_hosted_write_allowed into a condition, never as a bare statement;
#     wpe_ai_hosted_write_allowed names the door, reads whether it was stopped, asks
#     ws_write_plan, and keeps the text through ws_hosted_keep, which names
#     wpe_write_keep_old_text; the event table (wpe_host_events) has host_ev_permission as its
#     permission member; host_answer_permission( is named once outside its own definition in
#     we_ai_host.c.
#  k3 The told-after call.  wpe_ai_checkpoint_wrote( is named only by host_ev_written, which
#     must name it and is the event table's last member: the engine's edit, told when its
#     result comes back, with no limit on how many a turn holds.
#  k4 An engine told to write without asking.  In we_ai_host.c the only HOST_MODE_ define is
#     HOST_MODE_ASK "manual", the word after "--permission-mode" is that define, and no flag
#     skips the asks; in the we_ai files e_ai_cli_mode is only given WPE_AI_CLI_TEXTONLY.
#     What no clause sees: the CLI's own settings (permissions.allow rules), its hooks, and a
#     host command the user configured.  Those writes fall to the review (J1, J3).
#  l  An image is not guarded by the mode.  A function that names ws_take_before_image,
#     wpe_ckrec_then_image, wpe_ckrec_then_image_late, ws_rows_of_held_file or
#     ws_restore_snapshot does not read ck_mode (an assignment is not a read), and
#     ws_revert_path asks wpe_ckrec_may_restore before it reads ck_mode.
#  m  The copy is decided by the record.  ws_take_before_image is named only by
#     ws_checkpoint_snapshot and ws_door_copy; wpe_ckrec_then_image_late only by ws_door_copy.
#  t  No time in the decision.  we_ai_ws.c and we_ai_ckrec.c name none of st_ctim, st_mtim,
#     st_ctime, st_mtime, CLOCK_REALTIME, CLOCK_REALTIME_COARSE (CLOCK_MONOTONIC is the wait's
#     own); and the functions that decide where a text is held (wpe_ckrec_old_text, every
#     ck_old_ function, ws_door_text, ws_door_old_text, ws_door_ask_git where they exist) name no
#     wpe_seen_judge*, wpe_seen_mtime, wpe_seen_ctime, seen_ctime, seen_mtime, WPE_STAT_CTIM or
#     WPE_STAT_MTIM: which copy holds a text is a question of its bytes.
#  p  The text r writes back has one owner.  ws_restore_git asks ws_git_restored_text and names
#     none of the questions it asks (ws_git_names_filter, ws_git_entry_is_link,
#     ws_git_show_checked, ws_folders_stay_in_tree, ws_name_is_link, wpe_write_unlink_at), so a second
#     asker of that text gets the bytes the restore writes.
#  o  Object half (read with $(NM) through tests/objsyms.sh): we_ai_ckrec.o imports
#     none of the removing or renaming calls; we_ai_ws.o imports them only where
#     the allow file lists a use.
#
# Comments and string literals are blanked first (tests/blank-c.awk); a call
# split over lines is read as one; a function with its body on one line, or in
# K&R form, is a function; a #define whose body holds code is refused.  A clause
# that names a function the file does not define fails: the scan is blind.
#
# --selftest runs only the canaries: a clean fixture that must be quiet, and one
# fixture per clause and per bypass above that must be named.  Without it the
# script scans the sources and then runs the canaries.  With no nm or no object
# list the object half is not run: SKIP, exit 77, never 0.
#
# Environment (set by `make check`): NM, ONE_OWNER_OBJECTS, CC, srcdir.
# Exit: 0 clean, 1 offenders or a blind scanner, 77 a half that needs nm.

SRCDIR=${srcdir:-.}
BAD=1
SKIP=77
ALLOW=
NMTOOL=${NM:-nm}
# A switch that misses an enumerator must not compile, with or without a
# default: gcc names both cases -Wswitch-enum, clang names the one with no
# default -Wswitch.
SWITCH_FLAGS="-Wswitch -Wswitch-enum -Werror=switch -Werror=switch-enum"
OBJECTS=
SELFTEST_ONLY=
HERE=$(cd "$(dirname "$0")" && pwd)
. "$HERE/objsyms.sh"
. "$HERE/compiler.sh"

while [ $# -gt 0 ]; do
  case $1 in
    --srcdir) shift; SRCDIR=$1 ;;
    --allow) shift; ALLOW=$1 ;;
    --nm) shift; NMTOOL=$1 ;;
    --selftest) SELFTEST_ONLY=1 ;;
    -*) echo "check-checkpoint-record: unknown argument $1" >&2; exit $BAD ;;
    *) OBJECTS="$OBJECTS $1" ;;
  esac
  shift
done
[ -n "$ALLOW" ] || ALLOW=$HERE/checkpoint-record.allow
[ -n "$OBJECTS" ] || OBJECTS=$ONE_OWNER_OBJECTS

. "$HERE/workdir.sh"
work_dir checkpoint-record $BAD
: > "$WORK/problems"

problem() { echo "$*" >> "$WORK/problems"; }

BLANK_C=$(cat "$HERE/blank-c.awk")

# The names each clause looks for, in the one place that holds them.
A_NAMES="unlink unlinkat remove rmdir rename renameat renameat2 system popen syscall"
X_NAMES="execl execlp execle execv execvp execvpe execve fexecve posix_spawn posix_spawnp"
# wpe_ckrec_bits_changed: a link has no bits of its own.  ck_take_entry makes the entry of a record that was kept on the disk,
# and takes a target only for a link.
KIND_CALLERS="ck_add_entry ck_walk_entry ck_folder_now wpe_ckrec_bits_changed ck_take_entry"
WORDS_LAST="ALL changes reverted|no files changed|not put back (the pane|not seen (the pane|removed by the run|moved by the run|cannot say what the run did"
E_NAMES="readdir opendir fdopendir scandir nftw ftw fts_open glob wpe_read_folder wpe_read_entry_look wpe_read_entry_kind"
C_NAMES="is_new ck_before ck_met ck_listed ck_unwatched ck_untracked ck_ignored ck_files"
GIT_VERBS="ls-files ls-tree show checkout diff stash add commit rev-parse check-ignore update-index version"
ROW_CALLERS="ws_rows_of_verdict ws_rows_of_edit ws_row_not_compared ws_changes_from_gitdiff ws_row_of_unread_git_edit ws_hash_rows_add ws_row_of_bits ws_row_of_new_closed ws_add_change"
CMP_CALLERS="ck_is_same_link ck_under_replaced_root ck_root_still_the_one ck_locate ck_known_object ck_walk_dir ck_is_skipped ck_add_tool_parents ck_verdict_cmp wpe_ckrec_verdict_of ck_note_is_kept ck_same_text ck_texts_find ck_kept_find ck_saves_find ck_bits_find ck_kept_is_of ck_in_tool_root ck_folded_cmp ck_fold_first ck_fold_has ck_is_one_way ck_one_names_ask wpe_ckrec_tracked_otherwise"
# Clause c, default deny.  A file-scope object of we_ai_ws.c that is a pointer, a table, a struct or a
# type that is not a plain number, character or 1-D array of them may hold names, paths or texts of its
# own, and so can be a second record.  Each one allowed is named here with its reason; a new one is an
# offender until it is argued here, in a review of the owner.
#   ck_rec              the record itself (the one owner)
#   ck_dirs             the folders the snapshot watches: the walk's input, not a state of a path
#   ck_mode_paths       the files whose permission bits were recorded: the numbers of the mode files
#   ws_sentences        the pane's sentences already said, so one is said once
#   ws_session_grants   the commands the user allowed for the session
#   ws_ids              the review's identity rows (digest and kind of a file), a review of `c`
#   ck_hash_rows        what the review found changed among ignored files (the hash record's rows)
#   ck_hash_then        the checkpoint's hash record of ignored files (we_runhash.c's own table)
#   ck_facts_now        the review's git facts, taken once
#   ck_hash_unread      why git could not be asked for the hash record (an answer, not a list)
#   ck_unread_why       why the last round did not see everything: one cause, read from the record's own notes
#                       when the round is built, so the review is not called over; it says nothing about a path
#   ws_review_where     where the review's commit goes (a struct of numbers and one name)
#   ws_review_where_reply  what git answered when the review asked (an answer)
#   ws_looks            the nesting of the assistant's waits (levels, not paths)
#   ws_run_git          where HEAD stood and the names of the run's commits (git's object names and refs; no
#                       path and no text of the workspace)
#   ck_root             the workspace folder held open (one handle)
#   ws_store            the state folder's room (one handle)
#   ck_kept             the review as it is on disk for the next start (we_ai_kept.c's own table): made from the
#                       record's rows, and read in place of a record only when the editor that had it is gone
#   ws_restore_ahead    git's old texts of the next files of one revert, fetched together: each is used once by the
#                       restore of its file and dropped when the revert ends; it decides nothing about a path
#   sess                the assistant's one session (its conversation, not a path)
#   ws_hook_pending     the one run of the user's hooks that he stopped, kept until his next act settles what they
#                       left in his index: the paths it added to git for the commit (never a record of the review)
#   ws_back            the way back from a revert, while the files are put back: a list of we_ai_kept.c's own kind
#                       that becomes ck_kept when the review is over; it decides nothing about the revert itself
#   ws_stands           what stood at the files of the way back when he took it, and
#   ws_other            the assistant's texts of it: both lists of we_ai_kept.c's own kind, for an editor that is killed
#   ws_half             the files a revert could not write to their end, with what it left there: his old texts are owed
#   ws_answered         the files he said yes to in a review he left for later: his answer, not a record of the run
#   ck_aside           the folders of the reviews put aside for another task: where each is on disk, and no path of a
#                       run; the list in the folder is read by the one reader of a kept review
#   ws_cut              a run of an editor that ended in the middle: what its file says (we_ai_openrun.h owns the text) and the
#                       list of its last look; the names are the record's, which is read back from the same file
#   ws_live             the times this editor's own run was at work, in we_ai_openrun.h's own struct and filled by its
#                       owner: no path, name or copy is in it
#   ws_turn             when the hosted engine's turn began and whether it told of a tool: a clock reading and flags
#   ws_hook_touched   the files the hooks run that a review marked, until the user commits: it outlives the
#                       record of one run on purpose, and decides one thing, whether g is offered; no verdict,
#                       copy or revert reads it
#   ws_hook_files       the names of the hook files, one text for one box
#   ws_projects         the repositories of the workspace git was asked about, for the question a write is put
#                       by; it holds no file of the run, and no verdict, copy or revert reads it
#   ck_bits             the permission bits of the files git tracked at the checkpoint (we_ai_bits.h owns the table): bits
#                       alone, about names git's list gives; no verdict on a path is made from it
#   ws_heap_his_name    the first files that may be his and went into the wastebasket, for the one line that names them; no decision reads it
#   ws_heap_his_last    how sure that was of the last one, for the way back
#   ck_objects          which objects the files git tracked were: numbers alone, asked only whether r may write over an older file
#   ck_folders_then     the folders there were at the checkpoint, by name: the record's own list, sorted, or read back at the
#                       next start; asked only whether a folder is one the run made
#   ws_new_folders      the folders of the last walk that are not in it: names for the kept list, which r takes away when empty
#   ck_bits_rows        the files whose bits the review found changed: made anew by each look, read by its rows and r
#   ck_bits_names       git's list of that look: which names the table is about
#   ws_opened           the folders a revert has just opened, until the look that follows: no path of a run
#   ws_rest            how the files were as a turn of a hosted engine ended (we_ai_rest.c's own table), to name at his
#                       next task what changed since; no review, no revert and no commit reads it
#   ws_unsure           those of them somebody may have been in since the run ended, until the same look
#   ws_left_folders     how the run left the folders whose bits it changed: whether he was in one since, no verdict on a path
#   ws_remains          the rows a look after the revert still found: what the last line counts once the way back took the record's place
#   ws_respell          the files a revert put back, until it ends and gives them the spelling the disk had for them
#   ws_stays            the run's folders that held something when a file in them went, until the look after the revert
#   ws_ways             the folders the revert at work opened and the bits each is owed (we_ai_ways.h owns the list): empty
#                       before and after a revert
#   ws_back_made        the folders of the run a revert took away, with their bits, for the way back
#   ws_new_closed       the folders the run made and closed, as the walk of this look met them: each has a row and a note
#   ws_shown            the files the review named, while r is at work: r takes no other one away; it says nothing of what became of a path
#   ws_heap             the review's folder in the wastebasket (we_fileop.h owns it): a descriptor, a name and counts
#   ws_sign_allowed     the signing programs he said yes to while the editor runs: no file the run changed
FILE_SCOPE_ALLOWED="ws_sign_allowed ws_heap ws_heap_his_name ws_heap_his_last ws_shown ws_new_closed ws_ways ws_back_made ws_respell ws_stays ws_remains ws_rest ws_opened ck_bits ck_objects ck_folders_then ws_new_folders ck_bits_rows ck_bits_names ws_back ws_stands ws_other ws_half ws_answered ck_aside ws_cut ws_live ws_turn ws_projects ws_hook_touched ws_hook_files ck_rec ck_dirs ck_mode_paths ws_sentences ws_convs ws_let_go ws_use_conv ws_ids ck_hash_rows ck_hash_then ck_facts_now ck_hash_unread ck_unread_why ws_review_where ws_review_where_reply ws_looks ck_root ws_store ck_kept ws_restore_ahead sess ws_hook_pending ws_unsure ws_left_folders ws_run_git"
# Clause t: no time in the decision.  The names of a clock or of a file's times, in the two files that
# decide; and, in the functions that decide which copy holds a text, the identity judges that read times.
T_NAMES="st_ctim st_mtim st_ctime st_mtime CLOCK_REALTIME CLOCK_REALTIME_COARSE"
T_DECIDERS="wpe_ckrec_old_text ws_door_text ws_door_old_text ws_door_ask_git"
T_DECIDER_BANNED="wpe_seen_mtime wpe_seen_ctime seen_ctime seen_mtime WPE_STAT_CTIM WPE_STAT_MTIM"
WORDS="was changed during the run, not by|is not as git\047s checkpoint holds it|was not there under this name|the checkpoint has no copy of|could not be compared with the checkpoint|its text is in no copy and|[AI] new file|[AI] removed|[AI] moved|[AI] second name|[AI] new, kept|[AI] replaced|[AI] changed, no copy|[AI] not readable|not watched:|not seen after|is unseen|the snapshot watches|removed by the run|moved by the run|changed during the run|was written with no copy|the checkpoint did not look at|files the review does not list|ALL changes reverted|no files changed|not seen (the pane|not put back (the pane|is new, and it is as large|cannot say what the run did|the review saw|git could not list"
WS_STRUCT='typedef struct { char *path; int line; char *text; WpeCkVerdictKind kind; } ws_change;'

# ---- the scanner ------------------------------------------------------------
#
# One awk program per file.  It prints HIT lines (clause|file|function|what),
# DIR lines (the functions that name a removing, renaming or walking call, for
# the closure) and EDGE lines (who calls whom).  The program reads the file
# into code[] (literals blanked) and lit[] (literals kept), cuts it into
# functions at the column-0 headers, and walks the identifiers of each
# function's text joined into one string, so a call split over lines or a
# whole body on one line reads the same.
SCAN_AWK='
function header_name(line,   head, parts, k) {
  head = line
  sub(/\(.*/, "", head)
  sub(/[^A-Za-z0-9_]+$/, "", head)
  k = split(head, parts, /[^A-Za-z0-9_]+/)
  return parts[k]
}
function is_header(line) {
  return (line ~ /^[A-Za-z_]/ && line ~ /\(/ && line !~ /;[ \t]*$/ &&
          line !~ /^(typedef|struct|union|enum|extern)[ \t]/)
}
function hit(clause, fn, what) {
  printf "HIT|%s|%s|%s|%s\n", clause, base_name, fn, what
}
function listed(name, list,   n, parts, i) {
  n = split(list, parts, " ")
  for (i = 1; i <= n; i++) if (parts[i] == name) return 1
  return 0
}
# The sets, split once: A_SET[name] for every name of the list.
function fill_set(set, list,   n, parts, i) {
  n = split(list, parts, " ")
  for (i = 1; i <= n; i++) set[parts[i]] = 1
}
# Does the function FN have a body?  In a header a column-0 line may be a
# prototype that runs over several lines: a ";" before the first "{" says so.
function has_body(fn,   t, pb, ps) {
  if (!is_hdr) return 1
  t = ftext[fn]
  pb = index(t, "{"); ps = index(t, ";")
  return pb > 0 && (ps == 0 || pb < ps)
}
# One identifier TOK of function FN, a "call" when "(" follows, else "bare".
# A prototype gives no edge and no direct use (the closure reads functions
# that have a body).
function name_seen(fn, tok, kind,   body) {
  body = has_body(fn)
  if ((tok in A_SET) || (tok in X_SET)) prims[fn]++
  if (kind == "call" && body && !((fn SUBSEP tok) in edge_done)) {
    edge_done[fn SUBSEP tok] = 1
    printf "EDGE|%s|%s|%s\n", base_name, fn, tok
  }
  if (tok in A_SET) {
    if (body) printf "DIR|a|%s|%s|%s\n", base_name, fn, tok
    if (scope_ab) hit("a", fn, kind " of " tok)
  }
  if (substr(tok, 1, 11) == "wpe_fileop_") {
    if (body) printf "DIR|b|%s|%s|%s\n", base_name, fn, tok
    if (scope_ab) hit("b", fn, kind " of " tok)
  }
  if (tok in E_SET) {
    if ((tok in EL_SET) && body) printf "DIR|e|%s|%s|%s\n", base_name, fn, tok
    if (is_ws) hit("e", fn, kind " of " tok)
  }
  if (tok in C_SET) hit("c", fn, "the name " tok)
  if ((is_ws || is_ck) && (tok in T_SET))
    hit("t", fn, "the name " tok ": a decision of the checkpoint is made by content, never by a time")
  if ((is_ws || is_ck) && ((fn in TD_SET) || fn ~ /^ck_old_/) && ((tok in TB_SET) || tok ~ /^wpe_seen_judge/))
    hit("t", fn, "the name " tok " in a function that decides where a text is held: no stat or time judgment")
  if (tok == "ws_add_change" && !(fn in RC_SET))
    hit("d", fn, kind " of ws_add_change outside the places a row is made")
  if (is_ck && (tok in CMP_SET) && !(fn in CC_SET))
    hit("i", fn, kind " of " tok " outside the functions that order and look up paths")
  if (is_ck && tok == "wpe_seen_size" && fn != "ck_maybe_copy")
    hit("i", fn, "wpe_seen_size outside ck_maybe_copy")
  if (is_ck && tok == "wpe_seen_nlink" && fn != "ck_has_more_names")
    hit("i", fn, "wpe_seen_nlink outside ck_has_more_names: identity is not decided from a link count")
  if (is_ck && tok == "wpe_seen_kind" && !(fn in KC_SET))
    hit("i", fn, "wpe_seen_kind outside the functions that make an entry")
  if (is_ck_or_ws && (tok in X_SET)) hit("a", fn, kind " of " tok)
  if (is_ai && body && (tok in X_SET)) printf "DIR|a|%s|%s|%s\n", base_name, fn, tok
}
function walk_names(fn, text,   rest, tok, after) {
  rest = text
  while (match(rest, /[A-Za-z_][A-Za-z0-9_]*/)) {
    tok = substr(rest, RSTART, RLENGTH)
    after = substr(rest, RSTART + RLENGTH)
    rest = after
    name_seen(fn, tok, (after ~ /^[ \t]*\(/) ? "call" : "bare")
  }
}
# The strings of one function: shell words and git verbs (a), the words the
# owner spells (f).
function check_literals(fn, text,   t, rest, verb, parts, n, i) {
  t = text
  gsub(/"[ \t]*"/, "", t)                     # adjacent literals are one
  if (base_name == "we_ai_host.c") check_host_literals(fn, t)
  if (scope_ab) {
    if (t ~ /(^|[^A-Za-z0-9_])rm[ \t]/ || t ~ /(^|[^A-Za-z0-9_])mv[ \t]/ ||
        t ~ /find[^"]*-delete/ || t ~ /(^|[^A-Za-z0-9_])xargs[ \t]/ ||
        t ~ /(^|[^A-Za-z0-9_])(shred|rsync)[ \t]/ || t ~ /"(rm|mv|rmdir|unlink|shred)"/ ||
        t ~ /git[ \t]+(--literal-pathspecs[ \t]+)?(clean|rm|mv|reset|restore|rebase|prune|gc)([^A-Za-z-]|$)/)
      hit("a", fn, "a shell command that removes or moves")
  }
  if (is_ws) {
    if (t ~ /("|&&|;|\|)[ \t]*(find|ls|du|tree)[ \t]/)
      hit("e", fn, "a shell walk through the command runner")
    rest = t
    while (match(rest, /("|&&|;|\|)[ \t]*git[ \t]+(--literal-pathspecs[ \t]+)?[a-z%][a-z-]*/)) {
      verb = substr(rest, RSTART, RLENGTH)
      rest = substr(rest, RSTART + RLENGTH)
      n = split(verb, parts, /[ \t]+/)
      verb = parts[n]
      # A sentence or a trace line that starts with the word git ("git did not answer", "git question inside ...") is
      # words, not a command.
      if (verb !~ /^%/ && verb !~ /^(did|question)$/ && !listed(verb, git_verbs))
        hit("a", fn, "the git verb " verb " is not one of the allowed set")
    }
    rest = t
    while (match(rest, /ws_git_list[ \t]*\([ \t]*"[a-z-]+/)) {
      verb = substr(rest, RSTART, RLENGTH)
      rest = substr(rest, RSTART + RLENGTH)
      sub(/^.*"/, "", verb)
      if (!listed(verb, git_verbs)) hit("a", fn, "ws_git_list asks git for " verb)
    }
  }
  if (is_ai && !is_ws && !is_hdr && !is_ck) {
    n = split(words_last, parts, "|")
    for (i = 1; i <= n; i++)
      if (index(t, parts[i]) > 0) hit("f", fn, "the words " parts[i] " are the owner" "\047" "s")
  }
  if (is_ws || is_hdr) {
    n = split(words, parts, "|")
    for (i = 1; i <= n; i++)
      if (index(t, parts[i]) > 0) hit("f", fn, "the words " parts[i] " are the owner" "\047" "s")
  }
}
# Clause c: the file scope of we_ai_ws.c, default deny.  A "static" object that is a pointer, an array of
# more than one dimension, or of a type that is not a plain number or character (a struct, an enum, a
# typedef) can hold names, paths or texts of its own, so it is an offender unless the allow list names it.
function scope_hit(nm, ty, stars, dims) {
  if (listed(nm, file_scope_ok)) return
  if (ty == "char" && stars >= 2 && dims == 0) hit("c", "-", "a list of names of its own: char **" nm)
  else if (ty == "char" && stars == 1 && dims >= 1) hit("c", "-", "a list of names of its own: an array of char pointers " nm)
  else hit("c", "-", "a file-scope object that can hold a table of its own: " nm " (" ty ")")
}
# The type of the first declarator of a declaration: its words without the name, the stars and the dimensions.
function scope_type_of(first,   ty) {
  ty = first
  sub(/\[.*$/, "", ty)
  sub(/[ \t]*[A-Za-z0-9_]+[ \t]*$/, "", ty)
  gsub(/\*/, " ", ty); gsub(/[ \t]+/, " ", ty)
  sub(/^ /, "", ty); sub(/ $/, "", ty)
  return ty
}
function scope_is_plain(ty,   n, parts, i) {
  n = split(ty, parts, " ")
  if (n == 0) return 0
  for (i = 1; i <= n; i++) if (!(parts[i] in SCALAR_SET)) return 0
  return 1
}
# One declaration ("static TYPE a, *b[3]") of the file scope.
function check_scope_segment(seg,   body, parts, n, i, ty, nm, stars, dims, work) {
  body = seg
  sub(/^[ \t]*static[ \t]+/, "", body)
  if (body ~ /^(const|enum)[ \t]/) return
  sub(/[ \t]*(=|\{).*$/, "", body)
  if (body ~ /\(/ || body ~ /^[ \t]*$/) return
  n = split(body, parts, ",")
  ty = scope_type_of(parts[1])
  if (ty == "") return
  for (i = 1; i <= n; i++) {
    work = parts[i]
    stars = gsub(/\*/, "*", work)
    dims = gsub(/\[/, "[", work)
    work = parts[i]; sub(/\[.*$/, "", work); sub(/[ \t]+$/, "", work)
    nm = work; sub(/^.*[^A-Za-z0-9_]/, "", nm)
    if (nm == "") continue
    if (stars > 0 || dims > 1 || !scope_is_plain(ty)) scope_hit(nm, ty, stars, dims)
  }
}
# One column-0 line: a "static" declaration (several on a line are split at the ";"), or the
# opening and the closing of a "static struct { ... } name;" object.
function check_file_scope(line,   n, segs, i, s) {
  if (anon_open) {
    if (line ~ /^\}/) {
      anon_open = 0
      s = line
      sub(/^\}[ \t]*/, "", s); sub(/[ \t]*;.*$/, "", s); sub(/\[.*$/, "", s); gsub(/\*/, "", s)
      if (s != "") scope_hit(s, "struct", 0, 0)
    }
    return
  }
  if (line ~ /^static[ \t]+(struct|union)[ \t]*[A-Za-z_0-9]*[ \t]*\{[ \t]*$/) { anon_open = 1; return }
  if (line ~ /^static[ \t]+(struct|union)[^;{]*\{.*\}[ \t]*\**[ \t]*[A-Za-z_][A-Za-z0-9_]*[ \t]*(\[[^]]*\])*[ \t]*;[ \t]*$/) {
    s = line
    sub(/^.*\}[ \t]*/, "", s); sub(/[ \t]*;.*$/, "", s); sub(/\[.*$/, "", s); gsub(/\*/, "", s)
    scope_hit(s, "struct", 0, 0)
    return
  }
  if (line !~ /^static[ \t]/) {
    # a declaration that is not static: a column-0 line of words that ends in ";" and holds no call or brace
    if (line !~ /^[A-Za-z_]/ || line !~ /;[ \t]*$/ || line ~ /[{(]/) return
    if (line ~ /^(typedef|extern|enum|return|goto|break|continue|else|do)[ \t;]/) return
  }
  n = split(line, segs, ";")
  for (i = 1; i <= n; i++) {
    s = segs[i]
    if (i > 1 && s !~ /^[ \t]*static[ \t]/) continue
    check_scope_segment(s)
  }
}
# A #define: a macro with code, or one that names a call this clause forbids.
function check_define(body, lineno,   probe, name, rest, tok, after) {
  name = body
  sub(/^[ \t]*#[ \t]*define[ \t]+/, "", name)
  sub(/[^A-Za-z0-9_].*/, "", name)
  probe = body
  sub(/^[ \t]*#[ \t]*define[ \t]+[A-Za-z0-9_]+/, "", probe)
  sub(/^\([^)]*\)/, "", probe)
  gsub(/sizeof[ \t]*\(/, "(", probe)
  gsub(/__attribute__[ \t]*\(\([^)]*\)\)/, "", probe)
  if (!scope_ab) return
  if (probe ~ /[;{}]/ || probe ~ /[A-Za-z_][A-Za-z0-9_]*[ \t]*\(/)
    hit("a", "#define", "#define " name " holds code: the scan cannot expand a macro")
  rest = probe
  while (match(rest, /[A-Za-z_][A-Za-z0-9_]*/)) {
    tok = substr(rest, RSTART, RLENGTH)
    rest = substr(rest, RSTART + RLENGTH)
    if (tok in A_SET) hit("a", "#define", "#define " name " names " tok)
    if (substr(tok, 1, 11) == "wpe_fileop_") hit("b", "#define", "#define " name " names " tok)
    if (is_ws && (tok in E_SET)) hit("e", "#define", "#define " name " names " tok)
    if (tok == "ws_add_change") hit("d", "#define", "#define " name " names ws_add_change")
  }
}
# Does the text T name NAME as a call (an identifier followed by an open parenthesis)?
function names_call(t, name) {
  return t ~ ("(^|[^A-Za-z0-9_])" name "[ \t]*\\(")
}
# The text T with every assignment to ck_mode taken out: what is left of it that names ck_mode reads it.
function without_ck_mode_writes(t,   u) {
  u = t
  gsub(/(^|[^A-Za-z0-9_])ck_mode[ \t]*=[^=]/, " ", u)
  return u
}
# Where in T does the identifier NAME first stand as a word (0 when it does not)?
function word_at(t, name) {
  if (match(t, "(^|[^A-Za-z0-9_])" name "([^A-Za-z0-9_]|$)")) return RSTART
  return 0
}
# Where in T does a call of NAME first stand (0 when none)?
function call_at(t, name) {
  if (match(t, "(^|[^A-Za-z0-9_])" name "[ \t]*\\(")) return RSTART
  return 0
}
# k1 and k3: the door and the told-after call.  The write owner names the door before its first
# save; no other function names the door, and the told-after call has only the hosted places.
function check_door_calls(fn, t,   door, save) {
  if (fn == "wpe_ai_write_judged_file") {
    door = call_at(t, "wpe_ai_checkpoint_before_write")
    save = call_at(t, "wpe_write_save_text")
    if (door == 0) hit("k1", fn, "does not name wpe_ai_checkpoint_before_write before its first save")
    else if (save > 0 && door > save) hit("k1", fn, "saves before it names wpe_ai_checkpoint_before_write")
    # w: the answer of the door shapes the write in one place, ws_write_plan; the flags of the write
    # owner are the plan flags, never a literal of its own, so no answer is read at the save.
    if (call_at(t, "ws_write_plan") == 0) hit("w", fn, "does not name ws_write_plan: the write does not act on the answer of the door")
    if (word_at(t, "WPE_WRITE_NOFOLLOW") > 0 || word_at(t, "WPE_WRITE_OLD_TEXT_HELD") > 0 ||
        word_at(t, "WPE_WRITE_BACKUP_WHOLE_NAME") > 0 || word_at(t, "WPE_WRITE_BACKUP_REQUIRED") > 0)
      hit("w", fn, "names a write flag of its own: the flags come from ws_write_plan")
  }
  if (fn == "ws_write_plan") {
    if (word_at(t, "WPE_WRITE_OLD_TEXT_HELD") == 0 || word_at(t, "WPE_WRITE_BACKUP_WHOLE_NAME") == 0 ||
        word_at(t, "WPE_WRITE_BACKUP_REQUIRED") == 0)
      hit("w", fn, "does not name every flag of the write owner (held text, whole name, required copy)")
    if (word_at(t, "wpe_ckrec_kept_is") == 0) hit("w", fn, "does not ask the record whether the name is a copy it kept")
  }
  if (fn == "wpe_ai_hosted_write_allowed") {
    door = call_at(t, "wpe_ai_checkpoint_before_write")
    save = call_at(t, "ws_hosted_keep")
    if (door == 0) hit("k2", fn, "does not name wpe_ai_checkpoint_before_write")
    else if (save > 0 && door > save) hit("k2", fn, "keeps the text before it names wpe_ai_checkpoint_before_write")
    if (save == 0) hit("k2", fn, "does not name ws_hosted_keep: the old text is not kept")
    if (call_at(t, "ws_write_plan") == 0) hit("w", fn, "does not name ws_write_plan: the copy does not act on the answer of the door")
    if (word_at(t, "stopped") == 0) hit("k2", fn, "does not read whether the user stopped the question put to git")
    if (word_at(t, "WPE_WRITE_NOFOLLOW") > 0 || word_at(t, "WPE_WRITE_OLD_TEXT_HELD") > 0 ||
        word_at(t, "WPE_WRITE_BACKUP_WHOLE_NAME") > 0 || word_at(t, "WPE_WRITE_BACKUP_REQUIRED") > 0)
      hit("w", fn, "names a write flag of its own: the flags come from ws_write_plan")
  }
  if (fn == "ws_hosted_keep" && call_at(t, "wpe_write_keep_old_text") == 0)
    hit("k2", fn, "does not name wpe_write_keep_old_text")
  if (names_call(t, "wpe_ai_checkpoint_before_write") && fn != "wpe_ai_checkpoint_before_write" &&
      fn != "wpe_ai_write_judged_file" && fn != "wpe_ai_hosted_write_allowed")
    hit("k1", fn, "names the door outside the write owner and the hosted cover")
  if (names_call(t, "wpe_ai_checkpoint_wrote") && fn != "wpe_ai_checkpoint_wrote" &&
      fn != "host_ev_written")
    hit("k3", fn, "names the told-after call outside the hosted events")
  if (fn == "host_ev_written" && !names_call(t, "wpe_ai_checkpoint_wrote"))
    hit("k3", fn, "host_ev_written does not name the told-after call")
}
# p: the text `r` writes back for a tracked file has one owner, ws_git_restored_text.  The restore asks
# it and names none of the questions it asks (the link, the filter, the stored bytes, the folders on
# the way), so a second asker of that text takes the same bytes the restore writes.
function check_restored_text(fn, t,   k, n, names) {
  if (fn != "ws_restore_git") return
  if (!names_call(t, "ws_git_restored_text")) hit("p", fn, "does not ask ws_git_restored_text")
  n = split("ws_git_names_filter ws_git_entry_is_link ws_git_show_checked ws_folders_stay_in_tree ws_name_is_link wpe_write_unlink_at", names, " ")
  for (k = 1; k <= n; k++)
    if (word_at(t, names[k]) > 0) hit("p", fn, "names " names[k] ": the choice of the text r writes belongs to ws_git_restored_text")
}
# l and m: an image is never guarded by the mode, and the copy is decided by the record.
function check_image_owners(fn, t,   u, ask, mode) {
  u = without_ck_mode_writes(t)
  if ((names_call(t, "ws_take_before_image") || names_call(t, "wpe_ckrec_then_image") ||
       names_call(t, "wpe_ckrec_then_image_late") || names_call(t, "ws_rows_of_held_file") ||
       names_call(t, "ws_restore_snapshot")) && word_at(u, "ck_mode") > 0)
    hit("l", fn, "reads ck_mode in a function that takes, keeps, shows or restores an image")
  if (fn == "ws_revert_path") {
    ask = call_at(u, "wpe_ckrec_may_restore")
    mode = word_at(u, "ck_mode")
    if (ask == 0) hit("l", fn, "does not ask wpe_ckrec_may_restore")
    else if (mode > 0 && mode < ask) hit("l", fn, "reads ck_mode before it asks wpe_ckrec_may_restore")
  }
  if (names_call(t, "ws_take_before_image") && fn != "ws_checkpoint_snapshot" && fn != "ws_door_copy" &&
      fn != "ws_take_before_image")
    hit("m", fn, "takes a before image outside the checkpoint and the door copy")
  if (names_call(t, "wpe_ckrec_then_image_late") && fn != "ws_door_copy" && fn != "wpe_ckrec_then_image_late")
    hit("m", fn, "records a late copy outside the door copy")
}
# The return statements of the text T that do not match the regular expression OK_RE (in
# bad_returns), and how many there are in all (in all_returns): k2 reads what a function hands back.
function count_returns(t, ok_re,   rest, r) {
  rest = t; bad_returns = 0; all_returns = 0
  while (match(rest, /(^|[^A-Za-z0-9_])return([^A-Za-z0-9_][^;]*)?;/)) {
    r = substr(rest, RSTART, RLENGTH)
    rest = substr(rest, RSTART + RLENGTH)
    sub(/^.*return/, "return", r)
    all_returns++
    if (r !~ ok_re) bad_returns++
  }
}
# k2: a yes to a hosted request.  host_ev_permission hands back 0 or what host_cover_allowed_write
# gives (so every yes passes the copy); host_cover_allowed_write names the door and hands back the
# answer it was given; the event table has host_ev_permission as its permission member and
# host_ev_written as its last (k3); the answer goes out from one place.
function check_hosted_yes(fn, t,   table, items, n, rest, off, pos, asked, guard) {
  if (fn == "host_ev_permission") {
    asked = 0; guard = 0
    if (match(t, /=[ \t]*host_permission_answer[ \t]*\(/)) asked = RSTART
    if (match(t, /g_host_in_prompt[ \t]*=[ \t]*0/)) guard = RSTART
    if (asked == 0) hit("k2", fn, "never takes its answer from host_permission_answer")
    else if (guard > 0 && guard < asked) hit("k2", fn, "ends the guard (g_host_in_prompt = 0) before the answer and its copy")
    count_returns(t, "^return[ \t]+(0|ok)[ \t]*;")
    if (bad_returns > 0) hit("k2", fn, "returns an answer that is not 0 or ok")
    rest = t; off = 0
    while (match(rest, /(^|[^A-Za-z0-9_])return[ \t]+ok[ \t]*;/)) {
      pos = off + RSTART
      off += RSTART + RLENGTH - 1
      rest = substr(rest, RSTART + RLENGTH)
      if (asked > 0 && pos < asked) hit("k2", fn, "returns ok before it asks host_permission_answer")
    }
  }
  if (fn == "host_permission_answer") {
    count_returns(t, "^return[ \t]+(0|host_cover_allowed_write[ \t]*\\()")
    if (bad_returns > 0) hit("k2", fn, "returns an answer that did not pass through host_cover_allowed_write")
    if (all_returns - bad_returns == 0 || t !~ /return[ \t]+host_cover_allowed_write[ \t]*\(/)
      hit("k2", fn, "never returns through host_cover_allowed_write")
  }
  if (fn == "host_cover_allowed_write") {
    count_returns(t, "^return[ \t]+ok[ \t]*;")
    if (bad_returns > 0 || all_returns == 0) hit("k2", fn, "does not hand back the answer it was given (return ok)")
    if (!names_call(t, "wpe_ai_hosted_write_allowed")) hit("k2", fn, "does not name wpe_ai_hosted_write_allowed")
    else if (t !~ /(=|!|\(|,|&&|\|\||return)[ \t]*wpe_ai_hosted_write_allowed[ \t]*\(/)
      hit("k2", fn, "throws the answer of wpe_ai_hosted_write_allowed away")
  }
  if (match(t, /wpe_host_events[ \t]+[A-Za-z_][A-Za-z0-9_]*[ \t]*=[ \t]*\{[^}]*\}/)) {
    table = substr(t, RSTART, RLENGTH)
    sub(/^[^{]*\{/, "", table); sub(/\}.*$/, "", table)
    gsub(/[ \t]/, "", table)
    n = split(table, items, ",")
    if (n < 7 || items[6] != "host_ev_permission") hit("k2", fn, "the permission member of the event table is not host_ev_permission")
    if (n < 7 || items[7] != "host_ev_written") hit("k3", fn, "the last member of the event table is not host_ev_written")
  }
  if (base_name == "we_ai_host.c" && fn != "host_answer_permission") {
    rest = t
    while (match(rest, /(^|[^A-Za-z0-9_])host_answer_permission[ \t]*\(/)) {
      answer_calls++
      rest = substr(rest, RSTART + RLENGTH)
    }
  }
}
# k4: an engine told to write without asking.  In we_ai_host.c the one permission mode is the
# define HOST_MODE_ASK "manual", and the word after "--permission-mode" is that define; no flag
# that skips the asks.  In every we_ai file e_ai_cli_mode is only ever given WPE_AI_CLI_TEXTONLY.
# Not seen by any clause: the settings of the CLI itself (permissions.allow rules, its hooks) and a host
# command the user configured, which runs the flags its author wrote: those writes are caught by
# the review (J1, J3), not prevented.
function check_host_literals(fn, t,   u) {
  if (t ~ /dangerously-skip-permissions/) hit("k4", fn, "names a flag that lets the engine skip its permission asks")
  if (fn == "#define") {
    if (t ~ /(^|[^A-Za-z0-9_])HOST_MODE_[A-Z]+/ && t !~ /define[ \t]+HOST_MODE_ASK[ \t]+"manual"[ \t]*$/)
      hit("k4", fn, "a HOST_MODE_ define that is not HOST_MODE_ASK holding manual")
    return
  }
  u = t
  gsub(/"--permission-mode"[ \t]*;[ \t]*argv[ \t]*\[[^]]*\][ \t]*=[ \t]*HOST_MODE_ASK[ \t]*;/, "", u)
  if (u ~ /--permission-mode/) hit("k4", fn, "the word after --permission-mode is not HOST_MODE_ASK")
}
function check_cli_mode(fn, t,   rest, v) {
  rest = t
  while (match(rest, /(^|[^A-Za-z0-9_])e_ai_cli_mode[ \t]*=[^=]/)) {
    v = substr(rest, RSTART + RLENGTH - 1)
    rest = substr(rest, RSTART + RLENGTH)
    if (v !~ /^[ \t]*WPE_AI_CLI_TEXTONLY([^A-Za-z0-9_]|$)/)
      hit("k4", fn, "gives e_ai_cli_mode something but WPE_AI_CLI_TEXTONLY")
  }
}
BEGIN {
  blank_incom = 0; total = 0; answer_calls = 0
  fill_set(A_SET, a_names); fill_set(E_SET, e_names); fill_set(C_SET, c_names)
  fill_set(RC_SET, row_callers); fill_set(CC_SET, cmp_callers)
  fill_set(CMP_SET, "strcmp strncmp memcmp strcasecmp strncasecmp bcmp")
  fill_set(X_SET, x_names); fill_set(KC_SET, kind_callers)
  is_ck_or_ws = (is_ws + 0) || (is_ck + 0) || (is_hdr + 0)
  fill_set(EL_SET,"readdir opendir fdopendir scandir nftw ftw fts_open glob wpe_read_folder")
  fill_set(T_SET, t_names); fill_set(TD_SET, t_deciders); fill_set(TB_SET, t_banned)
  fill_set(SCALAR_SET, "unsigned signed int long short char size_t ssize_t time_t mode_t pid_t uid_t gid_t off_t double float volatile sig_atomic_t uint8_t uint16_t uint32_t uint64_t int8_t int16_t int32_t int64_t")
}
{
  total++
  was = blank_incom
  lit[total] = blank_c($0, 1)
  now = blank_incom
  blank_incom = was
  code[total] = blank_c($0, 2)
  blank_incom = now
}
END {
  fname = "-"
  for (i = 1; i <= total; i++) {
    line = code[i]
    if (line ~ /^[ \t]*#[ \t]*define[ \t]/) {
      body = line
      lbody = lit[i]
      while (body ~ /\\[ \t]*$/ && i < total) {
        sub(/\\[ \t]*$/, "", body)
        i++
        body = body " " code[i]
        lbody = lbody " " lit[i]
      }
      check_define(body, i)
      check_literals("#define", lbody)
      continue
    }
    if (line ~ /^[ \t]*#/) continue
    if (is_header(line)) { fname = header_name(line); defined[fname] = 1 }
    ftext[fname] = ftext[fname] " " line
    flit[fname] = flit[fname] " " lit[i]
    if (is_ws) check_file_scope(line)
    if (is_ws && line ~ /typedef[ \t]+struct/ && line ~ /ws_change[ \t]*;/) {
      norm = line
      gsub(/[ \t]+/, " ", norm)
      sub(/^ /, "", norm)
      sub(/ $/, "", norm)
      if (norm != ws_struct) hit("c", "-", "struct ws_change has members other than its four")
    }
  }
  for (fn in ftext) {
    walk_names(fn, ftext[fn])
    check_literals(fn, flit[fn])
    if (is_ws && fn != "ws_add_change" && ftext[fn] ~ /(\.|->)[ \t]*kind[ \t]*=[^=]/)
      hit("c", fn, "the member kind is written outside ws_add_change")
    if (is_ck && !(fn in CC_SET) &&
        (ftext[fn] ~ /\*[ \t]*[A-Za-z_][A-Za-z0-9_]*[ \t]*(==|!=)[ \t]*\*[ \t]*[A-Za-z_]/ ||
         ftext[fn] ~ /[A-Za-z_][A-Za-z0-9_]*[ \t]*\[[^]]*\][ \t]*(==|!=)[ \t]*[A-Za-z_][A-Za-z0-9_]*[ \t]*\[/))
      hit("i", fn, "compares characters of two paths outside the functions that order and look up paths")
    if (is_any_c && ftext[fn] ~ /\([ \t]*void[ \t]*\)[ \t]*wpe_ckrec_/)
      hit("g", fn, "a result of the owner is thrown away with a (void) cast")
    if (is_ai && !is_hdr) {
      check_door_calls(fn, ftext[fn])
      check_image_owners(fn, ftext[fn])
      check_hosted_yes(fn, ftext[fn])
      check_cli_mode(fn, ftext[fn])
    }
    if (is_ws) check_restored_text(fn, ftext[fn])
    if (is_ck && (fn == "ck_emit_present" || fn == "ck_emit_then_names")) {
      if (ftext[fn] ~ /(->|\.)[ \t]*(ignored|hidden)([^A-Za-z0-9_]|$)/)
        hit("n", fn, "reads the member ignored or hidden: ask ck_is_own_name and ck_is_quiet")
      if (ftext[fn] !~ /ck_is_quiet[ \t]*\(/)
        hit("n", fn, "does not ask ck_is_quiet whether a name was written")
    }
  }
  if (answer_calls > 1) hit("k2", "-", "the hosted answer goes out from more than one place (host_answer_permission)")
  split(need_here, needh, " ")
  for (k in needh) if (!(needh[k] in defined)) printf "BLIND|%s|%s is not defined: the clause is blind\n", base_name, needh[k]
  if (is_ck) {
    split(need_ck, needc, " ")
    for (k in needc) if (!(needc[k] in defined)) printf "BLIND|%s|%s is not defined: the clause is blind\n", base_name, needc[k]
  }
  if (is_ws) {
    split(need_ws, need, " ")
    for (k in need) if (!(need[k] in defined)) printf "BLIND|%s|%s is not defined: the clause is blind\n", base_name, need[k]
  }
  for (fn in defined)
    if (has_body(fn)) {
      printf "DEF|%s|%s\n", base_name, fn
      printf "PRIMS|%s|%s|%d\n", base_name, fn, prims[fn] + 0
    }
}
'

# scan_file FILE - the scanner on one file, with the sets of names the clauses use.  Its answer depends on
# the file's name and bytes alone, so it is made once for each: a canary plants one or two files in a copy
# of the tree, and scanning the other 150 again for each of them was most of the script's time.
scan_file() {
  path=$1
  mkdir -p "$WORK/scanned"
  set -- $(cksum < "$path")
  memo=$WORK/scanned/${path##*/}.$1-$2
  if [ ! -f "$memo" ]; then
    scan_file_now "$path" > "$memo.new" && mv "$memo.new" "$memo"
  fi
  cat "$memo"
}

# scan_file_now FILE - the scan itself.
scan_file_now() {
  path=$1
  file=${path##*/}
  case $file in
    we_ai_ws.c) is_ws=1; is_ck=0; ab=1 ;;
    we_ai_ckrec.c) is_ws=0; is_ck=1; ab=1 ;;
    *.h) is_ws=0; is_ck=0; ab=1 ;;
    *) is_ws=0; is_ck=0; ab=0 ;;
  esac
  is_hdr=0; is_ai=0
  need_here=
  case $file in
    we_ai_ui.c) need_here="host_ev_permission host_permission_answer host_cover_allowed_write host_ev_written" ;;
    we_ai_host.c) need_here="host_argv host_answer_permission" ;;
  esac
  case $file in *.h) is_hdr=1 ;; esac
  case $file in we_ai*) is_ai=1 ;; esac
  awk -v base_name="$file" -v is_ws=$is_ws -v is_ck=$is_ck -v scope_ab=$ab -v is_hdr=$is_hdr \
      -v is_ai=$is_ai -v x_names="$X_NAMES" -v kind_callers="$KIND_CALLERS" -v words_last="$WORDS_LAST" \
      -v is_any_c=$is_ai \
      -v a_names="$A_NAMES" -v e_names="$E_NAMES" -v c_names="$C_NAMES" \
      -v git_verbs="$GIT_VERBS" -v row_callers="$ROW_CALLERS" -v cmp_callers="$CMP_CALLERS" \
      -v file_scope_ok="$FILE_SCOPE_ALLOWED" -v words="$WORDS" -v ws_struct="$WS_STRUCT" \
      -v t_names="$T_NAMES" -v t_deciders="$T_DECIDERS" -v t_banned="$T_DECIDER_BANNED" \
      -v need_ws="ws_add_change ws_rows_of_verdict ws_rows_of_edit ws_changes_from_gitdiff ws_row_of_unread_git_edit wpe_ai_write_judged_file wpe_ai_hosted_write_allowed ws_hosted_keep ws_revert_path ws_door_copy ws_checkpoint_snapshot ws_restore_git ws_git_restored_text" \
      -v need_ck="ck_emit_present ck_emit_then_names ck_is_quiet ck_is_own_name wpe_ckrec_old_text" \
      -v need_here="$need_here" \
      "$BLANK_C$SCAN_AWK" "$path"
}

# The closure of the removing, renaming and walking calls over the functions of
# the we_ai files: a function of another file that does one of them, and every
# function that calls such a function, is named where we_ai_ws.c or
# we_ai_ckrec.c calls it.  Reads the DIR and EDGE lines of every file.
CLOSURE_AWK='
BEGIN {
  FS = "|"
  while ((getline line < leaf_file) > 0) {
    if (line ~ /^#/ || line ~ /^[ \t]*$/) continue
    n = split(line, f, "|")
    if (n != 5) continue
    split(f[2], cf, ":")
    if (cf[1] == "leaf") { leaf[cf[2]] = 1; leaf_in[cf[2]] = f[1]; leaf_n[cf[2]] = f[3] + 0; leaf_row[cf[2]] = line }
  }
}
$1 == "PRIMS" { prim_n[$2 SUBSEP $3] = $4 + 0 }
$1 == "DIR" { reach[$2 SUBSEP $4] = 1; dirfile[$2 SUBSEP $4] = $3; sets[$2] = 1 }
$1 == "EDGE" { nedge++; efile[nedge] = $2; ecaller[nedge] = $3; ecallee[nedge] = $4; defined_in[$3] = $2 }
$1 == "DEF" { defined_in[$3] = $2 }
END {
  # A leaf row names the file that defines the function, and its count is how
  # many removing or exec calls the function names directly: exact, and it may
  # only fall.  A leaf must not hide a removal added to its own body.
  for (lf in leaf) {
    if (!(lf in defined_in)) { printf "PROBLEM|leaf %s: no scanned file defines it: %s\n", lf, leaf_row[lf]; continue }
    if (defined_in[lf] != leaf_in[lf]) {
      printf "PROBLEM|leaf %s: the row names %s but it is defined in %s: %s\n", lf, leaf_in[lf], defined_in[lf], leaf_row[lf]
      continue
    }
    got = prim_n[defined_in[lf] SUBSEP lf] + 0
    if (got > leaf_n[lf])
      printf "PROBLEM|leaf %s names %d removing or exec call(s) in its own body, its row allows %d\n", lf, got, leaf_n[lf]
    else if (got < leaf_n[lf])
      printf "PROBLEM|stale allow line (the leaf names %d such call(s) now): %s\n", got, leaf_row[lf]
  }
  do {
    changed = 0
    for (e = 1; e <= nedge; e++)
      for (s in sets)
        if (((s SUBSEP ecallee[e]) in reach) && (ecallee[e] in defined_in) && !((s SUBSEP ecaller[e]) in reach) &&
            !(ecallee[e] in leaf)) {
          reach[s SUBSEP ecaller[e]] = 1; changed = 1
        }
  } while (changed)
  for (e = 1; e <= nedge; e++) {
    if (efile[e] != "we_ai_ws.c" && efile[e] != "we_ai_ckrec.c") continue
    callee = ecallee[e]
    if (!(callee in defined_in) || defined_in[callee] == efile[e]) continue
    if (defined_in[callee] == "we_ai_ckrec.c" || defined_in[callee] == "we_read.c") continue   # the owners may walk
    for (s in sets)
      if ((s SUBSEP callee) in reach && (callee in leaf)) {
        if (!(callee in leaf_used)) { leaf_used[callee] = 1; printf "LEAF|%s\n", callee }
      }
      else if ((s SUBSEP callee) in reach && !((efile[e] "|" ecaller[e] "|" s "|" callee) in done)) {
        done[efile[e] "|" ecaller[e] "|" s "|" callee] = 1
        printf "HIT|%s|%s|%s|closure: calls %s (%s), which removes, renames or walks\n", s, efile[e], ecaller[e], callee, defined_in[callee]
      }
  }
}
'

# reduce_hits ALLOW - the HIT lines on stdin against the allow file: a hit with
# no line, or more hits than a line allows, is an offender; a line that allows
# more than there are hits (or a function nobody names) is stale.  Prints the
# offences.
reduce_hits() {
  allow=$1
  awk -F'|' -v allow_file="$allow" '
    BEGIN {
      while ((getline line < allow_file) > 0) {
        if (line ~ /^#/ || line ~ /^[ \t]*$/) continue
        n = split(line, f, "|")
        if (n != 5) { printf "check-checkpoint-record: allow line is not file|clause:function|count|pass|reason: %s\n", line; continue }
        split(f[2], cf, ":")
        if (cf[1] == "leaf") continue
        key = cf[1] "|" f[1] "|" cf[2]
        allowed[key] = f[3] + 0
        allow_line[key] = line
      }
    }
    $1 == "HIT" {
      key = $2 "|" $3 "|" $4
      count[key]++
      what[key, count[key]] = $5
    }
    END {
      for (key in count) {
        a = (key in allowed) ? allowed[key] : 0
        if (count[key] > a) {
          split(key, kp, "|")
          for (i = a + 1; i <= count[key]; i++)
            printf "%s: %s: %s: %s\n", toupper(kp[1]), kp[2], kp[3], what[key, i]
        }
        else if (count[key] < a) printf "check-checkpoint-record: stale allow line (the count fell to %d): %s\n", count[key], allow_line[key]
      }
      for (key in allowed)
        if (!(key in count)) printf "check-checkpoint-record: stale allow line (nothing is named any more): %s\n", allow_line[key]
    }'
}

# stale_leaves ALLOW USED - a leaf the allow file declares that the checkpoint's
# code no longer calls (or that no longer reaches a removing call) is stale.
stale_leaves() {
  awk -F'|' -v used_file="$2" '
    BEGIN { while ((getline u < used_file) > 0) used[u] = 1 }
    /^#/ || /^[ \t]*$/ { next }
    { split($2, cf, ":")
      if (cf[1] == "leaf" && !(cf[2] in used))
        printf "check-checkpoint-record: stale leaf (no call of it from the checkpoint reaches a removing call): %s\n", $0 }' "$1"
}

# src_scan DIR TESTC ALLOW - the source half on a folder; prints the offences.
src_scan() {
  dir=$1; testc=$2; allow=$3
  : > "$WORK/scan.all"
  for path in "$dir"/we_ai*.c "$dir"/we_ai*.h; do
    [ -f "$path" ] || continue
    scan_file "$path" >> "$WORK/scan.all"
  done
  # every other product source takes part in the closure only: its functions
  # are the helpers a call from the checkpoint may go through
  for path in "$dir"/*.c; do
    [ -f "$path" ] || continue
    case ${path##*/} in we_ai*) continue ;; esac
    scan_file "$path" | grep -E '^(EDGE|DIR|DEF|PRIMS)\|' >> "$WORK/scan.all"
  done
  for need in we_ai_ws.c we_ai_ckrec.c we_ai_ckrec.h; do
    [ -f "$dir/$need" ] || echo "check-checkpoint-record: $dir/$need is not there: the scan is blind"
  done
  grep '^BLIND|' "$WORK/scan.all" | sed 's/^BLIND|//; s/|/: /'
  grep '^HIT|' "$WORK/scan.all" > "$WORK/scan.hits"
  awk -v leaf_file="$allow" "$CLOSURE_AWK" "$WORK/scan.all" > "$WORK/scan.closure"
  grep '^HIT|' "$WORK/scan.closure" >> "$WORK/scan.hits"
  grep '^LEAF|' "$WORK/scan.closure" | cut -d'|' -f2 > "$WORK/scan.leaves"
  grep '^PROBLEM|' "$WORK/scan.closure" | cut -d'|' -f2- | awk '{ print "check-checkpoint-record: " $0 }'
  reduce_hits "$allow" < "$WORK/scan.hits" | sort
  stale_leaves "$allow" "$WORK/scan.leaves"
  enum_scan "$dir" "$testc"
}

# ---- clause h: every state has words and a test -----------------------------

# enum_names HEADER ENUMTYPE - the enumerators of one enum of the owner's header.
enum_names() {
  awk "$BLANK_C"'
    { line = blank_c($0, 2) }
    line ~ /typedef[ \t]+enum[ \t]*\{/ { inside = 1; list = ""; sub(/^.*\{/, "", line) }
    inside {
      rest = line
      while (match(rest, /WPE_CK_[A-Z_]+/)) { list = list " " substr(rest, RSTART, RLENGTH); rest = substr(rest, RSTART + RLENGTH) }
      if (line ~ /\}/) {
        name = line; sub(/^.*\}[ \t]*/, "", name); sub(/[ \t]*;.*$/, "", name)
        if (name == want) all = all list
        inside = 0
      }
    }
    END { print all }' want="$2" "$1"
}

# fn_body FILE NAME - the text of one function, from its header to the closing
# brace at column 0, comments and literals blanked.
fn_body() {
  awk "$BLANK_C"'
    { line = blank_c($0, 2) }
    line ~ /^[A-Za-z_]/ && line ~ /\(/ && line !~ /;[ \t]*$/ {
      head = line; sub(/\(.*/, "", head); sub(/[^A-Za-z0-9_]+$/, "", head); k = split(head, p, /[^A-Za-z0-9_]+/)
      infn = (p[k] == want)
    }
    infn { print line }
    infn && line ~ /^\}/ { infn = 0 }' want="$2" "$1"
}

# switch_check CFILE ENUM_LIST FUNCTION... - every enumerator has a case in each
# function, and no function has a default.
switch_check() {
  cfile=$1; enums=$2; shift 2
  for fn in "$@"; do
    fn_body "$cfile" "$fn" > "$WORK/body.txt"
    if [ ! -s "$WORK/body.txt" ]; then
      echo "H: ${cfile##*/}: $fn is not defined: the clause is blind"
      continue
    fi
    # One pass for all the enumerators: a tr and a grep for each of them, for each function and canary,
    # was some 11000 process starts.
    awk -v enums="$(echo $enums)" -v file="${cfile##*/}" -v fn="$fn" '
      { flat = flat $0 " " }
      END {
        n = split(enums, e, " ")
        for (k = 1; k <= n; k++)
          if (flat !~ ("case[ \t\r]+" e[k] "[ \t\r]*:")) print "H: " file ": " fn " has no case for " e[k]
        if (flat ~ /default[ \t\r]*:/)
          print "H: " file ": " fn " has a default: an enumerator added later would pass unseen"
      }' "$WORK/body.txt"
  done
}

enum_scan() {
  dir=$1; testc=$2
  [ -f "$dir/we_ai_ckrec.h" ] && [ -f "$dir/we_ai_ckrec.c" ] || return 0
  kinds=$(enum_names "$dir/we_ai_ckrec.h" WpeCkVerdictKind)
  whys=$(enum_names "$dir/we_ai_ckrec.h" WpeCkWhy)
  olds=$(enum_names "$dir/we_ai_ckrec.h" WpeCkOld)
  [ -n "$kinds" ] && [ -n "$whys" ] && [ -n "$olds" ] ||
    { echo "H: we_ai_ckrec.h: WpeCkVerdictKind, WpeCkWhy or WpeCkOld not found: the clause is blind"; return 0; }
  switch_check "$dir/we_ai_ckrec.c" "$kinds" wpe_ckrec_row_text wpe_ckrec_sentence wpe_ckrec_kind_is_kept wpe_ckrec_kind_is_gone
  switch_check "$dir/we_ai_ckrec.c" "$whys" ck_why_words ck_why_word wpe_ckrec_note_sentence
  switch_check "$dir/we_ai_ckrec.c" "$olds" wpe_ckrec_kept_sentence
  if [ ! -f "$testc" ]; then
    echo "H: $testc is not there: no state has a test"
    return 0
  fi
  awk "$BLANK_C"'{ print blank_c($0, 2) }' "$testc" > "$WORK/test.code"
  for en in $kinds $whys $olds; do
    [ "$en" = WPE_CK_WHY_NONE ] && continue
    grep -q -w "$en" "$WORK/test.code" || echo "H: $(basename "$testc"): $en is not in a row: a state with no test"
  done
}

# ---- the object half ---------------------------------------------------------

# object_imports OBJECT - the calls OBJECT imports, as the C source names them:
# NetBSD's versioned spelling (__readdir30) also reads as the call it stands
# for (readdir), through the one table in tests/objsyms.sh, so the canary and
# the names this check refuses are seen on every system.
object_imports() {
  "$NMTOOL" -u "$1" 2>/dev/null | nm_undefined_source_names |
    awk "$OBJSYMS_AWK_LIB"'{ print; s = objsyms_source_name($0); if (s != $0) print s }'
}

# a_object_scan OBJECT... - who imports a removing or renaming call, read from
# the objects.  The owner's own canaries are seen or reported, never passed over.
a_object_scan() {
  seen_ck=0
  for obj in "$@"; do
    base=$(basename "$obj")
    base=${base#we-}
    if [ ! -f "$obj" ]; then echo "O: object $obj not found (build before the check)"; continue; fi
    object_imports "$obj" > "$WORK/obj.imports"
    case $base in
      we_ai_ckrec.o)
        seen_ck=1
        grep -qx readdir "$WORK/obj.imports" ||
          echo "O: canary: readdir not seen in we_ai_ckrec.o (LTO objects, wrong nm, or an empty object list)"
        for sym in $A_NAMES; do
          grep -qx "$sym" "$WORK/obj.imports" && echo "O: we_ai_ckrec.o imports $sym: the record removes and renames nothing"
        done ;;
      we_ai_ws.o)
        grep -qx realpath "$WORK/obj.imports" ||
          echo "O: canary: realpath not seen in we_ai_ws.o (LTO objects, wrong nm, or an empty object list)"
        for sym in $A_NAMES; do
          grep -qx "$sym" "$WORK/obj.imports" || continue
          [ "$sym" = unlink ] && grep -q "^we_ai_ws.c|a:[A-Za-z0-9_]*|[1-9]" "$ALLOW" 2> /dev/null && continue
          echo "O: we_ai_ws.o imports $sym and the allow file lists no use of it"
        done ;;
    esac
  done
  [ $seen_ck -eq 1 ] || echo "O: canary: we_ai_ckrec.o is not among the objects (an empty object list)"
}

SKIPPED=
real_objects() {
  if [ -z "$OBJECTS" ]; then
    SKIPPED="$SKIPPED the object half of the real tree not run (no object list: ONE_OWNER_OBJECTS or arguments);"
  elif [ "$NMTOOL" = ":" ] || ! command -v "$NMTOOL" > /dev/null 2>&1; then
    SKIPPED="$SKIPPED the object half of the real tree not run (no nm: $NMTOOL);"
  else
    a_object_scan $OBJECTS
  fi
}

# ---- the fixtures of the canaries ---------------------------------------------
#
# A clean tree holds the functions the clauses read, in their right shape, with
# marker lines (a comment that names the place).  A canary replaces a marker by
# an offender and the scan must name it, in a message that holds a word.

emit_ws_clean() {
  cat <<'EOF'
#include "we_ai_ckrec.h"
/* quiet in a comment: "[AI] new file", ALL changes reverted, unlink( and rm -f, readdir( */
typedef struct { char *path; int line; char *text; WpeCkVerdictKind kind; } ws_change;
static char **ck_dirs;    static int ck_dirs_n;
static char **ck_mode_paths;
static WpeCkRecord *ck_rec;
static int ck_n;
static char ck_leaf[96];
static int ws_gitq_started[4];
static const char *ws_names[] = { "a", "b" };
/* static WpeCkRecord *ck_in_a_comment;  a declaration in a comment is no declaration */
/*PLANT:fs*/
static long ws_now_ms(void)
{
 return CLOCK_MONOTONIC;
}
static int ws_door_old_text(void)
{
 /*PLANT:door_old*/
 return 0;
}
static int ws_git_restored_text(void)
{
 return 0;
}
static int ws_restore_git(void)
{
 ws_git_restored_text();   /*PLANT:restore_ask*/
 /*PLANT:restore_body*/
 return 0;
}
static void ws_add_change(ws_change **c, int *n, int *cap, const char *path, int line, const char *text, WpeCkVerdictKind kind)
{
 (*c)[*n].kind = kind;
}
static void ws_rows_of_verdict(ws_change **c, int *n, int *cap, const WpeCkVerdict *v)
{
 ws_add_change(c, n, cap,
               "p", 1, "t", v->kind);
}
static void ws_rows_of_edit(ws_change **c, int *n, int *cap)
{
 ws_add_change(c, n, cap, "p", 1, "t", WPE_CK_STAYED);
}
static void ws_changes_from_gitdiff(ws_change **c, int *n, int *cap)
{
 ws_add_change(c, n, cap, "p", 1, "t", WPE_CK_STAYED);
}
static void ws_row_of_unread_git_edit(ws_change **c, int *n, int *cap)
{
 ws_add_change(c, n, cap, "p", 1, "t", WPE_CK_STAYED);
}
int wpe_ai_scope_files(void)
{
 DIR *d = wpe_read_folder("x", 0, 0);
 struct dirent *de = readdir(d);
 return de != 0;
}
static int ws_take_away_snapshot(const char *p)
{
 return unlink(p);
}
static int ws_revert_command(char *cmd, int sz)
{
 return snprintf(cmd, sz, "cd %s && rm -f -- %s 2>&1", "a", "b");
}
static void ws_git_ok(void)
{
 run("cd %s && git --literal-pathspecs show %s", "x");
 ws_git_list("ls-files -z -- .");
 run("git %s", "x");
 wpe_write_leaf_ok("x");
 wpe_write_wrap("x");
}
int wpe_ai_write_judged_file(void)
{
 /*PLANT:before_door*/
 wpe_ai_checkpoint_before_write();   /*PLANT:door_call*/
 ws_write_plan();   /*PLANT:plan_call*/
 return wpe_write_save_text();
}
static int ws_hosted_keep(void)
{
 return wpe_write_keep_old_text(0, 0, 0, 0);   /*PLANT:keep_call*/
}
int wpe_ai_hosted_write_allowed(void)
{
 WpeAiDoor door;
 /*PLANT:hosted_first*/
 wpe_ai_checkpoint_before_write();   /*PLANT:hosted_door*/
 if (door.stopped) return 0;   /*PLANT:hosted_stop*/
 ws_write_plan();   /*PLANT:hosted_plan*/
 return ws_hosted_keep();   /*PLANT:hosted_keep*/
}
static void ws_write_plan(void)
{
 int f = WPE_WRITE_OLD_TEXT_HELD | WPE_WRITE_BACKUP_WHOLE_NAME | WPE_WRITE_BACKUP_REQUIRED;   /*PLANT:plan_flags*/
 wpe_ckrec_kept_is();   /*PLANT:plan_kept*/
}
static int ws_revert_path(void)
{
 int image;
 /*PLANT:revert_first*/
 if (wpe_ckrec_may_restore(0, 0, &image)) return 0;   /*PLANT:may_restore*/
 return ck_mode == 1;
}
static void ws_door_copy(void)
{
 ws_take_before_image();
 wpe_ckrec_then_image_late();
}
static void ws_checkpoint_snapshot(void)
{
 ws_take_before_image();
 ck_mode = 2;
}
static void ws_other(void)
{
 /*PLANT:body*/
}
/*PLANT:file*/
EOF
}

emit_other_clean() {
  cat <<'EOF'
static int other_clean(void) { return 0; }
/*PLANT:other*/
EOF
}

emit_ui_clean() {
  cat <<'EOF'
static void host_ev_text(void) { }
static void host_ev_tool(void) { }
static void host_ev_file(void)
{
 e_ai_cli_mode = WPE_AI_CLI_TEXTONLY;
 if (e_ai_cli_mode == WPE_AI_CLI_AUTO) return;
}
static int host_cover_allowed_write(void)
{
 int ok = 1;
 if (ok && !wpe_ai_hosted_write_allowed(0, 0, 0, 0))   /*PLANT:cover_door*/
  ok = 0;
 /*PLANT:cover_body*/
 return ok;
}
static int host_permission_answer(void)
{
 int ok = 1;
 /*PLANT:answer_body*/
 if (ok < 0) return 0;
 return host_cover_allowed_write(0, 0, 0, 0, ok);   /*PLANT:answer_return*/
}
static int host_ev_permission(void)
{
 int ok = 1;
 /*PLANT:perm_body*/
 if (ok < 0) return 0;
 g_host_in_prompt = 1;
 ok = host_permission_answer(0, 0, 0, 0, 0);   /*PLANT:perm_answer*/
 g_host_in_prompt = 0;
 return ok;   /*PLANT:perm_return*/
}
static void host_ev_written(void)
{
 wpe_ai_checkpoint_wrote();   /*PLANT:written_call*/
}
static const wpe_host_events g_host_ev = {
 host_ev_text, host_ev_tool, host_ev_file, host_ev_notice, host_ev_result,
 host_ev_permission, host_ev_written   /*PLANT:events*/
};
EOF
}

emit_host_clean() {
  cat <<'EOF'
#define HOST_MODE_ASK   "manual"   /*PLANT:mode_define*/
/*PLANT:host_define*/
static void host_answer_permission(void) { }
static void host_argv(void)
{
 argv[a++] = "--permission-mode";
 argv[a++] = HOST_MODE_ASK;   /*PLANT:mode_value*/
 /*PLANT:host_body*/
}
static void host_handle_line(void)
{
 host_answer_permission();   /*PLANT:answer*/
}
EOF
}

emit_product_clean() {
  cat <<'EOF'
static int product_clean(void) { return 0; }
void wpe_write_leaf_ok(const char *p)
{
 unlink(p);
 /*PLANT:leafbody*/
}
void wpe_write_wrap(const char *p) { wpe_write_leaf_ok(p); }
/*PLANT:nonai*/
EOF
}

emit_ck_clean() {
  cat <<'EOF'
static int ck_locate(const char *a, const char *b)
{
 return strcmp(a, b);
}
static int ck_maybe_copy(const WpeSeen *s)
{
 return (int)wpe_seen_size(s);
}
static int ck_other(void)
{
 /*PLANT:ck_body*/
 return 0;
}
static int ck_old_by_own(void)
{
 /*PLANT:ck_old*/
 return 0;
}
int wpe_ckrec_old_text(void)
{
 /*PLANT:old_text*/
 return 0;
}
int wpe_ckrec_kept_sentence(WpeCkOld why)
{
 switch (why) {
 case WPE_CK_OLD_NOTHING: return 0;
 case WPE_CK_OLD_HELD: return 1;    /*PLANT:case_old*/
 }
 /*PLANT:switch_old_tail*/
 return 0;
}
static int ck_is_own_name(const CkEntry *e)
{
 return e->hidden;
}
static int ck_is_quiet(WpeCkRecord *r, const CkEntry *e)
{
 return e->ignored && r != 0;
}
static int ck_emit_present(WpeCkRecord *r, const CkEntry *e)
{
 if (ck_is_own_name(e) || ck_is_quiet(r, e)) return 0;
 /*PLANT:ck_emit_present*/
 return 1;
}
static int ck_emit_then_names(WpeCkRecord *r, const CkEntry *t)
{
 if (ck_is_quiet(r, t)) return 0;   /*PLANT:ck_quiet_call*/
 /*PLANT:ck_emit_then*/
 return 1;
}
const char *wpe_ckrec_row_text(const WpeCkVerdict *v)
{
 switch (v->kind) {
 case WPE_CK_STAYED: return 0;
 case WPE_CK_CREATED: return "a";
 case WPE_CK_MOVED: return "b";    /*PLANT:case_moved*/
 }
 /*PLANT:switch_tail*/
 return 0;
}
int wpe_ckrec_sentence(char *out, int n, const WpeCkVerdict *v)
{
 switch (v->kind) {
 case WPE_CK_STAYED: case WPE_CK_CREATED: return 0;
 case WPE_CK_MOVED: return 1;
 }
 return 0;
}
int wpe_ckrec_kind_is_kept(WpeCkVerdictKind kind)
{
 switch (kind) {
 case WPE_CK_MOVED: return 1;
 case WPE_CK_STAYED: case WPE_CK_CREATED: return 0;
 }
 return 0;
}
int wpe_ckrec_kind_is_gone(WpeCkVerdictKind kind)
{
 switch (kind) {
 case WPE_CK_MOVED: return 1;
 case WPE_CK_STAYED: case WPE_CK_CREATED: return 0;
 }
 return 0;
}
static const char *ck_why_words(WpeCkWhy why)
{
 switch (why) {
 case WPE_CK_WHY_NONE: return "n";
 case WPE_CK_WHY_BOUND: return "b";
 }
 return "n";
}
static const char *ck_why_word(WpeCkWhy why)
{
 switch (why) {
 case WPE_CK_WHY_NONE: return "n";
 case WPE_CK_WHY_BOUND: return "b";
 }
 return "n";
}
int wpe_ckrec_note_sentence(char *out, int n, const WpeCkNote *note)
{
 switch (note->why) {
 case WPE_CK_WHY_NONE: break;
 case WPE_CK_WHY_BOUND: return 1;
 }
 return 0;
}
EOF
}

emit_hdr_clean() {
  cat <<'EOF'
typedef enum {
 WPE_CK_STAYED,            /* a comment */
 WPE_CK_CREATED,
 WPE_CK_MOVED
} WpeCkVerdictKind;
typedef enum { WPE_CK_WHY_NONE, WPE_CK_WHY_BOUND } WpeCkWhy;
typedef enum {
 WPE_CK_OLD_NOTHING,       /* a comment */
 WPE_CK_OLD_HELD
} WpeCkOld;
/*PLANT:hdr*/
EOF
}

emit_hdr2_clean() {
  cat <<'EOF'
static inline int words_clean(void) { return 0; }
/*PLANT:hdr2*/
EOF
}

emit_test_clean() {
  cat <<'EOF'
int kinds[] = { WPE_CK_STAYED, WPE_CK_CREATED, WPE_CK_WHY_BOUND };
int moved = WPE_CK_MOVED;    /*PLANT:tst_moved*/
int olds[] = { WPE_CK_OLD_NOTHING };
int old_held_row = WPE_CK_OLD_HELD;    /*PLANT:tst_old*/
EOF
}

emit_allow_clean() {
  cat <<'EOF'
# the fixture's allow file
we_ai_ws.c|e:wpe_ai_scope_files|2|keep|reads what the assistant may read
we_ai_ws.c|a:ws_take_away_snapshot|1|B|a created file is taken away
we_ai_ws.c|a:ws_revert_command|1|B|the git mode take-away
we_write.c|leaf:wpe_write_leaf_ok|1|keep|an owner entry point
# /*PLANT:allow*/
EOF
}

# plant_into DIR MARKER TEXT - DIR gets the clean fixtures, with the line that
# holds MARKER replaced by TEXT (\n is a line break; an empty TEXT deletes it).
plant_into() {
  dir=$1; marker=$2; text=$3
  rm -rf "$dir"; mkdir -p "$dir"
  for path in "$WORK/fx"/*; do
    file=$(basename "$path")
    awk -v m="/*PLANT:$marker*/" -v t="$text" '
      index($0, m) { if (t != "") print t; next }
      { print }' "$path" > "$dir/$file"
  done
}

# plant_more DIR MARKER TEXT - the same, in a folder already planted.
plant_more() {
  dir=$1; marker=$2; text=$3
  for path in "$dir"/*; do
    awk -v m="/*PLANT:$marker*/" -v t="$text" '
      index($0, m) { if (t != "") print t; next }
      { print }' "$path" > "$path.new" && mv "$path.new" "$path"
  done
}

canaries_run=0

# canary NAME MARKER TEXT WORD - the planted offender must be named, in a
# message that holds WORD.  canary2 plants a second marker first.
canary() {
  name=$1; marker=$2; text=$3; word=$4
  canaries_run=$((canaries_run + 1))
  plant_into "$WORK/fx-case" "$marker" "$text"
  case_scan "$name" "$word"
}
canary2() {
  name=$1; m1=$2; t1=$3; m2=$4; t2=$5; word=$6
  canaries_run=$((canaries_run + 1))
  plant_into "$WORK/fx-case" "$m1" "$t1"
  plant_more "$WORK/fx-case" "$m2" "$t2"
  case_scan "$name" "$word"
}
case_scan() {
  src_scan "$WORK/fx-case" "$WORK/fx-case/test_ai_ckrec.c" "$WORK/fx-case/fx.allow" > "$WORK/fx-case.out"
  grep -q -F "$2" "$WORK/fx-case.out" || problem "canary $1: not named with \"$2\" (the clause is blind)"
}

selftest() {
  mkdir -p "$WORK/fx"
  emit_ws_clean > "$WORK/fx/we_ai_ws.c"
  emit_other_clean > "$WORK/fx/we_ai_other.c"
  emit_ui_clean > "$WORK/fx/we_ai_ui.c"
  emit_host_clean > "$WORK/fx/we_ai_host.c"
  emit_product_clean > "$WORK/fx/we_write.c"
  emit_ck_clean > "$WORK/fx/we_ai_ckrec.c"
  emit_hdr_clean > "$WORK/fx/we_ai_ckrec.h"
  emit_hdr2_clean > "$WORK/fx/we_ai_words.h"
  emit_test_clean > "$WORK/fx/test_ai_ckrec.c"
  emit_allow_clean > "$WORK/fx/fx.allow"

  # The clean fixtures are quiet: the owner's own walk, an unlink with its
  # allow line, the words in a comment, a git verb of the allowed set.
  src_scan "$WORK/fx" "$WORK/fx/test_ai_ckrec.c" "$WORK/fx/fx.allow" > "$WORK/fx-clean.out"
  if [ -s "$WORK/fx-clean.out" ]; then
    problem "selftest: the clean fixtures are named (the clause is noisy):"
    cat "$WORK/fx-clean.out" >> "$WORK/problems"
  fi

  # a: the removing and renaming calls, and every way round them.
  canary a-call body ' unlink(p);' "call of unlink"
  canary a-remove body ' remove(p);' "call of remove"
  canary a-rename body ' rename(p, q);' "call of rename"
  canary a-rmdir body ' rmdir(p);' "call of rmdir"
  canary a-system body ' system(p);' "call of system"
  canary a-popen body ' popen(p, "r");' "call of popen"
  canary a-one-line fs 'static void one(char *p) { unlink(p); }' "unlink"
  canary a-knr fs 'static void kr_drop(p)\nchar *p;\n{ unlink(p); }' "unlink"
  canary a-split body ' unlink\n  (p);' "unlink"
  canary a-pointer fs 'static int (*kill_it)(const char *) = unlink;' "bare of unlink"
  canary a-define-alias fs '#define DROP unlink' "#define DROP names unlink"
  canary a-define-code fs '#define KILL(p) unlink(p)' "#define KILL holds code"
  canary a-over-allow body ' unlink(p);' "ws_other"
  canary a-adjacent-literals body ' run("r" "m -f -- %s", p);' "shell command that removes"
  canary a-adjacent-tab body ' run("cd x && r" "m\t-f %s", p);' "shell command that removes"
  canary a-find-delete body ' run("find . -delete");' "shell command that removes"
  canary a-git-clean body ' run("cd %s && git clean -f");' "shell command that removes"
  canary a-git-rm body ' run("git rm --cached x");' "shell command that removes"
  canary a-mv body ' run("cd d && mv a b");' "shell command that removes"
  canary a-git-verb body ' run("cd %s && git frobnicate x");' "git verb frobnicate"
  canary a-git-list-verb body ' ws_git_list("clean -f");' "asks git for clean"
  canary a-hidden-in-header hdr2 'static inline void hdr_drop(char *p) { unlink(p); }' "unlink"
  canary2 a-helper-elsewhere other 'static void ai_drop(const char *p) { unlink(p); }' body ' ai_drop("x");' "closure: calls ai_drop"
  canary2 a-helper-two-deep other 'static void ai_drop(const char *p) { unlink(p); }\nstatic void ai_wrap(const char *p) { ai_drop(p); }' body ' ai_wrap("x");' "closure: calls ai_wrap"
  canary2 a-helper-rename other 'static void ai_move(const char *p) { rename(p, p); }' body ' ai_move("x");' "closure: calls ai_move"

  # a, round two: a helper in a product file that is not a we_ai file, a raw
  # system call, the exec family, a lone program name.
  canary2 a-helper-product-file nonai 'static void wpe_write_copy_remove(const char *p) { unlink(p); }' body ' wpe_write_copy_remove("x");' "closure: calls wpe_write_copy_remove"
  canary2 a-exec-helper-in-ai-file other 'static void wpe_ai_plant_exec(void) { execlp("rm", "rm", "-f", "x", 0); }' body ' wpe_ai_plant_exec();' "closure: calls wpe_ai_plant_exec"
  canary2 a-depth-two-new-file nonai 'static void drop_it(const char *p) { unlink(p); }\nvoid wpe_new_public(const char *p) { drop_it(p); }' body ' wpe_new_public("x");' "closure: calls wpe_new_public"
  canary2 a-depth-three-new-file nonai 'static void drop_it(const char *p) { unlink(p); }\nstatic void mid_it(const char *p) { drop_it(p); }\nvoid wpe_new_top(const char *p) { mid_it(p); }' body ' wpe_new_top("x");' "closure: calls wpe_new_top"
  canary a-leaf-hides-a-removal leafbody ' if (p[0] == 0x2f) unlink(p);' "names 2 removing or exec call"
  canary a-leaf-hides-an-exec leafbody ' execlp("rm", "rm", "-f", p, 0);' "names 2 removing or exec call"
  canary2 a-leaf-file-mismatch nonai 'void wpe_plant_two_deep(const char *p) { unlink(p); }' allow 'we_fileop.c|leaf:wpe_plant_two_deep|1|keep|x' "defined in we_write.c"
  canary a-leaf-no-such-function allow 'we_write.c|leaf:wpe_plant_nowhere|0|keep|x' "no scanned file defines it"
  canary a-stale-leaf allow 'we_write.c|leaf:wpe_write_never_called|1|keep|x' "stale leaf"
  canary a-syscall body ' syscall(SYS_unlink, p);' "call of syscall"
  canary a-execlp body ' execlp("rm", "rm", "-f", p, 0);' "call of execlp"
  canary a-execvp body ' execvp(prog, argv);' "call of execvp"
  canary a-posix-spawn body ' posix_spawn(&pid, "/bin/rm", 0, 0, argv, 0);' "call of posix_spawn"
  canary a-lone-rm body ' char *argv[] = { "rm", p, 0 };' "shell command that removes"

  # b: the names owner.
  canary b-call body ' wpe_fileop_remove(p, &x, &y);' "call of wpe_fileop_remove"
  canary b-tree body ' wpe_fileop_remove_tree(p);' "call of wpe_fileop_remove_tree"
  canary b-pointer fs 'static int (*mover)(const char *) = wpe_fileop_move;' "bare of wpe_fileop_move"
  canary b-define fs '#define MOVE wpe_fileop_move' "#define MOVE names wpe_fileop_move"

  # c: no list of names of its own.
  canary c-is-new body ' int is_new = 1;' "is_new"
  canary c-renamed-list fs 'static char **ck_seen_names;' "ck_seen_names"
  canary c-old-list fs 'static char **ck_before;' "ck_before"
  canary c-ck-files body ' ck_files = 0;' "ck_files"
  canary c-struct-member fs 'typedef struct { char *path; int line; char *text; int fresh; WpeCkVerdictKind kind; } ws_change;' "struct ws_change"
  canary c-kind-write body ' c->kind = 1;' "kind is written outside ws_add_change"
  canary c-kind-write-dot body ' (*c)[0].kind = WPE_CK_CREATED;' "kind is written outside ws_add_change"

  canary c-char-array fs 'static char *seen_names[64];' "array of char pointers seen_names"
  canary c-char-array-plain fs 'char *seen_names[WS_MAX];' "array of char pointers seen_names"
  canary c-not-static-struct fs 'WsIdRow ws_wrote_plain[WS_MAX];' "ws_wrote_plain"
  # c, default deny: a table of any other shape is an offender until the allow list argues it.
  canary c-struct-pointer fs 'static WsIdRow *ws_wrote_list;' "ws_wrote_list"
  canary c-struct-pointer-two-spaces fs 'static WsIdRow  *ws_wrote_spaced;' "ws_wrote_spaced"
  canary c-struct-pointer-star-by-type fs 'static WsIdRow* ws_wrote_glued;' "ws_wrote_glued"
  canary c-typedef-pointer fs 'static ws_name_t *ws_wrote_typedef;' "ws_wrote_typedef"
  canary c-struct-array fs 'static WpeAiWaitScope ws_wrote_levels[8];' "ws_wrote_levels"
  canary c-struct-scalar fs 'static WpeRunHashes ws_wrote_hashes;' "ws_wrote_hashes"
  canary c-two-dimensions fs 'static char ws_wrote_names[8][64];' "ws_wrote_names"
  canary c-int-two-dimensions fs 'static int ws_wrote_grid[8][8];' "ws_wrote_grid"
  canary c-single-char-pointer fs 'static char *ws_wrote_one;' "ws_wrote_one"
  canary c-second-on-the-line fs 'static int ws_wrote_n; static char **ws_wrote_second;' "ws_wrote_second"
  canary c-comma-list fs 'static int ws_wrote_a, *ws_wrote_b;' "ws_wrote_b"
  canary c-anonymous-struct fs 'static struct {\n int n;\n} ws_wrote_anon;' "ws_wrote_anon"
  canary c-union-object fs 'static union {\n int i;\n} ws_wrote_union;' "ws_wrote_union"
  canary c-one-line-struct fs 'static struct { char *a; } ws_wrote_oneline;' "ws_wrote_oneline"
  canary c-enum-scalar fs 'static WsGitReply ws_wrote_reply;' "ws_wrote_reply"

  # t: no time in the decision.
  canary t-ctim body ' x = st.st_ctim;' "st_ctim"
  canary t-mtim body ' x = st.st_mtim;' "st_mtim"
  canary t-ctime body ' x = st.st_ctime;' "st_ctime"
  canary t-mtime body ' x = st.st_mtime;' "st_mtime"
  canary t-realtime body ' clock_gettime(CLOCK_REALTIME, &ts);' "CLOCK_REALTIME"
  canary t-realtime-coarse body ' clock_gettime(CLOCK_REALTIME_COARSE, &ts);' "CLOCK_REALTIME_COARSE"
  canary t-in-the-record ck_body ' x = st.st_ctim;' "st_ctim"
  canary t-clock-in-the-record ck_body ' clock_gettime(CLOCK_REALTIME, &ts);' "CLOCK_REALTIME"
  canary t-judge-in-the-door door_old ' wpe_seen_judge_untouched(a, b);' "wpe_seen_judge_untouched"
  canary t-seen-time-in-the-door door_old ' x = a->seen_ctime;' "seen_ctime"
  canary t-judge-in-the-record ck_old ' wpe_seen_judge(a, b);' "wpe_seen_judge"
  canary t-mtime-call-in-the-record old_text ' wpe_seen_mtime(s);' "wpe_seen_mtime"

  # d: where a row is made.
  canary d-call body ' ws_add_change(c, n, cap, "p", 1, "t", WPE_CK_CREATED);' "outside the places a row is made"
  canary d-pointer body ' void (*add)(void) = ws_add_change;' "bare of ws_add_change"
  canary d-define fs '#define ADD ws_add_change' "#define ADD names ws_add_change"

  # e: one walk.
  canary e-readdir body ' readdir(d);' "call of readdir"
  canary e-opendir body ' opendir(p);' "call of opendir"
  canary e-fdopendir body ' fdopendir(1);' "call of fdopendir"
  canary e-scandir body ' scandir(p, 0, 0, 0);' "call of scandir"
  canary e-nftw body ' nftw(p, 0, 1, 0);' "call of nftw"
  canary e-glob body ' glob(p, 0, 0, 0);' "call of glob"
  canary e-read-folder body ' wpe_read_folder(p, 0, 0);' "call of wpe_read_folder"
  canary e-entry-look body ' wpe_read_entry_look(d, "x", 0);' "call of wpe_read_entry_look"
  canary e-pointer fs 'static void *walker = readdir;' "bare of readdir"
  canary e-define fs '#define WALK opendir' "#define WALK names opendir"
  canary2 e-helper-elsewhere other 'static void ai_walk(const char *p) { opendir(p); }' body ' ai_walk("x");' "closure: calls ai_walk"

  canary e-shell-find body ' run("cd %s && find . -type f", q);' "shell walk"
  canary e-shell-ls body ' run("ls -R");' "shell walk"

  # f: the words are the owner's.
  canary f-helper-in-another-file other 'static void say_last(void) { puts("ALL changes reverted to the checkpoint"); }' "words ALL changes reverted"
  canary f-helper-sentence other 'static void say_it(void) { puts("moved by the run: x"); }' "words moved by the run"
  canary f-new-file body ' say("[AI] new file");' "words [AI] new file"
  canary f-split body ' say("[AI] new " "file");' "words [AI] new file"
  canary f-removed body ' say("[AI] removed");' "words [AI] removed"
  canary f-changed-no-copy body ' say("[AI] changed, no copy");' "words [AI] changed, no copy"
  canary f-changed-during body ' say("changed during the run: x");' "words changed during the run"
  canary f-wrote body ' say("x was written with no copy in the checkpoint");' "words was written with no copy"
  canary f-late-copy body ' say("the checkpoint did not look at x");' "words the checkpoint did not look at"
  canary f-quiet body ' say("2 files the review does not list were changed");' "words files the review does not list"
  canary f-last-line body ' say("ALL changes reverted to the checkpoint");' "words ALL changes reverted"
  canary f-empty body ' say("=== AI changeset: no files changed ===");' "words no files changed"
  canary f-not-watched body ' say("not watched: x");' "words not watched:"
  canary f-bound body ' say("the snapshot watches %d files");' "words the snapshot watches"
  canary f-in-header hdr2 '#define WS_ALL "ALL changes reverted"' "words ALL changes reverted"
  canary f-in-header-table hdr2 'static const char *words_row[] = { "[AI] moved here" };' "words [AI] moved"
  canary f-define-in-ws fs '#define WS_LAST "not put back (the pane"' "words not put back (the pane"
  canary f-edited body ' say("x was changed during the run, not by the assistant");' "words was changed during the run, not by"
  canary f-edited-git body ' say("x is not as git'"'"'s checkpoint holds it");' "words is not as git"
  canary f-made body ' say("x was not there under this name when");' "words was not there under this name"
  canary f-no-copy body ' say("the checkpoint has no copy of x");' "words the checkpoint has no copy of"
  canary f-not-checked body ' say("x could not be compared with the checkpoint (y)");' "words could not be compared with the checkpoint"
  canary f-refusal body ' say("Cannot write x: its text is in no copy and y");' "words its text is in no copy and"
  canary f-edited-in-header hdr2 '#define WS_EDITED "was not there under this name"' "words was not there under this name"

  # g: no result of the owner thrown away.
  canary g-void-cast body ' (void)wpe_ckrec_judge_all(r, &v);' "thrown away"
  canary g-void-cast-spaced body ' ( void ) wpe_ckrec_may_remove(r, p, &v);' "thrown away"

  # h: every state has words and a test.
  canary h-missing-case case_moved '' "wpe_ckrec_row_text has no case for WPE_CK_MOVED"
  canary h-default switch_tail ' default: return 0;' "has a default"
  canary h-missing-test tst_moved '' "WPE_CK_MOVED is not in a row"
  canary h-new-enumerator hdr 'typedef enum { WPE_CK_WHY_EXTRA } WpeCkWhy;' "WPE_CK_WHY_EXTRA"
  canary h-new-kind-no-case hdr 'typedef enum { WPE_CK_NEWKIND } WpeCkVerdictKind;' "WPE_CK_NEWKIND"
  canary h-old-missing-case case_old '' "wpe_ckrec_kept_sentence has no case for WPE_CK_OLD_HELD"
  canary h-old-default switch_old_tail ' default: return 0;' "wpe_ckrec_kept_sentence has a default"
  canary h-old-missing-test tst_old '' "WPE_CK_OLD_HELD is not in a row"
  canary h-old-new-enumerator hdr 'typedef enum { WPE_CK_OLD_EXTRA } WpeCkOld;' "WPE_CK_OLD_EXTRA"

  # p: the text r writes back has one owner.
  canary p-restore-stops-asking restore_ask '' "does not ask ws_git_restored_text"
  canary p-restore-asks-git-itself restore_body ' ws_git_show_checked(rel, 1, &t, &n, r, 9);' "names ws_git_show_checked"
  canary p-restore-asks-the-filter restore_body ' ws_git_names_filter(rel);' "names ws_git_names_filter"
  canary p-restore-asks-the-link restore_body ' ws_git_entry_is_link(rel);' "names ws_git_entry_is_link"
  canary p-restore-checks-folders restore_body ' ws_folders_stay_in_tree(path);' "names ws_folders_stay_in_tree"
  canary p-restore-removes-the-link restore_body ' wpe_write_unlink_at(fd, leaf);' "names wpe_write_unlink_at"

  # i: identity is not decided here.
  canary i-strcmp ck_body ' strcmp(a, b);' "call of strcmp"
  canary i-strncmp ck_body ' strncmp(a, b, 3);' "call of strncmp"
  canary i-memcmp ck_body ' memcmp(a, b, 3);' "call of memcmp"
  canary i-pointer ck_body ' int (*cmp)(const char *, const char *) = strcmp;' "bare of strcmp"
  canary i-nlink ck_body ' return (int)wpe_seen_nlink(s);' "wpe_seen_nlink"
  canary i-kind ck_body ' return wpe_seen_kind(s) == 1;' "wpe_seen_kind outside"
  canary i-kind-and-size ck_body ' return wpe_seen_kind(s) == wpe_seen_kind(t);' "wpe_seen_kind outside"
  canary i-char-compare ck_body ' return *a == *b;' "compares characters"
  canary i-index-compare ck_body ' return a[i] != b[i];' "compares characters"
  canary i-size ck_body ' return (int)wpe_seen_size(s);' "wpe_seen_size outside ck_maybe_copy"

  # n: a quiet name is skipped only by asking whether it was written.
  canary n-member-ignored ck_emit_present ' if (e->ignored) return 0;' "reads the member ignored or hidden"
  canary n-member-hidden ck_emit_then ' if (t->hidden) return 0;' "reads the member ignored or hidden"
  canary n-member-dot ck_emit_present ' if ((*e).ignored) return 0;' "reads the member ignored or hidden"
  canary n-predicate-dropped ck_quiet_call '' "does not ask ck_is_quiet"

  # k1: the door is named by the write owner before its first save, and by nothing else
  # (the hosted cover, which the hosted pass adds, is the one other place).
  canary k1-door-dropped door_call '' "does not name wpe_ai_checkpoint_before_write before"
  canary k1-save-first before_door ' wpe_write_save_text();' "saves before it names wpe_ai_checkpoint_before_write"
  # w: the door's answer shapes the write in ws_write_plan, and the write owner's flags are its own.
  canary w-plan-dropped plan_call '' "does not name ws_write_plan"
  canary w-flag-literal before_door ' int fl = WPE_WRITE_NOFOLLOW;' "names a write flag of its own"
  canary w-flag-literal-held before_door ' int fl = WPE_WRITE_OLD_TEXT_HELD;' "names a write flag of its own"
  canary w-plan-flags-dropped plan_flags '' "does not name every flag of the write owner"
  canary w-plan-kept-dropped plan_kept '' "does not ask the record whether the name is a copy it kept"
  canary k1-other-caller body ' wpe_ai_checkpoint_before_write();' "names the door outside"
  canary k1-other-caller-split body ' wpe_ai_checkpoint_before_write\n  (f, real, 0);' "names the door outside"
  # k2: a yes to a hosted request passes the copy, and the answer goes out from one place.
  canary k2-return-ok perm_body ' return ok;' "returns ok before it asks host_permission_answer"
  canary k2-return-one perm_return ' return 1;' "returns an answer that is not 0 or ok"
  canary k2-return-split perm_body ' if (ok) return\n  ok;' "returns ok before it asks host_permission_answer"
  canary k2-answer-dropped perm_answer '' "never takes its answer from host_permission_answer"
  canary k2-guard-early perm_body ' g_host_in_prompt = 0;' "ends the guard"
  canary k2-answer-return-ok answer_body ' return ok;' "did not pass through host_cover_allowed_write"
  canary k2-answer-return-one answer_return ' return 1;' "did not pass through host_cover_allowed_write"
  canary k2-cover-changes-answer cover_body ' return 1;' "does not hand back the answer"
  canary k2-cover-no-door cover_door '' "does not name wpe_ai_hosted_write_allowed"
  canary k2-cover-bare-statement cover_door ' wpe_ai_hosted_write_allowed(0, 0, 0, 0);' "throws the answer of wpe_ai_hosted_write_allowed away"
  canary k2-hosted-no-door hosted_door '' "does not name wpe_ai_checkpoint_before_write"
  canary k2-hosted-keeps-first hosted_first ' ws_hosted_keep();' "keeps the text before it names"
  canary k2-hosted-no-stop hosted_stop '' "does not read whether the user stopped"
  canary w-hosted-no-plan hosted_plan '' "does not name ws_write_plan: the copy"
  canary k2-hosted-no-keep hosted_keep '' "does not name ws_hosted_keep"
  canary w-hosted-flag-literal hosted_first ' int fl = WPE_WRITE_BACKUP_REQUIRED;' "names a write flag of its own"
  canary k2-keep-no-owner keep_call '' "does not name wpe_write_keep_old_text"
  canary k2-table-permission events ' host_ev_other, host_ev_written' "permission member of the event table is not host_ev_permission"
  canary k2-answer-twice answer ' host_answer_permission();\n host_answer_permission();' "more than one place"
  # k3: the told-after call has only the hosted place.
  canary k3-other-caller body ' wpe_ai_checkpoint_wrote();' "names the told-after call outside"
  canary k3-written-drops written_call '' "does not name the told-after call"
  canary k3-table-last events ' host_ev_permission, host_ev_other' "last member of the event table is not host_ev_written"
  # k4: no engine is told to write without asking.
  canary k4-define-edits host_define '#define HOST_MODE_EDITS "acceptEdits"' "HOST_MODE_ define"
  canary k4-define-changed mode_define '#define HOST_MODE_ASK   "auto"' "HOST_MODE_ define"
  canary k4-mode-literal mode_value ' argv[a++] = "acceptEdits";' "not HOST_MODE_ASK"
  canary k4-mode-other-define mode_value ' argv[a++] = HOST_MODE_OTHER;' "not HOST_MODE_ASK"
  canary k4-skip-flag host_body ' argv[a++] = "--dangerously-skip-permissions";' "skip its permission asks"
  canary k4-cli-mode body ' e_ai_cli_mode = WPE_AI_CLI_EDITS;' "WPE_AI_CLI_TEXTONLY"
  canary k4-cli-mode-compact body ' e_ai_cli_mode=WPE_AI_CLI_AUTO;' "WPE_AI_CLI_TEXTONLY"
  # l: no image function reads the mode (an assignment is not a read), and the revert asks the record first.
  canary l-restore-reads-mode body ' ws_restore_snapshot(); if (ck_mode == 1) return;' "reads ck_mode in a function"
  canary l-bang-reads-mode body ' ws_rows_of_held_file(); if (!ck_mode) return;' "reads ck_mode in a function"
  canary l-then-image-reads-mode body ' wpe_ckrec_then_image(); if (ck_mode != 2) return;' "reads ck_mode in a function"
  canary l-revert-reads-first revert_first ' if (ck_mode == 1) return 1;' "reads ck_mode before it asks"
  canary l-revert-never-asks may_restore '' "does not ask wpe_ckrec_may_restore"
  # m: the copy is decided by the record: one function takes the late image.
  canary m-take-elsewhere body ' ws_take_before_image();' "takes a before image outside"
  canary m-late-elsewhere body ' wpe_ckrec_then_image_late();' "records a late copy outside"

  selftest_compile
  selftest_objects
}

# The -Wswitch-enum half: a switch that misses an enumerator does not compile.
selftest_compile() {
  test_cc_require
  mkdir -p "$WORK/fxc"
  cat > "$WORK/fxc/miss.c" <<'EOF'
typedef enum { A_ONE, A_TWO, A_THREE } A;
int f(A a)
{
 switch (a) {
 case A_ONE: return 1;
 case A_TWO: return 2;
 }
 return 0;
}
EOF
  canaries_run=$((canaries_run + 1))
  # SWITCH_FLAGS, not -Wswitch-enum alone: clang reports a missed enumerator
  # in a switch with no default: under -Wswitch, so with only
  # -Werror=switch-enum the canary compiled on FreeBSD and OpenBSD.
  if test_cc $SWITCH_FLAGS -fsyntax-only -c "$WORK/fxc/miss.c" > /dev/null 2>&1; then
    problem "canary h-switch-enum: a switch that misses an enumerator compiles (the flag is not in force)"
  fi
}

emit_obj_ck_clean() { cat <<'EOF'
#include <dirent.h>
int ck_clean(DIR *d) { return readdir(d) != 0; }
EOF
}
emit_obj_ck_unlink() { cat <<'EOF'
#include <dirent.h>
#include <unistd.h>
int ck_dirty(DIR *d, const char *p) { return readdir(d) != 0 || unlink(p); }
EOF
}
emit_obj_ws_clean() { cat <<'EOF'
#include <stdlib.h>
int ws_clean(char *t) { return realpath(t, 0) != 0; }
EOF
}
emit_obj_ws_rename() { cat <<'EOF'
#include <stdio.h>
#include <stdlib.h>
int ws_dirty(char *t) { return realpath(t, 0) != 0 || rename(t, t); }
EOF
}

make_fixture_object() {
  name=$1; emitter=$2
  $emitter > "$WORK/fxo/${name%.o}.c"
  test_cc -c -o "$WORK/fxo/$name" "$WORK/fxo/${name%.o}.c" 2> "$WORK/fxo/cc.err"
}

selftest_objects() {
  if [ "$NMTOOL" = ":" ] || ! command -v "$NMTOOL" > /dev/null 2>&1; then
    SKIPPED="$SKIPPED the selftest's object canaries not run (no nm: $NMTOOL);"
    return
  fi
  mkdir -p "$WORK/fxo"
  make_fixture_object we_ai_ckrec.o emit_obj_ck_clean &&
    make_fixture_object we_ai_ws.o emit_obj_ws_clean || {
    problem "selftest: the fixture objects were not compiled: $(cat "$WORK/fxo/cc.err")"
    return
  }
  $NMTOOL -u "$WORK/fxo/we_ai_ckrec.o" > /dev/null 2>&1 || { problem "selftest: $NMTOOL cannot read an object"; return; }
  canaries_run=$((canaries_run + 1))
  ALLOW_SAVE=$ALLOW; ALLOW=$WORK/fx/fx.allow
  a_object_scan "$WORK/fxo/we_ai_ckrec.o" "$WORK/fxo/we_ai_ws.o" > "$WORK/fxo/clean.out"
  if [ -s "$WORK/fxo/clean.out" ]; then
    problem "selftest: the clean objects are named (the clause is noisy):"
    cat "$WORK/fxo/clean.out" >> "$WORK/problems"
  fi
  # The record's object that imports unlink.
  canaries_run=$((canaries_run + 1))
  mkdir -p "$WORK/fxo/d1"
  emit_obj_ck_unlink > "$WORK/fxo/d1/we_ai_ckrec.c"
  test_cc -c -o "$WORK/fxo/d1/we_ai_ckrec.o" "$WORK/fxo/d1/we_ai_ckrec.c" 2> /dev/null
  a_object_scan "$WORK/fxo/d1/we_ai_ckrec.o" "$WORK/fxo/we_ai_ws.o" > "$WORK/fxo/case.out"
  grep -q -F "we_ai_ckrec.o imports unlink" "$WORK/fxo/case.out" ||
    problem "canary o-ckrec-imports-unlink: not named (the object half is blind)"
  # The checkpoint's object that imports rename, which no allow line lists.
  canaries_run=$((canaries_run + 1))
  mkdir -p "$WORK/fxo/d2"
  emit_obj_ws_rename > "$WORK/fxo/d2/we_ai_ws.c"
  test_cc -c -o "$WORK/fxo/d2/we_ai_ws.o" "$WORK/fxo/d2/we_ai_ws.c" 2> /dev/null
  a_object_scan "$WORK/fxo/we_ai_ckrec.o" "$WORK/fxo/d2/we_ai_ws.o" > "$WORK/fxo/case.out"
  grep -q -F "we_ai_ws.o imports rename" "$WORK/fxo/case.out" ||
    problem "canary o-ws-imports-rename: not named (the object half is blind)"
  # An object list without the record's object.
  canaries_run=$((canaries_run + 1))
  a_object_scan "$WORK/fxo/we_ai_ws.o" > "$WORK/fxo/case.out"
  grep -q -F "we_ai_ckrec.o is not among the objects" "$WORK/fxo/case.out" ||
    problem "canary o-no-record-object: not named (the object half is blind)"
  # An object nm cannot read.
  canaries_run=$((canaries_run + 1))
  mkdir -p "$WORK/fxo/d3"
  echo "this is not an object" > "$WORK/fxo/d3/we_ai_ckrec.o"
  a_object_scan "$WORK/fxo/d3/we_ai_ckrec.o" > "$WORK/fxo/case.out"
  grep -q -F "readdir not seen in we_ai_ckrec.o" "$WORK/fxo/case.out" ||
    problem "canary o-unreadable-object: not named (the object half is blind)"
  # An object that is not there.
  canaries_run=$((canaries_run + 1))
  a_object_scan "$WORK/fxo/missing.o" > "$WORK/fxo/case.out"
  grep -q -F "missing.o not found" "$WORK/fxo/case.out" ||
    problem "canary o-missing-object: not named (the object half is blind)"
  ALLOW=$ALLOW_SAVE
}

# The allow file must be there and name only clauses the script reads.
check_allow() {
  [ -f "$ALLOW" ] || { problem "no allow file at $ALLOW"; return; }
  awk -F'|' '
    /^#/ || /^[ \t]*$/ { next }
    { split($2, cf, ":")
      if (NF != 5 || cf[1] !~ /^(a|b|e|leaf)$/) { print "check-checkpoint-record: allow line " NR " is not file|clause:function|count|pass|reason of clause a, b or e: " $0; bad = 1 } }
    END { exit bad }' "$ALLOW" >> "$WORK/problems" || :
}

check_allow

# The canaries come first: a scan that sees nothing must fail the build.
selftest

if [ -z "$SELFTEST_ONLY" ]; then
  { src_scan "$SRCDIR" "$SRCDIR/tests/test_ai_ckrec.c" "$ALLOW"; real_objects; } > "$WORK/real.out"
  cat "$WORK/real.out" >> "$WORK/problems"
  test_cc_require
  canaries_run=$((canaries_run + 1))
  # The file is compiled as the build compiles it, through the config.h that
  # configure wrote for this system (Makefile.am: AM_CPPFLAGS), never with
  # feature macros named here: _XOPEN_SOURCE=600 hides AT_FDCWD on FreeBSD
  # and OpenBSD, so the check failed there on a declaration the build has.
  if ! test_cc -std=gnu17 -I. -include ./config.h $SWITCH_FLAGS \
        -fsyntax-only -I"$SRCDIR" "$SRCDIR/we_ai_ckrec.c" > "$WORK/swenum.out" 2>&1; then
    problem "H: we_ai_ckrec.c does not compile with -Wswitch-enum:"
    cat "$WORK/swenum.out" >> "$WORK/problems"
  fi
fi

if [ -s "$WORK/problems" ]; then
  echo "check-checkpoint-record: FAIL"
  cat "$WORK/problems"
  exit $BAD
fi
if [ -n "$SKIPPED" ]; then
  echo "check-checkpoint-record: SKIP,$SKIPPED the source halves and their canaries passed"
  exit $SKIP
fi
echo "check-checkpoint-record: ok (a, b, c, d, e, f, g, h, i, k1, k2, k3, k4, l, m, n, o, p, t; $canaries_run canaries)"
exit 0
