#!/bin/sh
# check-gdbmi-record.sh -- the bytes of a line of gdb's machine interface have
# one owner.
#
# we_gdbmi.c holds, sizes, copies and refuses the bytes of an MI line: a
# record and a splitter grow as the line needs, up to one bound,
# E_GDBMI_RECORD_MAX.  A site that holds a line of gdb in an array of its own,
# or compares a length with the bound, is how one limit became three that
# disagreed (a splitter of 32 KiB, a copy of 32 KiB, an arena of 53 KiB) and a
# stack of 64 frames at a long folder was read as "the program has exited".
#
#   check-gdbmi-record.sh [--srcdir DIR]
#
# Five rules, each with a canary: the script plants an offender in a copy of
# the sources and fails when the rule does not name it, so a scanner gone
# blind fails instead of passing.
#
#  1. No fixed MI buffer outside the owner.  In a top level source or header
#     other than we_gdbmi.c and we_gdbmi.h, an array declarator whose size
#     names E_GDBMI_ fails.  In we_gdbmi.h, the definitions of E_GDBMI_RECORD
#     and E_GDBMI_SPLIT hold no array but the record's class.
#  2. The old ceilings stay gone.  The names of the fixed arenas and of the
#     function that copied a line into one appear in no source and no test
#     (comments are not read).
#  3. One bound.  E_GDBMI_RECORD_MAX is defined once, in we_gdbmi.h, and is
#     compared with a length only in we_gdbmi.c; outside it the bound is used
#     in a compile-time check (a typedef of a negative size, whose line ends
#     "? 1 : -1]"), nowhere else.
#  4. Two readers.  Outside we_gdbmi.c, e_gdbmi_parse_span, e_gdbmi_parse_line
#     and e_gdbmi_read_result are called only in e_d_gm_read_answer and
#     e_d_gm_read_line, and e_gdbmi_console_join only in
#     e_d_gm_version_answered.
#  6. The engine's cut is counted.  In we_debreq.c only the functions that
#     cut an answer compare with a room, and the one that drops bytes counts
#     them in the answer's dropped.
#
# Exit: 0 clean, 1 offenders or a blind scanner.

SRCDIR=${srcdir:-.}
BAD=1

while [ $# -gt 0 ]; do
  case $1 in
    --srcdir) shift; SRCDIR=$1 ;;
    *) echo "check-gdbmi-record: unknown argument $1" >&2; exit $BAD ;;
  esac
  shift
done

OWNER_HEADER=we_gdbmi.h
OWNER_SOURCE=we_gdbmi.c
BOUND=E_GDBMI_RECORD_MAX

# Rule 2: the names that are gone.
GONE='E_GDBMI_LINE_MAX|E_GDBMI_TEXT_MAX|E_GDBMI_NODES_MAX|E_GDBMI_ERR_TOO_BIG|E_GDBMI_ERR_LONG|e_gdbmi_parse_result|e_d_gm_result'
# Rule 4: the only functions outside the owner that call a parser entry.
PARSER_CALLERS='e_d_gm_read_answer e_d_gm_read_line'
# Rule 6: the only functions of the request engine that compare with a room
# and so may cut bytes of an answer (and the one that grows a buffer).
CUTTERS='buf_reserve answer_append_upto answer_append_err answer_place e_d_req_set_reason'

. "$(dirname "$0")/workdir.sh"
work_dir gdbmi-record $BAD
: > "$WORK/problems"

problem() { echo "$*" >> "$WORK/problems"; }

# The sources as they are now: the end of the script checks that no canary
# changed one.
SUMS_BEFORE=$(cksum "$SRCDIR"/*.c "$SRCDIR"/*.h "$SRCDIR"/tests/*.c "$SRCDIR"/tests/*.h 2>/dev/null)

# strip_comments FILE - the file's lines with comments blanked, string
# literals kept, one output line per input line.
strip_comments() {
  # The answer depends on the bytes of the file only, so it is made once for
  # each content: every canary scans a tree that differs in one file, and
  # reading every file character by character again for each took minutes.
  strip_path "$1"
  cat "$SC_PATH"
}

# strip_path FILE - SC_PATH is the file that holds strip_comments of FILE,
# SC_KEY the key of its content.
strip_path() {
  set -- "$1" $(cksum < "$1")
  SC_KEY=$2-$3
  SC_PATH=$WORK/strip/$SC_KEY
  if [ ! -f "$SC_PATH" ]; then
    mkdir -p "$WORK/strip"
    strip_comments_read "$1" > "$SC_PATH.$$" && mv "$SC_PATH.$$" "$SC_PATH"
  fi
}

strip_comments_read() {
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

# struct_arrays FILE NAME - "line|text" of each array declarator inside the
# definition of the struct typedef'd as NAME, except the record's class.
struct_arrays() {
  awk -v name="$2" '
    /^typedef struct/ { buf = ""; start = NR; inside = 1; next }
    inside && /^}[ \t]*[A-Za-z_]+[ \t]*;/ {
      closing = $0; sub(/^}[ \t]*/, "", closing); sub(/[ \t]*;.*$/, "", closing)
      inside = 0
      if (closing != name) next
      n = split(buf, rows, "\n")
      for (i = 1; i <= n; i++)
        if (rows[i] ~ /\[[^]]*\]/ && rows[i] !~ /klass\[/)
          print rows[i]
      next
    }
    inside { buf = buf $0 "\n" }' "$1"
}

# file_findings REL STRIPPED - what rules 1 to 4 find in one source: REL is
# its name under the tree, STRIPPED its text without comments.  Rule 2 reads
# every file, rules 1, 3 and 4 the top level ones other than the owner.
file_findings() {
  rel=$1; s=$2
  # 2. the old ceilings stay gone
  grep -n -w -E "$GONE" "$s" | while IFS= read -r hit; do
    echo "R2: a ceiling the owner removed is back: $rel:${hit%%:*}"
  done
  case $rel in */*|"$OWNER_SOURCE"|"$OWNER_HEADER") return 0 ;; esac
  # 1. no fixed MI buffer outside the owner
  grep -n -E '\[[^]]*E_GDBMI_[A-Z_]*[^]]*\]' "$s" | while IFS= read -r hit; do
    echo "R1: an array sized by E_GDBMI_ outside the owner: $rel:${hit%%:*}"
  done
  # 3. the bound is defined once and compared only by the owner
  grep -n -E "^[[:space:]]*#[[:space:]]*define[[:space:]]+$BOUND([^A-Za-z0-9_]|\$)" "$s" |
    while IFS= read -r hit; do
      echo "R3: $BOUND is defined outside $OWNER_HEADER: $rel:${hit%%:*}"
    done
  grep -n -w "$BOUND" "$s" | grep -v -F '? 1 : -1]' |
    grep -v -E "^[0-9]+:[[:space:]]*#" | while IFS= read -r hit; do
      echo "R3: $BOUND is used outside the owner and a compile-time check: $rel:${hit%%:*}"
    done
  # 4. two callers of the parser
  awk -v rel="$rel" -v ok="$PARSER_CALLERS" '
    BEGIN { n = split(ok, a, " "); for (i = 1; i <= n; i++) allowed[a[i]] = 1 }
    /^[A-Za-z_][A-Za-z0-9_ \t\*]*[ \t\*][A-Za-z_][A-Za-z0-9_]*[ \t]*\(/ && $0 !~ /;[ \t]*$/ {
      s = $0; sub(/[ \t]*\(.*$/, "", s); sub(/^.*[ \t\*]/, "", s); fn = s }
    /(^|[^A-Za-z0-9_])(e_gdbmi_parse_span|e_gdbmi_parse_line|e_gdbmi_read_result)[ \t]*\(/ {
      if (!(fn in allowed))
        print "R4: the parser is called outside " ok ": " rel ":" NR " in " fn }
    /(^|[^A-Za-z0-9_])e_gdbmi_console_join[ \t]*\(/ {
      if (fn != "e_d_gm_version_answered")
        print "R4: e_gdbmi_console_join is called outside e_d_gm_version_answered: " rel ":" NR " in " fn }
  ' "$s"
}

# scan_tree DIR OUT - run the three rules on the sources under DIR; the
# findings go to OUT, one per line.
scan_tree() {
  dir=$1; out=$2
  t=$(mktemp -d "$WORK/scan.XXXXXX")
  mkdir "$t/s"
  : > "$out"
  # Rules 1 to 4 read one file at a time: what they find in a file depends on
  # its bytes and its name only, so it is made once for each content.
  for f in "$dir"/*.c "$dir"/*.h "$dir"/tests/*.c "$dir"/tests/*.h; do
    [ -f "$f" ] || continue
    rel=${f#"$dir"/}
    strip_path "$f"
    case $rel in tests/*) tag=tests_${rel#tests/} ;; *) tag=$rel ;; esac
    found=$WORK/found/$SC_KEY.$tag
    if [ ! -f "$found" ]; then
      mkdir -p "$WORK/found"
      file_findings "$rel" "$SC_PATH" > "$found.$$" && mv "$found.$$" "$found"
    fi
    [ -s "$found" ] && cat "$found" >> "$out"
  done

  # 1. no fixed MI buffer outside the owner
  : > "$t/s/$OWNER_HEADER"
  [ -f "$dir/$OWNER_HEADER" ] && strip_comments "$dir/$OWNER_HEADER" > "$t/s/$OWNER_HEADER"
  [ -s "$t/s/$OWNER_HEADER" ] && grep -q "E_GDBMI_RECORD" "$t/s/$OWNER_HEADER" ||
    echo "R1: $OWNER_HEADER does not define E_GDBMI_RECORD (the scan is blind or the owner is gone)" >> "$out"
  for name in E_GDBMI_RECORD E_GDBMI_SPLIT; do
    struct_arrays "$t/s/$OWNER_HEADER" "$name" | while IFS= read -r row; do
      echo "R1: $name holds a fixed array in $OWNER_HEADER:$row"
    done >> "$out"
  done

  # 3. one bound: defined once, compared only by the owner
  n=$(grep -c -E "^[[:space:]]*#[[:space:]]*define[[:space:]]+$BOUND([^A-Za-z0-9_]|\$)" "$t/s/$OWNER_HEADER")
  [ "$n" = 1 ] || echo "R3: $BOUND is defined $n times in $OWNER_HEADER, it should be once" >> "$out"

  # 6. the engine's cut is counted
  if [ -f "$dir/we_debreq.c" ]; then
    strip_comments "$dir/we_debreq.c" > "$t/s/we_debreq.c"
    awk -v ok="$CUTTERS" '
      BEGIN { n = split(ok, a, " "); for (i = 1; i <= n; i++) allowed[a[i]] = 1 }
      /^[A-Za-z_][A-Za-z0-9_ \t\*]*[ \t\*][A-Za-z_][A-Za-z0-9_]*[ \t]*\(/ && $0 !~ /;[ \t]*$/ {
        s = $0; sub(/[ \t]*\(.*$/, "", s); sub(/^.*[ \t\*]/, "", s); fn = s }
      /([<>]=?[ \t]*room([^A-Za-z0-9_]|$)|(^|[^A-Za-z0-9_])room[ \t]*[<>])/ {
        if (!(fn in allowed))
          print "R6: bytes of an answer are cut in " fn " at we_debreq.c:" NR ", outside " ok }
      fn == "answer_append_upto" && /dropped/ { counted = 1 }
      END { if (!counted) print "R6: answer_append_upto does not count what it drops" }
    ' "$t/s/we_debreq.c" >> "$out"
  else
    echo "R6: we_debreq.c not found (the scan is blind)" >> "$out"
  fi
  rm -rf "$t"
}

# sums - the checksum of every source the checks read, in a fixed order.
sums() {
  cksum "$SRCDIR"/*.c "$SRCDIR"/*.h "$SRCDIR"/tests/*.c "$SRCDIR"/tests/*.h 2>/dev/null
}

# read_only_sources - one read-only copy of the sources, made once.  A tree
# of a canary links to it and never to the real sources, so a write through
# a link fails (the copy has no write permission) and cannot reach the
# user's tree.
read_only_sources() {
  [ -d "$WORK/ro" ] && return 0
  mkdir "$WORK/ro" "$WORK/ro/tests" || return 1
  for f in "$SRCDIR"/*.c "$SRCDIR"/*.h "$SRCDIR"/tests/*.c "$SRCDIR"/tests/*.h; do
    rel=${f#"$SRCDIR"/}
    [ -f "$f" ] && cat "$f" > "$WORK/ro/$rel"
  done
  # The files only: a folder without write permission cannot be emptied.
  chmod a-w "$WORK"/ro/*.c "$WORK"/ro/*.h "$WORK"/ro/tests/*.c "$WORK"/ro/tests/*.h 2>/dev/null
  return 0
}

# copy_tree DIR - a tree of the sources, each file a link to the read-only
# copy.  A canary changes a file only through plant_line or own_file.
copy_tree() {
  mkdir -p "$1/tests"
  read_only_sources
  for f in "$WORK"/ro/*.c "$WORK"/ro/*.h; do [ -f "$f" ] && ln -s "$f" "$1/"; done
  for f in "$WORK"/ro/tests/*.c "$WORK"/ro/tests/*.h; do [ -f "$f" ] && ln -s "$f" "$1/tests/"; done
}

# own_file TREE FILE - FILE of the tree as a file of its own, with the
# permissions to be changed.
own_file() {
  rm -f "$1/$2"
  cat "$WORK/ro/$2" > "$1/$2"
}

# plant_line TREE FILE LINE - the one way a canary adds a line to a source.
plant_line() {
  own_file "$1" "$2"
  printf '%s\n' "$3" >> "$1/$2"
}

# canary RULE FILE LINE - the rule must name the offender planted in a copy.
canary() {
  rule=$1; file=$2; line=$3
  rm -rf "$WORK/copy"
  copy_tree "$WORK/copy"
  if [ ! -f "$WORK/copy/$file" ]; then
    problem "canary $rule: $file not found under $SRCDIR (the scan is blind)"
    return
  fi
  plant_line "$WORK/copy" "$file" "$line"
  scan_tree "$WORK/copy" "$WORK/canary.out"
  grep -q "^$rule:" "$WORK/canary.out" ||
    problem "canary $rule: a planted offender in $file was not named (the rule is blind)"
}

# canary_in_struct NAME - an array planted inside the definition of NAME.
canary_in_struct() {
  rm -rf "$WORK/copy"
  copy_tree "$WORK/copy"
  # The array goes in just before the closing line of the struct NAME.
  awk -v name="$1" '
    /^typedef struct/ { open = 1; held = "" }
    open {
      if ($0 ~ /^}[ \t]*[A-Za-z_]+[ \t]*;/) {
        closing = $0; sub(/^}[ \t]*/, "", closing); sub(/[ \t]*;.*$/, "", closing)
        if (closing == name) held = held " char planted[4096];\n"
        printf "%s%s\n", held, $0
        open = 0
      } else held = held $0 "\n"
      next
    }
    { print }' "$WORK/copy/$OWNER_HEADER" > "$WORK/planted.h"
  rm -f "$WORK/copy/$OWNER_HEADER"
  cp "$WORK/planted.h" "$WORK/copy/$OWNER_HEADER"
  scan_tree "$WORK/copy" "$WORK/canary.out"
  grep -q "^R1:.*$1 holds a fixed array" "$WORK/canary.out" ||
    problem "canary R1: an array planted in $1 was not named (the rule is blind)"
}

if [ ! -f "$SRCDIR/$OWNER_HEADER" ] || [ ! -f "$SRCDIR/we_debug.c" ]; then
  problem "canary: $OWNER_HEADER or we_debug.c not found under $SRCDIR (the scan is blind)"
else
  scan_tree "$SRCDIR" "$WORK/real.out"
  cat "$WORK/real.out" >> "$WORK/problems"
  canary R1 we_debug.c 'static char own_line[E_GDBMI_RECORD_MAX];'
  canary_in_struct E_GDBMI_RECORD
  canary_in_struct E_GDBMI_SPLIT
  canary R2 we_debug.c '#define E_GDBMI_LINE_MAX 32768'
  canary R2 tests/test_gdbmi.c 'static int own = e_gdbmi_parse_result(0, 0, 0);'
  canary R3 we_debug.c '#define E_GDBMI_RECORD_MAX 5'
  canary R3 we_debug.c 'static int own_fits(size_t n) { return n > E_GDBMI_RECORD_MAX; }'
  canary R4 we_debug.c 'static int own_read(const char *l, E_GDBMI_RECORD *r) { return e_gdbmi_parse_line(l, r); }'
  canary R4 we_debug.c 'static void own_join(const char *t, char *o, size_t n) { e_gdbmi_console_join(t, o, n); }'
  canary R6 we_debreq.c 'static void own_cut(size_t n, size_t room) { if (n > room) n = room; }'
fi

[ "$(sums)" = "$SUMS_BEFORE" ] ||
  problem "the sources under $SRCDIR changed while the check ran (a canary wrote into them)"

if [ -s "$WORK/problems" ]; then
  echo "check-gdbmi-record: FAIL"
  cat "$WORK/problems"
  exit $BAD
fi
echo "check-gdbmi-record: ok (5 rules, 10 canaries)"
exit 0
