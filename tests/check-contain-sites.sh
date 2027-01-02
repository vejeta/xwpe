#!/bin/sh
# check-contain-sites.sh -- every program the assistant starts names how it is
# held, through the one owner, we_contain.c.
#
# A command the assistant runs with the editor's whole environment and no limit
# is how a provider key reaches a model's command.  That cannot happen while
# every start goes through wpe_contain_start with the profile of what it is,
# and the start gate (we_child.c) refuses an assistant start that names none.
# A second way to start an assistant child, or a site that passes no profile,
# is how one command would run unheld, one site after another.
#
#   check-contain-sites.sh [--srcdir DIR] [--selftest|--list]
#
# Rules (comments and string literals are blanked first):
#  1. No we_ai*.c calls wpe_child_start, wpe_child_capture, wpe_child_probe or
#     wpe_child_run_to_file (or their _plan forms), nor the start plan's
#     wpe_startplan_start, _start_words, _start_carried, _capture, _probe,
#     _run_to_file or _fixed: the assistant's children start in we_contain.c.
#  2. WPE_CHILD_ORIGIN_AI is spelled only in we_contain.c (which sets it with
#     the containment), in we_child.c (the gate and its definition) and in
#     we_child.h.
#  3. Every wpe_contain_start( call in we_ai*.c passes a profile: a
#     &wpe_contain_<kind> or the name `profile`, never NULL or nothing.
#  4. ai_capture_spawn( is called only by ai_capture_start_with, which is
#     reached from ai_capture_start and the door ai_run_capture, and passes the
#     `profile` it was given (ai_capture_again alone calls it a second time,
#     with what the run kept of that start); ai_capture_start( and
#     ai_run_capture( are called only by the capture faces, each with a
#     &wpe_contain_<kind>; host_spawn( is called only by wpe_host_start, with
#     host_profile( or a &wpe_contain_<kind>.
#  5. The old faces are gone: wpe_ai_run_capture(, wpe_ai_run_capture_status(,
#     wpe_ai_run_capture_bounded( and wpe_ai_capture_start( are spelled
#     nowhere.
#  6. execve, execvp and the other exec calls appear only in we_child.c.
#  7. The start gate reads the profile: wpe_child_unplanned in we_child.c
#     spells WPE_CHILD_ORIGIN_AI and the containment's refusal.
#  8. The sandbox's wrappers (bwrap, pasta) are named in a string only in
#     we_contain.c.
#  9. In we_contain.c a wrapper is looked up only by contain_wrapper_find with
#     one of its three fixed names, which searches the fixed system folders
#     and never PATH or the workspace.
# 10. wpe_child_probe_contained, which asks the system what it can hold, is
#     called only in we_contain.c (defined in we_child.c).
# 11. The supervision of a child (the wrapper's vector, the helper's channel)
#     is set only in we_contain.c and we_child.c.
# 30. What the review hides has one owner, we_ai_ownnames.h: we_ai_ckrec.c never
#     tests a leading dot (a dot file the run makes is a row), and no we_ai*.c
#     compares a name with the editor's own names itself.
# Rule 6 leaves xwpe-contain.c out: it is the sandbox's first process, a
# program of its own whose stage 2 needs nothing of the editor.  Its command
# line for the lanes (we_contain_face.c) starts nothing itself: it asks the
# owner (tests/check-contain-face.sh).  It leaves we_gitcopy.c out too, a part of
# that program only: under the name git it stands in the user's terminal for the
# git it starts, which keeps its streams, its group and its keys, and no editor,
# plan or loop is there for the owner to work with.
#
# Canaries: each rule's scan over a planted offender must name it, and over a
# planted clean line must not; a scan that fails either is wrong and fails the
# script.  --selftest runs only them.
#
# Exit: 0 clean, 1 offender or a wrong scanner.

SRCDIR=${srcdir:-.}
MODE=all
while [ $# -gt 0 ]; do
  case $1 in
    --srcdir) shift; SRCDIR=$1 ;;
    --selftest) MODE=selftest ;;
    --list) MODE=list ;;
    *) echo "check-contain-sites: unknown argument $1" >&2; exit 1 ;;
  esac
  shift
done

HERE=$(cd "$(dirname "$0")" && pwd)
BLANK_C=$(cat "$HERE/blank-c.awk")

# blank FILE... : the files with comments and the contents of literals blanked,
# each line as "file:line:text".
blank() {
  for f in "$@"; do
    awk "$BLANK_C"' BEGIN { blank_incom = 0 }
      { printf "%s:%d:%s\n", FILENAME, NR, blank_c($0, 0) }' "$f"
  done
}

# Rule 1.
scan_starts() {
  grep -E '(^|[^A-Za-z0-9_])(wpe_child_start|wpe_child_capture|wpe_child_probe|wpe_child_run_to_file|wpe_child_capture_plan|wpe_child_probe_plan|wpe_child_run_to_file_plan|wpe_startplan_start|wpe_startplan_start_words|wpe_startplan_start_carried|wpe_startplan_capture|wpe_startplan_probe|wpe_startplan_run_to_file|wpe_startplan_fixed)[[:space:]]*\('
}
# Rule 2 (the files that may spell it are not given to this scan).
scan_origin() {
  grep -E 'WPE_CHILD_ORIGIN_AI'
}
# Rule 3: a call whose first argument is not a profile.
scan_unprofiled() {
  grep -E 'wpe_contain_start[[:space:]]*\(' |
    grep -vE 'wpe_contain_start[[:space:]]*\([[:space:]]*(&wpe_contain_[a-z_]+|profile)[[:space:]]*,' |
    grep -vE '^[^:]*:[0-9]+:[[:space:]]*(static[[:space:]]+)?(int|char|void)[[:space:]]+wpe_contain_start'
}
# Rule 5.
scan_old_faces() {
  grep -E '(^|[^A-Za-z0-9_])(wpe_ai_run_capture|wpe_ai_run_capture_status|wpe_ai_run_capture_bounded|wpe_ai_capture_start)[[:space:]]*\('
}
# Rule 6.
scan_exec() {
  grep -E '(^|[^A-Za-z0-9_])(execve|execvp|execv|execl|execlp|execle|execvpe|fexecve)[[:space:]]*\('
}
# Rule 8 (run over the text with its literals kept, comments blanked): the
# sandbox's wrappers are named in a string only in the owner.
scan_wrapper_names() {
  grep -E '"([^"]*[^A-Za-z0-9_"])?(bwrap|pasta)([^A-Za-z0-9_"][^"]*)?"'
}
# Rule 9: a call that looks a wrapper up with something but the owner's three names.
scan_wrapper_lookup() {
  grep -E '(^|[^A-Za-z0-9_])contain_wrapper_find[[:space:]]*\(' |
    grep -vE 'contain_wrapper_find[[:space:]]*\([[:space:]]*CONTAIN_(BWRAP|PASTA|IP)_NAME[[:space:]]*,' |
    grep -vE '^[^:]*:[0-9]+:(static[[:space:]]+)?int[[:space:]]+contain_wrapper_find|^[^:]*:[0-9]+:static int contain_wrapper_find'
}
# Rule 12 (run over the text with its literals kept): git's own names are
# spelled by the enumerator (we_gitscan.c) and never by the sandbox's owner.
scan_git_names() {
  grep -E '"(\.git|gitdir:|commondir|HEAD|hooks|objects|refs)"'
}
# Rule 17: the walks that look for git entries have no depth bound; depth was
# how a repository ten folders down and a link fifteen levels down went unseen.
scan_walk_depth() {
  grep -E '(^|[^A-Za-z0-9_])(WPE_GIT_WALK_DEPTH|GW_WALK_DEPTH)([^A-Za-z0-9_]|$)'
}
# Rule 18 (over the text with its literals kept): the names other tools run
# are in one table, we_runmark.c; no other file spells a second copy.
scan_runmark_names() {
  grep -E '"(\.gitlab-ci\.yml|\.github/workflows|Taskfile\.yml|CMakeLists\.txt|\.vscode/tasks\.json)"'
}
# Rule 19 (over the text with its literals kept): what git says it reads and
# runs is asked in one place, we_ai_ws.c (ws_git_answer), through the facts
# profiles; no other file spells the question or uses those profiles, so no
# second reader of a config can grow beside git's own answer.
scan_facts_question() {
  grep -E '(--show-origin|--git-path hooks|&wpe_contain_git_facts)'
}
# Rule 20 (over the text with its literals kept, in we_ai_path.c only): the
# names the edit tool asks about are the entries of the review's table
# (we_runmark.c); the scope file spells none, so the two lists cannot drift.
scan_edit_tool_names() {
  grep -E '"(xwperc|\.xwpe-ai\.md|AGENTS\.md|CLAUDE\.md|QWEN\.md|\.claude|\.mcp\.json|\.qwen|\.husky|\.pre-commit-config\.yaml|lefthook[A-Za-z.-]*|\.lefthook\.[a-z]+|\.gitmodules)"'
}
# Rule 21 (over the text with its literals kept): a git config key is spelled
# only where git's own answer is parsed (we_gitfacts.c) or where the sandbox
# sets one for git (we_contain.c); no file reads a config of its own.
scan_config_keys() {
  grep -iE '"[^"]*(hookspath|includeif|\[include\]|include\.path)[^"]*"'
}
# Rule 22: the one function that asks git for the edit tool is installed in
# one place, we_ai_ws.c (the scope file only holds the pointer).
scan_ask_install() {
  grep -E '(^|[^A-Za-z0-9_])wpe_path_git_ask_set[[:space:]]*\('
}
# Rule 23 (over the text with its literals kept): what makes the editor's own
# git ignore attributes (the empty attribute source, no global or system
# attributes file, no external diff or text conversion) is spelled only in the
# environment builder, we_contain.c.
scan_attr_suppression() {
  grep -E '(GIT_ATTR_SOURCE|GIT_ATTR_NOSYSTEM|core\.attributesFile|--no-ext-diff|--no-textconv)'
}
# Rule 24: the switch that turns that suppression on is thrown only by the
# review (we_ai_ws.c), which found the change that asks for it.
scan_attr_switch() {
  grep -E '(^|[^A-Za-z0-9_])wpe_contain_git_attrs_ignore[[:space:]]*\('
}
# Rule 13: the function that encloses each line using a bind option; the
# places of a view are bound only where the order and the once-only rule are kept.
scan_bind_sites() {
  awk -F: '{ line = $0; sub(/^[^:]*:[0-9]+:/, "", line) }
    line ~ /^(static|int|void)[^;]*\(/ && line !~ /;[[:space:]]*$/ { fn = line }
    line ~ /CONTAIN_BW_(BIND|RO)/ && line !~ /#define/ {
      if (fn !~ /contain_(argv_system|argv_host_files|argv_masks|bind_take|argv_binds|argv_places|argv_program|argv_dns_bind|argv_git_front|lock_bind|swap_bind|argv_swap|argv_swap_masks)\(/)
        print $0
    }'
}
# statements: the lines "file:line:text" of a blanked file joined into one line for each C statement
# ("file:line:text" of its first line, the text of the rest appended after a space).  A statement
# ends at a line that ends in ";", "{" or "}", at a preprocessor line and at a blank line; a function
# header is a statement of its own, so a definition whose body shares the header's line gives two
# statements and a rule that skips a header still reads that body.  So a rule reads a call whole
# however the source breaks it.
statements() {
  awk -F: '
    # end_statement(text) : print the statement text ends and return the body
    # that follows a function header in it, which is a statement of its own.
    # The return is empty when text was one statement.
    function end_statement(text,   at, head) {
      at = index(text, "{")
      if (at > 1) {
        head = substr(text, 1, at - 1)
        gsub(/[[:space:]]+$/, "", head)
        if (head ~ /^(static|int|void|const|char)[^;]*\)$/) {
          print first head " {"
          return substr(text, at + 1)
        }
      }
      print first text
      return ""
    }
    {
      line = $0; pre = $0
      sub(/^[^:]*:[0-9]+:/, "", line)
      match(pre, /^[^:]*:[0-9]+:/); pre = substr(pre, 1, RLENGTH)
      t = line; gsub(/^[[:space:]]+|[[:space:]]+$/, "", t)
      if (t == "") { if (buf != "") print first buf; buf = ""; next }
      if (buf == "") first = pre
      buf = buf (buf == "" ? "" : " ") t
      if (t ~ /^#/) { print first buf; buf = ""; next }
      if (t ~ /[;{}][[:space:]]*$/) {
        body = end_statement(buf)
        gsub(/^[[:space:]]+|[[:space:]]+$/, "", body)
        buf = ""
        if (body != "") print first body
      }
    }
    END { if (buf != "") print first buf }'
}
# Rule 13b (over the text with its literals kept, read a statement at a time): a bind has one name.
# Every contain_vec_add3 of a bind option has the same text as its third and fourth argument (the
# null device and a link are the two other shapes), and no bind option is added alone or with one
# argument, so a folder can never be bound at a second name and then escape the masks.  A call split
# over several lines, or several calls in one statement, are read whole.  Only a function header is
# skipped: a statement that ends in ";" or in "}" is read, so the body of a definition whose header
# shared its line is read too.
scan_bind_names() {
  statements | awk '
    function trim(s) { gsub(/^[[:space:]]+|[[:space:]]+$/, "", s); return s }
    # the arguments of the call whose text starts right after its "(": into arg[1..n]; n
    function call_args(s, arg,   i, c, depth, n, cur, inq, len) {
      n = 0; depth = 0; cur = ""; inq = 0; len = length(s)
      for (i = 1; i <= len; i++) {
        c = substr(s, i, 1)
        if (inq) { cur = cur c; if (c == "\\") { i++; cur = cur substr(s, i, 1) } else if (c == "\"") inq = 0; continue }
        if (c == "\"") inq = 1
        else if (c == "(") depth++
        else if (c == ")") { if (depth == 0) break; depth-- }
        else if (c == "," && depth == 0) { arg[++n] = trim(cur); cur = ""; continue }
        cur = cur c
      }
      arg[++n] = trim(cur)
      return n
    }
    {
      stmt = $0; sub(/^[^:]*:[0-9]+:/, "", stmt)
      if (stmt ~ /^(static|int|void)[^;]*\(/ && stmt !~ /[;}][[:space:]]*$/) { fn = stmt; next }
      rest = stmt
      # a swap shows a folder at a second name: its one bind is contain_swap_bind, called by the two swap functions only
      swap_body = fn ~ /(^|[^A-Za-z0-9_])contain_swap_bind[[:space:]]*\(/
      # the lock of the session layer is a file of the editor shown at one fixed name: contain_lock_bind, for the program only
      lock_body = fn ~ /(^|[^A-Za-z0-9_])contain_lock_bind[[:space:]]*\(/
      while (match(rest, /contain_vec_add3[[:space:]]*\(/)) {
        after = substr(rest, RSTART + RLENGTH)
        n = call_args(after, arg)
        # the git front: the real git at its own place in /run, and the front over the file git leads to
        front = fn ~ /(^|[^A-Za-z0-9_])contain_argv_git_front[[:space:]]*\(/ && arg[2] == "CONTAIN_BW_RO" &&
                ((arg[3] == "v->git_over" && arg[4] == "WPE_GITFRONT_REAL") || (arg[3] == "v->git_front" && (arg[4] == "v->git_over" || arg[4] == "v->git_inner")) ||
                 (arg[3] == "v->git_door" && arg[4] == "WPE_GITDOOR_PATH"))
        if (!(front || arg[2] == "CONTAIN_BW_SYMLINK" || arg[3] == "CONTAIN_NULL_DEVICE" || (arg[2] == "CONTAIN_BW_RO" && arg[3] == "v->dns.file") || (swap_body && arg[2] == "opt" && arg[3] == "src" && arg[4] == "dst") || (lock_body && arg[2] == "CONTAIN_BW_RO" && arg[3] == "src" && arg[4] == "CONTAIN_LAYER_LOCK_INSIDE")) && arg[3] != arg[4]) { print $0; break }
        rest = after
      }
      if (stmt ~ /(^|[^A-Za-z0-9_])contain_swap_bind[[:space:]]*\(/ && fn !~ /(^|[^A-Za-z0-9_])contain_argv_swap(_masks)?[[:space:]]*\(/) print $0
      if (stmt ~ /(^|[^A-Za-z0-9_])contain_lock_bind[[:space:]]*\(/ && fn !~ /(^|[^A-Za-z0-9_])contain_argv_program[[:space:]]*\(/) print $0
      if (stmt ~ /contain_vec_add2?[[:space:]]*\([^,]*,[[:space:]]*CONTAIN_BW_(BIND|RO)[[:space:]]*[,)]/) print $0
    }'
}
# Rule 13c (over the text with its literals kept): the bubblewrap words that bind or lay a name are
# spelled only in their #define lines, so a call cannot sidestep rule 13 by writing the word out.
scan_bind_words() {
  grep -E '"--(bind|ro-bind|symlink|dir)"' | grep -v '#define'
}
# Rule 55: the names have one emitter.  A link or an empty folder is added to the vector only by
# contain_argv_names, and by contain_argv_system for the /var/run link.
scan_name_emitters() {
  scan_outside 'CONTAIN_BW_(SYMLINK|DIR)' 'contain_(argv_names|argv_system)[(]' | grep -v '#define'
}
# Rule 56: the lists of names have one writer each.  Links and empty folders are added only by the
# two lay helpers, the remembered names only by contain_name_remember, whatever the view is called.
scan_name_lists_laid() {
  scan_outside '(contain_list_push|wpe_contain_list_add)[[:space:]]*[(][[:space:]]*&[A-Za-z_][A-Za-z0-9_]*(->|[.])(links|link_targets|name_dirs)[[:space:]]*,|(->|[.])(links|link_targets|name_dirs)[.](n|v|cap)[[:space:]]*([+][+]|--|[+]=|=[^=])' \
    'contain_name_(lay_link|lay_dir)[(]'
}
scan_name_lists_asked() {
  scan_outside '(contain_list_push|wpe_contain_list_add)[[:space:]]*[(][[:space:]]*&[A-Za-z_][A-Za-z0-9_]*(->|[.])(names|name_reals)[[:space:]]*,|(->|[.])(names|name_reals)[.](n|v|cap)[[:space:]]*([+][+]|--|[+]=|=[^=])' \
    'contain_name_remember[(]'
}
# Rule 57 (a shape rule: it cannot see a door that calls the owner and also calls a helper that adds
# to a place list; the rows of the owner catch that bypass): each function that takes a name from the
# user or the command calls contain_name_ask and holds no realpath, no place list of its own.
# contain_links_make is the one door not yet moved (the system view keeps its own names).
check_name_doors() {
  for fn in contain_host_grants_from contain_view_show_command_path contain_view_show_path \
            contain_view_show_home_folder contain_view_show_programs contain_view_workspace_name; do
    body=$(blank we_contain.c | sed -e 's/^[^:]*:[0-9]*://' |
           awk -v f="$fn" '$0 ~ "^static int " f "\\(" { on = 1 } on { print } on && /^}/ { exit }')
    case $body in
      *contain_name_ask*) ;;
      *) echo "we_contain.c: $fn does not ask the owner of names (contain_name_ask)"; continue ;;
    esac
    printf '%s\n' "$body" | grep -E 'realpath[[:space:]]*\(|&v->(ro|rw|roots)([^A-Za-z0-9_]|$)' |
      sed -e "s/^/we_contain.c: $fn: /"
  done
}
# scan_outside PATTERN ALLOWED : the lines of a blanked file that match the
# pattern inside a function whose header does not match ALLOWED.  A function's
# own header line is never a use of it.  A one-line definition (header and
# body on the same line) counts as inside that function.
scan_outside() {
  awk -F: -v pat="$1" -v ok="$2" '{ line = $0; sub(/^[^:]*:[0-9]+:/, "", line) }
    line ~ /^(static|int|void|const|char)[^;]*\(/ && line !~ /;[[:space:]]*$/ {
      fn = line
      # If this is a one-line function (contains {), check the body part
      if (line ~ /{/) {
        body = line
        sub(/.*{/, "", body)
        if (body ~ pat && fn !~ ok) print $0
      }
      next
    }
    line ~ pat { if (fn !~ ok) print $0 }'
}
# Rule 25: the journal of a run has one owner.  It is written by
# contain_journal_write, taken away by contain_run_drop and by the replay of
# a dead editor's journals, and replayed only there.
scan_journal_save() {
  scan_outside '(^|[^A-Za-z0-9_])wpe_gitwatch_journal_save[[:space:]]*[(]' 'contain_journal_write[(]'
}
scan_journal_remove() {
  scan_outside '(^|[^A-Za-z0-9_])wpe_gitwatch_journal_remove[[:space:]]*[(]' 'contain_run_drop[(]'
}
scan_journal_replay() {
  scan_outside '(^|[^A-Za-z0-9_])wpe_gitwatch_journal_replay(_text)?[[:space:]]*[(]' 'contain_replay_watch[(]'
}
# Rule 26: the lease token is the watch's alone: taken and dropped where the
# watch looks (the end of a run, a replayed journal), set nowhere else, and
# read by the one start.
scan_token_use() {
  scan_outside '(^|[^A-Za-z0-9_])contain_token_(take|drop)[[:space:]]*[(]' 'contain_(run_finish|replay_watch)[(]'
}
scan_token_assign() {
  scan_outside '(^|[^A-Za-z0-9_])contain_lease_token[[:space:]]*([+][+]|--|=[^=])' 'contain_token_(take|drop)[(]'
}
scan_token_read() {
  scan_outside '(^|[^A-Za-z0-9_])contain_token_covers[[:space:]]*[(]' 'wpe_contain_start[(]'
}
# Rule 27: one builder starts every git of the checkpoint and the review.  The
# capture faces for git are called only by ws_git_run (we_ai_ws.c), which runs
# lines made by ws_git_fmt from the pinned git.
scan_git_capture() {
  scan_outside '(^|[^A-Za-z0-9_])wpe_ai_run_capture_git[a-z_]*[[:space:]]*[(]' 'ws_git_start[(]'
}
# Rule 28 (over the text with its literals kept): no string literal starts a
# shell line, or a command inside one, with the word git: the lines name the
# pinned git by WS_GIT_WORD.  `stash create` is spelled nowhere.
scan_bare_git() {
  grep -E '"git (-|add|commit|checkout|diff|show|log|status|ls-|rev-parse|update-index|stash|config|check-ignore|cat-file|write-tree)|(&&|;|[{(]) git [a-z-]|stash create'
}
# Rule 29: a git folder enters an editor git's view only through contain_git_place,
# which is the one caller of the folder-showing function in the git views.  A hosted command's view
# gives a linked worktree its own folder through it too (contain_git_worktree_writes).
scan_git_place() {
  scan_outside '(^|[^A-Za-z0-9_])contain_git_form[[:space:]]*[(]' 'contain_git_(place|entry|form|worktree_writes)[(]'
}
# Rule 14: the functions that show a place the editor derived call the gate.
check_derived_gate() {
  for fn in contain_path_folder_add contain_link_target_add contain_link_usable contain_links_fold_run contain_link_gate; do
    body=$(awk -v f="$fn" '$0 ~ "^static int " f "\\(" { on = 1 } on { print } on && /^}/ { exit }' we_contain.c)
    # a link's target goes through contain_link_usable, which asks contain_link_gate, which asks
    # contain_place_gate once for each folder; the folder shown for many of them (contain_links_fold_run)
    # asks contain_link_gate too
    [ "$fn" = contain_link_target_add ] && body=$(printf '%s\n' "$body" | sed -e 's/contain_link_usable/contain_place_gate/g')
    [ "$fn" = contain_link_usable ] && body=$(printf '%s\n' "$body" | sed -e 's/contain_link_gate/contain_place_gate/g')
    [ "$fn" = contain_links_fold_run ] && body=$(printf '%s\n' "$body" | sed -e 's/contain_link_gate/contain_place_gate/g')
    case $body in
      *contain_place_gate*) ;;
      *) echo "we_contain.c: $fn shows a derived place without contain_place_gate" ;;
    esac
  done
  check_link_tree_first
}
# Beside rule 14 (line based, like 13b): a PATH link's target is shown only inside the link's own
# tree, so in contain_link_target_add the call to contain_link_tree stands before any line that adds
# a place (contain_list_add_existing).
check_link_tree_first() {
  awk '/^static int contain_link_target_add\(/ { on = 1 } on { print } on && /^}/ { exit }' we_contain.c |
    awk '/contain_link_tree\(/ && !tree { tree = NR }
         /contain_picks_add\(/ && !add { add = NR }
         END { if (!tree || (add && add < tree))
                 print "we_contain.c: contain_link_target_add shows a PATH link target before contain_link_tree" }'
}
# Rule 15: the view is checked once it is made (by its verify, which turns a failed check into a
# refusal with words; rule 60 keeps the check itself out of the makers).
check_view_checked() {
  body=$(awk '/^static int contain_view_make\(/ { on = 1 } on { print } on && /^}/ { exit }' we_contain.c)
  case $body in
    *contain_view_verify*) ;;
    *) echo "we_contain.c: contain_view_make does not call contain_view_verify" ;;
  esac
}
# Rule 63 (line based, like 58): every list the bind vector takes from the host's tree is passed to
# contain_view_pin.  A function that adds a bind (contain_argv_system, contain_argv_binds,
# contain_argv_places, contain_argv_program) names the lists it reads as v->NAME on the line of the bind
# option; each NAME must be read by contain_view_pin too, so a place added to the vector and not to
# the pin is a place whose replacement by a link nobody would see.  Masks (the null device) are not
# places of the host's tree.
check_pin_lists() {
  src=$(blank we_contain.c | sed -e 's/^[^:]*:[0-9]*://')
  pin=$(printf '%s\n' "$src" |
        awk '$0 ~ /^static int contain_view_pin\(/ && $0 !~ /;[[:space:]]*$/ { on = 1 } on { print } on && /^}/ { exit }')
  if [ -z "$pin" ]; then
    echo "we_contain.c: contain_view_pin is not there"
    return
  fi
  for fn in contain_argv_system contain_argv_binds contain_argv_places contain_argv_program; do
    printf '%s\n' "$src" |
      awk -v f="$fn" '$0 ~ "^static int " f "\\(" && $0 !~ /;[[:space:]]*$/ { on = 1 } on { print } on && /^}/ { exit }' |
      grep -E 'CONTAIN_BW_(BIND|RO)|contain_bind_take' | grep -v CONTAIN_NULL_DEVICE |
      grep -oE -e '->[a-z_]+' | sed -e 's/^->//' | sort -u |
      while read -r name; do
        printf '%s\n' "$pin" | grep -qE -e "->$name([^a-z_]|\$)" ||
          echo "we_contain.c: $fn binds v->$name from the host's tree and contain_view_pin does not pin it"
      done
  done
  check_pin_chains "$src" "$pin"
}
# Beside rule 63: the folders on the way to a nested place are a list of their own (a local one, made by
# wpe_contain_view_chains), bound by contain_argv_binds and so pinned too: contain_view_pin must ask
# contain_pin_chains, which must ask wpe_contain_view_chains.
check_pin_chains() {
  binds=$(printf '%s\n' "$1" |
          awk '$0 ~ "^static int contain_argv_binds\\(" && $0 !~ /;[[:space:]]*$/ { on = 1 } on { print } on && /^}/ { exit }')
  case $binds in
    *contain_bind_take*chains*) ;;
    *) return ;;
  esac
  printf '%s\n' "$2" | grep -qE 'contain_pin_chains[[:space:]]*\(' ||
    echo "we_contain.c: contain_argv_binds binds the chains and contain_view_pin does not pin them"
  printf '%s\n' "$1" |
    awk '$0 ~ "^static int contain_pin_chains\\(" && $0 !~ /;[[:space:]]*$/ { on = 1 } on { print } on && /^}/ { exit }' |
    grep -qE 'wpe_contain_view_chains[[:space:]]*\(' ||
    echo "we_contain.c: contain_pin_chains does not ask wpe_contain_view_chains for the folders the vector binds"
}
# Rule 65: the helper is told the places the editor planned, by one function.  Both vectors that run the
# helper, the namespace one (contain_argv_program) and the one without bubblewrap (wpe_contain_host_argv),
# build its command line with contain_argv_helper, which adds the --same entries through contain_argv_same,
# and that function is the only one that spells the option, from the view's pins.
check_same_entries() {
  body=$(fn_body contain_argv_program we_contain.c)
  case $body in
    *contain_argv_helper\(a,\ v\)*) ;;
    *) echo "we_contain.c: contain_argv_program adds the helper without the --same entries" ;;
  esac
  body=$(awk '/^char \*\*wpe_contain_host_argv\(/ { on = 1 } on { print } on && /^}/ { exit }' we_contain.c)
  case $body in
    *contain_argv_helper\(\&a,\ v\)*) ;;
    *) echo "we_contain.c: wpe_contain_host_argv adds the helper without the --same entries" ;;
  esac
  body=$(fn_body contain_argv_helper we_contain.c)
  case $body in
    *contain_argv_same\(*) ;;
    *) echo "we_contain.c: contain_argv_helper does not add the --same entries (contain_argv_same)" ;;
  esac
  body=$(fn_body contain_argv_same we_contain.c)
  case $body in
    *WPE_CONTAIN_OPT_SAME*v-\>pins*) ;;
    *) echo "we_contain.c: contain_argv_same does not write --same from the view's pins" ;;
  esac
  case $body in
    *contain_pin_watched\(*) ;;
    *) echo "we_contain.c: contain_argv_same does not ask contain_pin_watched which pins the helper compares" ;;
  esac
  all=$(grep -c 'WPE_CONTAIN_OPT_SAME' we_contain.c)
  mine=$(printf '%s\n' "$body" | grep -c 'WPE_CONTAIN_OPT_SAME')
  [ "$all" = "$mine" ] || echo "we_contain.c: --same is spelled outside contain_argv_same"
  # the plan's list of places is numbered by the same question, or a number would name another place
  body=$(fn_body contain_plan_pins_keep we_contain.c)
  case $body in
    *contain_pin_watched\(*) ;;
    *) echo "we_contain.c: contain_plan_pins_keep does not ask contain_pin_watched (its numbers would not match the helper's)" ;;
  esac
}
# Rule 66: every open in the pin's header is close-on-exec, so no descriptor of a host folder reaches
# the command.  A statement (a call split over lines is read whole) that opens without O_CLOEXEC.
scan_pin_opens() {
  statements | grep -E '(^|[^A-Za-z0-9_])(open|openat|openat2)[[:space:]]*\(' | grep -v 'O_CLOEXEC'
}
# Rule 64: a Landlock rule is made on a descriptor opened as the pin opens a place (we_pin.h), never on a
# path resolved again.  No file of the helper opens a place with O_PATH itself (wpe_pin_open is the one that
# does), and lock_grant, which makes a rule, takes a descriptor.  A call split over lines is read whole.
scan_lock_path_opens() {
  statements | grep -E '(^|[^A-Za-z0-9_])O_PATH([^A-Za-z0-9_]|$)'
}
check_lock_grant_fd() {
  head=$(grep -E '^static int lock_grant\(' we_contain_lock.c)
  if [ -z "$head" ]; then
    echo "we_contain_lock.c: lock_grant (the one function that makes a rule) is not there"
    return
  fi
  case $head in
    *"const char"*) echo "we_contain_lock.c: lock_grant takes a path: a rule must be made on a descriptor that was compared" ;;
  esac
}
# Rule 67: the way to every nested place is held.  wpe_contain_view_chains hands each list of nested places
# (the masks of both kinds, the granted and the read-only places, the helper) to contain_chain_place, and
# contain_argv_binds binds what it returns, so a folder above a hidden place cannot be renamed.
check_chain_owner() {
  body=$(fn_body wpe_contain_view_chains we_contain.c)
  for list in mask_dirs mask_files grants ro helper; do
    if ! printf '%s\n' "$body" | grep -Eq "contain_chain_place\(.*v->$list(\.v|\))"; then
      echo "we_contain.c: wpe_contain_view_chains does not pass v->$list to contain_chain_place"
    fi
  done
  body=$(fn_body contain_argv_binds we_contain.c)
  case $body in
    *wpe_contain_view_chains\(*) ;;
    *) echo "we_contain.c: contain_argv_binds does not ask wpe_contain_view_chains" ;;
  esac
  case $body in
    *contain_bind_take\(*chains*) ;;
    *) echo "we_contain.c: contain_argv_binds does not bind the folders of chains" ;;
  esac
}
# Rule 58 (line based: it reads the order of the calls as they stand in the text, so a call spelled
# through a pointer or a macro is not seen).  In each view maker no call that adds a place stands after
# contain_view_cover, and contain_toolchains_make (the places the editor derives) stands after
# contain_user_reads_make and contain_lane_places (the places the user chose), so a derived place never
# decides what a chosen one is and no folder shown later shows again what the cover hid.
scan_view_order() {
  awk -F: '{ line = $0; sub(/^[^:]*:[0-9]+:/, "", line) }
    line ~ /^(static|int|void)[^;]*\(/ && line !~ /;[[:space:]]*$/ {
      fn = line; cov = 0; tc = 0; next }
    fn !~ /contain_view_(make|host_command|host_files)\(/ { next }
    {
      s = line
      while (match(s, /contain_(roots_make|grants_make|host_grants_make|user_reads_make|toolchains_make|view_show_[a-z_]*|profile_places|git_protect_make|lane_places|view_cover)[[:space:]]*[(]/)) {
        name = substr(s, RSTART, RLENGTH); sub(/[[:space:]]*[(]/, "", name)
        if (name == "contain_view_cover") cov = 1
        else if (cov) print $0 "  <- " name " after contain_view_cover"
        if (name == "contain_toolchains_make") tc = 1
        if (tc && (name == "contain_lane_places" || name == "contain_user_reads_make"))
          print $0 "  <- " name " after contain_toolchains_make"
        s = substr(s, RSTART + RLENGTH)
      }
    }'
}
# Rule 59: the masks are made by one step.  contain_masks_make is called by contain_view_cover only
# (the unit tests' seam apart), and the lists of masks are appended to by contain_mask_add,
# contain_cover_add and wpe_contain_view_host_runtime only, and by contain_private_add, which gives
# a command an empty folder of its own (a tmpfs it may write) where a host view would show a real one.
scan_masks_make_callers() {
  scan_outside 'contain_masks_make[[:space:]]*[(]' 'contain_(view_cover|masks_make)[(]|wpe_contain_test_masks_make[(]' |
    grep -vE ':[0-9]+:static .*;[[:space:]]*$'
}
scan_mask_writers() {
  scan_outside '(contain_list_push|wpe_contain_list_add)[[:space:]]*[(][[:space:]]*&[A-Za-z_][A-Za-z0-9_]*(->|[.])mask_(dirs|files)[[:space:]]*,|(->|[.])mask_(dirs|files)[.](n|v|cap)[[:space:]]*([+][+]|--|[+]=|=[^=])' \
    'contain_(mask_add|cover_add|private_add)[(]|wpe_contain_view_host_runtime[(]'
}
# Rule 61: the mount table has one reader (contain_mounts_read) and a mount's number one (contain_mount_id_of);
# the other paths of a hidden place are found nowhere else.
# Rule 62: contain_hidden_why is asked by contain_name_why_place (every gate's first reason), by the view's
# check of its places (contain_check_reach) and by the seam of the tests; and contain_name_why_place is
# asked by the gates: the names' gate, the place gate of a listed folder, the place gate of a derived
# one and the workspace gate.
scan_hidden_why_callers() {
  scan_outside 'contain_hidden_why[[:space:]]*[(]' 'contain_(hidden_why|name_why_place|check_reach)[(]|wpe_contain_test_hidden_why[(]' |
    grep -vE ':[0-9]+:static .*;[[:space:]]*$'
}
check_hidden_why_doors() {
  for pair in contain_name_why_not:contain_name_why_place contain_place_why_not:contain_name_why_place \
              contain_place_gate:contain_place_narrow contain_home_link_followed:contain_place_narrow \
              contain_place_narrow:contain_name_why_place contain_roots_gate:contain_name_why_place \
              contain_name_why_place:contain_hidden_why; do
    door=${pair%%:*}
    asked=${pair##*:}
    body=$(awk -v fn="^(static )?[a-z ]*[*]?$door[(]" '$0 ~ fn && $0 !~ /;[[:space:]]*$/ { on = 1 } on { print } on && /^}/ { exit }' we_contain.c)
    case $body in
      *"$asked"*) ;;
      *) echo "we_contain.c: $door does not ask $asked" ;;
    esac
  done
}
# Rule 60: the owner's checks of a view are read by their verify only, so a failed check is a refusal
# with words and never the "-1" a view maker returns for memory.
scan_check_readers() {
  scan_outside 'contain_view_(host_)?check[[:space:]]*[(]' 'contain_view_(host_)?(check|verify)[(]' |
    grep -vE ':[0-9]+:static .*;[[:space:]]*$'
}
# Rule 16: the one way to start takes the writable view's lease and records
# what the watch compares after the command.
check_start_leases() {
  body=$(awk '/^int wpe_contain_start\(/ { on = 1 } on { print } on && /^}/ { exit }' we_contain.c)
  case $body in
    *contain_lease_held*) ;;
    *) echo "we_contain.c: wpe_contain_start does not take the lease (contain_lease_held)" ;;
  esac
  case $body in
    *contain_run_make*) ;;
    *) echo "we_contain.c: wpe_contain_start does not record the watch (contain_run_make)" ;;
  esac
  case $body in
    *contain_look_holds_start*) ;;
    *) echo "we_contain.c: wpe_contain_start does not ask whether a look holds the start (contain_look_holds_start)" ;;
  esac
}
# Rule 26, the look: the layer tells the assistant when a look begins and ends,
# so the waiter sees every question of the watch as one family.  fn_body prints
# a function defined in the first column of a file; first_line is the number of
# the first line of its input that holds a text, or 0.
fn_body() {
  awk -v f="$1" '!on && $0 ~ "^(static )?[a-z][a-z_ ]*[ *]" f "\\(" && $0 !~ /;[[:space:]]*$/ { on = 1 } on { print } on && /^}/ { exit }' "$2"
}
first_line() {
  awk -v t="$1" 'index($0, t) { print NR; found = 1; exit } END { if (!found) print 0 }'
}
# in_order FILE FUNCTION T1 T2 ... : the texts are all there and come in that order in the function.
in_order() {
  src=$1; fn=$2; shift 2
  body=$(fn_body "$fn" "$src")
  prev=0
  for t in "$@"; do
    at=$(printf '%s\n' "$body" | first_line "$t")
    if [ "$at" = 0 ] || [ "$at" -le "$prev" ]; then
      echo "$src: $fn does not have $t after what comes before it"
    fi
    prev=$at
  done
}
check_look_brackets() {
  in_order we_contain.c contain_run_finish 'contain_look_begin(' 'contain_token_take(' 'contain_token_drop(' 'contain_look_end('
  in_order we_contain.c contain_journal_replay_all 'contain_look_begin(' 'wpe_journal_replay_all(' 'contain_look_end('
}
# The replay of a watch record is named only where its family is bracketed.
scan_replay_watch_named() {
  scan_outside '(^|[^A-Za-z0-9_])contain_replay_watch([^A-Za-z0-9_(]|[[:space:]]*[,)])' 'contain_(journal_replay_all|replay_watch)[(]'
}
# The waiter's answers are read in the layer's own readers alone.
scan_look_own_read() {
  scan_outside '(->|[.])look_own[[:space:]]*[)(]' 'contain_look_holds_start[(]'
}
scan_look_state_read() {
  scan_outside '(->|[.])look_state[[:space:]]*[)(]' 'contain_look_state[(]'
}
scan_look_state_call() {
  scan_outside '(^|[^A-Za-z0-9_])contain_look_state[[:space:]]*[(]' 'contain_look_(state|whole|holds_start)[(]'
}
# Rule 10: the contained probe, which asks the system what it can hold, is the owner's alone.
scan_contained_probe() {
  grep -E '(^|[^A-Za-z0-9_])wpe_child_probe_contained[[:space:]]*\('
}
# Rule 11: a start whose program is a wrapper chosen by a caller: the wrapper's vector
# (WpeChildContain.argv) and the supervision flag are set only by the owner.
scan_contain_fields() {
  grep -E '(\.|->)(supervised|contain_argv)[[:space:]]*=|\.argv[[:space:]]*=[[:space:]]*(plan|wrap)'
}
# Rule 30: only the three files that walk the workspace for the record and the
# review may not spell a leading-dot decision.  An allow entry exempts a whole
# function definition or a define, never a mention of its name.  A function that
# walks a directory may not be exempted: its names belong to the owner too.
DOT_ALLOW=${DOT_NAMES_ALLOW:-tests/dot-names.allow}
scan_dot_tokens() {
  awk -F: -v allow="$DOT_ALLOW" '
    BEGIN {
      while ((getline row < allow) > 0) {
        if (row ~ /^[[:space:]]*(#|$)/) continue
        split(row, a, "|")
        if (a[2] == "function") fnok[a[1] SUBSEP a[3]] = 1
        if (a[2] == "define") defok[a[1] SUBSEP a[3]] = 1
      }
      close(allow)
    }
    {
      file = $1
      line = $0
      sub(/^[^:]*:[0-9]+:/, "", line)
      if (indef) {
        if (line ~ /readdir[[:space:]]*[(]/) print $0
        indef = (line ~ /\\[[:space:]]*$/)
        next
      }
      if (infn) {
        if (line ~ /readdir[[:space:]]*[(]/) print $0
        if (line ~ /^}/) infn = 0
        next
      }
      if (line ~ /^#define[[:space:]]/) {
        unit = line
        sub(/^#define[[:space:]]+/, "", unit)
        sub(/[^A-Za-z0-9_].*$/, "", unit)
        if (defok[file SUBSEP unit]) {
          indef = (line ~ /\\[[:space:]]*$/)
          next
        }
      }
      for (key in fnok) {
        split(key, a, SUBSEP)
        if (a[1] != file) continue
        pat = "^[A-Za-z_][A-Za-z0-9_[:space:]\\*]*[[:space:]\\*]" a[2] "[[:space:]]*[(]"
        if (line ~ pat && line !~ /;[[:space:]]*$/) {
          if (line ~ /readdir[[:space:]]*[(]/) print $0
          opens = gsub(/[{]/, "{", line)
          closes = gsub(/[}]/, "}", line)
          infn = (opens == 0 || opens != closes)
          next
        }
      }
      if (line ~ /'\''\.'\''|'\''\\x2e'\''|'\''\\56'\''|'\''\\056'\''/ ||
          line ~ /(^|[^A-Za-z0-9_])(46|0x2e|056)([^A-Za-z0-9_]|$)/ ||
          line ~ /"\."|"\.\."|"\.(git|ai-hook|xwpe)/ ||
          line ~ /"[^"]*\\(x2e|056)/)
        print $0
    }'
}
# scan_dot_walkers: every directory walk outside the record and review files
# must be listed with what it walks and why it is not a review walk.
scan_dot_walkers() {
  awk -F: -v allow="$DOT_ALLOW" '
    BEGIN {
      while ((getline row < allow) > 0) {
        if (row ~ /^[[:space:]]*(#|$)/) continue
        split(row, a, "|")
        if (a[2] == "walker") ok[a[1] SUBSEP a[3]] = 1
      }
      close(allow)
    }
    {
      file = $1
      line = $0
      sub(/^[^:]*:[0-9]+:/, "", line)
      if (line ~ /^[A-Za-z_][A-Za-z0-9_[:space:]\*]*[[:space:]][A-Za-z_][A-Za-z0-9_]*[[:space:]]*[(]/ && line !~ /;[[:space:]]*$/) {
        head = line
        sub(/[[:space:]]*[(].*$/, "", head)
        sub(/^.*[[:space:]\*]/, "", head)
        fn = head
      }
      if (line ~ /readdir[[:space:]]*[(]/ && !ok[file SUBSEP fn]) print $0
      if (line ~ /^}/) fn = ""
    }'
}
# scan_outside_unit PATTERN ALLOWED : the lines that match the pattern inside a
# function or a #define (with its continued lines) whose header does not match ALLOWED.
scan_outside_unit() {
  awk -F: -v pat="$1" -v ok="$2" '{ line = $0; sub(/^[^:]*:[0-9]+:/, "", line) }
    indef { indef = (line ~ /\\[[:space:]]*$/) ; if (line ~ pat && unit !~ ok) print $0; next }
    line ~ /^#define[[:space:]]/ { unit = line; indef = (line ~ /\\[[:space:]]*$/); if (line ~ pat && unit !~ ok) print $0; next }
    line ~ /^(static|int|void|const|char)[^;]*\(/ && line !~ /;[[:space:]]*$/ { unit = line; next }
    line ~ pat { if (unit !~ ok) print $0 }'
}
# Rules 31 to 38: the rooms.  A contained git of the editor has one writable folder of its own, the
# `out/` of its room; the places a start trusts are written by no start.
# Rule 31: a writable place is added to a view of the editor's git only where a room's out/ or a git
# folder's data names are (contain_git_room_make, contain_git_form, contain_git_entry, contain_signing_make),
# and where a lane's own command line names a folder (contain_lane_places: the folders of --rw, which the
# place gate judges like any other), and where an engine's view names the user's home and the
# temporary folders it writes (contain_view_host_files), and an engine's own folder and the folder
# of its copy of the notes (contain_view_engine_folder, contain_engine_notes_place), and the history of
# the repository of a linked worktree, with the worktree's own folder (contain_git_worktree_writes).
# contain_home_hold adds entries of a workspace whose own top it has just made read-only: it narrows.
scan_rw_adds() {
  scan_outside 'list_add[a-z_]*[[:space:]]*[(][[:space:]]*&v->rw' 'contain_(git_room_make|git_form|git_entry|git_way_down|git_hold_in_writable|signing_make|lane_places|git_worktree_writes|view_engine_folder|engine_notes_place|home_hold)[(]'
}
# Rule 32 (over the text with its literals kept): the old scratch folder is spelled nowhere.
scan_scratch() {
  grep -E 'contain_scratch|git-scratch|WS_GIT_SCRATCH|wpe_contain_scratch_set'
}
# Rule 33 (over the text with its literals kept): the places a git is told to keep its objects and
# its index are spelled in the builder of a read's exports and in the lines that make their own
# (the checkpoint's, the one that makes it again for the next editor, and the hooks', in a private
# copy and on the user's own files), nowhere else.
scan_object_index_names() {
  scan_outside_unit '(GIT_OBJECT_DIRECTORY|GIT_INDEX_FILE)=' 'ws_git_store_exports[(]|WS_CHECKPOINT_LINE|WS_TAKE_UP_LINE|WS_HOOKRUN_FMT|WS_HOOKCMT_FMT|WS_COMMIT_(TREE|COMMIT|SIGNED_FMT|FMT)|WS_BEGUN_INDEX_FMT'
}
# Rule 34 (over the text with its literals kept): no line of the editor's git makes a folder; the
# editor makes them in the room before the start.
scan_mkdir_in_git_line() {
  grep -E '"([^"]*[^A-Za-z0-9_"])?mkdir([^A-Za-z0-9_"][^"]*)?"'
}
# Rule 35: a room's folder is made by mkdtemp in the one function that makes rooms.
scan_mkdtemp() {
  scan_outside '(^|[^A-Za-z0-9_])mkdtemp[[:space:]]*[(]' 'contain_room_made_at[(]|contain_dns_own_folder[(]'
}
# Rule 36: a room is made only where a start is made.  Only a maker that exists is listed
# (ws_git_run_with, the commit's stage); the pass that adds the hooks' wait adds its own name here.
scan_room_make() {
  scan_outside '(^|[^A-Za-z0-9_])wpe_contain_room_make[[:space:]]*[(]' 'ws_git_run_with[(]|ws_stage_make[(]|ws_hook_wait_begin[(]'
}
# Rule 39 (over the text with its literals kept): the commit form, the one line that makes the
# review's commit from the stage (WS_COMMIT_FMT and the parts it is built of).  It never spells ` commit -q` (the commit is made
# by commit-tree, from the stage's tree), never `--force-remove`, takes every path-reading git verb
# (add, ls-files, rm) only after --literal-pathspecs, adds the listed paths once, writes the real
# index once (update-index) and moves the branch once (update-ref).
scan_commit_form() {
  awk -F: '
    function bad(l) { return l ~ / commit -q/ || l ~ /--force-remove/ || l ~ /WS_GIT_WORD " (add|ls-files|rm)([^A-Za-z-]|$)/ }
    function count(l) {
      nadd += gsub(/WS_GIT_WORD " (\\"[$]@\\" )?--literal-pathspecs add/, "&", l)
      nidx += gsub(/WS_GIT_WORD " update-index/, "&", l)
      nref += gsub(/WS_GIT_WORD " update-ref/, "&", l)
    }
    function take(l, whole) { if (unit ~ /WS_COMMIT_(HEAD|TREE|COMMIT|STAGE_FMT|SIGNED_FMT|FMT)([^A-Z_]|$)/) { seen = 1; count(l); if (bad(l)) print whole } }
    { line = $0; sub(/^[^:]*:[0-9]+:/, "", line) }
    indef { indef = (line ~ /\\[[:space:]]*$/); take(line, $0); next }
    line ~ /^#define[[:space:]]/ { unit = line; indef = (line ~ /\\[[:space:]]*$/); take(line, $0); next }
    END { if (seen && (nadd != 1 || nidx != 1 || nref != 1)) print "commit form: add " nadd+0 ", update-index " nidx+0 ", update-ref " nref+0 " (each must be 1)" }'
}
# Rule 38: a room's folder is removed only after its start is over, and only by the owner's few
# functions: the folder is walked by contain_room_remove_path (called by the room's own removal,
# by the failure of a room's making and by the replay of a dead editor's record), and that removal,
# contain_room_remove, is reached only from the drop, from the end of a start's run and from the
# editor's end.  A busy room is thereby never removed by a caller that did not ask the owner.
scan_room_remove_path() {
  scan_outside '(^|[^A-Za-z0-9_])contain_room_remove_path[[:space:]]*[(]' 'wpe_contain_room_make[(]|contain_room_remove[(]|contain_room_replay[(]'
}
scan_room_remove() {
  scan_outside '(^|[^A-Za-z0-9_])contain_room_remove[[:space:]]*[(]' 'wpe_contain_room_drop[(]|contain_room_run_over[(]|wpe_contain_rooms_drop_all[(]'
}
# Rule 38 (the walk): the walk that removes a folder of the editor's own is called only by the
# room's removal and the room's seal (we_contain.c), by the run folder's end and the removal of a
# dead editor's run folder (we_rundir.c), and by the drop of a git's run folder (we_gitcopy.c).
scan_tree_drop() {
  scan_outside '(^|[^A-Za-z0-9_])wpe_tree_drop(_below)?[[:space:]]*[(]' 'contain_room_remove_path[(]|wpe_contain_room_seal[(]|wpe_run_folder_end[(]|run_folder_drop_alone[(]|run_folder_reclaim[(]|wpe_ckf_drop[(]|wpe_gitcopy_drop[(]|sweep_alone[(]'
}
# Rule 37: who is still running is decided by the journal primitive alone, and a record is put on
# the disk whole only by it (and a room's `in/` file by the room's own writer).  What a pid is now and
# which boot this is are read by the owner of process identity (we_procid.c) for the journal alone.
scan_liveness() {
  grep -E '(^|[^A-Za-z0-9_])(wpe_child_process_exists|wpe_procid_(read|own_start|same_start|boot|other_boot|start_put|start_take))[[:space:]]*[(]'
}
# Rule 37 (every product source but the journal and the owner): the owner's calls are spelled nowhere else.
# The start word's grammar is the owner's, and the owner line's the journal's: a second place that put or
# took a start word would be a second parser of the line.
scan_procid_use() {
  grep -E '(^|[^A-Za-z0-9_])wpe_procid_(read|own_start|same_start|boot|other_boot|start_put|start_take)[[:space:]]*[(]'
}
# Rule 37: "the editor ended" means the whole process (we_procid.h): the main thread never ends alone, so
# no product source calls pthread_exit.
scan_pthread_exit() {
  grep -E '(^|[^A-Za-z0-9_])pthread_exit[[:space:]]*[(]'
}
scan_record_write() {
  scan_outside '(^|[^A-Za-z0-9_])wpe_write_record[[:space:]]*[(]' 'wpe_contain_room_write_in[(]|wpe_journal_write_whole[(]|contain_dns_file_ensure[(]'
}
# Rule 40: the hooks' changes the user accepted are written to the project by the apply plan alone.  A file
# is written through ws_restore_before_image only by the revert's two restores and by the plan's own write
# and put-back (ws_apply_item_write, ws_apply_item_put_back); the one-by-one apply of an earlier pass
# (ws_hook_apply) and its stage feeder (ws_stage_take_text) are spelled nowhere.
scan_apply_write() {
  scan_outside '(^|[^A-Za-z0-9_])ws_restore_before_image[[:space:]]*[(]' 'ws_restore_git[(]|ws_restore_snapshot[(]|ws_apply_item_write[(]|ws_apply_item_put_back[(]'
}
scan_old_apply() {
  grep -E '(^|[^A-Za-z0-9_])(ws_hook_apply|ws_stage_take_text)[[:space:]]*[(]'
}
# Rules 42 to 47: the hooks' run (pass 3.4).  The run is started in one place and has one profile; its
# line spells no option that changes the hooks' own pathspecs; a room is dropped by three functions; the
# wait never waits on a process; the caches of the managers are named by one predicate.
# Rule 42: the hooks' capture is started only by the wait's own start.
scan_hook_capture_start() {
  scan_outside '(^|[=(,[:space:]])wpe_ai_capture_start_hooks[[:space:]]*[(]' 'ws_hook_wait_begin[(]'
}
# Rule 43: the hooks' profile is named only by the capture that starts them: a run of the hooks never goes
# through the bounded capture (ai_run_capture) or any other face.
scan_hook_profile() {
  awk -F: '{ line = $0; sub(/^[^:]*:[0-9]+:/, "", line) }
    line ~ /^wpe_ai_capture[[:space:]]*[*][[:space:]]*wpe_ai_capture_start_hooks[(]/ { infn = 1 }
    line ~ /wpe_contain_git_hooks/ && !infn { print $0 }
    infn && line ~ /^}/ { infn = 0 }'
}
# Rule 44 (over the text with its literals kept): the hooks' line spells no --literal-pathspecs, which
# exports GIT_LITERAL_PATHSPECS into the hooks' own environment.
scan_hook_literal() {
  awk -F: '
    { line = $0; sub(/^[^:]*:[0-9]+:/, "", line) }
    indef { indef = (line ~ /\\[[:space:]]*$/); if (unit ~ /WS_HOOKRUN_FMT/ && line ~ /literal-pathspecs/) print $0; next }
    line ~ /^#define[[:space:]]/ { unit = line; indef = (line ~ /\\[[:space:]]*$/); if (unit ~ /WS_HOOKRUN_FMT/ && line ~ /literal-pathspecs/) print $0; next }'
}
# Rule 45: a room is dropped by the three functions that own the end of one.
scan_room_drop() {
  scan_outside '(^|[^A-Za-z0-9_])wpe_contain_room_drop[[:space:]]*[(]' 'ws_git_room_finish[(]|ws_store_drop[(]|ws_stage_drop[(]'
}
# Rule 46: no function of the wait waits on a process; the capture's end is the one thing it waits for.
scan_hook_wait_pid() {
  awk -F: '{ line = $0; sub(/^[^:]*:[0-9]+:/, "", line) }
    line ~ /^(static|int|void|const|char)[^;]*\(/ && line !~ /;[[:space:]]*$/ { infn = (line ~ /(ws_hook_wait_|ai_wait_)/); next }
    infn && line ~ /(wpe_child_group_gone|waitpid|wpe_child_wait|(^|[^A-Za-z0-9_])wait[[:space:]]*[(]|(^|[^A-Za-z0-9_])kill[[:space:]]*[(])/ { print $0 }'
}
# Rule 47: where a manager's cache is on the host is asked by the view's own function and the plan's, which
# both read the view's record of what was shown, so a cache is named to the hooks only when it is shown.
scan_hook_cache_host() {
  scan_outside '(^|[^A-Za-z0-9_])contain_hook_cache_host[[:space:]]*[(]' 'contain_hook_caches_show[(]|contain_plan_env_hook_caches[(]'
}
# Rule 48: the old side of a change the hooks made is set by one function, from the editor's own bytes (the
# stage, or its own read); whatever the hooks' copy says it was is never kept.
scan_hook_old_side() {
  scan_outside '(^|[^A-Za-z0-9_])old_text[[:space:]]*=[^=]' 'ws_hook_trust_old[(]'
}
# Rule 49: the room's answers (out/raw, out/blobs, out/hookexit) are read by one function,
# ws_hook_room_changes, which lets across the path, the new bytes and the one bit of the hooks' exit; the
# run's fields that hold them are set by the answers' taker and let go by the run's own free.
scan_hook_room_read() {
  scan_outside '(->|[.])(raw|blobs|rl|bl|hookexit|hl)[^A-Za-z0-9_]' 'ws_hook_room_changes[(]|ws_hook_take_answers[(]|ws_hook_run_free[(]'
}
# Rule 50: no mode of the hooks' copy is kept: the commit's mode is the editor's own knowledge of the file.
scan_hook_modes() {
  grep -E '(^|[^A-Za-z0-9_])(old_mode|new_mode)([^A-Za-z0-9_]|$)'
}
# Rule 51 (over the text with its literals kept): "clean" is never decided from status alone.  The line
# WS_CLEAN_FMT asks ls-files -v (a hidden entry is not tagged H), diff-index --cached, hash-object and status.
scan_clean_form() {
  awk -F: '
    { line = $0; sub(/^[^:]*:[0-9]+:/, "", line) }
    line ~ /^#define[[:space:]]/ { inunit = (line ~ /WS_CLEAN_FMT/); cont = (line ~ /\\[[:space:]]*$/); if (inunit) { seen = 1; text = text line } next }
    inunit && cont { cont = (line ~ /\\[[:space:]]*$/); text = text line; next }
    { inunit = 0 }
    END { if (seen) {
            if (text !~ /ls-files -v/) print "clean form: no ls-files -v"
            if (text !~ /diff-index --cached/) print "clean form: no diff-index --cached"
            if (text !~ /hash-object/) print "clean form: no hash-object"
            if (text !~ /status --porcelain/) print "clean form: no status" } }'
}
# Rule 41: the kind of the apply's journal is registered in one statement of the assistant's places
# function, before it sets the state folder: no replay can run before the folder is set, so every
# kind is known before the first replay.  A call in any other function, or after the state folder is
# set in that one, is named.
scan_journal_kind() {
  awk -F: '{ line = $0; sub(/^[^:]*:[0-9]+:/, "", line) }
    line ~ /^(static|int|void|const|char)[^;]*\(/ && line !~ /;[[:space:]]*$/ { fn = line; seen = 0; next }
    line ~ /wpe_contain_state_set[[:space:]]*[(]/ { seen = 1 }
    line ~ /(^|[^A-Za-z0-9_])wpe_journal_kind[[:space:]]*[(]/ { if (fn !~ /wpe_ai_contain_places_register[(]/ || seen) print $0 }'
}

# Rules 52 to 54: what the editor writes itself is never the run's change (we_ai_ownnames.h).
# Rule 52: the record has one mechanism for the editor's own folders, the owner's.  The old second one (a
# folder the walks skip) is spelled nowhere: not its setter, its test, nor a member of the record or its ask.
scan_old_skip() {
  grep -E '(^|[^A-Za-z0-9_])(wpe_ckrec_set_skip|ck_is_skipped)([^A-Za-z0-9_]|$)|(->|[.])skip([^A-Za-z0-9_]|$)'
}
# Rule 53: every door of the record asks the owner.  tests/own-doors.allow lists, for we_ai_ckrec.c:
#   door|F    a public function a tool's names come in through: the first statement after its spelling is
#             `if (!ck_admit_tool_name(`, and ck_admit_tool_name is the only caller of ck_tool_name_is_own
#   walk|F    the walk of a folder: it asks wpe_own_is_hidden before it hands an entry to ck_walk_entry
#   adder|F   a function that calls ck_put, ck_add_entry or ck_look_folder_entry (a name enters the record)
# A function that adds an entry and is not listed is named, and so is a listed one that no longer does, so
# the list only shrinks and a new way in is a decision.
OWN_DOORS_ALLOW=${OWN_DOORS_ALLOW:-tests/own-doors.allow}
scan_own_doors() {
  awk -F: -v allow="$OWN_DOORS_ALLOW" '
    BEGIN {
      while ((getline row < allow) > 0) {
        if (row ~ /^[[:space:]]*(#|$)/) continue
        split(row, a, "|")
        if (a[1] == "door") door[a[2]] = 1
        if (a[1] == "walk") walk[a[2]] = 1
        if (a[1] == "adder") adder[a[2]] = 1
      }
      close(allow)
    }
    { line = $0; sub(/^[^:]*:[0-9]+:/, "", line) }
    line ~ /^[A-Za-z_][A-Za-z0-9_ \t*]*[ \t*][A-Za-z_][A-Za-z0-9_]*[ \t]*[(]/ && line !~ /;[ \t]*$/ {
      head = line; sub(/[ \t]*[(].*$/, "", head); sub(/^.*[ \t*]/, "", head)
      fn = head; seen[fn] = 1; after = 0
      next
    }
    line ~ /^}/ { fn = ""; next }
    line ~ /^[ \t]/ && line ~ /(^|[^A-Za-z0-9_])(ck_put|ck_add_entry|ck_look_folder_entry)[ \t]*[(]/ {
      called[fn] = 1
      if (!(fn in adder) && !(fn in door)) print $0 "  (adds an entry, not listed as an adder or a door)"
    }
    line ~ /^[ \t]/ && line ~ /(^|[^A-Za-z0-9_])ck_tool_name_is_own[ \t]*[(]/ && fn != "ck_admit_tool_name" {
      print $0 "  (the owner is asked outside ck_admit_tool_name)"
    }
    (fn in door) && after == 1 {
      after = 2
      checked[fn] = 1
      if (line !~ /^[ \t]*if \(!ck_admit_tool_name[ \t]*[(]/) print $0 "  (the first statement of a door is not its ask)"
      next
    }
    (fn in door) && after == 0 && line ~ /(ckrec_spell|ck_spell_at)[ \t]*[(]/ { after = 1; next }
    (fn in walk) && line ~ /(^|[^A-Za-z0-9_])wpe_own_is_hidden[ \t]*[(]/ { asked[fn] = 1 }
    (fn in walk) && line ~ /^[ \t]/ && line ~ /(^|[^A-Za-z0-9_])ck_walk_entry[ \t]*[(]/ && !asked[fn] {
      print $0 "  (an entry is handed on before the owner is asked)"
    }
    END {
      for (f in door) {
        if (!seen[f]) print "tests/own-doors.allow: the door " f " is not in the file (stale row)"
        else if (!checked[f]) print "tests/own-doors.allow: the door " f " has no ask after its spelling"
      }
      for (f in walk) if (!seen[f]) print "tests/own-doors.allow: the walk " f " is not in the file (stale row)"
      for (f in adder) if (!called[f]) print "tests/own-doors.allow: " f " adds no entry any more (stale row)"
    }'
}
# Rule 54: the editor's own places are named by one function, from the owner of the folders (we_write.c);
# the record asks the folders nothing.  The wastebasket has a function of its own: a revert may have to make it, and
# it is named then, for the review that follows in the same run.
scan_own_place_call() {
  scan_outside '(^|[^A-Za-z0-9_])wpe_own_place[[:space:]]*[(]' 'ws_name_(own_place|wastebasket)[(]'
}
scan_record_folders() {
  grep -E '(^|[^A-Za-z0-9_])(wpe_own_dir|wpe_state_dir|wpe_run_dir|wpe_config_dir|wpe_legacy_dir|realpath)[[:space:]]*[(]'
}

# blank_keep FILE... : like blank, but the contents of literals stay.
blank_keep() {
  for f in "$@"; do
    awk "$BLANK_C"' BEGIN { blank_incom = 0 }
      { printf "%s:%d:%s\n", FILENAME, NR, blank_c($0, 1) }' "$f"
  done
}

# selftest_one_scan LABEL FILTER SCAN TEXT WANT : TEXT as a planted we_contain.c, read with FILTER
# (blank or blank_keep) and SCAN; WANT is "named" or "clean".  Prints a line and fails when wrong.
selftest_one_scan() {
  printf '%s\n' "$4" > "$1/c.c"
  got=$($2 "$1/c.c" | $3)
  if [ "$5" = named ] && [ -z "$got" ]; then
    echo "check-contain-sites: the $6 scan does not name a planted offender (blind): $4" >&2
    return 1
  fi
  if [ "$5" = clean ] && [ -n "$got" ]; then
    echo "check-contain-sites: the $6 scan names a line that is fine: $4" >&2
    return 1
  fi
  return 0
}

# selftest_name_rules: the canaries of rules 13b, 13c and 55 to 57, the names of the host view.
selftest_name_rules() {
  td=$1; nbad=0
  FN='static int rogue(ContainVec *a)\n{\n%s\n}'
  while IFS='|' read -r want scan filter text; do
    selftest_one_scan "$td" "$filter" "$scan" "$(printf "$FN" "$text")" "$want" "$scan" || nbad=1
  done <<EOF
named|scan_bind_names|blank_keep| return contain_vec_add3(a, CONTAIN_BW_BIND, src, name);
named|scan_bind_names|blank_keep| return contain_vec_add3(a, CONTAIN_BW_RO, "/tmp/x", "/tmp/y");
named|scan_bind_names|blank_keep| return contain_vec_add(a, CONTAIN_BW_BIND);
clean|scan_bind_names|blank_keep| return contain_vec_add3(a, CONTAIN_BW_RO, "/", "/");
clean|scan_bind_names|blank_keep| rc = contain_vec_add3(a, b[i].opt, b[i].path, b[i].path);
clean|scan_bind_names|blank_keep| return contain_vec_add3(a, CONTAIN_BW_RO, CONTAIN_NULL_DEVICE, v->mask_files.v[i]);
clean|scan_bind_names|blank_keep| return contain_vec_add3(a, CONTAIN_BW_SYMLINK, target, name);
clean|scan_bind_names|blank_keep| return contain_vec_add3(a, CONTAIN_BW_RO, v->dns.file, v->dns.target);
named|scan_bind_names|blank_keep| return contain_vec_add3(a, CONTAIN_BW_RO, v->dns.other, v->dns.target);
named|scan_bind_names|blank_keep| return contain_vec_add3(a, CONTAIN_BW_BIND, v->dns.file, v->dns.target);
named|scan_bind_names|blank_keep| return contain_vec_add3(a, CONTAIN_BW_RO, v->git_front, v->git_over);
named|scan_bind_words|blank_keep| return contain_vec_add3(a, "--bind", src, name);
named|scan_bind_words|blank_keep| return contain_vec_add3(a, "--symlink", src, name);
clean|scan_bind_words|blank_keep| #define CONTAIN_BW_BIND     "--bind"
named|scan_name_emitters|blank| return contain_vec_add3(a, CONTAIN_BW_SYMLINK, x, y);
named|scan_name_emitters|blank| return contain_vec_add2(a, CONTAIN_BW_DIR, x);
named|scan_name_lists_laid|blank| return contain_list_push(&v->links, x);
named|scan_name_lists_laid|blank| return wpe_contain_list_add(&view->name_dirs, x);
named|scan_name_lists_laid|blank| v->link_targets.n = 0;
clean|scan_name_lists_laid|blank| wpe_contain_list_free(&v->links);
named|scan_name_lists_asked|blank| return contain_list_push(&other->name_reals, x);
EOF
  # The two emitters and the writers are clean in their own functions.
  printf 'static int contain_argv_names(ContainVec *a)\n{\n return contain_vec_add3(a, CONTAIN_BW_SYMLINK, x, y);\n}\n' > "$td/c.c"
  if [ -n "$(blank "$td/c.c" | scan_name_emitters)" ]; then
    echo "check-contain-sites: the name-emitter scan names contain_argv_names" >&2
    nbad=1
  fi
  printf 'static int contain_name_lay_link(WpeContainView *v)\n{\n return contain_list_push(&v->links, x);\n}\nstatic int contain_name_remember(WpeContainView *v)\n{\n return contain_list_push(&v->names, x);\n}\n' > "$td/c.c"
  if [ -n "$(blank "$td/c.c" | scan_name_lists_laid)$(blank "$td/c.c" | scan_name_lists_asked)" ]; then
    echo "check-contain-sites: the name-list scans name the lay helpers or contain_name_remember" >&2
    nbad=1
  fi
  mkdir -p "$td/d"
  printf 'static int contain_host_grants_from(WpeContainView *v)\n{\n if (realpath(x, y))\n  return contain_name_ask(v, x, 1, 0);\n return 0;\n}\n' > "$td/d/we_contain.c"
  if [ -z "$(cd "$td/d" && check_name_doors)" ]; then
    echo "check-contain-sites: the door scan does not see a realpath in a door (blind)" >&2
    nbad=1
  fi
  printf 'static int contain_host_grants_from(WpeContainView *v)\n{\n return wpe_contain_list_add(&v->ro, x);\n}\n' > "$td/d/we_contain.c"
  if [ -z "$(cd "$td/d" && check_name_doors)" ]; then
    echo "check-contain-sites: the door scan does not see a door that never asks the owner (blind)" >&2
    nbad=1
  fi
  return $nbad
}

# selftest_view_rules: the canaries of rules 58 to 60, the order of a view maker, its masks and its check.
selftest_view_rules() {
  td=$1; nbad=0
  MK='static int contain_view_make(WpeContainView *v)\n{\n%s\n}'
  OT='static int other(WpeContainView *v)\n{\n%s\n}'
  while IFS='|' read -r want scan fmt text; do
    selftest_one_scan "$td" blank "$scan" "$(printf "$fmt" "$text")" "$want" "$scan" || nbad=1
  done <<EOF
named|scan_view_order|$MK| if (contain_view_cover(v, p) || contain_lane_places(v)) return -1;
named|scan_view_order|$MK| if (contain_view_cover(v, p) || contain_git_protect_make(v, p)) return -1;
named|scan_view_order|$MK| if (contain_toolchains_make(v, x) || contain_user_reads_make(v)) return -1;
named|scan_view_order|$MK| if (contain_toolchains_make(v, x) || contain_lane_places(v)) return -1;
clean|scan_view_order|$MK| if (contain_user_reads_make(v) || contain_lane_places(v) || contain_toolchains_make(v, x) || contain_view_cover(v, p)) return -1;
clean|scan_view_order|$OT| if (contain_view_cover(v, p) || contain_lane_places(v)) return -1;
named|scan_masks_make_callers|$OT| return contain_masks_make(v, p);
clean|scan_masks_make_callers|$OT| return wpe_contain_view_check(v);
named|scan_mask_writers|$OT| return wpe_contain_list_add(&v->mask_dirs, x);
named|scan_mask_writers|$OT| return wpe_contain_list_add(&view->mask_files, x);
clean|scan_mask_writers|$OT| wpe_contain_list_free(&v->mask_dirs);
named|scan_check_readers|$MK| return contain_view_check(v, p, &m);
named|scan_check_readers|$MK| return contain_view_host_check(v, 1);
EOF
  printf 'static int contain_mask_add(WpeContainView *v)\n{\n return wpe_contain_list_add(&v->mask_dirs, x);\n}\nstatic int contain_view_cover(WpeContainView *v)\n{\n return contain_masks_make(v, p);\n}\nstatic int contain_view_verify(WpeContainView *v)\n{\n why = contain_view_check(v, p, &m);\n}\nstatic const char *contain_view_check(WpeContainView *v)\n{\n return 0;\n}\n' > "$td/c.c"
  if [ -n "$(blank "$td/c.c" | scan_mask_writers)$(blank "$td/c.c" | scan_masks_make_callers)$(blank "$td/c.c" | scan_check_readers)" ]; then
    echo "check-contain-sites: a view rule names the mask step, the cover or the verify" >&2
    nbad=1
  fi
  return $nbad
}

# selftest_pin_rules: the canaries of rules 13b (a statement, not a line), 63 and 66, the pin.
selftest_pin_rules() {
  td=$1; nbad=0
  # 13b: a bind with two names split over two lines is named, the same bind with one name is not, and
  # two calls in one statement are both read.
  printf 'static int rogue(ContainVec *a)\n{\n return contain_vec_add3(a, CONTAIN_BW_BIND,\n                         src,\n                         name);\n}\n' > "$td/c.c"
  if [ -z "$(blank_keep "$td/c.c" | scan_bind_names)" ]; then
    echo "check-contain-sites: the bind-name scan does not see a two-line alias bind (blind)" >&2
    nbad=1
  fi
  printf 'static int fine(ContainVec *a)\n{\n return contain_vec_add3(a, CONTAIN_BW_BIND,\n                         b[i].path,\n                         b[i].path);\n}\n' > "$td/c.c"
  if [ -n "$(blank_keep "$td/c.c" | scan_bind_names)" ]; then
    echo "check-contain-sites: the bind-name scan names a two-line bind that has one name" >&2
    nbad=1
  fi
  printf 'static int rogue(ContainVec *a)\n{\n if (contain_vec_add3(a, CONTAIN_BW_RO, x, x) ||\n     contain_vec_add3(a, CONTAIN_BW_RO, y, z))\n  return -1;\n return 0;\n}\n' > "$td/c.c"
  if [ -z "$(blank_keep "$td/c.c" | scan_bind_names)" ]; then
    echo "check-contain-sites: the bind-name scan does not read the second call of a statement (blind)" >&2
    nbad=1
  fi
  # 13b: a definition whose body shares its header line is read like any other, so an alias bind
  # written that way is named and a bind of one name is not.
  printf 'static int rogue(ContainVec *a) { return contain_vec_add3(a, CONTAIN_BW_BIND, src, name); }\n' > "$td/c.c"
  if [ -z "$(blank_keep "$td/c.c" | scan_bind_names)" ]; then
    echo "check-contain-sites: the bind-name scan does not see an alias bind in a one-line definition (blind)" >&2
    nbad=1
  fi
  printf 'static int fine(ContainVec *a) { return contain_vec_add3(a, CONTAIN_BW_BIND, b[i].path, b[i].path); }\n' > "$td/c.c"
  if [ -n "$(blank_keep "$td/c.c" | scan_bind_names)" ]; then
    echo "check-contain-sites: the bind-name scan names a one-line bind that has one name" >&2
    nbad=1
  fi
  # 13b: the body of a one-line definition is read whatever it starts with, so a body that starts
  # with a type word is not taken for the header.
  printf 'static int rogue(ContainVec *a) { int rc = contain_vec_add3(a, CONTAIN_BW_BIND, src, name); return rc; }\n' > "$td/c.c"
  if [ -z "$(blank_keep "$td/c.c" | scan_bind_names)" ]; then
    echo "check-contain-sites: the bind-name scan takes the body of a one-line definition for its header (blind)" >&2
    nbad=1
  fi
  # 13b: the definition of the call itself, written on one line, is a header and not a bind.
  printf 'static int contain_vec_add3(ContainVec *a, const char *opt, const char *x, const char *y) { return 0; }\n' > "$td/c.c"
  if [ -n "$(blank_keep "$td/c.c" | scan_bind_names)" ]; then
    echo "check-contain-sites: the bind-name scan names the one-line definition of contain_vec_add3" >&2
    nbad=1
  fi
  # 13b: the three names of a swap's bind are allowed only inside contain_swap_bind, and it is called only by
  # the two swap functions.
  printf 'static int contain_argv_places(ContainVec *a, const char *opt, const char *src, const char *dst)\n{\n return contain_vec_add3(a, opt, src, dst);\n}\n' > "$td/c.c"
  if [ -z "$(blank_keep "$td/c.c" | scan_bind_names)" ]; then
    echo "check-contain-sites: the bind-name scan lets the swap's names through outside contain_swap_bind (blind)" >&2
    nbad=1
  fi
  printf 'static int contain_argv_places(ContainVec *a)\n{\n return contain_swap_bind(a, CONTAIN_BW_BIND, x, y);\n}\n' > "$td/c.c"
  if [ -z "$(blank_keep "$td/c.c" | scan_bind_names)" ]; then
    echo "check-contain-sites: the bind-name scan lets contain_swap_bind be called outside the swap functions (blind)" >&2
    nbad=1
  fi
  printf 'static int contain_swap_bind(ContainVec *a, const char *opt, const char *src, const char *dst)\n{\n return contain_vec_add3(a, opt, src, dst);\n}\nstatic int contain_argv_swap(ContainVec *a)\n{\n return contain_swap_bind(a, CONTAIN_BW_BIND, x, y);\n}\nstatic int contain_argv_swap_masks(ContainVec *a)\n{\n return contain_swap_bind(a, CONTAIN_BW_RO, x, y);\n}\n' > "$td/c.c"
  if [ -n "$(blank_keep "$td/c.c" | scan_bind_names)" ]; then
    echo "check-contain-sites: the bind-name scan names the swap's own bind and its two callers" >&2
    nbad=1
  fi
  # 13b: the lock's second name is allowed only inside contain_lock_bind, called by contain_argv_program.
  printf 'static int contain_argv_places(ContainVec *a, const char *src)\n{\n return contain_vec_add3(a, CONTAIN_BW_RO, src, CONTAIN_LAYER_LOCK_INSIDE);\n}\n' > "$td/c.c"
  if [ -z "$(blank_keep "$td/c.c" | scan_bind_names)" ]; then
    echo "check-contain-sites: the bind-name scan lets the lock's name through outside contain_lock_bind (blind)" >&2
    nbad=1
  fi
  printf 'static int contain_argv_places(ContainVec *a)\n{\n return contain_lock_bind(a, x);\n}\n' > "$td/c.c"
  if [ -z "$(blank_keep "$td/c.c" | scan_bind_names)" ]; then
    echo "check-contain-sites: the bind-name scan lets contain_lock_bind be called outside contain_argv_program (blind)" >&2
    nbad=1
  fi
  printf 'static int contain_lock_bind(ContainVec *a, const char *src)\n{\n return contain_vec_add3(a, CONTAIN_BW_RO, src, CONTAIN_LAYER_LOCK_INSIDE);\n}\nstatic int contain_argv_program(ContainVec *a)\n{\n return contain_lock_bind(a, x);\n}\n' > "$td/c.c"
  if [ -n "$(blank_keep "$td/c.c" | scan_bind_names)" ]; then
    echo "check-contain-sites: the bind-name scan names the lock's own bind and its caller" >&2
    nbad=1
  fi
  # 66: an open without O_CLOEXEC in the pin's header, on one line and over two.
  printf 'static inline int f(void)\n{\n return openat(fd, x, O_PATH | O_NOFOLLOW);\n}\n' > "$td/c.h"
  if [ -z "$(blank "$td/c.h" | scan_pin_opens)" ]; then
    echo "check-contain-sites: the pin-open scan does not see an open without O_CLOEXEC (blind)" >&2
    nbad=1
  fi
  printf 'static inline int f(void)\n{\n return openat(fd, x,\n               O_PATH | O_NOFOLLOW);\n}\n' > "$td/c.h"
  if [ -z "$(blank "$td/c.h" | scan_pin_opens)" ]; then
    echo "check-contain-sites: the pin-open scan does not see a two-line open without O_CLOEXEC (blind)" >&2
    nbad=1
  fi
  printf 'static inline int f(void)\n{\n return openat(fd, x,\n               O_PATH | O_NOFOLLOW | O_CLOEXEC);\n}\nstatic inline int wpe_pin_open(const char *p)\n{\n return wpe_pin_open(p);\n}\n' > "$td/c.h"
  if [ -n "$(blank "$td/c.h" | scan_pin_opens)" ]; then
    echo "check-contain-sites: the pin-open scan names a close-on-exec open or a call of wpe_pin_open" >&2
    nbad=1
  fi
  # 63: a list the vector binds and the pin does not read is named; one the pin reads is not, and a
  # list whose name starts with another's (ro and roots) is not taken for it.
  mkdir -p "$td/p"
  printf 'static int contain_argv_binds(ContainVec *a, const WpeContainView *v)\n{\n for (i = 0; i < v->extra.n; i++)\n  contain_bind_take(b, &n, CONTAIN_BW_BIND, v->extra.v[i]);\n return 0;\n}\nstatic int contain_view_pin(WpeContainView *v)\n{\n const WpeContainList *lists[] = { &v->roots, &v->ro };\n return 0;\n}\n' > "$td/p/we_contain.c"
  if [ -z "$(cd "$td/p" && check_pin_lists)" ]; then
    echo "check-contain-sites: the pin-list scan does not see a bound list the pin leaves out (blind)" >&2
    nbad=1
  fi
  printf 'static int contain_argv_binds(ContainVec *a, const WpeContainView *v)\n{\n for (i = 0; i < v->ro.n; i++)\n  contain_bind_take(b, &n, CONTAIN_BW_RO, v->ro.v[i]);\n return 0;\n}\nstatic int contain_view_pin(WpeContainView *v)\n{\n const WpeContainList *lists[] = { &v->roots };\n return 0;\n}\n' > "$td/p/we_contain.c"
  if [ -z "$(cd "$td/p" && check_pin_lists)" ]; then
    echo "check-contain-sites: the pin-list scan takes the pin of roots for the pin of ro (blind)" >&2
    nbad=1
  fi
  printf 'static int contain_argv_binds(ContainVec *a, const WpeContainView *v)\n{\n for (i = 0; i < v->ro.n; i++)\n  contain_bind_take(b, &n, CONTAIN_BW_RO, v->ro.v[i]);\n return contain_vec_add3(a, CONTAIN_BW_RO, CONTAIN_NULL_DEVICE, v->mask_files.v[i]);\n}\nstatic int contain_view_pin(WpeContainView *v)\n{\n const WpeContainList *lists[] = { &v->ro };\n return 0;\n}\n' > "$td/p/we_contain.c"
  if [ -n "$(cd "$td/p" && check_pin_lists)" ]; then
    echo "check-contain-sites: the pin-list scan names a list the pin reads, or a mask" >&2
    nbad=1
  fi
  # 63, the chains: the vector binds them, so the pin must ask for them, through the one function that does.
  CHAIN_BIND='static int contain_argv_binds(ContainVec *a, const WpeContainView *v)\n{\n for (i = 0; i < chains.n; i++)\n  contain_bind_take(b, &n, CONTAIN_BW_BIND, chains.v[i]);\n return 0;\n}\n'
  printf "${CHAIN_BIND}static int contain_view_pin(WpeContainView *v)\n{\n const WpeContainList *lists[] = { &v->roots };\n return 0;\n}\n" > "$td/p/we_contain.c"
  if [ -z "$(cd "$td/p" && check_pin_lists)" ]; then
    echo "check-contain-sites: the pin-list scan does not see bound chains that the pin leaves out (blind)" >&2
    nbad=1
  fi
  printf "${CHAIN_BIND}static int contain_pin_chains(WpeContainView *v)\n{\n return 0;\n}\nstatic int contain_view_pin(WpeContainView *v)\n{\n rc = contain_pin_chains(v);\n return 0;\n}\n" > "$td/p/we_contain.c"
  if [ -z "$(cd "$td/p" && check_pin_lists)" ]; then
    echo "check-contain-sites: the pin-list scan does not see a chain pin that never asks for the chains (blind)" >&2
    nbad=1
  fi
  printf "${CHAIN_BIND}static int contain_pin_chains(WpeContainView *v)\n{\n return wpe_contain_view_chains(v, &chains);\n}\nstatic int contain_view_pin(WpeContainView *v)\n{\n rc = contain_pin_chains(v);\n return 0;\n}\n" > "$td/p/we_contain.c"
  if [ -n "$(cd "$td/p" && check_pin_lists)" ]; then
    echo "check-contain-sites: the pin-list scan names a pin that asks for the chains" >&2
    nbad=1
  fi
  # 64: a place opened with O_PATH in the helper's files, on one line and over two, is named; the pin's own
  # call is not; and a lock_grant that takes a path is named, one that takes a descriptor is not.
  printf 'static int f(void)\n{\n return open(path, O_PATH | O_CLOEXEC);\n}\n' > "$td/c.c"
  if [ -z "$(blank "$td/c.c" | scan_lock_path_opens)" ]; then
    echo "check-contain-sites: the lock-open scan does not see an O_PATH open (blind)" >&2
    nbad=1
  fi
  printf 'static int f(void)\n{\n return open(path,\n             O_NOFOLLOW | O_PATH);\n}\n' > "$td/c.c"
  if [ -z "$(blank "$td/c.c" | scan_lock_path_opens)" ]; then
    echo "check-contain-sites: the lock-open scan does not see a two-line O_PATH open (blind)" >&2
    nbad=1
  fi
  printf 'static int f(void)\n{\n /* an open with O_PATH is the pin'"'"'s */\n return wpe_pin_open(path);\n}\n' > "$td/c.c"
  if [ -n "$(blank "$td/c.c" | scan_lock_path_opens)" ]; then
    echo "check-contain-sites: the lock-open scan names the pin's call or a comment" >&2
    nbad=1
  fi
  mkdir -p "$td/l"
  printf 'static int lock_grant(int ruleset, const char *path, uint64_t rights)\n{\n return 0;\n}\n' > "$td/l/we_contain_lock.c"
  if [ -z "$(cd "$td/l" && check_lock_grant_fd)" ]; then
    echo "check-contain-sites: the lock-grant scan does not see a grant that takes a path (blind)" >&2
    nbad=1
  fi
  printf 'static int lock_grant(int ruleset, int fd, uint64_t rights)\n{\n return 0;\n}\n' > "$td/l/we_contain_lock.c"
  if [ -n "$(cd "$td/l" && check_lock_grant_fd)" ]; then
    echo "check-contain-sites: the lock-grant scan names a grant that takes a descriptor" >&2
    nbad=1
  fi
  printf 'static int other(void)\n{\n return 0;\n}\n' > "$td/l/we_contain_lock.c"
  if [ -z "$(cd "$td/l" && check_lock_grant_fd)" ]; then
    echo "check-contain-sites: the lock-grant scan does not see a lock owner with no lock_grant (blind)" >&2
    nbad=1
  fi
  return $nbad
}

# selftest_dot_structure: exercise definition-scoped exemptions and the walker list.
selftest_dot_structure() {
  t=$1
  saved_allow=$DOT_ALLOW
  bad=0
  DOT_ALLOW=$t/dot-names.allow
  printf '%s|function|ws_root|test exemption\n' "$t/we_ai_ws.c" > "$DOT_ALLOW"

  printf '%s\n' 'static const char *other(void) { return ws_root("."); }' > "$t/we_ai_ws.c"
  rows=$(blank_keep "$t/we_ai_ws.c" | scan_dot_tokens)
  if ! printf '%s\n' "$rows" | grep -q 'other'; then
    echo 'check-contain-sites: a mention outside an exempt definition was missed' >&2
    bad=1
  fi

  printf '%s\n' \
    'static const char *ws_root(void) { return "."; }' \
    'static const char *other(void) { return "."; }' > "$t/we_ai_ws.c"
  rows=$(blank_keep "$t/we_ai_ws.c" | scan_dot_tokens)
  if [ "$(printf '%s\n' "$rows" | wc -l)" -ne 1 ] || ! printf '%s\n' "$rows" | grep -q 'other'; then
    echo 'check-contain-sites: a one-line exemption leaked into the next function' >&2
    printf '%s\n' "$rows" >&2
    bad=1
  fi

  printf '%s\n' \
    'static int ws_root(void) {' \
    ' return readdir(dir) != NULL;' \
    '}' > "$t/we_ai_ws.c"
  if [ -z "$(blank_keep "$t/we_ai_ws.c" | scan_dot_tokens)" ]; then
    echo 'check-contain-sites: an exempt function may not walk a directory' >&2
    bad=1
  fi

  printf '%s\n' \
    'static int contain_new_walker(void) {' \
    ' while ((de = readdir(dir)) != NULL) continue;' \
    '}' > "$t/we_contain.c"
  if [ -z "$(blank_keep "$t/we_contain.c" | scan_dot_walkers)" ]; then
    echo 'check-contain-sites: a new directory walker was missed' >&2
    bad=1
  fi

  DOT_ALLOW=$saved_allow
  return $bad
}

# selftest_own_rules: the canaries of rules 52 to 54.  Each scan must name a planted offender and leave a
# planted clean line alone.
selftest_own_rules() {
  t=$1
  saved_doors=$OWN_DOORS_ALLOW
  bad=0
  OWN_DOORS_ALLOW=$t/own-doors.allow
  printf '%s\n' 'door|wpe_ckrec_listed|x' 'walk|ck_walk_dir|x' 'adder|ck_add_entry|x' > "$OWN_DOORS_ALLOW"
  # the clean shape of a door, a walk and an adder: nothing named
  printf '%s\n' \
    'static CkEntry *ck_add_entry(WpeCkRecord *r)' \
    '{' \
    ' return ck_put(r);' \
    '}' \
    'void wpe_ckrec_listed(WpeCkRecord *r, const char *path)' \
    '{' \
    ' char p[9];' \
    ' if (ckrec_spell(path, p, sizeof p) != 0) return;' \
    ' if (!ck_admit_tool_name(r, 0, p, 0)) return;' \
    ' (void)ck_add_entry(r);' \
    '}' \
    'static int ck_walk_dir(WpeCkRecord *r)' \
    '{' \
    ' if (wpe_own_is_hidden(dir, name)) continue;' \
    ' ck_walk_entry(r);' \
    '}' \
    'static int ck_admit_tool_name(const WpeCkRecord *r)' \
    '{' \
    ' return !ck_tool_name_is_own(r);' \
    '}' \
    'static void ck_walk_entry(WpeCkRecord *r)' \
    '{' \
    ' (void)ck_add_entry(r);' \
    '}' > "$t/we_ai_ckrec.c"
  # ck_walk_entry is not listed in this planted allow file: it is the one named, and only it
  rows=$(blank "$t/we_ai_ckrec.c" | scan_own_doors)
  if [ "$(printf '%s\n' "$rows" | grep -c 'ck_add_entry(r)')" != 1 ] || \
     ! printf '%s\n' "$rows" | grep -q 'not listed as an adder'; then
    echo 'check-contain-sites: the doors scan does not name exactly an unlisted adder' >&2
    printf '%s\n' "$rows" >&2
    bad=1
  fi
  printf '%s\n' 'adder|ck_walk_entry|x' >> "$OWN_DOORS_ALLOW"
  if [ -n "$(blank "$t/we_ai_ckrec.c" | scan_own_doors)" ]; then
    echo 'check-contain-sites: the doors scan names the clean shape' >&2
    blank "$t/we_ai_ckrec.c" | scan_own_doors >&2
    bad=1
  fi
  # a door whose ask is not the first statement after the spelling
  printf '%s\n' \
    'void wpe_ckrec_listed(WpeCkRecord *r, const char *path)' \
    '{' \
    ' if (ckrec_spell(path, p, sizeof p) != 0) return;' \
    ' look(p);' \
    ' if (!ck_admit_tool_name(r, 0, p, 0)) return;' \
    '}' > "$t/we_ai_ckrec.c"
  if ! blank "$t/we_ai_ckrec.c" | scan_own_doors | grep -q 'first statement of a door'; then
    echo 'check-contain-sites: the doors scan does not see a door that asks late (blind)' >&2
    bad=1
  fi
  # a door that never asks
  printf '%s\n' \
    'void wpe_ckrec_listed(WpeCkRecord *r, const char *path)' \
    '{' \
    ' if (ckrec_spell(path, p, sizeof p) != 0) return;' \
    ' (void)ck_add_entry(r);' \
    '}' > "$t/we_ai_ckrec.c"
  if ! blank "$t/we_ai_ckrec.c" | scan_own_doors | grep -q 'first statement of a door'; then
    echo 'check-contain-sites: the doors scan does not see a door with no ask (blind)' >&2
    bad=1
  fi
  # the owner asked outside its one caller
  printf '%s\n' \
    'static void ck_other(WpeCkRecord *r)' \
    '{' \
    ' if (ck_tool_name_is_own(r, 0, p, 0)) return;' \
    '}' > "$t/we_ai_ckrec.c"
  if ! blank "$t/we_ai_ckrec.c" | scan_own_doors | grep -q 'outside ck_admit_tool_name'; then
    echo 'check-contain-sites: the doors scan does not see the owner asked outside its caller (blind)' >&2
    bad=1
  fi
  # a walk that hands an entry on before it asks
  printf '%s\n' \
    'static int ck_walk_dir(WpeCkRecord *r)' \
    '{' \
    ' ck_walk_entry(r);' \
    ' if (wpe_own_is_hidden(dir, name)) continue;' \
    '}' > "$t/we_ai_ckrec.c"
  if ! blank "$t/we_ai_ckrec.c" | scan_own_doors | grep -q 'before the owner is asked'; then
    echo 'check-contain-sites: the doors scan does not see a walk that asks late (blind)' >&2
    bad=1
  fi
  # a stale row: the listed adder no longer adds
  printf '%s\n' 'static void ck_quiet(void)' '{' ' return;' '}' > "$t/we_ai_ckrec.c"
  if ! blank "$t/we_ai_ckrec.c" | scan_own_doors | grep -q 'stale row'; then
    echo 'check-contain-sites: the doors scan does not see a stale row (blind)' >&2
    bad=1
  fi
  OWN_DOORS_ALLOW=$saved_doors
  # rule 52: the old skip, in each of its spellings, and not the names that only look like it
  for planted in ' wpe_ckrec_set_skip(r, p);' ' if (ck_is_skipped(r, path)) return;' ' r->skip = x;' ' ask.skip = y;'; do
    printf '%s\n' "$planted" > "$t/c.c"
    if [ -z "$(blank "$t/c.c" | scan_old_skip)" ]; then
      echo "check-contain-sites: the old-skip scan does not see a planted offender (blind): $planted" >&2
      bad=1
    fi
  done
  for planted in ' return wpe_own_scope_skips(name);' ' t->skipped++;' ' rd->skipping = 1;'; do
    printf '%s\n' "$planted" > "$t/c.c"
    if [ -n "$(blank "$t/c.c" | scan_old_skip)" ]; then
      echo "check-contain-sites: the old-skip scan names a line that only looks like it: $planted" >&2
      bad=1
    fi
  done
  # rule 54: a place named outside its one function, and the record asking the folders
  printf 'static void rogue(void)\n{\n wpe_own_place(p);\n}\n' > "$t/c.c"
  if [ -z "$(blank "$t/c.c" | scan_own_place_call)" ]; then
    echo 'check-contain-sites: the place scan does not see a place named in another function (blind)' >&2
    bad=1
  fi
  printf 'static void ws_name_own_place(int kind)\n{\n wpe_own_place(own.path);\n}\nint wpe_own_place_holds(const char *p)\n{\n return 0;\n}\n' > "$t/c.c"
  if [ -n "$(blank "$t/c.c" | scan_own_place_call)" ]; then
    echo 'check-contain-sites: the place scan names the one function that names places' >&2
    bad=1
  fi
  for planted in ' rc = wpe_own_dir(WPE_OWN_STATE, NULL, 0, &o, &w);' ' if (realpath(p, real)) return;' ' wpe_state_dir(d, n);'; do
    printf '%s\n' "$planted" > "$t/c.c"
    if [ -z "$(blank "$t/c.c" | scan_record_folders)" ]; then
      echo "check-contain-sites: the record-folders scan does not see a planted offender (blind): $planted" >&2
      bad=1
    fi
  done
  return $bad
}

selftest() {
  . "$HERE/workdir.sh"
  work_dir check-contain-sites 1
  T=$WORK
  bad=0
  selftest_dot_structure "$T" || bad=1
  selftest_own_rules "$T" || bad=1
  # each: name|scan|planted offender
  while IFS='|' read -r name scan planted; do
    printf '%s\n' "$planted" > "$T/c.c"
    if [ -z "$(blank "$T/c.c" | $scan)" ]; then
      echo "check-contain-sites: the $name scan does not see a planted offender (blind): $planted" >&2
      bad=1
    fi
  done <<EOF
starts|scan_starts| rc = wpe_child_start(&spec, &c, ended, data);
starts|scan_starts| out = wpe_child_capture(argv, buf, n, 5, &st, "x");
starts|scan_starts| rc = wpe_startplan_start(p, argv, &io, &c, ended, data);
starts|scan_starts| rc = wpe_startplan_start_words(p, &io, &c, ended, data);
starts|scan_starts| rc = wpe_startplan_start_carried(p, &io, &c, ended, data);
starts|scan_starts| rc = wpe_startplan_capture(p, out, max, 5000, &st, "x");
starts|scan_starts| rc = wpe_startplan_probe(p, out, max, 5000, &st, "x");
starts|scan_starts| rc = wpe_startplan_run_to_file(p, path, 5000, &st, "x");
starts|scan_starts| p = wpe_startplan_fixed(kind, "x", argv);
origin|scan_origin| spec.origin = WPE_CHILD_ORIGIN_AI;
unprofiled|scan_unprofiled| rc = wpe_contain_start(NULL, &spec, &c, ended, data);
unprofiled|scan_unprofiled| rc = wpe_contain_start(p, &spec, &c, ended, data);
oldfaces|scan_old_faces| out = wpe_ai_run_capture(cmd);
oldfaces|scan_old_faces| out = wpe_ai_run_capture_status(cmd, &st);
oldfaces|scan_old_faces| c = wpe_ai_capture_start(cmd, 5, done, ud);
exec|scan_exec| execvp(argv[0], argv);
exec|scan_exec| execve(prog, argv, envp);
lookup|scan_wrapper_lookup| found = contain_wrapper_find(getenv("PATH"), out, n);
lookup|scan_wrapper_lookup| found = contain_wrapper_find(name, out, n);
probe|scan_contained_probe| ran = wpe_child_probe_contained(&c, argv, out, n, 5000, &st, "x");
fields|scan_contain_fields| spec.contain->supervised = 1;
fields|scan_contain_fields| plan.child.supervised = 1;
EOF
  # The literals are kept for the wrapper names: its own canaries.
  while IFS='|' read -r name scan planted; do
    printf '%s\n' "$planted" > "$T/c.c"
    if [ -z "$(blank_keep "$T/c.c" | $scan)" ]; then
      echo "check-contain-sites: the $name scan does not see a planted offender (blind): $planted" >&2
      bad=1
    fi
  done <<EOF
wrapper|scan_wrapper_names| char *p = "/usr/bin/bwrap";
wrapper|scan_wrapper_names| const char *w = "pasta";
wrapper|scan_wrapper_names| snprintf(cmd, n, "pasta --config-net -- %s", x);
gitnames|scan_git_names| char *n = ".git";
gitnames|scan_git_names| if (strcmp(name, "hooks") == 0) return 1;
gitnames|scan_git_names| static const char *k = "gitdir:";
runmark|scan_runmark_names| static const char *t = "Taskfile.yml";
runmark|scan_runmark_names| if (!strcmp(base, ".github/workflows")) return 1;
EOF
  while IFS='|' read -r name scan planted; do
    printf '%s\n' "$planted" > "$T/c.c"
    if [ -z "$(blank_keep "$T/c.c" | $scan)" ]; then
      echo "check-contain-sites: the $name scan does not see a planted offender (blind): $planted" >&2
      bad=1
    fi
  done <<EOF
facts|scan_facts_question| static const char *q = "config --list --show-origin -z";
facts|scan_facts_question| return ai_run_capture(cmd, 10, status, NULL, &wpe_contain_git_facts);
editnames|scan_edit_tool_names| static const char *k = "AGENTS.md";
editnames|scan_edit_tool_names| if (!strcmp(comp, ".husky")) return 1;
editnames|scan_edit_tool_names| {"lefthook-local.yaml", 0},
configkeys|scan_config_keys| if (!strcasecmp(key, "hookspath")) n = v;
configkeys|scan_config_keys| static const char *sec = "[include]";
configkeys|scan_config_keys| char *k = "includeIf";
attrsuppress|scan_attr_suppression| "GIT_ATTR_SOURCE=4b825dc642cb6eb9a060e54bf8d69288fbee4904",
attrsuppress|scan_attr_suppression| static const char *flags = "--no-ext-diff --no-textconv";
attrsuppress|scan_attr_suppression| "GIT_CONFIG_KEY_5=core.attributesFile",
dottokens|scan_dot_tokens|  if (name[0] == '\x2e') return 1;
dottokens|scan_dot_tokens|  if (name[0] == '\56') return 1;
dottokens|scan_dot_tokens|  if (name[0] == '\056') return 1;
dottokens|scan_dot_tokens|  if (name[0] == 46) return 1;
dottokens|scan_dot_tokens|  if (name[0] == 0x2e) return 1;
dottokens|scan_dot_tokens|  if (name[0] == 056) return 1;
dottokens|scan_dot_tokens|  if (!strcmp(name, ".")) return 1;
dottokens|scan_dot_tokens|  if (!strcmp(name, "..")) return 1;
dottokens|scan_dot_tokens|  if (!strcmp(name, ".git")) continue;
dottokens|scan_dot_tokens|  if (strncmp(name, ".ai-hook-", 9) == 0) return 1;
dottokens|scan_dot_tokens|  if (!strcmp(leaf, ".xwpe-ai-session")) return 1;
dottokens|scan_dot_tokens|  static const char *s = "abc\x2edef";
dottokens|scan_dot_tokens|  static const char *s = "abc\056def";
dothidden|scan_dot_tokens|  if (de->d_name[0] == '.') { ck_walk_hidden(r, side, path, &seen); continue; }
dothidden|scan_dot_tokens|  (void)ck_add_entry(r, side, p, &seen, leaf[0] == '.');
dothidden|scan_dot_tokens|  if (*de->d_name == '.') { ck_walk_hidden(r, side, path, &seen); continue; }
dothidden|scan_dot_tokens|  if (rel[0] == '.') return 1;
dothidden|scan_dot_tokens|  if (*name != '.') return 0;
dothidden|scan_dot_tokens|  if ('.' == name[0]) return 1;
EOF
  while IFS='|' read -r name scan planted; do
    printf '%s\n' "$planted" > "$T/c.c"
    if [ -z "$(blank "$T/c.c" | $scan)" ]; then
      echo "check-contain-sites: the $name scan does not see a planted offender (blind): $planted" >&2
      bad=1
    fi
  done <<EOF
askinstall|scan_ask_install| wpe_path_git_ask_set(my_asker);
attrswitch|scan_attr_switch| wpe_contain_git_attrs_ignore(1);
EOF
  while IFS='|' read -r name scan clean; do
    printf '%s\n' "$clean" > "$T/c.c"
    if [ -n "$(blank_keep "$T/c.c" | $scan)" ]; then
      echo "check-contain-sites: the $name scan names a line that is fine: $clean" >&2
      bad=1
    fi
  done <<EOF
editnames|scan_edit_tool_names| static const char *k = "AGENTS.mdx";
editnames|scan_edit_tool_names| /* the .husky folder */
configkeys|scan_config_keys| static const char *k = "core.pager";
dothidden|scan_dot_tokens| if (de->d_name[0] == '/') continue;
dothidden|scan_dot_tokens| static int ws_scope_skips_dotfile(const char *name) { return name[0] == '/'; }
dothidden|scan_dot_tokens| if (l == 2 && p[0] == '/' && p[1] == '/') return 0;
dothidden|scan_dot_tokens| if (*q == '/') { q++; }
dothidden|scan_dot_tokens| snprintf(name, sizeof name, WPE_OWN_FMT_HOOK, (long)getpid(), w->datnam);
dothidden|scan_dot_tokens| static const char *suffix = "gitattributes";
dothidden|scan_dot_tokens| enum { WIDTH = 460, HEX = 0x2ef, OCTAL = 0560 };
attrsuppress|scan_attr_suppression| /* GIT_ATTR_SOURCE is set by the builder */
EOF
  while IFS='|' read -r name scan planted; do
    printf '%s\n' "$planted" > "$T/c.c"
    if [ -z "$(blank "$T/c.c" | $scan)" ]; then
      echo "check-contain-sites: the $name scan does not see a planted offender (blind): $planted" >&2
      bad=1
    fi
  done <<EOF
walkdepth|scan_walk_depth| #define GW_WALK_DEPTH 12
walkdepth|scan_walk_depth| if (depth >= WPE_GIT_WALK_DEPTH) return 0;
EOF
  while IFS='|' read -r name scan clean; do
    printf '%s\n' "$clean" > "$T/c.c"
    if [ -n "$(blank "$T/c.c" | $scan)" ]; then
      echo "check-contain-sites: the $name scan names a line that is fine: $clean" >&2
      bad=1
    fi
  done <<EOF
walkdepth|scan_walk_depth| /* there is no GW_WALK_DEPTH any more */
walkdepth|scan_walk_depth| #define GW_WALK_ENTRIES 1000000
EOF
  while IFS='|' read -r name scan clean; do
    printf '%s\n' "$clean" > "$T/c.c"
    if [ -n "$(blank_keep "$T/c.c" | $scan)" ]; then
      echo "check-contain-sites: the $name scan names a line that is fine: $clean" >&2
      bad=1
    fi
  done <<EOF
gitnames|scan_git_names| const char *c = ".gitconfig";
gitnames|scan_git_names| /* the .git folder */
EOF
  # Rules 13 to 15 read a function's body: a planted we_contain.c per canary.
  printf 'static int rogue(ContainVec *a)\n{\n return contain_vec_add3(a, CONTAIN_BW_BIND, x, x);\n}\n' > "$T/c.c"
  if [ -z "$(blank "$T/c.c" | scan_bind_sites)" ]; then
    echo "check-contain-sites: the bind-site scan does not see a bind outside the ordered one (blind)" >&2
    bad=1
  fi
  printf 'static int contain_argv_binds(ContainVec *a)\n{\n return contain_vec_add3(a, CONTAIN_BW_BIND, x, x);\n}\n' > "$T/c.c"
  if [ -n "$(blank "$T/c.c" | scan_bind_sites)" ]; then
    echo "check-contain-sites: the bind-site scan names the ordered bind" >&2
    bad=1
  fi
  selftest_name_rules "$T" || bad=1
  selftest_view_rules "$T" || bad=1
  selftest_pin_rules "$T" || bad=1
  mkdir "$T/g"
  # Rule 67: a chain maker that skips one list of nested places, or binds that skip the chains.
  CHAIN_LISTS=' if (contain_chain_place(chains, v, v->mask_dirs.v[i])) return -1;\n if (contain_chain_place(chains, v, v->grants.v[i])) return -1;\n if (contain_chain_place(chains, v, v->ro.v[i])) return -1;\n return contain_chain_place(chains, v, v->helper);\n'
  CHAIN_FILES=' if (contain_chain_place(chains, v, v->mask_files.v[i])) return -1;\n'
  CHAIN_BINDS='static int contain_argv_binds(ContainVec *a)\n{\n wpe_contain_view_chains(v, &chains);\n contain_bind_take(b, &n, X, chains.v[i]);\n return 0;\n}\n'
  printf "int wpe_contain_view_chains(const WpeContainView *v)\n{\n$CHAIN_LISTS return 0;\n}\n$CHAIN_BINDS" > "$T/g/we_contain.c"
  if [ -z "$(cd "$T/g" && check_chain_owner)" ]; then
    echo "check-contain-sites: the chain scan does not see a list of nested places left out (blind)" >&2
    bad=1
  fi
  printf "int wpe_contain_view_chains(const WpeContainView *v)\n{\n$CHAIN_LISTS$CHAIN_FILES return 0;\n}\n$CHAIN_BINDS" > "$T/g/we_contain.c"
  if [ -n "$(cd "$T/g" && check_chain_owner)" ]; then
    echo "check-contain-sites: the chain scan names a chain maker that passes every list" >&2
    bad=1
  fi
  printf "int wpe_contain_view_chains(const WpeContainView *v)\n{\n$CHAIN_LISTS$CHAIN_FILES return 0;\n}\nstatic int contain_argv_binds(ContainVec *a)\n{\n return 0;\n}\n" > "$T/g/we_contain.c"
  if [ -z "$(cd "$T/g" && check_chain_owner)" ]; then
    echo "check-contain-sites: the chain scan does not see binds that skip the chains (blind)" >&2
    bad=1
  fi
  # Rule 65: the helper of both vectors gets the --same entries, from the one function that writes them.
  SAME_HOST='char **wpe_contain_host_argv(const WpeContainView *v)\n{\n if (contain_argv_helper(&a, v))\n  return NULL;\n return a.v;\n}\n'
  SAME_PROGRAM='static int contain_argv_program(ContainVec *a)\n{\n return contain_argv_helper(a, v);\n}\n'"$SAME_HOST"
  SAME_HELPER='static int contain_argv_helper(ContainVec *a)\n{\n return contain_argv_same(a, v);\n}\n'
  SAME_KEEP='static int contain_plan_pins_keep(WpeContainPlan *plan)\n{\n if (contain_pin_watched(v, i))\n  return wpe_contain_list_add(\&plan->pins, v->pins.v[i]);\n return 0;\n}\n'
  SAME_EMITTER='static int contain_argv_same(ContainVec *a)\n{\n if (contain_pin_watched(v, i))\n  return contain_vec_add2(a, WPE_CONTAIN_OPT_SAME, v->pins.v[i]);\n return 0;\n}\n'"$SAME_KEEP"
  printf "$SAME_PROGRAM$SAME_HELPER$SAME_EMITTER" > "$T/g/we_contain.c"
  if [ -n "$(cd "$T/g" && check_same_entries)" ]; then
    echo "check-contain-sites: the --same scan names a vector that carries the entries" >&2
    bad=1
  fi
  printf 'static int contain_argv_program(ContainVec *a)\n{\n return contain_vec_add(a, v->helper);\n}\n%s%s%s' "$SAME_HOST" "$SAME_HELPER" "$SAME_EMITTER" > "$T/g/we_contain.c"
  if [ -z "$(cd "$T/g" && check_same_entries)" ]; then
    echo "check-contain-sites: the --same scan does not see a helper added without the entries (blind)" >&2
    bad=1
  fi
  printf 'static int contain_argv_program(ContainVec *a)\n{\n return contain_argv_helper(a, v);\n}\nchar **wpe_contain_host_argv(const WpeContainView *v)\n{\n if (contain_vec_add(&a, v->helper))\n  return NULL;\n return a.v;\n}\n%s%s' "$SAME_HELPER" "$SAME_EMITTER" > "$T/g/we_contain.c"
  if [ -z "$(cd "$T/g" && check_same_entries)" ]; then
    echo "check-contain-sites: the --same scan does not see the step without bubblewrap start its helper without the entries (blind)" >&2
    bad=1
  fi
  printf "$SAME_PROGRAM"'static int contain_argv_helper(ContainVec *a)\n{\n return 0;\n}\n'"$SAME_EMITTER" > "$T/g/we_contain.c"
  if [ -z "$(cd "$T/g" && check_same_entries)" ]; then
    echo "check-contain-sites: the --same scan does not see a helper builder that skips the emitter (blind)" >&2
    bad=1
  fi
  printf "$SAME_PROGRAM$SAME_HELPER$SAME_EMITTER"'static int rogue(ContainVec *a)\n{\n return contain_vec_add(a, WPE_CONTAIN_OPT_SAME);\n}\n' > "$T/g/we_contain.c"
  if [ -z "$(cd "$T/g" && check_same_entries)" ]; then
    echo "check-contain-sites: the --same scan does not see the option spelled outside its one writer (blind)" >&2
    bad=1
  fi
  printf "$SAME_PROGRAM$SAME_HELPER"'static int contain_argv_same(ContainVec *a)\n{\n return contain_vec_add2(a, WPE_CONTAIN_OPT_SAME, v->pins.v[i]);\n}\n'"$SAME_KEEP" > "$T/g/we_contain.c"
  if [ -z "$(cd "$T/g" && check_same_entries)" ]; then
    echo "check-contain-sites: the --same scan does not see an emitter that compares every pin (blind)" >&2
    bad=1
  fi
  printf "$SAME_PROGRAM$SAME_HELPER"'static int contain_argv_same(ContainVec *a)\n{\n if (contain_pin_watched(v, i))\n  return contain_vec_add2(a, WPE_CONTAIN_OPT_SAME, v->pins.v[i]);\n return 0;\n}\nstatic int contain_plan_pins_keep(WpeContainPlan *plan)\n{\n return wpe_contain_list_add(\&plan->pins, v->pins.v[i]);\n}\n' > "$T/g/we_contain.c"
  if [ -z "$(cd "$T/g" && check_same_entries)" ]; then
    echo "check-contain-sites: the --same scan does not see a plan list that is not numbered like the helper's (blind)" >&2
    bad=1
  fi
  printf 'static int contain_path_folder_add(WpeContainView *v)\n{\n return 0;\n}\nstatic int contain_link_target_add(WpeContainView *v)\n{\n return 0;\n}\nstatic int contain_view_make(WpeContainView *v)\n{\n return 0;\n}\n' > "$T/g/we_contain.c"
  if [ -z "$(cd "$T/g" && check_derived_gate)" ] || [ -z "$(cd "$T/g" && check_view_checked)" ]; then
    echo "check-contain-sites: the gate or view-check scan does not see a missing call (blind)" >&2
    bad=1
  fi
  printf 'int wpe_contain_start(const WpeContainProfile *p)\n{\n return 0;\n}\n' > "$T/g/we_contain.c"
  if [ -z "$(cd "$T/g" && check_start_leases)" ]; then
    echo "check-contain-sites: the lease scan does not see a start without the lease (blind)" >&2
    bad=1
  fi
  printf 'int wpe_contain_start(const WpeContainProfile *p)\n{\n if (contain_lease_held()) return -1;\n return contain_run_make(p) != 0;\n}\n' > "$T/g/we_contain.c"
  if [ -z "$(cd "$T/g" && check_start_leases)" ]; then
    echo "check-contain-sites: the lease scan does not see a start that skips the look's hold (blind)" >&2
    bad=1
  fi
  printf 'int wpe_contain_start(const WpeContainProfile *p)\n{\n if (contain_look_holds_start()) return -1;\n if (contain_lease_held()) return -1;\n return contain_run_make(p) != 0;\n}\n' > "$T/g/we_contain.c"
  if [ -n "$(cd "$T/g" && check_start_leases)" ]; then
    echo "check-contain-sites: the lease scan names a start that takes it" >&2
    bad=1
  fi
  # The look's brackets: the begin after the token is taken, the replay's family not bracketed.
  printf 'static void contain_run_finish(ContainRun *run)\n{\n contain_token_take();\n contain_look_begin(1);\n contain_token_drop();\n contain_look_end();\n}\nstatic void contain_journal_replay_all(void)\n{\n contain_look_begin(2);\n wpe_journal_replay_all(d, s, 0);\n contain_look_end();\n}\n' > "$T/g/we_contain.c"
  if [ -z "$(cd "$T/g" && check_look_brackets)" ]; then
    echo "check-contain-sites: the look-bracket scan does not see a begin after the token is taken (blind)" >&2
    bad=1
  fi
  printf 'static void contain_run_finish(ContainRun *run)\n{\n contain_look_begin(1);\n contain_token_take();\n contain_token_drop();\n contain_look_end();\n}\nstatic void contain_journal_replay_all(void)\n{\n wpe_journal_replay_all(d, s, 0);\n}\n' > "$T/g/we_contain.c"
  if [ -z "$(cd "$T/g" && check_look_brackets)" ]; then
    echo "check-contain-sites: the look-bracket scan does not see a replay with no bracket (blind)" >&2
    bad=1
  fi
  printf 'static void contain_run_finish(ContainRun *run)\n{\n contain_look_begin(1);\n contain_token_take();\n contain_token_drop();\n contain_look_end();\n}\nstatic void contain_journal_replay_all(void)\n{\n contain_look_begin(2);\n wpe_journal_replay_all(d, s, 0);\n contain_look_end();\n}\n' > "$T/g/we_contain.c"
  if [ -n "$(cd "$T/g" && check_look_brackets)" ]; then
    echo "check-contain-sites: the look-bracket scan names a bracketed look" >&2
    bad=1
  fi
  printf 'static int contain_link_target_add(WpeContainView *v)\n{\n contain_picks_add(k, x, 0);\n if (!contain_link_tree(v)) return 0;\n return contain_link_gate(v);\n}\n' > "$T/g/we_contain.c"
  if [ -z "$(cd "$T/g" && check_link_tree_first)" ]; then
    echo "check-contain-sites: the link-tree scan does not see a target shown before its tree is asked (blind)" >&2
    bad=1
  fi
  printf 'static int contain_path_folder_add(WpeContainView *v)\n{\n return contain_place_gate(v);\n}\nstatic int contain_link_target_add(WpeContainView *v)\n{\n if (!contain_link_tree(v)) return 0;\n if (contain_link_usable(v)) return 0;\n return contain_picks_add(k, x, 0);\n}\nstatic int contain_link_usable(WpeContainView *v)\n{\n return contain_link_gate(v);\n}\nstatic int contain_links_fold_run(WpeContainView *v)\n{\n return contain_link_gate(v);\n}\nstatic int contain_link_gate(WpeContainView *v)\n{\n return contain_place_gate(v);\n}\nstatic int contain_view_make(WpeContainView *v)\n{\n return contain_view_verify(v);\n}\n' > "$T/g/we_contain.c"
  if [ -n "$(cd "$T/g" && check_derived_gate)" ] || [ -n "$(cd "$T/g" && check_view_checked)" ]; then
    echo "check-contain-sites: the gate or view-check scan names a function that calls it" >&2
    bad=1
  fi
  while IFS='|' read -r name scan clean; do
    printf '%s\n' "$clean" > "$T/c.c"
    if [ -n "$(blank_keep "$T/c.c" | $scan)" ]; then
      echo "check-contain-sites: the $name scan names a line that is fine: $clean" >&2
      bad=1
    fi
  done <<EOF
wrapper|scan_wrapper_names| /* the bwrap wrapper */
wrapper|scan_wrapper_names| const char *w = "pastaless";
wrapper|scan_wrapper_names| const char *w = "my_bwrap_like";
EOF
  while IFS='|' read -r name scan clean; do
    printf '%s\n' "$clean" > "$T/c.c"
    if [ -n "$(blank "$T/c.c" | $scan)" ]; then
      echo "check-contain-sites: the $name scan names a line that is fine: $clean" >&2
      bad=1
    fi
  done <<EOF
starts|scan_starts| /* wpe_child_start(&spec, &c, ended, data); */
starts|scan_starts| wpe_ai_trace("wpe_child_start(");
starts|scan_starts| /* wpe_startplan_start(p, argv, &io, &c, ended, data); */
starts|scan_starts| p = wpe_startplan_new(kind, "x");
starts|scan_starts| wpe_startplan_free(p);
starts|scan_starts| rc = wpe_contain_start(profile, &spec, &c, ended, data);
unprofiled|scan_unprofiled| rc = wpe_contain_start(&wpe_contain_tool, &spec, &c, ended, data);
unprofiled|scan_unprofiled| if (wpe_contain_start(profile, &spec, &h->child, host_on_ended, h) != 0)
unprofiled|scan_unprofiled| int wpe_contain_start(const WpeContainProfile *p, WpeChildSpec *spec, WpeChild *c,
oldfaces|scan_old_faces| out = wpe_ai_run_capture_git(cmd);
oldfaces|scan_old_faces| out = wpe_ai_run_capture_git_status(cmd, &st);
oldfaces|scan_old_faces| c = wpe_ai_capture_start_tool(cmd, 5, done, ud);
exec|scan_exec| /* execvp(argv[0], argv) */
exec|scan_exec| wpe_child_exec(spec, p, &t, &keep, &words, editor);
EOF
  # Rules 25 and 26 read a function's body: a planted function per canary.
  while IFS='|' read -r name scan call allowed; do
    printf 'static void rogue(WpeGitWatch *w)\n{\n %s\n}\n' "$call" > "$T/c.c"
    if [ -z "$(blank "$T/c.c" | $scan)" ]; then
      echo "check-contain-sites: the $name scan does not see a call outside its owner (blind): $call" >&2
      bad=1
    fi
    printf 'static void %s(WpeGitWatch *w)\n{\n %s\n}\n' "$allowed" "$call" > "$T/c.c"
    if [ -n "$(blank "$T/c.c" | $scan)" ]; then
      echo "check-contain-sites: the $name scan names the owner $allowed: $call" >&2
      bad=1
    fi
  done <<EOF
journalsave|scan_journal_save|wpe_gitwatch_journal_save(w, path);|contain_journal_write
journalremove|scan_journal_remove|wpe_gitwatch_journal_remove(path);|contain_run_drop
journalreplay|scan_journal_replay|rc = wpe_gitwatch_journal_replay(path, say, NULL, &held);|contain_replay_watch
journalreplay|scan_journal_replay|rc = wpe_gitwatch_journal_replay_text(text, say, NULL, &held);|contain_replay_watch
tokenuse|scan_token_use|contain_token_take();|contain_run_finish
tokenuse|scan_token_use|contain_token_drop();|contain_replay_watch
tokenassign|scan_token_assign|contain_lease_token++;|contain_token_take
tokenassign|scan_token_assign|contain_lease_token = 1;|contain_token_drop
tokenread|scan_token_read|if (contain_token_covers(p)) return 0;|wpe_contain_start
replaywatch|scan_replay_watch_named|wpe_journal_kind("watch", contain_replay_watch);|contain_journal_replay_all
lookownread|scan_look_own_read|if (contain_look_waiter->look_own()) return 0;|contain_look_holds_start
lookstateread|scan_look_state_read|return contain_look_waiter->look_state();|contain_look_state
lookstatecall|scan_look_state_call|int s = contain_look_state();|contain_look_whole
gitcapture|scan_git_capture|out = wpe_ai_run_capture_git_status(cmd, &status);|ws_git_start
gitplace|scan_git_place|rc = contain_git_form(v, dir, 1);|contain_git_place
rwadd|scan_rw_adds|rc = contain_list_add_existing(&v->rw, scratch);|contain_git_room_make
rwadd|scan_rw_adds|rc = wpe_contain_list_add(&v->rw, dir);|contain_git_entry
rwadd|scan_rw_adds|if (contain_list_add_existing(&v->rw, contain_lane->rw.v[i]))|contain_lane_places
mkdtemp|scan_mkdtemp|char *p = mkdtemp(tpl);|contain_room_made_at
mkdtemp|scan_mkdtemp|char *p = mkdtemp(tpl);|contain_dns_own_folder
roommake|scan_room_make|rc = wpe_contain_room_make(&room, WPE_ROOM_START);|ws_git_run_with
roommake|scan_room_make|rc = wpe_contain_room_make(&s->room, WPE_ROOM_HELD);|ws_stage_make
roommake|scan_room_make|rc = wpe_contain_room_make(&w->room, WPE_ROOM_START);|ws_hook_wait_begin
roomremovepath|scan_room_remove_path|rc = contain_room_remove_path(path, dev, ino, lost, n);|contain_room_replay
roomremove|scan_room_remove|rc = contain_room_remove(rec);|contain_room_run_over
treedrop|scan_tree_drop|rc = wpe_tree_drop(path, dev, ino, 0700, 0, lost, n);|contain_room_remove_path
treedropbelow|scan_tree_drop|rc = wpe_tree_drop_below(fd, dev, 0, lost, n);|wpe_contain_room_seal
recordwrite|scan_record_write|rc = wpe_write_record(path, text, len, &o);|wpe_journal_write_whole
recordwrite|scan_record_write|rc = wpe_write_record(path, bytes, len, &o);|wpe_contain_room_write_in
recordwrite|scan_record_write|rc = wpe_write_record(n->file, text, strlen(text), &o);|contain_dns_file_ensure
applywrite|scan_apply_write|rc = ws_restore_before_image(f, full, text, len);|ws_apply_item_write
applywrite|scan_apply_write|rc = ws_restore_before_image(f, it->full, it->old, it->old_len);|ws_apply_item_put_back
hookstart|scan_hook_capture_start|w->cap = wpe_ai_capture_start_hooks(line, 600, done, w);|ws_hook_wait_begin
roomdrop|scan_room_drop|wpe_contain_room_drop(&room);|ws_git_room_finish
roomdrop|scan_room_drop|wpe_contain_room_drop(&s->room);|ws_stage_drop
roomdrop|scan_room_drop|wpe_contain_room_drop(&ws_store);|ws_store_drop
hookoldside|scan_hook_old_side|c->old_text = NULL;|ws_hook_trust_old
hookroomread|scan_hook_room_read|if (!r->raw) return -1;|ws_hook_room_changes
hookroomread|scan_hook_room_read|r->blobs = answers[1].text;|ws_hook_take_answers
hookroomread|scan_hook_room_read|free(r->raw);|ws_hook_run_free
hookroomread|scan_hook_room_read|return r->hookexit != NULL;|ws_hook_room_changes
hookcachehost|scan_hook_cache_host|ok = contain_hook_cache_host(c, host, sizeof host);|contain_hook_caches_show
hookcachehost|scan_hook_cache_host|ok = contain_hook_cache_host(c, host, sizeof host);|contain_plan_env_hook_caches
EOF
  # A definition whose body shares its header line is read like any other body: the room's answers
  # read there are named (rule 49), and the owner's own one-line definition is not.
  printf 'static int rogue(WsHookRun *r) { return r->hookexit != NULL; }\n' > "$T/c.c"
  if [ -z "$(blank "$T/c.c" | scan_hook_room_read)" ]; then
    echo "check-contain-sites: the room-read scan does not see a read in a one-line definition (blind)" >&2
    bad=1
  fi
  printf 'static int ws_hook_room_changes(WsHookRun *r) { return r->hookexit != NULL; }\n' > "$T/c.c"
  if [ -n "$(blank "$T/c.c" | scan_hook_room_read)" ]; then
    echo "check-contain-sites: the room-read scan names a one-line definition of its owner" >&2
    bad=1
  fi
  # Rule 51: a clean form that decides from status alone is named; the whole form is not.
  printf '#define WS_CLEAN_FMT \\\n "cd %%s" WS_GIT_WORD " ls-files --error-unmatch" \\\n WS_GIT_WORD " status --porcelain=v1"\n' > "$T/c.c"
  if [ -z "$(blank_keep "$T/c.c" | scan_clean_form)" ]; then
    echo "check-contain-sites: the clean-form scan does not see a form without ls-files -v (blind)" >&2
    bad=1
  fi
  printf '#define WS_CLEAN_FMT \\\n "x" WS_GIT_WORD " ls-files -v" \\\n WS_GIT_WORD " diff-index --cached" \\\n WS_GIT_WORD " hash-object" \\\n WS_GIT_WORD " status --porcelain=v1"\n' > "$T/c.c"
  if [ -n "$(blank_keep "$T/c.c" | scan_clean_form)" ]; then
    echo "check-contain-sites: the clean-form scan names a whole form" >&2
    bad=1
  fi
  # Rule 50: a mode of the hooks' copy kept in a change is named; a line that only says "mode" is not.
  printf 'static void rogue(WsHookChange *c)\n{\n c->new_mode = nm;\n}\n' > "$T/c.c"
  if [ -z "$(blank "$T/c.c" | scan_hook_modes)" ]; then
    echo "check-contain-sites: the hook-mode scan does not see new_mode (blind)" >&2
    bad=1
  fi
  printf 'static void clean(WsHookChange *c)\n{\n c->exec = (st.st_mode & S_IXUSR) != 0;\n}\n' > "$T/c.c"
  if [ -n "$(blank "$T/c.c" | scan_hook_modes)" ]; then
    echo "check-contain-sites: the hook-mode scan names a clean line" >&2
    bad=1
  fi
  # Rule 43: the hooks' profile is named by the capture that starts them alone.
  printf 'static void rogue(void)\n{\n c = ai_run_capture(cmd, 5, &wpe_contain_git_hooks);\n}\n' > "$T/c.c"
  if [ -z "$(blank "$T/c.c" | scan_hook_profile)" ]; then
    echo "check-contain-sites: the hooks'-profile scan does not see a bounded capture with the hooks' profile (blind)" >&2
    bad=1
  fi
  printf 'wpe_ai_capture *wpe_ai_capture_start_hooks(const char *cmd)\n{\n return ai_capture_start(cmd, &wpe_contain_git_hooks);\n}\n' > "$T/c.c"
  if [ -n "$(blank "$T/c.c" | scan_hook_profile)" ]; then
    echo "check-contain-sites: the hooks'-profile scan names the capture that starts the hooks" >&2
    bad=1
  fi
  # Rule 44: the hooks' line spells no --literal-pathspecs; another line may.
  printf '#define WS_HOOKRUN_FMT \\\n "x" WS_GIT_WORD " --literal-pathspecs add" \\\n "y"\n' > "$T/c.c"
  if [ -z "$(blank_keep "$T/c.c" | scan_hook_literal)" ]; then
    echo "check-contain-sites: the hooks'-line scan does not see --literal-pathspecs (blind)" >&2
    bad=1
  fi
  printf '#define WS_COMMIT_FMT \\\n "x" WS_GIT_WORD " --literal-pathspecs add" \\\n "y"\n' > "$T/c.c"
  if [ -n "$(blank_keep "$T/c.c" | scan_hook_literal)" ]; then
    echo "check-contain-sites: the hooks'-line scan names another line's --literal-pathspecs" >&2
    bad=1
  fi
  # Rule 46: a function of the wait that waits on a process is named; one that does not, is not.
  for call in 'rc = wpe_child_group_gone(pgid);' 'waitpid(pid, &st, 0);' 'kill(pid, SIGTERM);'; do
    printf 'static int ws_hook_wait_stop(WsHookWait *w)\n{\n %s\n}\n' "$call" > "$T/c.c"
    if [ -z "$(blank "$T/c.c" | scan_hook_wait_pid)" ]; then
      echo "check-contain-sites: the wait-on-a-process scan does not see: $call (blind)" >&2
      bad=1
    fi
  done
  # The turn moved to the owner (we_ai_wait.c): its functions are named ai_wait_*, and are scanned too.
  for call in 'rc = wpe_child_group_gone(pgid);' 'waitpid(pid, &st, 0);' 'kill(pid, SIGTERM);'; do
    printf 'static int ai_wait_turn(WpeAiWaitRun *r)\n{\n %s\n}\n' "$call" > "$T/c.c"
    if [ -z "$(blank "$T/c.c" | scan_hook_wait_pid)" ]; then
      echo "check-contain-sites: the wait-on-a-process scan does not see the owner's turn: $call (blind)" >&2
      bad=1
    fi
  done
  printf 'static int ws_hook_wait_stop(WsHookWait *w)\n{\n wpe_ai_capture_cancel(w->cap);\n}\nstatic int other(void)\n{\n waitpid(p, 0, 0);\n}\n' > "$T/c.c"
  if [ -n "$(blank "$T/c.c" | scan_hook_wait_pid)" ]; then
    echo "check-contain-sites: the wait-on-a-process scan names a clean wait or another function" >&2
    bad=1
  fi
  # Rules 32, 34 and 37 read the text with its literals kept.
  while IFS='|' read -r name scan planted; do
    printf '%s\n' "$planted" > "$T/c.c"
    if [ -z "$(blank_keep "$T/c.c" | $scan)" ]; then
      echo "check-contain-sites: the $name scan does not see a planted offender (blind): $planted" >&2
      bad=1
    fi
  done <<EOF
scratch|scan_scratch|static char contain_scratch[WPE_PATH_SIZE];
scratch|scan_scratch|#define WS_GIT_SCRATCH "git-scratch"
scratch|scan_scratch| wpe_contain_scratch_set(d->path);
gitmkdir|scan_mkdir_in_git_line| "cd %s && S=%s && mkdir -p \"\$S/ckobj\" && git status"
gitmkdir|scan_mkdir_in_git_line| x = "mkdir";
liveness|scan_liveness| if (!wpe_child_process_exists(pid)) return 0;
liveness|scan_liveness| wpe_procid_read((long)pid, &running);
liveness|scan_liveness| wpe_procid_boot(now, sizeof now);
liveness|scan_liveness| if (wpe_procid_other_boot(boot, now)) return 0;
liveness|scan_liveness| same = wpe_procid_same_start(&recorded, &running.start);
liveness|scan_liveness| wpe_procid_own_start(&mine);
liveness|scan_liveness| if (wpe_procid_start_take(w[2], &start) != 0) return 0;
liveness|scan_liveness| wpe_procid_start_put(word, sizeof word, &start);
procid|scan_procid_use| if (wpe_procid_start_take(w[2], &start) != 0) return 0;
procid|scan_procid_use| wpe_procid_start_put(word, sizeof word, &start);
procid|scan_procid_use| wpe_procid_read((long)pid, &running);
procid|scan_procid_use| wpe_procid_boot(now, sizeof now);
procid|scan_procid_use| if (wpe_procid_other_boot(boot, now)) return 0;
procid|scan_procid_use| same = wpe_procid_same_start(&recorded, &running.start);
procid|scan_procid_use| wpe_procid_own_start(&mine);
pthread_exit|scan_pthread_exit| pthread_exit(NULL);
pthread_exit|scan_pthread_exit| if (done) pthread_exit (0);
EOF
  while IFS='|' read -r name scan clean; do
    printf '%s\n' "$clean" > "$T/c.c"
    if [ -n "$(blank_keep "$T/c.c" | $scan)" ]; then
      echo "check-contain-sites: the $name scan names a line that is fine: $clean" >&2
      bad=1
    fi
  done <<EOF
scratch|scan_scratch| /* the scratch folder is gone */
gitmkdir|scan_mkdir_in_git_line| static const char *w = "mkdirs";
gitmkdir|scan_mkdir_in_git_line| /* mkdir -p reuse was the defect */
liveness|scan_liveness| /* wpe_child_process_exists( is the primitive's */
liveness|scan_liveness| /* wpe_procid_read( is the journal's */
procid|scan_procid_use| /* wpe_procid_read( is the journal's */
procid|scan_procid_use| static int my_wpe_procid_read_count;
procid|scan_procid_use| /* wpe_procid_start_take( is the journal's */
procid|scan_procid_use| static int my_wpe_procid_start_put_count;
pthread_exit|scan_pthread_exit| /* pthread_exit( ends a thread, and is never called here */
pthread_exit|scan_pthread_exit| static int no_pthread_exit_here;
EOF
  # Rule 39: the commit form.  A planted line in a block named WS_COMMIT_FMT is seen; a clean block is not named.
  while IFS='|' read -r name planted; do
    printf '#define WS_COMMIT_FMT \\\n "x" WS_GIT_WORD " --literal-pathspecs add -f" \\\n "y" WS_GIT_WORD " update-index" \\\n "z" WS_GIT_WORD " update-ref"%s\n' "$planted" > "$T/c.c"
    if [ -z "$(blank_keep "$T/c.c" | scan_commit_form)" ]; then
      echo "check-contain-sites: the commit-form scan does not see a planted offender (blind): $name" >&2
      bad=1
    fi
  done <<EOF
commit -q| " commit -q -m x"
force-remove| " update-index --force-remove"
bare add| WS_GIT_WORD " add -f"
bare ls-files| WS_GIT_WORD " ls-files -s"
second update-ref| WS_GIT_WORD " update-ref x"
EOF
  printf '#define WS_COMMIT_FMT \\\n "x" WS_GIT_WORD " --literal-pathspecs add -f" \\\n "y" WS_GIT_WORD " update-index" \\\n "z" WS_GIT_WORD " update-ref"\nstatic int other(void) { return " commit -q"; }\n' > "$T/c.c"
  if [ -n "$(blank_keep "$T/c.c" | scan_commit_form)" ]; then
    echo "check-contain-sites: the commit-form scan names a clean block or a line of another unit" >&2
    bad=1
  fi
  # Rule 36 lists no maker that does not exist yet: a function of a later pass's name is a fourth maker today.
  for early in ws_apply_room_make; do
    printf 'static void %s(void)\n{\n rc = wpe_contain_room_make(&room, WPE_ROOM_START);\n}\n' "$early" > "$T/c.c"
    if [ -z "$(blank "$T/c.c" | scan_room_make)" ]; then
      echo "check-contain-sites: the room-maker scan allows $early, which does not exist yet (blind)" >&2
      bad=1
    fi
  done
  # Rule 38: the drop's own functions may remove a room; a third site may not.
  for owner in wpe_contain_room_drop contain_room_run_over wpe_contain_rooms_drop_all; do
    printf 'static void %s(void)\n{\n rc = contain_room_remove(rec);\n}\n' "$owner" > "$T/c.c"
    if [ -n "$(blank "$T/c.c" | scan_room_remove)" ]; then
      echo "check-contain-sites: the room-removal scan names $owner, which may remove a room" >&2
      bad=1
    fi
  done
  # Rule 40: the old apply is spelled nowhere; a call of the restore outside the plan is seen, the plan's own are not.
  printf ' if (ws_hook_apply(f, r) != 0) return -1;\n' > "$T/c.c"
  if [ -z "$(blank "$T/c.c" | scan_old_apply)" ]; then
    echo "check-contain-sites: the old-apply scan does not see ws_hook_apply (blind)" >&2
    bad=1
  fi
  printf ' rc = ws_stage_take_text(s, rel, bytes, len, 0);\n' > "$T/c.c"
  if [ -z "$(blank "$T/c.c" | scan_old_apply)" ]; then
    echo "check-contain-sites: the old-apply scan does not see ws_stage_take_text (blind)" >&2
    bad=1
  fi
  printf ' rc = ws_stage_take_one(s, rel, bytes, len, 0);\n' > "$T/c.c"
  if [ -n "$(blank "$T/c.c" | scan_old_apply)" ]; then
    echo "check-contain-sites: the old-apply scan names ws_stage_take_one" >&2
    bad=1
  fi
  # Rule 41: the kind is registered once, in the places function, before the state folder is set.
  printf 'static void rogue(void)\n{\n (void)wpe_journal_kind("apply", f);\n}\n' > "$T/c.c"
  if [ -z "$(blank "$T/c.c" | scan_journal_kind)" ]; then
    echo "check-contain-sites: the journal-kind scan does not see a registration in another function (blind)" >&2
    bad=1
  fi
  printf 'void wpe_ai_contain_places_register(void)\n{\n wpe_contain_state_set(p);\n (void)wpe_journal_kind("apply", f);\n}\n' > "$T/c.c"
  if [ -z "$(blank "$T/c.c" | scan_journal_kind)" ]; then
    echo "check-contain-sites: the journal-kind scan does not see a registration after the state folder is set (blind)" >&2
    bad=1
  fi
  printf 'void wpe_ai_contain_places_register(void)\n{\n (void)wpe_journal_kind("apply", f);\n wpe_contain_state_set(p);\n}\n' > "$T/c.c"
  if [ -n "$(blank "$T/c.c" | scan_journal_kind)" ]; then
    echo "check-contain-sites: the journal-kind scan names the registration it allows" >&2
    bad=1
  fi
  # Rule 33 reads a function's or a #define's lines: planted files.
  printf 'static void rogue(void)\n{\n x = "export GIT_INDEX_FILE=y";\n}\n' > "$T/c.c"
  if [ -z "$(blank_keep "$T/c.c" | scan_object_index_names)" ]; then
    echo "check-contain-sites: the object-and-index scan does not see a spelling outside its owners (blind)" >&2
    bad=1
  fi
  printf '#define WS_OTHER_LINE \\\n "cd %%s && export GIT_OBJECT_DIRECTORY=x" \\\n "y"\n' > "$T/c.c"
  if [ -z "$(blank_keep "$T/c.c" | scan_object_index_names)" ]; then
    echo "check-contain-sites: the object-and-index scan does not see a spelling in another #define (blind)" >&2
    bad=1
  fi
  printf '#define WS_CHECKPOINT_LINE \\\n "export GIT_INDEX_FILE=y" \\\n "GIT_OBJECT_DIRECTORY=z"\nstatic int ws_git_store_exports(char *o)\n{\n return f(o, "export GIT_OBJECT_DIRECTORY=x GIT_INDEX_FILE=y");\n}\n' > "$T/c.c"
  if [ -n "$(blank_keep "$T/c.c" | scan_object_index_names)" ]; then
    echo "check-contain-sites: the object-and-index scan names the checkpoint's line or the builder" >&2
    bad=1
  fi
  # Rule 28 reads the text with its literals kept.
  for planted in 'cd %s && git status' 'x = "git log";' 'a; git add -A' 'stash create'; do
    printf '%s\n' "$planted" > "$T/c.c"
    if [ -z "$(blank_keep "$T/c.c" | scan_bare_git)" ]; then
      echo "check-contain-sites: the bare-git scan does not see a planted offender (blind): $planted" >&2
      bad=1
    fi
  done
  printf '%s\n' 'cd %s && " WS_GIT_WORD " status' > "$T/c.c"
  if [ -n "$(blank_keep "$T/c.c" | scan_bare_git)" ]; then
    echo "check-contain-sites: the bare-git scan names a line that uses WS_GIT_WORD" >&2
    bad=1
  fi
  return $bad
}

if [ "$MODE" = selftest ]; then
  selftest || exit 1
  echo "check-contain-sites: selftest ok"
  exit 0
fi

cd "$SRCDIR" || exit 1
if [ "$MODE" = list ]; then
  blank_keep we_ai_ckrec.c we_ai_ws.c we_gitscan.c | scan_dot_tokens
  blank_keep we_contain.c we_gitwatch.c we_journal.c we_ai_path.c we_ai.c we_ai_ui.c | scan_dot_walkers
  exit 0
fi
selftest || exit 1
fail=0

AI_FILES=$(ls we_ai*.c 2>/dev/null)
ALL_FILES=$(ls *.c 2>/dev/null)

report() {
  # report RULE TEXT FOUND
  if [ -n "$3" ]; then
    echo "check-contain-sites: rule $1: $2" >&2
    echo "$3" >&2
    fail=1
  fi
}

# shellcheck disable=SC2086
report 1 "an assistant file starts a child itself; start it with wpe_contain_start and a profile:" \
  "$(blank $AI_FILES | scan_starts)"

OTHERS=$(for f in $ALL_FILES; do case $f in (we_contain.c|we_child.c) ;; (*) echo "$f" ;; esac; done)
# shellcheck disable=SC2086
report 2 "WPE_CHILD_ORIGIN_AI outside we_contain.c and we_child.c:" "$(blank $OTHERS | scan_origin)"

# shellcheck disable=SC2086
report 3 "wpe_contain_start without a profile:" "$(blank $AI_FILES | scan_unprofiled)"

# Rule 4: the callers of the private spawn and start functions.
callers() {
  # callers FUNCTION : "file:line:text" of every call of it.  A definition
  # starts in the first column; a call is inside a function, indented.
  blank $AI_FILES | grep -E "(^|[^A-Za-z0-9_])$1[[:space:]]*\(" |
    grep -vE '^[^:]*:[0-9]+:[A-Za-z]'
}
spawn_calls=$(callers ai_capture_spawn)
# The one other call starts a command that never ran once more (ai_capture_again): with what the first
# start was given, which only that start's caller has kept in the run.
again_call='ai_capture_spawn[[:space:]]*\(c, c->cmd, c->profile\)'
n=$(printf '%s\n' "$spawn_calls" | grep -cE "$again_call")
kept=$(blank we_ai.c | grep -E -e '->profile[[:space:]]*=[^=]')
if [ "$n" != 1 ] || [ "$(printf '%s\n' "$kept" | grep -cE -e '->profile = profile;')" != 1 ] ||
   [ "$(printf '%s\n' "$kept" | grep -c .)" != 1 ]; then
  report 4 "a second start must pass the run's kept command and profile, kept in one place:" "$spawn_calls
$kept"
fi
spawn_calls=$(printf '%s\n' "$spawn_calls" | grep -vE "$again_call")
off=$(printf '%s\n' "$spawn_calls" | grep -vE 'ai_capture_spawn[[:space:]]*\([^;]*,[[:space:]]*profile[[:space:]]*\)' | grep -v '^$')
report 4 "ai_capture_spawn called without the profile it was given:" "$off"
n=$(printf '%s\n' "$spawn_calls" | grep -c .)
if [ "$n" != 1 ]; then
  report 4 "ai_capture_spawn must be called by ai_capture_start_with only (found $n calls):" "$spawn_calls"
fi
off=$(callers ai_capture_start | grep -vE 'ai_capture_start[[:space:]]*\([^;]*&wpe_contain_[a-z_]+\)' | grep -v '^$')
report 4 "ai_capture_start called without a &wpe_contain_<kind>:" "$off"
off=$(callers ai_run_capture | grep -vE 'ai_run_capture[[:space:]]*\([^;]*&wpe_contain_[a-z_]+\)' | grep -v '^$')
report 4 "ai_run_capture called without a &wpe_contain_<kind>:" "$off"
off=$(callers host_spawn | grep -vE 'host_spawn[[:space:]]*\([^;]*(host_profile[[:space:]]*\(|&wpe_contain_[a-z_]+)' | grep -v '^$')
report 4 "host_spawn called without a profile:" "$off"

# shellcheck disable=SC2086
report 5 "an old capture face that took no profile:" "$(blank $ALL_FILES | scan_old_faces)"

# xwpe-contain.c is a program of its own (the first process of a sandbox): the
# command it starts is the one thing it does, and it links nothing of the editor.
# we_gitcopy.c is its git, which starts the real one.
EXECS=$(for f in $ALL_FILES; do case $f in (we_child.c|xwpe-contain.c|we_gitcopy.c) ;; (*) echo "$f" ;; esac; done)
# shellcheck disable=SC2086
report 6 "an exec outside we_child.c:" "$(blank $EXECS | scan_exec)"

# Rules 8 to 11: the sandbox has one owner.
NOT_OWNER=$(for f in $ALL_FILES; do case $f in (we_contain.c) ;; (*) echo "$f" ;; esac; done)
NOT_OWNER_OR_CHILD=$(for f in $ALL_FILES; do case $f in (we_contain.c|we_child.c) ;; (*) echo "$f" ;; esac; done)
# shellcheck disable=SC2086
report 8 "a wrapper of the sandbox (bwrap, pasta) named in a string outside we_contain.c:" \
  "$(blank_keep $NOT_OWNER | scan_wrapper_names)"
report 9 "a wrapper looked up by something but its fixed name (it is found in the fixed system folders only):" \
  "$(blank we_contain.c | scan_wrapper_lookup)"
# shellcheck disable=SC2086
report 10 "the contained probe is asked outside we_contain.c:" \
  "$(blank $NOT_OWNER_OR_CHILD | scan_contained_probe)"
# shellcheck disable=SC2086
report 11 "the supervision of a child is set outside we_contain.c and we_child.c:" \
  "$(blank $NOT_OWNER_OR_CHILD | scan_contain_fields)"

# Rules 12 to 15: git inside a place the command may write, and the derived places.
report 12 "git's own names spelled in the sandbox's owner (ask we_gitscan.c):" \
  "$(blank_keep we_contain.c | scan_git_names)"
report 13 "a place bound outside the one ordered, once-only bind:" \
  "$(blank we_contain.c | scan_bind_sites)"
report "13b" "a bind with two names, or a bind option added alone (a folder is bound once, at its real path):" \
  "$(blank_keep we_contain.c | scan_bind_names)"
report "13c" "a bubblewrap word that binds or lays a name written out (use the CONTAIN_BW_ word):" \
  "$(blank_keep we_contain.c | scan_bind_words)"
report 55 "a link or an empty folder added to the vector outside contain_argv_names:" \
  "$(blank we_contain.c | scan_name_emitters)"
report 56 "a list of names written outside its one writer (contain_name_lay_link, contain_name_lay_dir, contain_name_remember):" \
  "$({ blank we_contain.c | scan_name_lists_laid; blank we_contain.c | scan_name_lists_asked; })"
report 57 "a door of the host view's names that does not ask the owner, or reads a place itself:" "$(check_name_doors)"
report 14 "a derived place shown without the gate:" "$(check_derived_gate)"
report 15 "the view is not checked after it is made:" "$(check_view_checked)"
report 58 "a view maker lays a place after the cover step, or derives a place before the places the user chose:" \
  "$(blank we_contain.c | scan_view_order)"
report 59 "the masks made outside contain_view_cover, or a list of masks written outside its writers:" \
  "$({ blank we_contain.c | scan_masks_make_callers; blank we_contain.c | scan_mask_writers; })"
report 60 "the check of a view read outside its verify (a view maker returns memory failure only):" \
  "$(blank we_contain.c | scan_check_readers)"
report 61 "the mount table's file spelled outside contain_mounts_read, or a file description's mount number outside contain_mount_id_of:" \
  "$({ blank_keep $ALL_FILES | scan_outside 'mountinfo' 'contain_mounts_read[(]'; blank_keep $ALL_FILES | scan_outside 'fdinfo' 'contain_mount_id_of[(]'; })"
report 63 "a list the bind vector takes from the host's tree and contain_view_pin does not pin:" "$(check_pin_lists)"
report 66 "an open in we_pin.h without O_CLOEXEC (a descriptor of a host folder would reach the command):" \
  "$(blank we_pin.h | scan_pin_opens)"
report 62 "a place gate that does not ask the other paths of the hidden places (contain_name_why_place is the one that does), or contain_hidden_why asked by another function:" \
  "$({ blank we_contain.c | scan_hidden_why_callers; check_hidden_why_doors; })"
report 65 "the helper of the namespace vector is not told the places the editor planned (--same, written by contain_argv_same only):" \
  "$(check_same_entries)"
report 64 "a Landlock rule made from a path (an O_PATH open in the helper's files outside wpe_pin_open, or a lock_grant that takes a path):" \
  "$({ blank we_contain_lock.c xwpe-contain.c | scan_lock_path_opens; check_lock_grant_fd; })"
report 67 "the way to a nested place is not held (a list of nested places is not given to contain_chain_place, or the binds skip chains):" \
  "$(check_chain_owner)"
report 16 "the one way to start skips the lease or the watch:" "$(check_start_leases)"
# shellcheck disable=SC2086
report 17 "a depth bound on a walk for git entries (count the folders, say when the count stops it):" \
  "$(blank $ALL_FILES | scan_walk_depth)"
RUNMARK_OTHERS=$(for f in $ALL_FILES; do case $f in (we_runmark.c) ;; (*) echo "$f" ;; esac; done)
# shellcheck disable=SC2086
report 18 "the names other tools run spelled outside we_runmark.c (ask wpe_runmark_by_name):" \
  "$(blank_keep $RUNMARK_OTHERS | scan_runmark_names)"
# Rule 19: the question to git about what it reads and runs has one owner.
FACTS_OTHERS=$(for f in $ALL_FILES; do case $f in (we_ai_ws.c|we_ai.c|we_contain.c|we_contain.h|we_ai.h) ;; (*) echo "$f" ;; esac; done)
# shellcheck disable=SC2086
report 19 "git's reads-and-runs question asked outside we_ai_ws.c (ask ws_git_answer):" \
  "$(blank_keep $FACTS_OTHERS | scan_facts_question)"

# Rule 20: the scope file spells none of the edit tool's names.
report 20 "the edit tool's names spelled in we_ai_path.c (they are the table's, ask wpe_runmark_edit_asks):" \
  "$(blank_keep we_ai_path.c | scan_edit_tool_names)"
# Rule 21: a git config key is spelled only where git's answer or the settings' own text is parsed, or
# the sandbox sets one.  we_gitset.c reads the two texts of a change, which git has not been asked about.
CONFIG_OTHERS=$(for f in $ALL_FILES; do case $f in (we_gitfacts.c|we_gitset.c|we_contain.c) ;; (*) echo "$f" ;; esac; done)
# shellcheck disable=SC2086
report 21 "a git config key spelled outside we_gitfacts.c, we_gitset.c and we_contain.c (no other file reads a config):" \
  "$(blank_keep $CONFIG_OTHERS | scan_config_keys)"
# Rule 22: the asker for the edit tool is installed in one place.
INSTALL_OTHERS=$(for f in $ALL_FILES; do case $f in (we_ai_ws.c|we_ai_path.c) ;; (*) echo "$f" ;; esac; done)
# shellcheck disable=SC2086
report 22 "the edit tool's git asker installed outside we_ai_ws.c:" "$(blank $INSTALL_OTHERS | scan_ask_install)"
# Rule 23: the suppression of attributes is spelled by the environment builder alone.
ATTR_OTHERS=$(for f in $ALL_FILES; do case $f in (we_contain.c) ;; (*) echo "$f" ;; esac; done)
# shellcheck disable=SC2086
report 23 "what makes the editor's git ignore attributes spelled outside we_contain.c:" \
  "$(blank_keep $ATTR_OTHERS | scan_attr_suppression)"
# Rule 24: the switch is thrown by the review only.
SWITCH_OTHERS=$(for f in $ALL_FILES; do case $f in (we_ai_ws.c|we_contain.c) ;; (*) echo "$f" ;; esac; done)
# shellcheck disable=SC2086
report 24 "the attributes switch thrown outside the review (we_ai_ws.c):" "$(blank $SWITCH_OTHERS | scan_attr_switch)"

# Rule 25: the journal has one owner (we_contain.c; we_gitwatch.c holds the functions).
JOURNAL_OTHERS=$(for f in $ALL_FILES; do case $f in (we_contain.c|we_gitwatch.c) ;; (*) echo "$f" ;; esac; done)
# shellcheck disable=SC2086
report 25 "the journal of a run written, taken away or replayed outside its owner in we_contain.c:" \
  "$( { blank we_contain.c | scan_journal_save; blank we_contain.c | scan_journal_remove
        blank we_contain.c | scan_journal_replay
        blank $JOURNAL_OTHERS | grep -E 'wpe_gitwatch_journal_(save|remove|replay)[[:space:]]*\(' ; } )"
# Rule 26: the lease token is the watch's alone.
# shellcheck disable=SC2086
report 26 "the watch's lease token taken, set or read outside the watch:" \
  "$( { blank we_contain.c | scan_token_use; blank we_contain.c | scan_token_assign
        blank we_contain.c | scan_token_read
        blank $JOURNAL_OTHERS | grep -E 'contain_(lease_token|token_covers|token_take|token_drop)' ; } )"
# Rule 26, the look: its brackets stand where the watch looks, and the waiter is read by the layer's own readers.
report 26 "the look's brackets are not where the watch looks (begin before the token is taken, end after it is dropped):" \
  "$(check_look_brackets)"
report 26 "the replay of a watch record is named outside the function that brackets its family:" \
  "$(blank we_contain.c | scan_replay_watch_named)"
report 26 "the look waiter's answers are read outside the layer's own readers:" \
  "$( { blank we_contain.c | scan_look_own_read; blank we_contain.c | scan_look_state_read
        blank we_contain.c | scan_look_state_call; } )"

# Rules 27 to 29: the editor's own git has one builder, one pinned program, one place for its folders.
GIT_CAPTURE_USERS=$(for f in $AI_FILES; do case $f in (we_ai.c) ;; (*) echo "$f" ;; esac; done)
# shellcheck disable=SC2086
report 27 "a git of the checkpoint or the review started outside ws_git_run (we_ai_ws.c):" \
  "$(blank $GIT_CAPTURE_USERS | scan_git_capture)"
# shellcheck disable=SC2086
report 28 "a string literal starts a shell line with a bare git (use WS_GIT_WORD; no stash create):" \
  "$(blank_keep $AI_FILES we_gitwatch.c | scan_bare_git)"
report 29 "a git folder shown to an editor git outside contain_git_place:" \
  "$(blank we_contain.c | scan_git_place)"

# Rule 30: the record and review spell no dot decision; every other directory
# walker says what it walks.  Arithmetic leading-dot tests are behaviour's gate.
DOT_WALK_FILES="we_contain.c we_treedrop.c we_gitwatch.c we_journal.c we_ai_path.c we_ai.c we_ai_ui.c"
# shellcheck disable=SC2086
report 30 "a record or review file spells a dot decision outside its listed definition:" \
  "$(blank_keep we_ai_ckrec.c we_ai_ws.c we_gitscan.c | scan_dot_tokens)"
# shellcheck disable=SC2086
report 30 "a directory walker is not listed in tests/dot-names.allow:" \
  "$(blank_keep $DOT_WALK_FILES | scan_dot_walkers)"

# Rules 31 to 37: the rooms (a contained git of the editor writes one folder of its own, its room's out/).
report 31 "a writable place added to a view outside the room's out/ and git's data names:" \
  "$(blank we_contain.c | scan_rw_adds)"
# shellcheck disable=SC2086
report 32 "the old git scratch folder spelled (a start now has a room of its own):" \
  "$(blank_keep $ALL_FILES | scan_scratch)"
# shellcheck disable=SC2086
report 33 "where a git keeps its objects or its index is told outside the read's exports, the checkpoint's line and the hooks' line:" \
  "$(blank_keep $AI_FILES | scan_object_index_names)"
report 34 "a line of the editor's git makes a folder (the editor makes it in the room before the start):" \
  "$(blank_keep we_ai_ws.c | scan_mkdir_in_git_line)"
report 35 "a folder made by mkdtemp in we_contain.c outside the one function that makes a room:" \
  "$(blank we_contain.c | scan_mkdtemp)"
# shellcheck disable=SC2086
report 36 "a room made outside the place a start is made (ws_git_run_with, ws_stage_make):" \
  "$(blank $AI_FILES | scan_room_make)"
report 39 "the commit form spells a commit, a forced removal or a path verb the way it may not, or its add, update-index or update-ref is not one:" \
  "$(blank_keep we_ai_ws.c | scan_commit_form)"
report 37 "who is still running decided outside the journal primitive (we_journal.c):" \
  "$(blank we_contain.c we_gitwatch.c | scan_liveness)"
# shellcheck disable=SC2086
report 37 "the owner of process identity (we_procid.c) called outside the journal (we_journal.c):" \
  "$(blank $(ls *.c *.h | grep -vE '^(we_journal\.c|we_procid\.[ch])$') | scan_procid_use)"
# shellcheck disable=SC2086
report 37 "pthread_exit called (an editor whose main thread ends alone is not 'ended', we_procid.h):" \
  "$(blank $(ls *.c *.h) | scan_pthread_exit)"
report 37 "a record written outside wpe_journal_write_whole (and a room's in/ file):" \
  "$(blank we_contain.c we_gitwatch.c we_journal.c | scan_record_write)"
# Rule 38: a room's folder is removed only through the owner's removal, after its start is over.
report 38 "a room's folder walked and removed outside the room's own removal, the failure of its making and a dead editor's replay:" \
  "$(blank we_contain.c | scan_room_remove_path)"
report 38 "a room removed outside the drop, the end of a start's run and the editor's end:" \
  "$(blank we_contain.c | scan_room_remove)"
# shellcheck disable=SC2086
report 38 "the folder walk (wpe_tree_drop, wpe_tree_drop_below) called outside the room's removal and seal:" \
  "$(blank $(ls *.c | grep -v '^we_treedrop\.c$') | scan_tree_drop)"

# Rules 40 and 41: the apply of the hooks' changes has one owner, and its journal kind one place.
report 40 "a file written through ws_restore_before_image outside the revert and the apply plan:" \
  "$(blank $AI_FILES | scan_apply_write)"
report 40 "the one-by-one apply of an earlier pass is spelled (the apply plan replaced it):" \
  "$(blank $AI_FILES | scan_old_apply)"
report 41 "a journal kind registered outside wpe_ai_contain_places_register, or after the state folder is set:" \
  "$(blank $AI_FILES | scan_journal_kind)"

# Rules 42 to 47: the hooks' run.
# shellcheck disable=SC2086
report 42 "the hooks' capture started outside ws_hook_wait_begin:" \
  "$(blank $AI_FILES | scan_hook_capture_start)"
# shellcheck disable=SC2086
report 43 "the hooks' profile named outside the capture that starts the hooks (a run of the hooks never goes through another face):" \
  "$(blank $AI_FILES | scan_hook_profile)"
report 44 "the hooks' line spells --literal-pathspecs (it exports GIT_LITERAL_PATHSPECS into the hooks' environment):" \
  "$(blank_keep we_ai_ws.c | scan_hook_literal)"
# shellcheck disable=SC2086
report 45 "a room dropped outside ws_git_room_finish, ws_store_drop and ws_stage_drop:" \
  "$(blank $AI_FILES | scan_room_drop)"
report 46 "a function of the hooks' wait waits on a process (the wait is for the capture's end alone):" \
  "$(blank we_ai_ws.c we_ai_wait.c | scan_hook_wait_pid)"
report 47 "a manager's cache asked for outside the view that shows it and the plan that names it:" \
  "$(blank we_contain.c | scan_hook_cache_host)"
report 48 "the old side of a change of the hooks set outside ws_hook_trust_old (the hooks' own copy must not decide it):" \
  "$(blank we_ai_ws.c | scan_hook_old_side)"
report 49 "the hooks' room's answers (out/raw, out/blobs, out/hookexit) read outside ws_hook_room_changes (the one reader, which lets across the path, the new bytes and the one bit of the hooks' exit):" \
  "$(blank we_ai_ws.c | scan_hook_room_read)"
report 51 "the clean form decides from status alone (it must ask ls-files -v, diff-index --cached, hash-object and status):" \
  "$(blank_keep we_ai_ws.c | scan_clean_form)"
report 50 "a mode of the hooks' copy kept in a change (the commit's mode is the editor's own knowledge of the file):" \
  "$(blank we_ai_ws.c | scan_hook_modes)"

# Rules 52 to 54: the editor's own places have one owner (we_ai_ownnames.h).
# shellcheck disable=SC2086
report 52 "the record's second mechanism for the editor's own folders is spelled (a folder the walks skip; the owner keeps places):" \
  "$(blank $(ls *.c *.h) | scan_old_skip)"
report 53 "a name enters the record around the owner, or tests/own-doors.allow is stale:" \
  "$(blank we_ai_ckrec.c | scan_own_doors)"
# shellcheck disable=SC2086
report 54 "wpe_own_place called outside ws_name_own_place (the places are named once, after wpe_own_begin):" \
  "$(blank $AI_FILES we_contain.c | scan_own_place_call)"
report 54 "the record asks the folders of the editor (it is told nothing: the owner knows the places):" \
  "$(blank we_ai_ckrec.c | scan_record_folders)"

# Rule 7: the gate.
gate=$(awk '/^wpe_child_unplanned|^static int wpe_child_unplanned|^static int wpe_child_uncontained/ { on = 1 }
            on { print } /^}/ { on = 0 }' we_child.c)
case $gate in
  *WPE_CHILD_ORIGIN_AI*) ;;
  *) report 7 "wpe_child_unplanned does not judge an assistant start (WPE_CHILD_ORIGIN_AI):" "we_child.c" ;;
esac
case $gate in
  *"->contain"*) ;;
  *) report 7 "the start gate does not read the containment:" "we_child.c" ;;
esac

if [ "$fail" != 0 ]; then
  exit 1
fi
echo "check-contain-sites: ok"
exit 0
