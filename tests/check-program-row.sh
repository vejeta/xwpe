#!/bin/sh
# check-program-row.sh -- the program's unfinished line in Messages has one
# owner.
#
# A program that prints half a line ("x = ") and goes on after a stop, a step
# or another writer's line must keep one row in Messages.  The owner
# (we_progrow.c) keeps that line as text and takes the row out of the buffer
# and back around every other writer's append; the writers of Messages bracket
# their append with wpe_wait_lift and wpe_wait_lay, and those call the owner's
# hooks.  Code that holds a flag of its own for "the program owns the last
# row", or types program bytes into a row by itself, is how a row was cut in
# two at every step and how the next bytes were typed onto another writer's
# line.
#
#   check-program-row.sh [--allow FILE] [--srcdir DIR] [--selftest]
#
# Rules, each with a canary: the script plants an offender in a copy of the
# sources and fails when the rule does not name it, so a scanner gone blind
# fails instead of passing.  Scope: the top-level sources, never tests/;
# comments are blanked.  A rule looks at the FUNCTION a name appears in (the
# last header seen at column 0), never at a line number.
#
#  P1 One reader.  A function of we_debug.c that names the program's terminal
#     (e_d_pty_master, or the start's pty_fd) and calls read() is an offender
#     unless it is e_d_pty_take.
#  P2 One door to the capture.  e_d_prog_output_take is named by
#     e_d_program_wrote (and the capture's own helper) only;
#     e_d_prog_output_append, _append_line and e_d_prog_output_add by the
#     capture's own helpers and the writers that keep the program's text for
#     the User Screen alone (CAPTURE_OK below).  DAP and a68g hand their text
#     to e_d_program_wrote like every other backend.
#  P4 Program text is not said as a line.  A function that names the capture
#     of the program's text (e_d_prog_output, or a call into it) or hands text
#     to its door (e_d_program_wrote) does not also
#     call e_d_p_message, e_view_append or e_view_append_line: a piece that
#     ends inside a line would become a row of its own, and the program's
#     empty lines would be dropped.  The door shows it on the program's row.
#  P3 One door to the owner.  wpe_progrow_aside, _back and _cleared are named
#     by we_waitline.c only; wpe_progrow_write by e_d_output_show and
#     e_run_drain_pty only; wpe_progrow_end by e_d_quit_state,
#     e_d_start_watch, e_d_say_after_output, e_run_with_pty and
#     e_run_drain_pty only.
#  P5 The state is the owner's.  we_progrow.c has no file-scope object that is
#     not static (and, when its object file is found, nm shows no global data
#     symbol); no other source names g_progrow.
#  P6 Gone for good.  The functions and fields of the assemblers the owner
#     replaces (GONE below) are named by no more sources than the ceiling in
#     tests/program-row.allow says; each pass that removes one lowers it, and
#     a name that is back above its ceiling fails.
#  P7 A run begin forgets nothing of the program's.  e_d_run_begin and
#     e_d_async_reset name no wpe_progrow_ function: a continue or a step is
#     not the end of the program's line.
#  P8 Every debugger has its row.  Each DEB_ constant of the debugger-type
#     enum in we_debug.c has a line in tests/program-row.backends, the name of
#     a row that exists under tests/ or "none: <reason>".  A new backend fails
#     the build until it has a row or a reason.
#  P9 An allow line is alive.  Its ceiling is what the sources hold now, to the
#     count, so a line that is too high, or whose name is gone, fails until it
#     is lowered or deleted.
#  P10 The Ctrl-F9 run goes through the owner.  e_run_drain_pty hands every
#     read to wpe_progrow_write and says no line itself; e_run_with_pty ends
#     the program's row twice, before the run and after it.  A run whose
#     text is shown another way splits its half line again.
#  P11 The line after the output reads it first and ends the row.
#     e_d_quit_state, e_d_start_watch and e_d_say_after_output each call
#     wpe_progrow_end: the end of a session, the end of a start's wait and
#     the line said after the program's own text are where the unfinished row
#     stops being the program's.  e_d_say_after_output also reads the
#     program's terminal (e_d_pty_take) and shows what it read
#     (e_d_output_show) before it says that line, so the last bytes the
#     program printed come above it.  The calls are read in that order, with
#     the text shown by e_d_output_show(1) (open Messages), so a call moved
#     after the line, or made as e_d_output_show(0), is named too.  No row sees either: the
#     reader on the fd loop takes the text first in practice, and the build
#     has opened Messages before the session, so what is left is written with
#     the window closed and the line still comes below it.  The scan guards
#     both.
#
# The allow file, tests/program-row.allow, has lines  name|count|reason.
# The backends file, tests/program-row.backends, has lines  DEB_NAME|row.
#
# Limit, said plainly: a backend that receives program text and neither
# captures it nor shows it through the owner is not seen by a scan; the rows
# of tests/test_debugger_integration.py are the net for that.
#
# Exit: 0 clean, 1 offenders or a blind scanner.

SRCDIR=${srcdir:-.}
BAD=1
ALLOW=
SELFTEST=0
HERE=$(cd "$(dirname "$0")" && pwd)

while [ $# -gt 0 ]; do
  case $1 in
    --srcdir) shift; SRCDIR=$1 ;;
    --allow) shift; ALLOW=$1 ;;
    --selftest) SELFTEST=1 ;;
    *) echo "check-program-row: unknown argument $1" >&2; exit $BAD ;;
  esac
  shift
done
[ -n "$ALLOW" ] || ALLOW=$HERE/program-row.allow

OWNER=we_progrow.c
HOOKS='wpe_progrow_aside wpe_progrow_back wpe_progrow_cleared'
HOOK_FILE=we_waitline.c
WRITERS='e_d_output_show e_run_drain_pty'
ENDERS='e_d_quit_state e_d_start_watch e_d_say_after_output e_run_with_pty e_run_drain_pty'
STATE=g_progrow
# P7: the functions that must name no function of the owner, and the names of
# the owner's functions they must not name.
KEEPERS='e_d_run_begin e_d_async_reset'
OWNER_CALLS='wpe_progrow_write wpe_progrow_end wpe_progrow_cursor wpe_progrow_aside wpe_progrow_back wpe_progrow_cleared'
BACKENDS_FILE=$HERE/program-row.backends
BACKENDS_SRC=we_debug.c
GONE='pty_owns_last_line pty_line_buf pty_line_len e_d_pty_flush_line e_d_pty_flush_to_messages e_d_pty_ensure_own_line e_d_pty_append_to_messages e_d_pty_read_to_messages e_d_messages_append_char e_d_messages_insert_char e_d_messages_erase_char e_d_a68g_show_in_messages g_dap_shown e_d_dap_drop_line_cr e_d_dap_show_new_output e_run_pty_apply_byte'
# P1: the one function that reads the program's terminal, and the names that
# say a function holds that terminal.
READER=e_d_pty_take
READER_FILE=we_debug.c
TERMINAL_NAMES='e_d_pty_master pty_fd'
# P2: the functions that put bytes into the capture of the program's text.
# TAKE_OK name e_d_prog_output_take: the door and the capture's own helper.
# CAPTURE_OK name the other three: the capture's own helpers, pdb (its text is
# kept for the User Screen only, never shown in Messages) and the Ctrl-F9 run
# (it is no debug session and feeds the User Screen).
CAPTURE_TAKE=e_d_prog_output_take
CAPTURE_NAMES='e_d_prog_output_append e_d_prog_output_append_line e_d_prog_output_add'
TAKE_OK='e_d_program_wrote e_d_prog_output_take e_d_prog_output_append'
CAPTURE_OK='e_d_prog_output_append e_d_prog_output_append_line e_d_prog_output_add e_d_pdb_capture_output e_run_drain_pty'
# P4: the capture's own name, and the writers of a line that must not be
# called by a function that handles the program's text.
CAPTURE_VAR=e_d_prog_output
DOOR=e_d_program_wrote
SAY_NAMES='e_d_p_message e_view_append e_view_append_line'
# P10: the Ctrl-F9 run's drain, and its start, which ends the program's row
# before the run and after it.
RUN_DRAIN=e_run_drain_pty
RUN_START=e_run_with_pty
RUN_START_ENDS=2
# P11: the functions of the debugger that end the program's row themselves,
# the one of them that says a line after the output, and the read of the
# program's terminal that must come before that line.
REQUIRED_END='e_d_quit_state e_d_start_watch e_d_say_after_output'
SAY_AFTER_OUTPUT=e_d_say_after_output
PTY_READ=e_d_pty_take
OUTPUT_SHOW=e_d_output_show
WATCH="$OWNER_CALLS $STATE $GONE $TERMINAL_NAMES read $CAPTURE_TAKE $CAPTURE_NAMES $CAPTURE_VAR $DOOR $SAY_NAMES $PTY_READ $OUTPUT_SHOW"

. "$(dirname "$0")/workdir.sh"
work_dir program-row $BAD
: > "$WORK/problems"
problem() { echo "$*" >> "$WORK/problems"; }

BLANK_C=$(cat "$HERE/blank-c.awk")

# scan_file FILE BASE - the facts of one source file, tab separated:
#   USE TAB file TAB function TAB name TAB count   a watched name, per function
#   P5: text                                      an offence of rule P5 in the owner
# The function is the last one whose header, a line from column 0 holding a
# "(" and not ending in ";", was seen.  Comments blanked, literals dropped.
scan_file() {
  awk -v file="$2" -v owner="$OWNER" -v names="$WATCH" "$BLANK_C"'
    BEGIN { n_w = split(names, want, " "); fn = ""; own = (file == owner) }
    FNR == 1 { blank_incom = 0 }

    function header_name(line,   head, parts, k) {
      head = line
      sub(/\(.*/, "", head)
      sub(/[^A-Za-z0-9_]+$/, "", head)
      k = split(head, parts, /[^A-Za-z0-9_]+/)
      return parts[k]
    }

    # count_word - how many times the line holds NAME as a whole word.
    function count_word(line, name,   n, pos, rest, prev, before, after, l) {
      if (!index(line, name)) return 0
      n = 0; rest = line; prev = ""; l = length(name)
      while ((pos = index(rest, name)) > 0) {
        before = (pos > 1) ? substr(rest, pos - 1, 1) : prev
        after = substr(rest, pos + l, 1)
        if (before !~ /[A-Za-z0-9_]/ && after !~ /[A-Za-z0-9_]/) n++
        prev = substr(name, l, 1)
        rest = substr(rest, pos + l)
      }
      return n
    }

    # rule_p5_line - a file-scope object of the owner that is not static.
    function rule_p5_line(line) {
      if (line !~ /^[A-Za-z_]/) return
      if (line ~ /^(static|typedef|extern|enum|union|return)[ \t]/) return
      if (line ~ /\(/ && line !~ /\(\*/) return
      if (line ~ /;[ \t]*$/ || line ~ /=/)
        print "P5: " file ":" FNR " a file-scope object that is not static: " line
    }

    {
      line = blank_c($0, 0)
      if (line ~ /^[A-Za-z_]/ && line ~ /\(/ && line !~ /;[ \t]*$/ &&
          line !~ /^(typedef|struct|union|enum|extern)[ \t]/)
        fn = header_name(line)
      # A prototype at column 0 belongs to no function.
      cfn = fn
      if (line ~ /^[A-Za-z_]/ && line ~ /\(/ && line ~ /;[ \t]*$/ &&
          line !~ /^(typedef|struct|union|enum)[ \t]/)
        cfn = "(declaration)"
      for (j = 1; j <= n_w; j++) {
        c = count_word(line, want[j])
        if (c > 0) cnt[cfn SUBSEP want[j]] += c
      }
      if (own) rule_p5_line(line)
    }

    END {
      for (k in cnt) {
        split(k, a, SUBSEP)
        printf "USE\t%s\t%s\t%s\t%d\n", file, a[1], a[2], cnt[k]
      }
    }' "$1"
}

# aggregate FACTSDIR REPLACED_BASE REPLACED_FACTS ALLOWTSV OUT - the rules
# that look at the whole tree, over the facts of every file in FACTSDIR except
# the facts of REPLACED_BASE (when given), which come from REPLACED_FACTS.
aggregate() {
  agg_dir=$1; agg_base=$2; agg_facts=$3; agg_allow=$4; agg_out=$5
  : > "$agg_out"
  [ -f "$agg_dir/$OWNER" ] || echo "blind: $OWNER not found in the scanned tree" >> "$agg_out"
  {
    for agg_f in "$agg_dir"/*; do
      [ -f "$agg_f" ] || continue
      [ "${agg_f##*/}" = "$agg_base" ] && continue
      cat "$agg_f"
    done
    [ -n "$agg_facts" ] && cat "$agg_facts"
  } | awk -F'\t' -v allowed="$agg_allow" -v owner="$OWNER" -v hooks="$HOOKS" \
        -v hook_file="$HOOK_FILE" -v writers="$WRITERS" -v enders="$ENDERS" \
        -v state="$STATE" -v gone="$GONE" -v keepers="$KEEPERS" \
        -v owner_calls="$OWNER_CALLS" -v reader="$READER" \
        -v reader_file="$READER_FILE" -v terminal="$TERMINAL_NAMES" \
        -v take_name="$CAPTURE_TAKE" -v capture_names="$CAPTURE_NAMES" \
        -v take_ok="$TAKE_OK" -v capture_ok="$CAPTURE_OK" \
        -v capture_var="$CAPTURE_VAR" -v door="$DOOR" \
        -v say_names="$SAY_NAMES" -v run_drain="$RUN_DRAIN" \
        -v run_start="$RUN_START" -v run_start_ends="$RUN_START_ENDS" \
        -v required_end="$REQUIRED_END" -v say_after="$SAY_AFTER_OUTPUT" \
        -v pty_read="$PTY_READ" -v output_show="$OUTPUT_SHOW" '
    function add(rule, text) { out[rule, ++count[rule]] = text }
    function in_list(list, word,   n, i, parts) {
      n = split(list, parts, " ")
      for (i = 1; i <= n; i++) if (parts[i] == word) return 1
      return 0
    }
    BEGIN {
      while ((getline line < allowed) > 0) {
        split(line, a, "\t"); ++nallow
        allow_name[nallow] = a[1]; allow_count[nallow] = a[2]; ceiling[a[1]] = a[2]
      }
    }
    $1 == "USE" {
      file = $2; fn = $3; name = $4; n = $5 + 0
      total[name] += n
      is_header = (file ~ /\.h$/)
      if (in_list(hooks, name) && file != hook_file && file != owner && file != "we_progrow.h")
        add("P3", "P3: " file ":" fn " names " name "; only " hook_file " calls the owner'"'"'s hooks")
      if (name == "wpe_progrow_write" && file != owner && file != "we_progrow.h" && !in_list(writers, fn))
        add("P3", "P3: " file ":" fn " calls wpe_progrow_write; only " writers " may")
      if (name == "wpe_progrow_end" && file != owner && file != "we_progrow.h" && !in_list(enders, fn))
        add("P3", "P3: " file ":" fn " calls wpe_progrow_end; only " enders " may")
      if (in_list(keepers, fn) && in_list(owner_calls, name))
        add("P7", "P7: " file ":" fn " calls " name "; a run begin forgets nothing of the program'"'"'s line")
      if (name == state && file != owner)
        add("P5", "P5: " file ":" fn " names " state ", the owner'"'"'s own state")
      key = file "\t" fn
      held[key, name] += n
      if (!(key in listed)) { listed[key] = 1; order[++nkeys] = key }
      next
    }
    { add(substr($0, 1, 2), $0) }
    # P1: a function that holds the program'"'"'s terminal and reads is the reader.
    function rule_p1(key,   parts, file, fn, i, nt, tn, holds) {
      split(key, parts, "\t"); file = parts[1]; fn = parts[2]
      nt = split(terminal, tn, " "); holds = 0
      for (i = 1; i <= nt; i++) {
        if (tn[i] == "pty_fd" && file != reader_file) continue
        if (held[key, tn[i]] > 0) holds = 1
      }
      if (holds && held[key, "read"] > 0 && fn != reader)
        add("P1", "P1: " file ":" fn " reads the program'"'"'s terminal; only " reader " may")
    }
    # P2: the capture of the program'"'"'s text has one door.
    function rule_p2(key,   parts, file, fn, i, nc, cn) {
      split(key, parts, "\t"); file = parts[1]; fn = parts[2]
      if (fn == "(declaration)") return      # a prototype calls nothing
      if (held[key, take_name] > 0 && !in_list(take_ok, fn))
        add("P2", "P2: " file ":" fn " calls " take_name "; only " take_ok " may")
      nc = split(capture_names, cn, " ")
      for (i = 1; i <= nc; i++)
        if (held[key, cn[i]] > 0 && !in_list(capture_ok, fn))
          add("P2", "P2: " file ":" fn " calls " cn[i] "; only " capture_ok " may")
    }
    # P4: a function that handles the capture of the program'"'"'s text does not
    # also say a line: the door shows the text on the program'"'"'s own row.
    function rule_p4(key,   parts, file, fn, i, nc, cn, ns, sn, takes, says) {
      split(key, parts, "\t"); file = parts[1]; fn = parts[2]
      if (fn == "(declaration)") return
      takes = (held[key, capture_var] > 0 || held[key, take_name] > 0 ||
               held[key, door] > 0)
      nc = split(capture_names, cn, " ")
      for (i = 1; i <= nc; i++) if (held[key, cn[i]] > 0) takes = 1
      says = 0
      ns = split(say_names, sn, " ")
      for (i = 1; i <= ns; i++) if (held[key, sn[i]] > 0) says = 1
      if (takes && says && !in_list(take_ok, fn) && !in_list(capture_ok, fn))
        add("P4", "P4: " file ":" fn " handles the program'"'"'s text and says a line; the text goes through e_d_program_wrote")
    }
    # P10: the Ctrl-F9 run hands its bytes to the owner and ends the row at
    # its start and at its end; a drain that says a line itself, or one that
    # forgets either call, shows the program'"'"'s text another way.
    function rule_p10(key,   parts, file, fn, i, ns, sn) {
      split(key, parts, "\t"); file = parts[1]; fn = parts[2]
      if (fn == run_drain) {
        p10_seen[fn] = 1
        if (held[key, "wpe_progrow_write"] < 1)
          add("P10", "P10: " file ":" fn " does not hand the program'"'"'s bytes to wpe_progrow_write")
        ns = split(say_names, sn, " ")
        for (i = 1; i <= ns; i++)
          if (held[key, sn[i]] > 0)
            add("P10", "P10: " file ":" fn " says a line with " sn[i] "; the text goes through wpe_progrow_write")
      }
      if (fn == run_start) {
        p10_seen[fn] = 1
        if (held[key, "wpe_progrow_end"] < run_start_ends)
          add("P10", "P10: " file ":" fn " ends the program'"'"'s row fewer than " run_start_ends " times (at the start and at the end of the run)")
      }
    }
    # P11: a function that ends the row of the program calls the end of the
    # owner, and the one that says a line after the output reads the terminal
    # of the program before that line.
    function rule_p11(key,   parts, file, fn) {
      split(key, parts, "\t"); file = parts[1]; fn = parts[2]
      if (!in_list(required_end, fn)) return
      p11_seen[fn] = 1
      if (held[key, "wpe_progrow_end"] < 1)
        add("P11", "P11: " file ":" fn " does not call wpe_progrow_end; the row of the program must end there")
      if (fn == say_after && held[key, pty_read] < 1)
        add("P11", "P11: " file ":" fn " says its line without reading the terminal of the program (" pty_read ") first")
      if (fn == say_after && held[key, output_show] < 1)
        add("P11", "P11: " file ":" fn " says its line without showing the program'"'"'s text (" output_show ") first")
    }
    END {
      for (k = 1; k <= nkeys; k++) { rule_p1(order[k]); rule_p2(order[k]); rule_p4(order[k]); rule_p10(order[k]); rule_p11(order[k]) }
      if (nkeys > 0 && !p10_seen[run_drain])
        add("P10", "P10: " run_drain " not found in the scanned tree (the scan is blind)")
      if (nkeys > 0 && !p10_seen[run_start])
        add("P10", "P10: " run_start " not found in the scanned tree (the scan is blind)")
      nend = split(required_end, req, " ")
      for (i = 1; i <= nend; i++)
        if (nkeys > 0 && !p11_seen[req[i]])
          add("P11", "P11: " req[i] " not found in the scanned tree (the scan is blind)")
      ngone = split(gone, g, " ")
      for (i = 1; i <= ngone; i++) {
        have = total[g[i]] + 0
        want = (g[i] in ceiling) ? ceiling[g[i]] + 0 : 0
        if (have > want)
          add("P6", "P6: " g[i] " is named " have " time(s), the ceiling is " want)
        if (have < want)
          add("P9", "P9: lower the ceiling of " g[i] " to " have " (it says " want ")")
      }
      for (k = 1; k <= nallow; k++)
        if (!in_list(gone, allow_name[k]))
          add("P9", "P9: stale allow line, " allow_name[k] " is not a name of the gone list")
      nrules = split("P1 P2 P3 P4 P5 P6 P7 P9 P10 P11", ord, " ")
      for (r = 1; r <= nrules; r++)
        for (k = 1; k <= count[ord[r]]; k++) print out[ord[r], k]
    }' >> "$agg_out"
}

# scan_tree DIR FACTSDIR - the facts of every top-level source of DIR, one
# file per source, named like the source.
scan_tree() {
  mkdir -p "$2"
  for st_f in "$1"/*.c "$1"/*.h; do
    [ -f "$st_f" ] || continue
    st_base=${st_f##*/}
    scan_file "$st_f" "$st_base" > "$2/$st_base"
  done
}

# check_object - the second look at rule P5: when the owner's object file is
# found, nm shows no global data symbol.  A tree with no object is not an
# error: the source scan already ran.
check_object() {
  co_obj=$(find "$SRCDIR" -maxdepth 1 -name '*we_progrow.o' 2>/dev/null | head -n 1)
  [ -n "$co_obj" ] || return 0
  command -v nm >/dev/null 2>&1 || return 0
  nm "$co_obj" 2>/dev/null | awk '$2 ~ /^[BCDGRSV]$/ { print "P5: " $3 " is a global data symbol of the owner" }' >> "$WORK/problems"
}

# check_backends SOURCE BACKENDS OUT - rule P8: every DEB_ constant of the
# debugger-type enum in SOURCE has a line in BACKENDS naming a row that exists
# under tests/ or giving a reason ("none: ..."), and no line is left for a
# constant that is gone.  Offences, and "blind:" when no constant is found, go
# to OUT.
check_backends() {
  cb_names=$(awk '/^ DEB_[A-Z0-9_]+[ \t]*=[ \t]*E_DS_/ { print $1 }' "$1" 2>/dev/null)
  : > "$3"
  if [ -z "$cb_names" ]; then
    echo "blind: no DEB_ constant found in $1 (rule P8)" >> "$3"
    return
  fi
  if [ ! -f "$2" ]; then
    echo "P8: no backends file at $2" >> "$3"
    return
  fi
  for cb_n in $cb_names; do
    cb_line=$(grep "^$cb_n|" "$2" | head -n 1)
    if [ -z "$cb_line" ]; then
      echo "P8: $cb_n has no line in $2" >> "$3"
      continue
    fi
    cb_what=$(echo "$cb_line" | cut -d'|' -f2-)
    case $cb_what in
      "none: "?*) ;;
      *)
        if ! find "$SRCDIR/tests" -name '*.py' -exec grep -lE "^def $cb_what\\(" {} + 2>/dev/null | grep -q .; then
          echo "P8: $cb_n names the row $cb_what, which no file under tests/ defines" >> "$3"
        fi ;;
    esac
  done
  grep -v '^#' "$2" | awk -F'|' 'NF >= 2 && $1 != "" { print $1 }' | while read -r cb_old; do
    echo "$cb_names" | grep -qx "$cb_old" ||
      echo "P8: $2 has a line for $cb_old, which is not a backend of $1" >> "$3"
  done
}

# check_say_order FILE OUT - rule P11, the order: in every e_d_say_after_output of FILE the
# calls come as e_d_pty_take, e_d_output_show(1), wpe_progrow_end, the line said.  A call
# that is missing, made in another order or with another argument is named in OUT.
check_say_order() {
  awk -v file="$1" -v fn="$SAY_AFTER_OUTPUT" -v take="$PTY_READ" -v show="$OUTPUT_SHOW" '
    $0 ~ "^(static )?[A-Za-z_][A-Za-z0-9_ \t\\*]*[ \t\\*]" fn "[ \t]*\\(" && $0 !~ /;[ \t]*$/ { inside = 1; step = 0; next }
    inside && /^}/ {
      if (step < 4)
        print "P11: " file ":" fn " does not call " take ", " show "(1), wpe_progrow_end and say its line, in that order (stopped after step " step ")"
      inside = 0; next
    }
    inside {
      line = $0; gsub(/\/\*[^*]*\*\//, "", line)
      if (step == 0 && line ~ (take "[ \t]*\\(")) step = 1
      else if (step == 1 && line ~ (show "[ \t]*\\([ \t]*1[ \t]*\\)")) step = 2
      else if (step == 2 && line ~ /wpe_progrow_end[ \t]*\(/) step = 3
      else if (step == 3 && line ~ /e_d_p_message[ \t]*\(/) step = 4
    }' "$1" >> "$2"
}

# plant_text FILE TEXT - FILE copied to the work folder with TEXT appended.
plant_text() {
  mkdir -p "$WORK/plant"
  cp "$SRCDIR/$1" "$WORK/plant/$1"
  printf '%b\n' "$2" >> "$WORK/plant/$1"
}

# scan_changed FILE - the rules on the real tree with the changed copy of FILE
# in the place of the original.
scan_changed() {
  scan_file "$WORK/plant/$1" "$1" > "$WORK/plant.facts"
  aggregate "$WORK/facts" "$1" "$WORK/plant.facts" "$WORK/allow.tsv" "$WORK/canary.out"
}

# canary RULE FILE TEXT - the rule must name the offender planted in a copy.
canary() {
  rule=$1; file=$2; text=$3
  if [ ! -f "$SRCDIR/$file" ]; then
    problem "canary $rule: $file not found under $SRCDIR (the scan is blind)"
    return
  fi
  plant_text "$file" "$text"
  scan_changed "$file"
  grep -q "^$rule:" "$WORK/canary.out" ||
    grep -q "^$rule:" "$WORK/plant.facts" ||
    problem "canary $rule: a planted offender in $file was not named (the rule is blind)"
}

# canary_quiet FILE TEXT - what the rules allow must stay quiet, so the
# function is what is matched and not the line.
canary_quiet() {
  file=$1; text=$2
  plant_text "$file" "$text"
  scan_changed "$file"
  if grep -q '^P[1234]:' "$WORK/canary.out"; then
    problem "canary quiet: a call inside an allowed function in $file was named"
  fi
}

: > "$WORK/allow.tsv"
if [ -f "$ALLOW" ]; then
  awk -F'|' -v out="$WORK/allow.tsv" '
    /^#/ || /^[ \t]*$/ { next }
    NF >= 3 && $1 != "" && $2 ~ /^[0-9]+$/ && $3 != "" { print $1 "\t" $2 > out; next }
    { print "bad line " NR " in the allow file: " $0 > "/dev/stderr"; bad = 1 }
    END { exit bad }' "$ALLOW" ||
    problem "the allow file $ALLOW has malformed lines"
else
  problem "no allow file at $ALLOW"
fi

if [ ! -f "$SRCDIR/$OWNER" ]; then
  problem "$OWNER not found under $SRCDIR (the scan is blind)"
else
  scan_tree "$SRCDIR" "$WORK/facts"
  aggregate "$WORK/facts" "" "" "$WORK/allow.tsv" "$WORK/real.out"
  check_backends "$SRCDIR/$BACKENDS_SRC" "$BACKENDS_FILE" "$WORK/backends.out"
  for say_f in "$SRCDIR"/*.c; do check_say_order "$say_f" "$WORK/real.out"; done
  if [ "$SELFTEST" = 0 ]; then
    cat "$WORK/real.out" "$WORK/backends.out" >> "$WORK/problems"
    check_object
  fi
  canary P3 we_debug.c 'static void planted_aside(BUFFER *b)\n{\n wpe_progrow_aside(b);\n}'
  canary P3 we_prog.c 'static void planted_cleared(void)\n{\n wpe_progrow_cleared();\n}'
  canary P3 we_debug.c 'static void planted_write(BUFFER *b)\n{\n wpe_progrow_write(b, "x", 1);\n}'
  canary P3 we_debug.c 'static void planted_end(void)\n{\n wpe_progrow_end();\n}'
  canary_quiet we_debug.c 'static void e_d_quit_state_planted(void)\n{\n}\nvoid e_d_output_show(BUFFER *b)\n{\n wpe_progrow_write(b, "x", 1);\n}\nstatic void e_d_say_after_output(void)\n{\n wpe_progrow_end();\n}\nstatic int e_d_pty_take(int n)\n{\n return read(e_d_pty_master, 0, n);\n}\nstatic void e_d_program_wrote(const char *b, int n)\n{\n e_d_prog_output_take(b, n);\n}\nstatic void e_d_pdb_capture_output(char *b, int n)\n{\n e_d_prog_output_append(b, n);\n}'
  # P1: a second reader of the program'"'"'s terminal, by the pty or by the start'"'"'s fd.
  canary P1 we_debug.c 'static void planted_reader(void)\n{\n int fd = e_d_pty_master;\n read(fd, 0, 0);\n}'
  canary P1 we_debug.c 'static void planted_start_reader(void)\n{\n int fd = e_d_start.pty_fd;\n read(fd, 0, 0);\n}'
  # P2: bytes into the capture from a function that is no door and no helper.
  canary P2 we_debug.c 'static void planted_capture(void)\n{\n e_d_prog_output_take("x", 1);\n}'
  canary P2 we_debug.c 'static void planted_append(void)\n{\n e_d_prog_output_append("x", 1);\n}'
  canary P2 we_prog.c 'static void planted_add(void)\n{\n e_d_prog_output_add("x", 1);\n}'
  # P4: the program's text said as a line, by the capture's call or its name.
  canary P4 we_debug.c 'static void planted_say(char *t, FENSTER *f)\n{\n e_d_program_wrote(t, 1);\n e_d_prog_output_take(t, 1);\n e_d_p_message(t, f, 0);\n}'
  canary P4 we_debug.c 'static void planted_say_name(char *t, FENSTER *f)\n{\n e_view_append_line(e_d_prog_output);\n}'
  canary P5 we_progrow.c 'int g_planted_leak;'
  canary P5 we_progrow.c 'char *g_planted_text = "x";'
  canary P5 we_debug.c 'static void planted_state(void)\n{\n g_progrow.len = 0;\n}'
  canary P6 we_debug.c 'static void planted_gone(void)\n{\n pty_line_buf[0] = 0;\n}'
  canary P6 we_prog.c 'static int pty_owns_last_line;'
  # P10: a drain that shows the text itself, and a run that ends the row once.
  canary P10 we_debug.c 'static void e_run_drain_pty(void)\n{\n e_view_append(0, "x");\n}'
  canary P10 we_debug.c 'static int e_run_with_pty(void)\n{\n wpe_progrow_end();\n return 0;\n}'
  # P11: a required end of the row that says its line but forgets the call.
  # The name is planted in a source that has no such function, because the
  # count of the real one would hide an offender planted beside it, and the
  # body holds a watched name so the scan sees the function at all.
  canary P11 we_prog.c 'static void e_d_say_after_output(void)\n{\n e_d_p_message("x", 0, 0);\n}'
  canary P11 we_prog.c 'static void e_d_quit_state(void)\n{\n e_d_p_message("x", 0, 0);\n}'
  canary P11 we_prog.c 'static void e_d_start_watch(void)\n{\n e_d_p_message("x", 0, 0);\n}'
  # P11: the line after the output that ends the row but says its line
  # without reading the terminal of the program first.
  canary P11 we_prog.c 'static void e_d_say_after_output(void)\n{\n wpe_progrow_end();\n}'
  # P11: the same function that reads the terminal and ends the row but never
  # shows the text it read, so Messages stays closed under the line.
  canary P11 we_prog.c 'static void e_d_say_after_output(void)\n{\n e_d_pty_take(1);\n wpe_progrow_end();\n}'
  # P11, the order: the text shown with Messages closed, and after the line.
  plant_text we_prog.c 'static void e_d_say_after_output(char *line)\n{\n e_d_pty_take(1);\n e_d_output_show(0);\n wpe_progrow_end();\n e_d_p_message(line, 0, 0);\n}'
  : > "$WORK/say.a"; check_say_order "$WORK/plant/we_prog.c" "$WORK/say.a"
  grep -q '^P11:' "$WORK/say.a" ||
    problem "canary P11: the output shown with e_d_output_show(0) was not named"
  plant_text we_prog.c 'static void e_d_say_after_output(char *line)\n{\n e_d_pty_take(1);\n wpe_progrow_end();\n e_d_output_show(1);\n e_d_p_message(line, 0, 0);\n}'
  : > "$WORK/say.b"; check_say_order "$WORK/plant/we_prog.c" "$WORK/say.b"
  grep -q '^P11:' "$WORK/say.b" ||
    problem "canary P11: the text shown after the row ended was not named"
  canary P7 we_debug.c 'static void e_d_run_begin(void)\n{\n wpe_progrow_end();\n}'
  canary P7 we_debug.c 'static void e_d_async_reset(void)\n{\n wpe_progrow_cursor(0, 0, 0);\n}'
  # P8: a backend without a line, a line naming no row, a line for no backend.
  grep -v '^DEB_PDB|' "$BACKENDS_FILE" > "$WORK/backends.nopdb"
  check_backends "$SRCDIR/$BACKENDS_SRC" "$WORK/backends.nopdb" "$WORK/p8.a"
  grep -q '^P8: DEB_PDB has no line' "$WORK/p8.a" ||
    problem "canary P8: a backend without a line was not named"
  { cat "$BACKENDS_FILE"; echo 'DEB_GDB|test_no_such_row_anywhere'; } > "$WORK/backends.norow"
  grep -v '^DEB_GDB|test_gdb' "$WORK/backends.norow" > "$WORK/backends.norow2"
  check_backends "$SRCDIR/$BACKENDS_SRC" "$WORK/backends.norow2" "$WORK/p8.b"
  grep -q '^P8: DEB_GDB names the row' "$WORK/p8.b" ||
    problem "canary P8: a line naming no row was not named"
  { cat "$BACKENDS_FILE"; echo 'DEB_NOPE|none: planted'; } > "$WORK/backends.stale"
  check_backends "$SRCDIR/$BACKENDS_SRC" "$WORK/backends.stale" "$WORK/p8.c"
  grep -q '^P8: .*DEB_NOPE' "$WORK/p8.c" ||
    problem "canary P8: a line for no backend was not named"
  plant_text "$BACKENDS_SRC" ' DEB_PLANTED = E_DS_PLANTED,'
  check_backends "$WORK/plant/$BACKENDS_SRC" "$BACKENDS_FILE" "$WORK/p8.d"
  grep -q '^P8: DEB_PLANTED has no line' "$WORK/p8.d" ||
    problem "canary P8: a new backend without a row was not named"
  printf 'int unrelated;\n' > "$WORK/plant/blind.c"
  check_backends "$WORK/plant/blind.c" "$BACKENDS_FILE" "$WORK/p8.e"
  grep -q '^blind:' "$WORK/p8.e" ||
    problem "canary P8: a source without a backend was not called blind"
  if [ "$SELFTEST" = 1 ] && [ -s "$WORK/backends.out" ]; then
    problem "the clean copy has a backend without a row:"
    cat "$WORK/backends.out" >> "$WORK/problems"
  fi
  # A ceiling above what the sources hold is named, so it falls.
  cp "$WORK/allow.tsv" "$WORK/allow.high"
  printf 'e_d_pty_flush_line\t99\n' >> "$WORK/allow.high"
  aggregate "$WORK/facts" "" "" "$WORK/allow.high" "$WORK/high.out"
  grep -q '^P9:' "$WORK/high.out" ||
    problem "canary P9: a ceiling above the sources was not named"
  # A line for a name that is not on the gone list is stale.
  cp "$WORK/allow.tsv" "$WORK/allow.stale"
  printf 'no_such_name_anywhere\t1\n' >> "$WORK/allow.stale"
  aggregate "$WORK/facts" "" "" "$WORK/allow.stale" "$WORK/stale.out"
  grep -q '^P9: stale' "$WORK/stale.out" ||
    problem "canary P9: a stale allow line was not named"
  # A scanner without the owner under it is blind, and says so.
  mkdir -p "$WORK/blind"
  aggregate "$WORK/blind" "" "" "$WORK/allow.tsv" "$WORK/blind.out"
  grep -q '^blind:' "$WORK/blind.out" ||
    problem "canary blind: a tree without $OWNER was not called blind"
  if [ "$SELFTEST" = 1 ] && [ -s "$WORK/real.out" ]; then
    problem "the clean copy is not quiet:"
    cat "$WORK/real.out" >> "$WORK/problems"
  fi
fi

if [ -s "$WORK/problems" ]; then
  echo "check-program-row: FAIL"
  cat "$WORK/problems"
  exit $BAD
fi
echo "check-program-row: ok (11 rules, every one with canaries)"
exit 0
