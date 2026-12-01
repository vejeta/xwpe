#!/bin/sh
# check-stack-rows.sh -- a Stack window row has one owner.
#
# A frame in the Stack window reads "#1  0x... in mid (v=3) at p.c:7": the
# file by its last name, the whole path kept for Enter.  Where a row is laid
# out, who names its file, where Enter reads the path from and how long the
# kept rows live each have one place.  A second place is how a row held the
# whole path of a 300 byte folder, and how Enter followed the row of one
# debugger with the listing of another.
#
#   check-stack-rows.sh [--srcdir DIR]
#
# Six rules, each with a canary: the script plants an offender in a copy of
# the sources and fails when the rule does not name it, so a scanner gone
# blind fails instead of passing.
#
#  1. No row is laid out outside the two fillers.  e_d_stack_put_row is
#     called only in e_d_stack_show_text, and e_d_frame_row only in
#     e_d_stack_window_fill.
#  2. A row is kept for Enter in one place.  e_d_stack_rows_keep is called
#     only in e_d_stack_put_row.
#  3. A frame's file is named by the owner.  No function of we_debug.c whose
#     name holds "frame" or "stack" calls strrchr with the folder separator,
#     and neither e_d_frame_row nor e_ds_stack_row_shown calls strrchr at all.
#  5. Enter on a gdb frame reads the kept row and nothing else.
#     e_make_stack_join (the window's lines put back together) is called only
#     in e_make_stack_window_row, which serves dbx and xdb, and
#     e_make_stack_kept_frame and e_make_stack_copy call neither it nor
#     wpe_row_text.  Enter and the bottom row read a listed frame (pdb, jdb,
#     a68g, adapters) only through e_d_stack_listed_frame, which asks that
#     the listing is the debugger in force's.
#  6. The kept rows have an owner of their life.  The fields of
#     e_d_stack_rows are written only in e_d_stack_rows_clear,
#     e_d_stack_rows_begin, e_d_stack_rows_grow and e_d_stack_rows_keep.
#
#  4. The bottom row asks the window on top in one place.
#     e_pane_cursor_says is called only in we_hfkt.c, and
#     e_status_cursor_moved once, in we_edit.c.
#
# Exit: 0 clean, 1 offenders or a blind scanner.

SRCDIR=${srcdir:-.}
BAD=1

while [ $# -gt 0 ]; do
  case $1 in
    --srcdir) shift; SRCDIR=$1 ;;
    *) echo "check-stack-rows: unknown argument $1" >&2; exit $BAD ;;
  esac
  shift
done

DEBUG_SOURCE=we_debug.c
SESSION_SOURCE=we_debsess.c
# Rule 6: the functions that may write the kept rows.
ROW_KEEPERS='e_d_stack_rows_clear e_d_stack_rows_begin e_d_stack_rows_grow e_d_stack_rows_keep'

. "$(dirname "$0")/workdir.sh"
work_dir stack-rows $BAD
: > "$WORK/problems"

problem() { echo "$*" >> "$WORK/problems"; }

# strip_comments FILE - the file's lines with comments blanked, string
# literals kept, one output line per input line.
strip_comments() {
  awk '
    BEGIN { incom = 0 }
    {
      line = $0; out = ""; n = length(line); i = 1; instr = 0
      while (i <= n) {
        c = substr(line, i, 1); d = substr(line, i, 2)
        if (incom) { if (d == "*/") { incom = 0; i += 2 } else i++; continue }
        if (instr) {
          out = out c
          if (c == "\\") { out = out substr(line, i + 1, 1); i += 2; continue }
          if (c == "\"") instr = 0
          i++; continue
        }
        if (d == "/*") { incom = 1; i += 2; continue }
        if (d == "//") break
        if (c == "\"") instr = 1
        out = out c; i++
      }
      print out
    }' "$1"
}

# AWK_FUNCTION_TRACKER - the awk lines that keep `fn` as the name of the
# function the current line is in: a line that starts a letter at column 0,
# holds a "(" and does not end in ";" is a definition's header.
AWK_FUNCTION_TRACKER='
  /^[A-Za-z_]/ {
    if ($0 ~ /\(/ && $0 !~ /;[ \t]*$/) {
      s = $0; sub(/[ \t]*\(.*$/, "", s); sub(/^.*[ \t\*]/, "", s); fn = s }
    header = 1
    next }
  { header = 0 }'

# called_only_in REL FILE NAME OK... - "R: ..." for each call of NAME in FILE
# that is not inside one of the functions OK (a definition and a prototype
# start at column 0 and are not calls).
called_only_in() {
  co_rule=$1; co_rel=$2; co_file=$3; co_name=$4; co_ok=$5
  awk -v rule="$co_rule" -v rel="$co_rel" -v name="$co_name" -v ok="$co_ok" "
    BEGIN { n = split(ok, a, \" \"); for (i = 1; i <= n; i++) allowed[a[i]] = 1 }
    $AWK_FUNCTION_TRACKER
    (\$0 ~ \"(^|[^A-Za-z0-9_])\" name \"[ \\t]*\\\\(\") {
      if (!(fn in allowed))
        print rule \": \" name \" is called in \" fn \" (\" rel \":\" NR \"), outside \" ok }
  " "$co_file"
}

# never_in RULE REL FILE FUNCTIONS PATTERN WHAT - "R: ..." for each line of
# the functions that matches PATTERN.  FUNCTIONS is a space separated list of
# names, or an awk regex after a leading "~".
never_in() {
  ni_rule=$1; ni_rel=$2; ni_file=$3; ni_sel=$4; ni_pat=$5; ni_what=$6
  awk -v rule="$ni_rule" -v rel="$ni_rel" -v sel="$ni_sel" -v pat="$ni_pat" -v what="$ni_what" "
    $AWK_FUNCTION_TRACKER
    {
      if (substr(sel, 1, 1) == \"~\") chosen = (fn ~ substr(sel, 2))
      else { chosen = 0; m = split(sel, b, \" \"); for (i = 1; i <= m; i++) if (b[i] == fn) chosen = 1 }
      if (chosen && \$0 ~ pat)
        print rule \": \" fn \" \" what \" (\" rel \":\" NR \")\"
    }
  " "$ni_file"
}

# scan_tree DIR OUT - run the rules on the sources under DIR; the findings
# go to OUT, one per line.
scan_tree() {
  dir=$1; out=$2
  t=$(mktemp -d "$WORK/scan.XXXXXX")
  : > "$out"
  for f in we_debug.c we_debsess.c; do
    if [ ! -f "$dir/$f" ]; then
      echo "R0: $f not found under $dir (the scan is blind)" >> "$out"
      rm -rf "$t"
      return
    fi
    strip_comments "$dir/$f" > "$t/$f"
  done
  mkdir "$t/all"
  for f in "$dir"/*.c; do
    [ -f "$f" ] && strip_comments "$f" > "$t/all/$(basename "$f")"
  done

  # 4. the bottom row asks the window on top in one place
  cursor_row_callers "$t/all" >> "$out"

  # 1. no row is laid out outside the two fillers
  called_only_in R1 $DEBUG_SOURCE "$t/$DEBUG_SOURCE" e_d_stack_put_row e_d_stack_show_text >> "$out"
  called_only_in R1 $DEBUG_SOURCE "$t/$DEBUG_SOURCE" e_d_frame_row e_d_stack_window_fill >> "$out"
  # 2. a row is kept in one place
  called_only_in R2 $DEBUG_SOURCE "$t/$DEBUG_SOURCE" e_d_stack_rows_keep e_d_stack_put_row >> "$out"
  # 3. a frame's file is named by the owner
  never_in R3 $DEBUG_SOURCE "$t/$DEBUG_SOURCE" '~frame|stack' 'strrchr[ \t]*[(].*DIRC' \
    "names a file with strrchr and the folder separator, the owner is e_ds_file_last_name" >> "$out"
  never_in R3 $DEBUG_SOURCE "$t/$DEBUG_SOURCE" 'e_d_frame_row' 'strrchr[ \t]*[(]' \
    "names a file with strrchr" >> "$out"
  never_in R3 $SESSION_SOURCE "$t/$SESSION_SOURCE" 'e_ds_stack_row_shown' 'strrchr[ \t]*[(]' \
    "names a file with strrchr" >> "$out"
  # 5. Enter on a gdb frame reads the kept row
  called_only_in R5 $DEBUG_SOURCE "$t/$DEBUG_SOURCE" e_make_stack_join e_make_stack_window_row >> "$out"
  never_in R5 $DEBUG_SOURCE "$t/$DEBUG_SOURCE" 'e_make_stack_kept_frame e_make_stack_copy' \
    'e_make_stack_join|wpe_row_text' "reads the window's text, a gdb frame is read from its kept row" >> "$out"
  called_only_in R5 $DEBUG_SOURCE "$t/$DEBUG_SOURCE" e_d_stack_row_frame e_d_stack_listed_frame >> "$out"
  # 6. the kept rows have an owner of their life
  other_writers "$t/$DEBUG_SOURCE" >> "$out"
  rm -rf "$t"
}

# cursor_row_callers DIR - "R4: ..." for a call of e_pane_cursor_says outside
# we_hfkt.c, and unless e_status_cursor_moved is called once, in we_edit.c.
# DIR holds the sources with their comments blanked; a definition or a
# prototype starts at column 0 and is not a call.
cursor_row_callers() {
  for crc_f in "$1"/*.c; do
    crc_name=$(basename "$crc_f")
    awk -v f="$crc_name" '
      /^[ \t]/ && /(^|[^A-Za-z0-9_])e_pane_cursor_says[ \t]*\(/ && f != "we_hfkt.c" {
        print "R4: e_pane_cursor_says is called outside we_hfkt.c: " f ":" NR }
      /^[ \t]/ && /(^|[^A-Za-z0-9_])e_status_cursor_moved[ \t]*\(/ {
        print "MOVED " f ":" NR }
    ' "$crc_f"
  done > "$WORK/crc.out"
  grep '^R4:' "$WORK/crc.out"
  crc_n=$(grep -c '^MOVED ' "$WORK/crc.out")
  if [ "$crc_n" != 1 ] || ! grep -q '^MOVED we_edit.c:' "$WORK/crc.out"; then
    echo "R4: e_status_cursor_moved is called $crc_n time(s), it should be once, in we_edit.c"
  fi
}

# other_writers FILE - "R6: ..." for a write of the kept rows in a function
# that is none of ROW_KEEPERS, whatever the function is called.
other_writers() {
  awk -v ok="$ROW_KEEPERS" "
    BEGIN { n = split(ok, a, \" \"); for (i = 1; i <= n; i++) allowed[a[i]] = 1 }
    $AWK_FUNCTION_TRACKER
    (\$0 ~ /e_d_stack_rows\\.[a-z]+(\\[[^]]*\\])?[ \\t]*(=[^=]|\\+\\+|--|\\+=|-=)|(\\+\\+|--)e_d_stack_rows\\./) {
      if (!(fn in allowed) && !header)
        print \"R6: \" fn \" writes the kept rows at we_debug.c:\" NR \", only \" ok \" may\" }
  " "$1"
}

copy_tree() {
  mkdir -p "$1"
  for f in "$SRCDIR"/*.c; do [ -f "$f" ] && cp "$f" "$1/"; done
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
  scan_tree "$WORK/copy" "$WORK/canary.out"
  grep -q "^$rule:" "$WORK/canary.out" ||
    problem "canary $rule: a planted offender in $file was not named (the rule is blind)"
}

NL='
'
if [ ! -f "$SRCDIR/$DEBUG_SOURCE" ] || [ ! -f "$SRCDIR/$SESSION_SOURCE" ]; then
  problem "canary: $DEBUG_SOURCE or $SESSION_SOURCE not found under $SRCDIR (the scan is blind)"
else
  scan_tree "$SRCDIR" "$WORK/real.out"
  cat "$WORK/real.out" >> "$WORK/problems"
  canary R1 $DEBUG_SOURCE "static void own_lay(void)${NL}{${NL} e_d_stack_put_row(0, 0, 0, 0, 0);${NL}}"
  canary R1 $DEBUG_SOURCE "static void own_row(void)${NL}{${NL} e_d_frame_row(0, 0, 0, 0);${NL}}"
  canary R2 $DEBUG_SOURCE "static void own_keep(void)${NL}{${NL} e_d_stack_rows_keep(0, 0);${NL}}"
  canary R3 $DEBUG_SOURCE "static void own_stack_name(const char *p)${NL}{${NL} const char *b = strrchr(p, DIRC);${NL}}"
  canary R3 $DEBUG_SOURCE "static void own_frame_blank(const char *p)${NL}{${NL} const char *b = strrchr (p, DIRC);${NL}}"
  canary R3 $DEBUG_SOURCE "static void e_d_frame_row(const char *p)${NL}{${NL} const char *b = strrchr(p, '/');${NL}}"
  canary R3 $SESSION_SOURCE "static void e_ds_stack_row_shown(const char *p)${NL}{${NL} const char *b = strrchr(p, '/');${NL}}"
  canary R4 $DEBUG_SOURCE "static void own_ask(FENSTER *f)${NL}{${NL} e_pane_cursor_says(f, 0, 0);${NL}}"
  canary R4 $DEBUG_SOURCE "static void own_moved(FENSTER *f)${NL}{${NL} e_status_cursor_moved(f);${NL}}"
  canary R5 $DEBUG_SOURCE "static void own_join(void)${NL}{${NL} e_make_stack_join(0, 0, 0);${NL}}"
  canary R5 $DEBUG_SOURCE "static void e_make_stack_kept_frame(void)${NL}{${NL} wpe_row_text(0, 0, 0);${NL}}"
  canary R5 $DEBUG_SOURCE "static void own_listed(BUFFER *b)${NL}{${NL} e_d_stack_row_frame(b);${NL}}"
  canary R6 $DEBUG_SOURCE "static void own_forget(void)${NL}{${NL} e_d_stack_rows.n = 0;${NL}}"
fi

if [ -s "$WORK/problems" ]; then
  echo "check-stack-rows: FAIL"
  cat "$WORK/problems"
  exit $BAD
fi
echo "check-stack-rows: ok (6 rules, 13 canaries)"
exit 0
