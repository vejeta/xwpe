#!/bin/sh
# check-debug-busy-keys.sh -- the debugger's lists have one writer each.
#
# The watch list (e_d_swtchs, e_d_nrwtchs, e_d_nwtchs) and the breakpoint list
# (e_d_nbrpts, e_d_sbrpts, e_d_ybrpts, e_d_nrbrpts) are read by position
# while gdb, gdb over MI or a debug adapter answers the questions of a stop,
# and by the painter until the stop is drawn.  A list that was made again
# under those readers is read past its end, and a list that was allocated
# over leaks.  So each list is written by functions that know when nothing
# reads it, and by no other code.
#
#   check-debug-busy-keys.sh [--allow FILE] [--srcdir DIR] [--list]
#
# Nine rules, each with a canary: the script plants an offender in a copy of
# the sources and fails when the rule does not name it, so a scanner gone
# blind fails instead of passing.
#
#  L1. The watch list is written only by functions named e_d_watch_list_*.
#      A write is an assignment to e_d_swtchs, e_d_nrwtchs or e_d_nwtchs, an
#      increment or decrement of one, or an assignment to an element of
#      e_d_swtchs.  The functions outside it that still write are in the
#      allow file with the number of lines each has; the count may only fall.
#  L2. The breakpoint list is written only by e_d_brk_list_* and
#      e_d_brk_grow.  A write is an assignment to e_d_sbrpts, e_d_ybrpts or
#      e_d_nrbrpts themselves (not to one entry of them: what the debugger
#      said of an entry is not the list's shape), or to e_d_nbrpts, or an
#      increment or decrement of it.  No allow line is possible.
#  L4. One finder for the editor's start breakpoint.  No debugger source makes
#      an index from the field that says an entry is owed its removal
#      (start_brk - 1, sw - 1, sw-1), and the functions that drop the entry
#      call e_d_brk_start_entry().  No allow line is possible.
#  B3. One owner says whether a breakpoint change waits for the debugger.
#      The state is read (e_d_ga_answering(), e_d_ga_at_stop(),
#      e_d_brk_must_wait()) by e_d_brk_route, e_d_brk_route_tells and
#      e_d_brk_route_holds, and by no function that changes the breakpoints
#      at a key or a line edit: the toggle, Remove all, the project's list
#      and the line-change hook ask the owner (e_d_brk_route_tells(),
#      e_d_brk_route_holds()) and tell the debugger through e_d_brk_route.  No
#      allow line is possible.
#  B1. One refusal.  A debugger key is refused with e_d_key_refuse only by
#      the door (e_d_key_door, e_d_key_preflight) and by the functions the allow file lists
#      with their counts: the keys not moved onto the door yet.  The old name
#      e_d_ga_refused( is in no source.
#  B2. Every key passes the door.  Remove all watches, Show stack and the
#      motion entries (Run, Step and Next, Go to cursor, Finish) ask
#      e_d_key_typed; Delete, Make and Edit watch and Enter on a frame ask
#      e_d_key_typed_watch.  A key that acts on its own is named, a function
#      that asks the door and also reads the debugger's state is named, and
#      L1 names a list write that is not in the list functions.
#  B4. No silent drop.  The kept keys' queue is we_debkeys.c's: no source
#      names its fields (e_d_ga.nact, e_d_ga.act, e_d_kept.), and
#      e_d_ga_actions_drop is gone, so every drop goes through the one that
#      names the keys.  The debt of a breakpoint change (brk_owed) is written
#      only by e_d_brk_owe_sync, e_d_brk_pay_sync and where a session begins
#      or ends.
#  B5. One row per kind.  The enum of we_debkeys.h and the table of
#      we_debkeys.c have as many kinds as rows, and the compile-time check is
#      still there.
#  L3. Whether a chain or a kept stop holds the lists is asked only by the
#      owners that decide what waits: the key owner (e_d_keys_state), the
#      breakpoint route and the watch loader.  No allow line is possible.
#
# --list prints what L1 found, as allow lines.
#
# Exit: 0 clean, 1 offenders or a blind scanner.

SRCDIR=${srcdir:-.}
HERE=$(dirname "$0")
ALLOW=
LIST=0
BAD=1

while [ $# -gt 0 ]; do
  case $1 in
    --allow) shift; ALLOW=$1 ;;
    --srcdir) shift; SRCDIR=$1 ;;
    --list) LIST=1 ;;
    *) echo "check-debug-busy-keys: unknown argument $1" >&2; exit $BAD ;;
  esac
  shift
done
[ -n "$ALLOW" ] || ALLOW=$HERE/debug-busy-keys.allow

SOURCE=we_debug.c
# The functions that must find the start entry through its finder.
FINDERS='e_mk_brk_main e_d_gb_start_entry_of e_d_gc_start_brk_goes'
# The functions that change the breakpoints for the user (a key, a project, a
# line edit): they never read the debugger's state themselves (rule B3).
BREAKPOINT_CHANGERS='e_make_breakpoint e_remove_breakpoints e_d_brk_flip_row
 e_d_brk_toggle_off e_d_brk_toggle_on e_d_brk_clear_user e_d_brk_list_replace
 e_d_brk_line_gone e_d_brk_lines_dropped e_d_brk_lines_shifted
 e_d_brk_lines_added wpe_buffer_lines_moved'
# The functions that may ask whether a chain or a kept stop holds the lists.
LISTS_HELD_READERS='e_d_watch_list_load e_d_watch_load_replay e_d_brk_route
 e_d_brk_route_holds e_d_keys_state'
# What the debugger's state is read through, by the owner only.
STATE_READS='e_d_ga_answering( e_d_ga_at_stop( e_d_brk_must_wait('

. "$(dirname "$0")/workdir.sh"
work_dir debug-busy-keys $BAD
: > "$WORK/problems"

problem() { echo "$*" >> "$WORK/problems"; }

# strip_code FILE - the file's lines with comments, string literals and
# character literals blanked, one output line per input line.
strip_code() {
  awk '
    BEGIN { incom = 0 }
    {
      line = $0; out = ""; n = length(line); i = 1
      while (i <= n) {
        c = substr(line, i, 1); d = substr(line, i, 2)
        if (incom) { if (d == "*/") { incom = 0; i += 2 } else i++; continue }
        if (d == "/*") { incom = 1; i += 2; continue }
        if (d == "//") break
        if (c == "\"" || c == "\047") {
          q = c; i++
          while (i <= n && substr(line, i, 1) != q) {
            if (substr(line, i, 1) == "\\") i++
            i++
          }
          i++; out = out q q; continue
        }
        out = out c; i++
      }
      print out
    }' "$1"
}

# writers FILE - "rule|function|line" for each write of a list found in a
# function body of the (stripped) FILE.  A function is the identifier before
# the "(" of the last header at the left margin, and its body runs to the
# brace that closes it; file level initialisers and declarations are no
# writes.
writers() {
  awk '
    function nest(s,    k, ch, n) {
      n = length(s)
      for (k = 1; k <= n; k++) {
        ch = substr(s, k, 1)
        if (ch == "{") depth++
        else if (ch == "}") depth--
      }
    }
    function write_of(s, names,   re) {
      re = "(^|[^A-Za-z0-9_>.])(" names ")[ \t]*(=|\\+=|-=)[^=]"
      if (s ~ re) return 1
      re = "(^|[^A-Za-z0-9_>.])(" names ")[ \t]*(\\+\\+|--)"
      if (s ~ re) return 1
      re = "(\\+\\+|--)[ \t]*(" names ")([^A-Za-z0-9_]|$)"
      if (s ~ re) return 1
      return 0
    }
    BEGIN { depth = 0; header = ""; fn = "" }
    {
      line = $0
      if (depth == 0 && line ~ /^[A-Za-z_]/) {
        header = ""
        if (match(line, /[A-Za-z_][A-Za-z0-9_]*[ \t]*\(/)) {
          header = substr(line, RSTART, RLENGTH); sub(/[ \t]*\($/, "", header)
        }
      }
      before = depth
      nest(line)
      if (before == 0 && depth > 0) fn = header
      if (fn != "" && (before > 0 || depth > 0)) {
        if (write_of(line, "e_d_swtchs|e_d_nrwtchs|e_d_nwtchs"))
          print "L1|" fn "|" NR
        else if (line ~ /(^|[^A-Za-z0-9_>.])e_d_swtchs\[[^]]*\][ \t]*(=|\+=|-=)[^=]/)
          print "L1|" fn "|" NR
        if (write_of(line, "e_d_nbrpts|e_d_sbrpts|e_d_ybrpts|e_d_nrbrpts"))
          print "L2|" fn "|" NR
      }
      if (depth == 0) fn = ""
    }' "$1"
}

# bodies FILE - write FILE.b once: "function|line|text" for each line of a
# function body of the (stripped) FILE.  A function is the identifier before
# the "(" of the last header at the left margin, and its body runs from the
# line that opens its brace to the line that closes it.  Every rule asks many
# questions of the same bodies; walking the braces character by character for
# each question made one scan take minutes, so the walk is done once per file
# and the questions read its result.  A stripped file is made fresh for each
# scan and never changed after, so the result cannot go stale.
bodies() {
  [ -f "$1.b" ] && return 0
  awk '
    function nest(s,    k, ch, n) {
      n = length(s)
      for (k = 1; k <= n; k++) {
        ch = substr(s, k, 1)
        if (ch == "{") depth++
        else if (ch == "}") depth--
      }
    }
    BEGIN { depth = 0; header = ""; fn = "" }
    {
      line = $0
      if (depth == 0 && line ~ /^[A-Za-z_]/) {
        header = ""
        if (match(line, /[A-Za-z_][A-Za-z0-9_]*[ \t]*\(/)) {
          header = substr(line, RSTART, RLENGTH); sub(/[ \t]*\($/, "", header)
        }
      }
      before = depth
      nest(line)
      if (before == 0 && depth > 0) fn = header
      if (fn != "" && (before > 0 || depth > 0))
        print fn "|" NR "|" line
      if (depth == 0) fn = ""
    }' "$1" > "$1.b"
}

# finds FILE FUNCTION CALL - is CALL on a line of the body of FUNCTION?
# Prints "seen" when the function is defined and "found" when it calls CALL.
finds() {
  bodies "$1"
  awk -F'|' -v want="$2" -v call="$3" '
    BEGIN { seen = 0; found = 0 }
    $1 == want {
      seen = 1
      text = $0; sub(/^[^|]*\|[^|]*\|/, "", text)
      if (index(text, call) > 0) found = 1
    }
    END { if (seen) print "seen"; if (found) print "found" }' "$1.b"
}

# callers FILE REGEX - "function|line" for each line of a function body of
# the (stripped) FILE that matches the extended regex REGEX.
callers() {
  bodies "$1"
  awk -F'|' -v re="$2" '
    {
      text = $0; sub(/^[^|]*\|[^|]*\|/, "", text)
      if (text ~ re) print $1 "|" $2
    }' "$1.b"
}

# only_in FILE REGEX RULE WHAT ALLOWED... - every function of the stripped FILE
# that matches REGEX must be one of ALLOWED, else RULE names it.
only_in() {
  oi_file=$1; oi_re=$2; oi_rule=$3; oi_what=$4; shift 4
  oi_names=" $* "
  callers "$oi_file" "$oi_re" | awk -F'|' -v names="$oi_names" -v rule="$oi_rule" -v what="$oi_what" '
    index(names, " " $1 " ") == 0 { seen[$1] = $2 }
    END { for (k in seen) print rule ": " k " " what " (line " seen[k] ")" }'
}

# scan_tree DIR OUT ALLOWED - run the rules on the sources under DIR; the
# findings go to OUT, one per line; L1 counts to OUT.found.  ALLOWED is a
# file of "function count" lines.
scan_tree() {
  dir=$1; out=$2; allowed=$3
  t=$(mktemp -d "$WORK/scan.XXXXXX")
  : > "$out"; : > "$t/writes"
  # Every source of the tree: the project loader (we_prog.c) declares the
  # lists too, and a writer there is as dangerous as one in we_debug.c.
  for f in $(grep -l -E 'e_d_(swtchs|nrwtchs|nwtchs|nbrpts|sbrpts|ybrpts|nrbrpts)' "$dir"/*.c); do
    [ -f "$f" ] || continue
    rel=${f#"$dir"/}
    strip_code "$f" > "$t/$rel.s"
    writers "$t/$rel.s" | awk -F'|' -v f="$rel" '{ print $1 "|" f ":" $2 "|" $3 }' >> "$t/writes"
  done
  if [ ! -f "$t/$SOURCE.s" ]; then
    echo "scan: $SOURCE not found under $dir (the scan is blind)" >> "$out"
    rm -rf "$t"
    return
  fi

  # The scan must see the writers it is there to allow.
  grep -q "^L1|$SOURCE:e_d_watch_list_clear|" "$t/writes" ||
    echo "scan: e_d_watch_list_clear writes nothing in $SOURCE (the scan is blind or the owner is gone)" >> "$out"
  grep -q "^L2|$SOURCE:e_d_brk_grow|" "$t/writes" ||
    echo "scan: e_d_brk_grow writes nothing in $SOURCE (the scan is blind or the owner is gone)" >> "$out"

  # L1. the watch list
  awk -F'|' '$1 == "L1" && $2 !~ /^[^:]*:e_d_watch_list_/ { cnt[$2]++ }
    END { for (k in cnt) print k, cnt[k] }' "$t/writes" | sort > "$out.found"
  awk '
    FILENAME == ARGV[1] { al[$1] = $2; next }
    {
      got[$1] = 1
      if (!($1 in al))
        print "L1: " $1 " writes the watch list (" $2 " line(s)): move it onto e_d_watch_list_*, or list it with its reason"
      else if ($2 + 0 > al[$1] + 0)
        print "L1: " $1 " writes the watch list on " $2 " line(s), the allow file says " al[$1]
      else if ($2 + 0 < al[$1] + 0)
        print "L1: " $1 " writes the watch list on " $2 " line(s), lower the allow line from " al[$1]
    }
    END { for (k in al) if (!(k in got)) print "L1: stale allow line, delete it: " k }' \
    "$allowed" "$out.found" >> "$out"

  # L2. the breakpoint list
  awk -F'|' '
    $1 == "L2" && $2 !~ /^[^:]*:e_d_brk_list_/ && $2 !~ /^[^:]*:e_d_brk_grow$/ {
      print "L2: " $2 " writes the breakpoint list (line " $3 ")" }' "$t/writes" |
    sort -u >> "$out"

  # L4. one finder for the start entry
  for s in "$t"/we_deb*.c.s; do
    [ -f "$s" ] || continue
    rel=${s#"$t"/}; rel=${rel%.s}
    grep -n -E '(start_brk|[^A-Za-z0-9_>.]sw)[ ]*-[ ]*1([^0-9]|$)' "$s" | while IFS= read -r hit; do
      echo "L4: an index made from the start entry's field: $rel:${hit%%:*}"
    done >> "$out"
  done
  for fn in $FINDERS; do
    res=$(finds "$t/$SOURCE.s" "$fn" 'e_d_brk_start_entry(')
    case $res in
      *seen*) ;;
      *) echo "L4: $fn is not defined in $SOURCE (the scan is blind)" >> "$out"; continue ;;
    esac
    case $res in
      *found*) ;;
      *) echo "L4: $fn does not find the start entry with e_d_brk_start_entry()" >> "$out" ;;
    esac
  done

  # B3. only the owner reads the debugger's state
  for fn in $BREAKPOINT_CHANGERS; do
    for call in $STATE_READS; do
      res=$(finds "$t/$SOURCE.s" "$fn" "$call")
      case $res in
        *found*) echo "B3: $fn reads the debugger's state with $call): ask e_d_brk_route_tells() or e_d_brk_route_holds()" >> "$out" ;;
      esac
    done
  done
  b3_owner e_d_brk_route e_d_ga_at_stop\(
  b3_owner e_d_brk_route_holds e_d_ga_answering\(
  b3_owner e_d_brk_route_holds e_d_brk_must_wait\(
  b3_owner e_d_brk_route_tells e_d_ga_at_stop\(
  b3_owner e_d_brk_toggle_on e_d_brk_route_tells\(
  b3_owner e_d_brk_toggle_off e_d_brk_route_tells\(
  b3_owner e_d_brk_clear_user e_d_brk_route_holds\(
  b3_owner e_remove_breakpoints e_d_brk_route\(

  scan_keys "$t" "$out" "$dir"
  rm -rf "$t"
}

# b2_door FUNCTION CALL - the key FUNCTION must exist in the scanned copy
# ($src, $out) and ask the door with CALL, else the key reaches the list or the
# debugger without it.
b2_door() {
  res=$(finds "$src" "$1" "$2")
  case $res in
    *seen*) ;;
    *) echo "B2: $1 is not defined in $SOURCE (the scan is blind or the key is gone)" >> "$out"; return ;;
  esac
  case $res in
    *found*) ;;
    *) echo "B2: $1 does not make the call $2 the door needs" >> "$out" ;;
  esac
}

# scan_keys T OUT DIR - rules B1, B2, B4, B5 and L3, on the stripped sources
# in T.
scan_keys() {
  t=$1; out=$2; dir=$3
  src="$t/$SOURCE.s"

  # B1. one refusal: the door, and the keys still listed with their reason
  callers "$src" 'e_d_key_refuse[(]' | awk -F'|' '{ cnt[$1]++ }
    END { for (k in cnt) print k, cnt[k] }' | sort > "$out.b1found"
  awk '
    FILENAME == ARGV[1] { al[$1] = $2; next }
    $1 == "e_d_key_door" || $1 == "e_d_key_preflight" { next }
    {
      got[$1] = 1
      if (!($1 in al))
        print "B1: " $1 " refuses a key itself (" $2 " call(s)): go through e_d_key_door, or list it with its reason"
      else if ($2 + 0 > al[$1] + 0)
        print "B1: " $1 " calls e_d_key_refuse " $2 " time(s), the allow file says " al[$1]
      else if ($2 + 0 < al[$1] + 0)
        print "B1: " $1 " calls e_d_key_refuse " $2 " time(s), lower the allow line from " al[$1]
    }
    END { for (k in al) if (!(k in got)) print "B1: stale allow line, delete it: " k }' \
    "$WORK/allowed.b1" "$out.b1found" >> "$out"
  res=$(finds "$src" e_d_key_door 'e_d_key_refuse(')
  case $res in
    *found*) ;;
    *) echo "B1: e_d_key_door (the door) does not make the refusal (the scan is blind or the door is gone)" >> "$out" ;;
  esac
  if grep -q 'e_d_ga_refused[(]' "$src"; then
    echo "B1: the old name e_d_ga_refused( is back in $SOURCE" >> "$out"
  fi

  # B2. the watch keys pass the door
  b2_door e_remove_all_watches 'e_d_key_typed('
  b2_door e_delete_watches 'e_d_key_typed_watch('
  b2_door e_make_watches 'e_d_key_typed_watch('
  b2_door e_edit_watches 'e_d_key_typed_watch('
  b2_door e_deb_stack 'e_d_key_typed('
  b2_door e_make_stack 'e_d_key_typed_watch('
  b2_door e_deb_run 'e_d_key_typed('
  b2_door e_d_step_next 'e_d_key_typed('
  b2_door e_d_goto_func 'e_d_key_typed('
  b2_door e_d_goto_cursor_line 'e_d_key_typed('
  # A function that asks the door does not read the debugger's state itself:
  # the verdict is the door's.
  callers "$src" 'e_d_key_typed(_watch)?[(]' | cut -d'|' -f1 | sort -u |
    while IFS= read -r fn; do
      for call in $STATE_READS; do
        res=$(finds "$src" "$fn" "$call")
        case $res in
          *found*) echo "B2: $fn asks the door and reads the debugger's state with $call): the door decides" >> "$out" ;;
        esac
      done
    done

  # B4. no silent drop: the queue is we_debkeys.c's, and the debt of a
  # breakpoint change is written in the places that owe and pay it
  for s in "$t"/we_deb*.c.s; do
    [ -f "$s" ] || continue
    rel=${s#"$t"/}; rel=${rel%.s}
    [ "$rel" = we_debkeys.c ] && continue
    grep -n -E 'e_d_ga[.](nact|act)([^A-Za-z_]|$)|e_d_ga_actions_drop|e_d_kept[.]' "$s" |
      while IFS= read -r hit; do
        echo "B4: the kept keys' queue is touched outside we_debkeys.c: $rel:${hit%%:*}"
      done >> "$out"
  done
  only_in "$src" 'brk_owed[ 	]*=[^=]' B4 "writes the breakpoint debt" \
    e_d_brk_owe_sync e_d_brk_pay_sync e_d_ga_forget e_d_ga_begin e_d_dr_begin \
    e_d_act_run_next >> "$out"
  callers "$src" 'brk_owed[ 	]*=[^=]' | grep -q '^e_d_brk_owe_sync|' ||
    echo "B4: e_d_brk_owe_sync writes no debt (the scan is blind or the owner is gone)" >> "$out"

  # B5. one row per kind
  if [ -f "$dir/we_debkeys.h" ] && [ -f "$dir/we_debkeys.c" ]; then
    kinds=$(awk '/^typedef enum/ { inenum = 1; n = 0; next }
      inenum && /E_D_KEY_KINDS/ { print n; exit }
      inenum && /^ E_D_KEY_[A-Z_]+,/ { n++ }
      /^}/ { inenum = 0 }' "$dir/we_debkeys.h")
    rows=$(grep -c -E '^ /\* E_D_KEY_[A-Z_]+ +\*/ [{]' "$dir/we_debkeys.c")
    if [ -z "$kinds" ] || [ "$kinds" != "$rows" ]; then
      echo "B5: we_debkeys.h has ${kinds:-no} kinds and we_debkeys.c has $rows table rows"  >> "$out"
    fi
    grep -q 'e_d_key_rows_cover_the_kinds' "$dir/we_debkeys.c" ||
      echo "B5: we_debkeys.c lost the compile-time check that the table covers the kinds" >> "$out"
  else
    echo "B5: we_debkeys.h or we_debkeys.c not found under $dir (the scan is blind)" >> "$out"
  fi

  # L3. the lists are read as held only where the owners decide
  only_in "$src" 'e_d_lists_held[(]' L3 "reads whether the lists are held" \
    $LISTS_HELD_READERS >> "$out"
  callers "$src" 'e_d_lists_held[(]' | grep -q '^e_d_keys_state|' ||
    echo "L3: e_d_keys_state does not ask whether the lists are held (the scan is blind or the owner is gone)" >> "$out"
}

# b3_owner FUNCTION CALL - FUNCTION must exist in the scanned copy ($t, $out)
# and make CALL; else the scan is blind or the owner is gone.
b3_owner() {
  res=$(finds "$t/$SOURCE.s" "$1" "$2")
  case $res in
    *seen*) ;;
    *) echo "B3: $1 is not defined in $SOURCE (the scan is blind or the owner is gone)" >> "$out"; return ;;
  esac
  case $res in
    *found*) ;;
    *) echo "B3: $1 does not make the call $2) the owner's rule needs" >> "$out" ;;
  esac
}

copy_tree() {
  mkdir -p "$1"
  for f in "$SRCDIR"/*.c "$SRCDIR"/we_debkeys.h; do [ -f "$f" ] && cp "$f" "$1/"; done
}

# canary_watch_without_door - a copy in which the watch keys never ask the
# door must make B2 name them.
canary_watch_without_door() {
  rm -rf "$WORK/copy"
  copy_tree "$WORK/copy"
  rm -f "$WORK/copy/$SOURCE"
  awk '{ gsub(/e_d_key_typed_watch\(/, "no_such_call_("); print }' \
    "$SRCDIR/$SOURCE" > "$WORK/copy/$SOURCE"
  scan_tree "$WORK/copy" "$WORK/canary.out" "$WORK/allowed"
  grep -q "^B2: e_delete_watches does not make the call" "$WORK/canary.out" ||
    problem "canary B2: a source in which the watch keys skip the door was not named (the rule is blind)"
}

# canary_run_without_door - a copy in which Run never asks the door must make
# B2 name e_deb_run.
canary_run_without_door() {
  rm -rf "$WORK/copy"
  copy_tree "$WORK/copy"
  rm -f "$WORK/copy/$SOURCE"
  awk '{ gsub(/e_d_key_typed\(E_D_KEY_RUN/, "no_such_call_(E_D_KEY_RUN"); print }' \
    "$SRCDIR/$SOURCE" > "$WORK/copy/$SOURCE"
  scan_tree "$WORK/copy" "$WORK/canary.out" "$WORK/allowed"
  grep -q "^B2: e_deb_run does not make the call" "$WORK/canary.out" ||
    problem "canary B2: a source in which Run skips the door was not named (the rule is blind)"
}

# canary_extra_kind - a copy in which the enum has a kind the table has no row
# for must make B5 name the mismatch.
canary_extra_kind() {
  rm -rf "$WORK/copy"
  copy_tree "$WORK/copy"
  rm -f "$WORK/copy/we_debkeys.h"
  awk '/^ E_D_KEY_KINDS/ { print " E_D_KEY_PLANTED," } { print }' \
    "$SRCDIR/we_debkeys.h" > "$WORK/copy/we_debkeys.h"
  scan_tree "$WORK/copy" "$WORK/canary.out" "$WORK/allowed"
  grep -q '^B5: .* kinds' "$WORK/canary.out" ||
    problem "canary B5: a kind with no table row was not named (the rule is blind)"
}

# canary RULE FILE TEXT - the rule must name the offender planted in a copy.
canary() {
  rule=$1; file=$2; text=$3
  rm -rf "$WORK/copy"
  copy_tree "$WORK/copy"
  if [ ! -f "$WORK/copy/$file" ]; then
    problem "canary $rule: $file not found under $SRCDIR (the scan is blind)"
    return
  fi
  printf '%s\n' "$text" >> "$WORK/copy/$file"
  scan_tree "$WORK/copy" "$WORK/canary.out" "$WORK/allowed"
  grep -q "^$rule:" "$WORK/canary.out" ||
    problem "canary $rule: a planted offender in $file was not named (the rule is blind)"
}

# canary_without - a copy of the source in which the finder is never called
# must make L4 name the functions that were to call it.
canary_without() {
  rm -rf "$WORK/copy"
  copy_tree "$WORK/copy"
  rm -f "$WORK/copy/$SOURCE"
  awk '{ gsub(/e_d_brk_start_entry\(/, "no_such_call_("); print }' \
    "$SRCDIR/$SOURCE" > "$WORK/copy/$SOURCE"
  scan_tree "$WORK/copy" "$WORK/canary.out" "$WORK/allowed"
  grep -q '^L4: .* does not find the start entry' "$WORK/canary.out" ||
    problem "canary L4: a source that never calls the finder was not named (the rule is blind)"
}

# canary_owner_without - a copy of the source in which nobody asks the owner
# whether a change waits must make B3 name the functions that were to.
canary_owner_without() {
  rm -rf "$WORK/copy"
  copy_tree "$WORK/copy"
  rm -f "$WORK/copy/$SOURCE"
  awk '{ gsub(/e_d_brk_route_tells\(/, "no_such_call_("); print }' \
    "$SRCDIR/$SOURCE" > "$WORK/copy/$SOURCE"
  scan_tree "$WORK/copy" "$WORK/canary.out" "$WORK/allowed"
  grep -q "^B3: e_d_brk_toggle_on does not make the call" "$WORK/canary.out" ||
    problem "canary B3: a source in which the toggle never asks the owner was not named (the rule is blind)"
}

# --- the allow file: rule|file|function|count|reason ---
: > "$WORK/allowed"
: > "$WORK/allowed.b1"
if [ -f "$ALLOW" ]; then
  awk -F'|' -v b1="$WORK/allowed.b1" '
    /^[ \t]*(#|$)/ { next }
    {
      if (NF < 5 || ($1 != "L1" && $1 != "B1") || $2 != "we_debug.c" || $4 !~ /^[0-9]+$/ || $5 == "") {
        print "bad line " NR " in the allow file: " $0 > "/dev/stderr"; bad = 1; next }
      if (($1 ":" $2 ":" $3) in seen) { print "duplicate allow line for " $3 > "/dev/stderr"; bad = 1; next }
      seen[$1 ":" $2 ":" $3] = 1
      if ($1 == "B1") print $3, $4 > b1
      else print $2 ":" $3, $4
    }
    END { exit bad }' "$ALLOW" > "$WORK/allowed" ||
    problem "the allow file $ALLOW has malformed or duplicate lines"
else
  problem "no allow file at $ALLOW"
fi

if [ ! -f "$SRCDIR/$SOURCE" ]; then
  problem "canary: $SOURCE not found under $SRCDIR (the scan is blind)"
else
  scan_tree "$SRCDIR" "$WORK/real.out" "$WORK/allowed"
  cat "$WORK/real.out" >> "$WORK/problems"
  if [ $LIST -eq 1 ]; then
    awk '{ split($1, p, ":"); print "L1|" p[1] "|" p[2] "|" $2 "|reason" }' "$WORK/real.out.found"
    exit 0
  fi
  canary L1 $SOURCE 'static void planted_watch_writer(void)
{
 e_d_nwtchs = 3;
}'
  canary L1 $SOURCE 'static void planted_watch_element(char *s)
{
 e_d_swtchs[0] = s;
}'
  canary L1 we_prog.c 'static void planted_loader_writer(void)
{
 e_d_nwtchs = 0;
}'
  canary L2 $SOURCE 'static void planted_brk_writer(void)
{
 e_d_nbrpts++;
}'
  canary L2 $SOURCE 'static void planted_brk_array(void)
{
 e_d_ybrpts = NULL;
}'
  canary L4 $SOURCE 'static int planted_start_index(int sw)
{
 return(sw - 1);
}'
  canary_without
  canary B3 $SOURCE 'static int e_d_brk_toggle_on(void)
{
 return(e_d_ga_answering());
}'
  canary B3 $SOURCE 'static int e_d_brk_clear_user(void)
{
 return(e_d_brk_must_wait() || e_d_ga_at_stop());
}'
  canary_owner_without
  canary B1 $SOURCE 'static int planted_refuser(FENSTER *f)
{
 return(e_d_key_refuse(f));
}'
  canary B4 $SOURCE 'static void planted_queue_count(void)
{
 e_d_ga.nact = 0;
}'
  canary B4 $SOURCE 'static void planted_debt_writer(void)
{
 e_d_ga.brk_owed = 1;
}'
  canary_watch_without_door
  canary_run_without_door
  canary B2 $SOURCE 'static int planted_door_reader(FENSTER *f)
{
 if (e_d_ga_answering())
  return(1);
 return(e_d_key_typed(E_D_KEY_RUN, f, 0));
}'
  canary_extra_kind
  canary L3 $SOURCE 'static int planted_held_reader(void)
{
 return(e_d_lists_held());
}'
  # An allow line that matches nothing must be named as stale.
  cp "$WORK/allowed" "$WORK/allowed.stale"
  echo "no_such_function 1" >> "$WORK/allowed.stale"
  scan_tree "$SRCDIR" "$WORK/stale.out" "$WORK/allowed.stale"
  grep -q '^L1: stale allow line' "$WORK/stale.out" ||
    problem "canary L1: an allow line that matches nothing was not named stale"
fi

if [ -s "$WORK/problems" ]; then
  echo "check-debug-busy-keys: FAIL"
  cat "$WORK/problems"
  exit $BAD
fi
echo "check-debug-busy-keys: ok ($(wc -l < "$WORK/real.out.found" | tr -d ' ') allowed watch writer(s), 9 rules, 19 canaries)"
exit 0
